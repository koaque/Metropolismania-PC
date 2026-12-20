// Controller input as the game sees it: held and newly pressed buttons, and input focus. While an owner
// holds the focus, every other owner gets the buttons without the focus mask.

#include "game_functions.h"
#include "game_globals.h"
#include "sdk.h"

namespace mm
{
    namespace
    {
        constexpr uint32_t kBufferBytes = 32; // what the pad library fills for a port

        uint32_t withoutFocus(uint32_t buttons, int owner)
        {
            const int32_t focus = globals::padFocusOwner;
            return focus != pad_focus::kNobody && focus != owner ? buttons & ~globals::padFocusMask : buttons;
        }
    }

    uint32_t Pad_Pressed(int owner) { return withoutFocus(globals::padPressed, owner); }
    uint32_t Pad_Held(int owner) { return withoutFocus(globals::padHeld, owner); }

    // Drops the focus if `owner` holds it (kAnyone: whoever holds it).
    void Pad_ReleaseFocus(int owner)
    {
        if (owner == pad_focus::kAnyone || globals::padFocusOwner == owner)
        {
            globals::padFocusOwner = pad_focus::kNobody;
            globals::padFocusMask = 0;
        }
    }

    // Held buttons with auto-repeat, for menus: on a new press at once (and the next repeat 30 frames later),
    // then every 5 frames while held; 0 in between.
    int Pad_GetRepeat()
    {
        globals::padRepeat = 0;
        if (globals::padPressed != 0)
        {
            const uint32_t held = globals::padHeld;
            if (held != 0)
                globals::padRepeatTimer = 30;
            globals::padRepeat = held;
        }
        else
        {
            if (globals::padRepeatTimer != 0)
                --globals::padRepeatTimer;
            if (globals::padRepeatTimer == 0)
            {
                globals::padRepeatTimer = 5;
                globals::padRepeat = globals::padHeld;
            }
        }
        return globals::padRepeat;
    }

    // Consumes a Cross press: it disappears from this frame's buttons and stays out of the held ones
    // until it is released, so the next screen does not see it again.
    void Pad_SwallowCross()
    {
        globals::padSwallowCross = 1;
        globals::padHeld &= ~pad::kCross;
        globals::padPressed &= ~pad::kCross;
    }

    // The port's pad buffer once the pad is ready (state 100), else 0.
    int Pad_GetData(int padPort)
    {
        const uint32_t index = padPort;
        if (globals::padPortStates[index] != 100)
            return 0;
        return globals::kPadBuffers.address + kBufferBytes * index;
    }

    PORT_FN(Pad_SwallowCross);
    PORT_FN(Pad_Pressed);
    PORT_FN(Pad_Held);
    PORT_FN(Pad_ReleaseFocus);
    PORT_FN(Pad_GetRepeat);
    PORT_FN(Pad_GetData);

    // Takes the pad focus for `owner` (buttons in `mask` hidden from others) unless someone holds it.
    void Pad_TakeFocus(int owner, int mask)
    {
        if (globals::padFocusOwner != pad_focus::kNobody)
            return;
        globals::padFocusOwner = owner;
        globals::padFocusMask = mask;
    }

    PORT_FN(Pad_TakeFocus);

    // ---- controller set-up and polling

    namespace
    {
        // Per-port words (two ports, 4 bytes each): the state machine's state (padPortStates), the frame count the pad
        // library last reported and the one before (the pad is dropped when it changes without being asked to), the fault
        // code of a pad that could not be set up, and one more word that only start-up clears.

        // The pad library's request states: waiting for a request to finish steps the state back one, so the same call
        // is made again until the request is done.
        enum PadState : int32_t
        {
            None = 0,
            SetModeWait = 0x2A,    // set main mode requested: finished (0), or still pending (1)
            SetMainMode = 0x29,
            QueryDualShock = 0x28,
            ActAlign = 0x46,
            InfoPressModeWait = 0x47,
            EnterPressMode = 0x4C,
            EnterPressModeWait = 0x4D,
            Failed = 99,
            Ready = 100,
        };
    }

    void PadInit()
    {
        sdk::scePadInit(0);
        for (uint32_t port = 0; port < 2u; ++port)
        {
            globals::padPortStates[port] = 0;
            globals::padFrame[port] = 0;
            globals::padLastFrame[port] = 0;
            globals::padFault[port] = 0;
            globals::padUnused[port] = 0;
            sdk::scePadPortOpen(port, 0, globals::kPadPortBuffers.as<uint8_t>() + 256 * port);
        }
        sdk::sceGsSyncPath(0, 0);
    }

    // Steps each port's set-up state machine (finding out what controller it is, switching a DualShock to analog mode and
    // pressure sensitivity), and once a pad is ready (100) reads its buttons; a pad whose frame counter changed unasked is
    // set up again from state 0.
    void Pad_Poll()
    {
        for (int port = 0; port < 2; ++port)
        {
            int32_t &state = globals::padPortStates[port], &fault = globals::padFault[port];
            const int64_t status = sdk::scePadGetState(port, 0);
            if (status == 0)
                state = 0;
            switch (state)
            {
            case EnterPressModeWait:
                if (sdk::scePadGetReqState(port, 0) == 1)
                    --state;
                if (sdk::scePadGetReqState(port, 0) == 0)
                {
                    state = Failed;
                    fault = 0x71;
                }
                break;
            case EnterPressMode:
                if (sdk::scePadEnterPressMode(port, 0) == 1)
                    ++state;
                break;
            case InfoPressModeWait:
                if (sdk::scePadGetReqState(port, 0) == 1)
                    --state;
                if (sdk::scePadGetReqState(port, 0) == 0)
                {
                    if (sdk::scePadInfoPressMode(port, 0) == 1)
                        state = EnterPressMode;
                    else
                    {
                        state = Failed;
                        fault = 0x70;
                    }
                }
                break;
            case ActAlign:
                globals::padActAlignData[0] = 0;
                globals::padActAlignData[1] = 1;
                for (uint32_t i = 2; i < 6u; ++i)
                    globals::padActAlignData[i] = 0xFF;
                if (sdk::scePadSetActAlign(0, 0, globals::padActAlignData) != 0)
                    ++state;
                break;
            case SetModeWait:
                if (sdk::scePadGetReqState(port, 0) == 1)
                    --state;
                if (sdk::scePadGetReqState(port, 0) == 0)
                    state = 0;
                break;
            case SetMainMode:
                if (sdk::scePadSetMainMode(port, 0, 1, 2) == 1)
                    ++state;
                break;
            case QueryDualShock:
                if (sdk::scePadInfoMode(port, 0, 4, -1) != 0)
                {
                    ++state;
                    if (sdk::scePadSetMainMode(port, 0, 1, 2) == 1)
                        ++state;
                }
                else
                {
                    state = Failed;
                    fault = 0x40;
                }
                break;
            case None:
                if (status == 6 || status == 2)
                {
                    int64_t mode = sdk::scePadInfoMode(port, 0, 1, 0);
                    if (mode != 0)
                    {
                        const int64_t term = sdk::scePadInfoMode(port, 0, 2, 0);
                        if (0 < term)
                            mode = term;
                        if (mode == 7)
                            state = ActAlign;
                        else if (mode == 4)
                            state = QueryDualShock;
                        else
                        {
                            state = Failed;
                            fault = 0x20;
                        }
                    }
                }
                break;
            default:
                if (status == 6 || status == 2)
                {
                    state = Ready;
                    sdk::scePadRead(port, 0, globals::kPadBuffers.as<uint8_t>() + kBufferBytes * port);
                    const int32_t last = globals::padLastFrame[port];
                    if (last != 0 && globals::padFrame[port] != last)
                    {
                        globals::padLastFrame[port] = 0;
                        state = 0;
                    }
                    globals::padLastFrame[port] = globals::padFrame[port];
                }
                break;
            }
        }
    }

    PORT_FN(PadInit);
    PORT_FN(Pad_Poll);

    // Once a frame: polls the pads and builds the button words from the first one's buffer. The two button bytes (+2, +3) are
    // active low and are turned round; on an analog pad (mode 7 in the high nibble of +1) each stick axis (+4..+7) beyond a
    // quarter of its travel either way counts as a button (the left stick as the direction buttons). The newly pressed buttons are those not held
    // the frame before; Cross is kept out of both while it is being swallowed (mm_Pad_SwallowCross) and the swallow ends
    // when Cross is let go. The result is the buffer's address (0 when the pad is not ready).
    int Pad_Update()
    {
        Pad_Poll();
        const int data = Pad_GetData(0);
        globals::padData = data;
        uint32_t held = 0;
        if (data != 0)
        {
            const GuestPtr<uint8_t> buffer{static_cast<uint32_t>(data)};
            held = ((static_cast<uint32_t>(buffer[2]) << 8) | buffer[3]) ^ 0xFFFF;
            if ((buffer[1] & 0xF0) == 0x70)
            {
                const auto axis = [&](int32_t at, uint32_t low, uint32_t high) {
                    const uint32_t value = buffer[at];
                    if (value < 64)
                        held |= low;
                    else if (value >= 193)
                        held |= high;
                };
                axis(4, pad::kRightStickLeft, pad::kRightStickRight);
                axis(5, pad::kRightStickUp, pad::kRightStickDown);
                axis(6, pad::kLeft, pad::kRight);
                axis(7, pad::kUp, pad::kDown);
            }
        }
        globals::padHeld = held;
        globals::padPressed = held & ~globals::padHeldBefore;
        globals::padHeldBefore = held;
        if ((held & pad::kCross) == 0)
            globals::padSwallowCross = 0;
        if (globals::padSwallowCross != 0)
            globals::padHeld &= ~pad::kCross;
        return data;
    }

    PORT_FN(Pad_Update);
}
