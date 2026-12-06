// MODMIDI.IRX (Sony's MIDI sequencer module of the CSL, the component sound library) as readable C++, written from what the module
// does (plan Z-A4, the middle path: see sdrdrv.cpp). Each input port holds a sound file (chunks "IECS", "Vers", "Head", "Midi", "Song")
// and a sequencer environment (sceMidiEnv, config/iop/yysound_types.h); every tick the playing ports read their MIDI events up to the
// current position and append the channel messages to the output buffers of the ports each channel is routed to, for the hardware
// synthesizer (MODHSYN) to play.
//
// The environment's private part (sceMidiEnv::system, from +0x54) is the track: +0x14 the read position, +0x18 the tick of the next
// event, +0x1C the time left over, +0x20 the ticks a call adds, +0x24 the file's division, +0x28 the microseconds of a quarter note,
// +0x2C the tempo scale, +0x30 the running status, +0x31 a running-status flag, +0x32 the master volume, +0x36 the channels in use,
// +0x38 and +0x48 a volume per channel, from +0x58 the last controller values of each channel (12 bytes a channel, 0xFF = none).
// The functions the game never reaches stay the original's code (call(at(...))).

#include "iop_port.h"
#include "modmidi_functions.h"

namespace iop::modmidi
{
    namespace
    {
        constexpr uint32_t at(uint32_t moduleOffset) { return kBase + moduleOffset; }

        uint32_t imp(uint32_t stubOffset, unsigned arguments, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0)
        {
            return callImport(at(stubOffset), arguments, a0, a1, a2, a3);
        }

        // ---- the module's variables and tables (offsets in its image)
        constexpr uint32_t kExportTable = 0x33C0;
        Var<int32_t> errorMessages{at(0x3B68)};          // module option: print errors
        Var<int32_t> debugMessages{at(0x3B6C)};          // module option: print chunk ids and tempos
        constexpr uint32_t kOptions = 0x3B70;            // the module's options: 12 bytes each (name, length, variable), ended by length 0
        constexpr uint32_t kChannelBits = 0x3BB0;        // uint16[16]: the bit of each channel
        Var<uint32_t> ticksPerCall{at(0x3BF0)};          // sceMidi_Init's clock << 7
        // chunk ids, compared with a chunk's first 8 bytes
        constexpr uint32_t kIdSony = 0x356C, kIdVersion = 0x3574, kIdHeader = 0x357C, kIdSong = 0x3584, kIdMidi = 0x358C;
        // strings, passed by address
        constexpr uint32_t kTextChunkId = 0x3554, kTextTempoLength = 0x35EC, kTextTempo = 0x3614, kTextOverrun = 0x3640;
        constexpr uint32_t kTextRunningStatus = 0x365C, kTextUnknownStatus = 0x3684;
        constexpr uint32_t kTextLoopDuplicate = 0x35A0, kTextLoopNotFound = 0x35D0, kTextSysExOverrun = 0x3620;
        constexpr uint32_t kRepeatInfo = 0x3BD0;           // what the repeat callback is given: +1 the count, +2 the pass, +4 the loop
        constexpr uint32_t kTrackLoops = 0x174;            // 8 loop points of 12 bytes: id (0xFF free), count, running status and
                                                           // flag, the tick and the read position at the loop's start

        // ---- the environment (sceMidiEnv) and its track (the private part)
        constexpr uint32_t kEnvMidiNum = 0x04, kEnvPosition = 0x08, kEnvStatus = 0x0C, kEnvOutPort = 0x10, kEnvExcOutPort = 0x30;
        constexpr uint32_t kEnvChMsgCallBack = 0x34, kEnvChMsgData = 0x38, kEnvMetaMsgCallBack = 0x3C, kEnvMetaMsgData = 0x40;
        constexpr uint32_t kEnvExcMsgCallBack = 0x44, kEnvRepeatCallBack = 0x4C;
        constexpr uint32_t kTrack = 0x54;
        constexpr uint32_t kTrackHeader = 0x00, kTrackMidi = 0x04, kTrackSong = 0x08, kTrackProgramTable = 0x0C, kTrackStart = 0x10;
        constexpr uint32_t kTrackCursor = 0x14, kTrackNextTick = 0x18, kTrackLeftOver = 0x1C, kTrackTickStep = 0x20, kTrackDivision = 0x24;
        constexpr uint32_t kTrackQuarterNote = 0x28, kTrackTempoScale = 0x2C, kTrackRunning = 0x30, kTrackRunningFlag = 0x31;
        constexpr uint32_t kTrackMasterVolume = 0x32, kTrackChannelsUsed = 0x36, kTrackVolume = 0x38, kTrackVolume2 = 0x48;
        constexpr uint32_t kTrackControllers = 0x58; // per channel, 12 bytes
        // within a channel's controllers
        constexpr uint32_t kCtlProgram = 0x0, kCtlBank = 0x1, kCtlModulation = 0x2, kCtlBreath = 0x3, kCtlPortamentoTime = 0x4;
        constexpr uint32_t kCtlVolume = 0x5, kCtlPan = 0x6, kCtlExpression = 0x7, kCtlSustain = 0x8, kCtlPortamento = 0x9, kCtlPitchBend = 0xA;
        constexpr uint32_t kStatusLoaded = 1, kStatusPlaying = 2, kStatusEnded = 4;

        uint32_t controllers(uint32_t track, uint32_t channel) { return track + kTrackControllers + channel * 12u; }
        uint32_t channelBit(uint32_t channel) { return load<uint16_t>(at(kChannelBits) + (channel & 0xFu) * 2u); }

        // The group's buffer context `index`: its buffer (the second word of the 8 byte pair).
        uint32_t groupBuffer(uint32_t group, uint32_t index) { return load<uint32_t>(load<uint32_t>(group + 4) + index * 8u + 4u); }

        [[noreturn]] void divisionByZero(const char *where) { fatal(where, 0); }
    }

    // ---- reading the sequence

    // A variable length number (7 bits a byte, the high bit set on all but the last) at the track's read position.
    uint32_t ReadVariableLength(uint32_t track)
    {
        uint32_t cursor = load<uint32_t>(track + kTrackCursor);
        uint32_t value = 0;
        uint8_t byte;
        do
        {
            byte = load<uint8_t>(cursor++);
            value = value * 0x80u + (byte & 0x7Fu);
        } while ((byte & 0x80u) != 0);
        store<uint32_t>(track + kTrackCursor, cursor);
        return value;
    }

    // The delta time before the next event, added to its tick; skipped once after a running status was cut (the flag).
    uint32_t ReadDeltaTime(uint32_t track)
    {
        if (load<uint8_t>(track + kTrackRunningFlag) != 0)
        {
            store<uint8_t>(track + kTrackRunningFlag, 0);
            return 0;
        }
        const uint32_t delta = ReadVariableLength(track);
        store<uint32_t>(track + kTrackNextTick, load<uint32_t>(track + kTrackNextTick) + delta);
        return delta;
    }

    // The ticks each call adds: the quarter note in microseconds over the division and the tempo scale (two 32 bit steps).
    void UpdateTickStep(uint32_t track)
    {
        const uint32_t division = load<uint32_t>(track + kTrackDivision);
        const uint32_t scale = load<uint32_t>(track + kTrackTempoScale);
        if (division == 0 || scale == 0)
            divisionByZero("MODMIDI: tick step with a zero division or tempo scale");
        const uint32_t quarter = load<uint32_t>(track + kTrackQuarterNote);
        store<uint32_t>(track + kTrackTickStep, (((quarter << 7) / division) << 8) / scale);
    }

    // The output buffer `index` of the output group (`outputs`: count, pairs), 0 past its end.
    uint32_t OutputBuffer(uint32_t index, uint32_t outputs)
    {
        if (index < load<uint32_t>(outputs))
            return load<uint32_t>(outputs + 4) + index * 8u;
        return 0;
    }

    // A channel's volume as sent: its two volumes and the master volume (0x80 each is unity), at most 127.
    uint32_t ChannelVolume(uint32_t track, uint32_t channel)
    {
        const uint32_t at = track + (channel & 0xFFu);
        const uint32_t volume = (static_cast<uint32_t>(load<uint8_t>(at + kTrackVolume)) * load<uint8_t>(at + kTrackVolume2) *
                                 load<uint8_t>(track + kTrackMasterVolume)) >> 14;
        return volume > 0x7F ? 0x7F : volume;
    }

    // A channel message (`size` bytes, low first) to every output port the channel is routed to (the environment's outPort mask). The
    // channel message callback may change it first (0 drops it). The channel is marked used.
    void SendChannelMessage(uint32_t env, uint32_t track, uint32_t outputs, uint32_t message, int32_t size)
    {
        Frame stack(frame::SendChannelMessage);
        message &= 0x7F7FFFu;
        const uint32_t callback = load<uint32_t>(env + kEnvChMsgCallBack);
        if (callback != 0)
        {
            message = call(callback, message, load<uint32_t>(env + kEnvChMsgData));
            if (message == 0)
                return;
        }
        store<uint16_t>(track + kTrackChannelsUsed, static_cast<uint16_t>(load<uint16_t>(track + kTrackChannelsUsed) | channelBit(message)));
        if (outputs == 0)
            return;
        uint32_t ports = load<uint16_t>(env + kEnvOutPort + (message & 0xFu) * 2u);
        uint32_t index = 0;
        while (ports != 0)
        {
            uint32_t step = 1;
            if ((ports & 1u) != 0)
            {
                const uint32_t pair = OutputBuffer(index, outputs);
                if (pair != 0)
                {
                    const uint32_t buffer = load<uint32_t>(pair + 4);
                    const uint32_t used = load<uint32_t>(buffer + 4);
                    const uint32_t after = used + static_cast<uint32_t>(size);
                    if (load<uint32_t>(buffer) < after + 8u)
                    {
                        if (errorMessages != 0)
                            imp(stub::printf, 1, at(kTextOverrun));
                    }
                    else
                    {
                        store<uint32_t>(buffer + 4, after);
                        uint32_t out = buffer + used + 8u;
                        uint32_t bytes = message;
                        for (int32_t i = 0; i < size; ++i, bytes >>= 8)
                            store<uint8_t>(out++, static_cast<uint8_t>(bytes));
                    }
                }
            }
            else if ((ports & 0xFu) == 0)
                step = 4;
            ports >>= step;
            index += step;
        }
    }

    // A meta event (type `type`): the meta message callback sees it first (0: the event is skipped, and the sequence goes on unless it is
    // the end of track). End of track (0x2F) stops the port; a tempo (0x51) of 3 bytes sets the quarter note. 0 stops the reading.
    uint32_t MetaEvent(uint32_t env, uint32_t track, uint32_t typeArgument)
    {
        Frame stack(frame::MetaEvent);
        const uint32_t length = ReadVariableLength(track);
        const uint32_t type = typeArgument & 0xFFu;
        const uint32_t callback = load<uint32_t>(env + kEnvMetaMsgCallBack);
        if (callback != 0 &&
            call(callback, type, load<uint32_t>(track + kTrackCursor), length, load<uint32_t>(env + kEnvMetaMsgData)) == 0)
        {
            store<uint32_t>(track + kTrackCursor, load<uint32_t>(track + kTrackCursor) + length);
            return type != 0x2F ? 1u : 0u;
        }
        if (type == 0x2F)
        {
            store<uint32_t>(env + kEnvStatus, load<uint32_t>(env + kEnvStatus) | kStatusEnded);
            return 0;
        }
        if (type != 0x51)
        {
            store<uint32_t>(track + kTrackCursor, load<uint32_t>(track + kTrackCursor) + length);
            return 1;
        }
        if (length != 3)
        {
            if (errorMessages != 0)
                imp(stub::printf, 2, at(kTextTempoLength), length);
            return 0;
        }
        const uint32_t cursor = load<uint32_t>(track + kTrackCursor);
        const uint32_t quarter = (static_cast<uint32_t>(load<uint8_t>(cursor)) << 16) + (static_cast<uint32_t>(load<uint8_t>(cursor + 1)) << 8) +
                                 load<uint8_t>(cursor + 2);
        store<uint32_t>(track + kTrackQuarterNote, quarter);
        if (debugMessages != 0)
        {
            if (quarter == 0)
                divisionByZero("MODMIDI: a tempo of zero");
            imp(stub::printf, 2, at(kTextTempo), 60000000u / quarter);
        }
        store<uint32_t>(track + kTrackCursor, load<uint32_t>(track + kTrackCursor) + 3);
        UpdateTickStep(track);
        return 1;
    }

    // The loop point `id` among the track's 8 (0 if none).
    uint32_t FindLoop(uint32_t loops, uint32_t id)
    {
        for (uint32_t i = 0; i < 8; ++i, loops += 12)
        {
            if (load<uint8_t>(loops) == (id & 0xFFu))
                return loops;
        }
        return 0;
    }

    // Loop points in the sequence by non-registered parameter numbers: NRPN 99 (0x63) with value 0 opens the data entry for a loop's
    // start (controller 6 names the loop: the position is remembered); with value 1, controller 38 (0x26) ends the loop: back to its
    // start, `value` times (0 forever). The repeat callback may refuse a pass. Without output ports (a seek) nothing loops.
    void RegisteredParameter(uint32_t env, uint32_t track, uint32_t number, uint32_t value, uint32_t outputs)
    {
        Frame stack(frame::RegisteredParameter);
        number &= 0xFFu;
        value &= 0xFFu;
        if (number == 0x63)
        {
            store<uint8_t>(track + 0x33, static_cast<uint8_t>(value));
            store<uint8_t>(track + 0x34, 0xFF);
            return;
        }
        if (number == 6)
        {
            store<uint8_t>(track + 0x34, static_cast<uint8_t>(value));
            if (load<uint8_t>(track + 0x33) != 0)
                return;
            uint32_t loop = FindLoop(track + kTrackLoops, value);
            if (loop == 0)
            {
                // the first free slot (past the last when none is free, as the original)
                loop = track + kTrackLoops;
                for (uint32_t i = 0; i < 8; ++i)
                {
                    if (load<uint8_t>(loop) == 0xFF)
                        break;
                    loop += 12;
                }
            }
            else if (load<uint8_t>(loop + 1) != 0xFF && errorMessages != 0)
                imp(stub::printf, 2, at(kTextLoopDuplicate), value);
            store<uint8_t>(loop + 0, static_cast<uint8_t>(value));
            store<uint8_t>(loop + 1, 0xFF);
            store<uint8_t>(loop + 2, load<uint8_t>(track + kTrackRunning));
            store<uint8_t>(loop + 3, load<uint8_t>(track + kTrackRunningFlag));
            store<uint32_t>(loop + 4, load<uint32_t>(track + kTrackNextTick));
            store<uint32_t>(loop + 8, load<uint32_t>(track + kTrackCursor));
            return;
        }
        if (number != 0x26)
            return;
        if (load<uint8_t>(track + 0x33) != 1 || load<uint8_t>(track + 0x34) == 0xFF || (load<uint32_t>(env + kEnvStatus) & 8u) != 0 ||
            outputs == 0)
            return;
        const uint32_t loop = FindLoop(track + kTrackLoops, load<uint8_t>(track + 0x34));
        if (loop == 0)
        {
            if (errorMessages != 0)
                imp(stub::printf, 2, at(kTextLoopNotFound), load<uint8_t>(track + 0x34));
            return;
        }
        if (load<uint8_t>(loop + 1) == 0xFF)
            store<uint8_t>(loop + 1, static_cast<uint8_t>(value));
        if (value != 0 && load<uint8_t>(loop + 1) == 0)
        {
            store<uint8_t>(loop + 1, 0xFF);
            return;
        }
        const uint32_t callback = load<uint32_t>(env + kEnvRepeatCallBack);
        if (callback != 0)
        {
            store<uint8_t>(at(kRepeatInfo) + 2, static_cast<uint8_t>(value - load<uint8_t>(loop + 1) + 1));
            store<uint32_t>(at(kRepeatInfo) + 4, load<uint8_t>(loop));
            store<uint8_t>(at(kRepeatInfo) + 1, static_cast<uint8_t>(value));
            if (call(callback, at(kRepeatInfo), load<uint32_t>(env + kEnvRepeatCallBack + 4)) == 0)
            {
                store<uint8_t>(loop + 1, 0xFF);
                return;
            }
        }
        store<uint32_t>(track + kTrackCursor, load<uint32_t>(loop + 8));
        const uint32_t tick = load<uint32_t>(loop + 4);
        store<uint32_t>(env + kEnvPosition, tick);
        store<uint32_t>(track + kTrackNextTick, tick);
        store<uint8_t>(track + kTrackRunningFlag, load<uint8_t>(loop + 3));
        store<uint8_t>(track + kTrackRunning, load<uint8_t>(loop + 2));
        if (value != 0)
            store<uint8_t>(loop + 1, static_cast<uint8_t>(load<uint8_t>(loop + 1) - 1));
    }

    void RegisteredParameterEntry(uint32_t env, uint32_t track, uint32_t number, uint32_t value)
    {
        RegisteredParameter(env, track, number, value, stackArgument(0));
    }

    // A continued system exclusive block (0xF7): skipped.
    void SysExContinued(uint32_t track)
    {
        store<uint32_t>(track + kTrackCursor, load<uint32_t>(track + kTrackCursor) - 1);
        const uint32_t length = ReadVariableLength(track);
        store<uint32_t>(track + kTrackCursor, load<uint32_t>(track + kTrackCursor) + length);
    }

    // A system exclusive message (0xF0): the callback sees it first (0 drops it); then 0xF0 and its bytes go to each port of the
    // exclusive output mask. (When port 0 is off the original skips four ports at once if any of ports 1 to 3 is on.)
    void SysExEvent(uint32_t env, uint32_t track, uint32_t outputs)
    {
        Frame stack(frame::SysExEvent);
        const uint32_t length = ReadVariableLength(track);
        const uint32_t callback = load<uint32_t>(env + kEnvExcMsgCallBack);
        if ((callback == 0 || call(callback, load<uint32_t>(track + kTrackCursor), length, load<uint32_t>(env + kEnvExcMsgCallBack + 4)) != 0) &&
            outputs != 0)
        {
            uint32_t ports = load<uint16_t>(env + kEnvExcOutPort);
            uint32_t index = 0;
            while (ports != 0)
            {
                uint32_t step = 1;
                if ((ports & 1u) == 0)
                {
                    if ((ports & 0xFu) != 0)
                        step = 4;
                }
                else
                {
                    const uint32_t pair = OutputBuffer(index, outputs);
                    if (pair != 0)
                    {
                        const uint32_t buffer = load<uint32_t>(pair + 4);
                        const uint32_t used = load<uint32_t>(buffer + 4);
                        if (load<uint32_t>(buffer) < used + length + 9u)
                        {
                            if (errorMessages != 0)
                                imp(stub::printf, 1, at(kTextSysExOverrun));
                        }
                        else
                        {
                            uint32_t out = buffer + used + 8u;
                            uint32_t in = load<uint32_t>(track + kTrackCursor);
                            store<uint32_t>(buffer + 4, used + 1u + length);
                            store<uint8_t>(out, 0xF0);
                            for (uint32_t i = 0; i < length; ++i)
                                store<uint8_t>(++out, load<uint8_t>(in++));
                        }
                    }
                }
                ports >>= step;
                index += step;
            }
        }
        store<uint32_t>(track + kTrackCursor, load<uint32_t>(track + kTrackCursor) + length);
    }

    // The events up to the environment's position: channel messages (controllers and programs remembered per channel) go to the output
    // ports; system exclusive and meta events are handled. 0 when the reading stops (end of track, an error), 1 otherwise.
    uint32_t PlayEvents(uint32_t env, uint32_t track, uint32_t outputs)
    {
        Frame stack(frame::PlayEvents);
        while (load<uint32_t>(track + kTrackNextTick) <= load<uint32_t>(env + kEnvPosition))
        {
            uint32_t cursor = load<uint32_t>(track + kTrackCursor);
            uint32_t status;
            uint32_t data1 = load<uint8_t>(cursor);
            store<uint32_t>(track + kTrackCursor, cursor + 1);
            if ((data1 & 0x80u) == 0)
            {
                status = load<uint8_t>(track + kTrackRunning);
                if (status == 0)
                {
                    if (errorMessages != 0)
                        imp(stub::printf, 3, at(kTextRunningStatus), data1, status);
                    return 0;
                }
            }
            else
            {
                status = data1;
                data1 = load<uint8_t>(cursor + 1);
                store<uint32_t>(track + kTrackCursor, cursor + 2);
            }
            if (status >= 0xF0)
            {
                store<uint8_t>(track + kTrackRunningFlag, 0);
                if (status == 0xF7)
                    SysExContinued(track);
                else if (status == 0xF0)
                    SysExEvent(env, track, outputs);
                else if (status == 0xFF)
                {
                    if (MetaEvent(env, track, data1) == 0)
                        return 0;
                }
                else
                {
                    if (errorMessages != 0)
                        imp(stub::printf, 2, at(kTextUnknownStatus), status);
                    return 0;
                }
                ReadDeltaTime(track);
                continue;
            }
            const uint32_t channel = status & 0xFu;
            const uint32_t kind = status & 0xF0u;
            const uint32_t ctl = controllers(track, channel);
            uint32_t message = status | data1 << 8;
            store<uint8_t>(track + kTrackRunning, static_cast<uint8_t>(status));
            uint32_t data2 = 0;
            int32_t size;
            // the third byte of a message, read at the cursor
            auto takeThird = [track]()
            {
                const uint32_t position = load<uint32_t>(track + kTrackCursor);
                store<uint32_t>(track + kTrackCursor, position + 1);
                return static_cast<uint32_t>(load<uint8_t>(position));
            };
            switch (kind)
            {
            case 0xB0:
            {
                data2 = takeThird();
                message |= data2 << 16;
                size = 3;
                const uint8_t value = static_cast<uint8_t>(data2 & 0x7Fu);
                switch (data1)
                {
                case 0x00: store<uint8_t>(ctl + kCtlBank, value); break;
                case 0x01: store<uint8_t>(ctl + kCtlModulation, value); break;
                case 0x02: store<uint8_t>(ctl + kCtlBreath, value); break;
                case 0x05: store<uint8_t>(ctl + kCtlPortamentoTime, value); break;
                case 0x06: case 0x26: case 0x62: case 0x63:
                    RegisteredParameter(env, track, data1, data2 & 0x7Fu, outputs);
                    break;
                case 0x07:
                {
                    // the volume is sent as heard: the channel volume through ChannelVolume
                    store<uint8_t>(track + kTrackVolume + channel, value);
                    store<uint8_t>(ctl + kCtlVolume, value);
                    const uint32_t heard = (data2 & 0x80u) | ChannelVolume(track, channel);
                    data2 = heard & 0xFFu;
                    message = (status | data1 << 8) | (heard << 16);
                    break;
                }
                case 0x0A: store<uint8_t>(ctl + kCtlPan, value); break;
                case 0x0B: store<uint8_t>(ctl + kCtlExpression, value); break;
                case 0x20: store<uint16_t>(env + kEnvOutPort + channel * 2u, static_cast<uint16_t>(1u << (data2 & 0xFu))); break;
                case 0x40: store<uint8_t>(ctl + kCtlSustain, value); break;
                case 0x41: store<uint8_t>(ctl + kCtlPortamento, value); break;
                default: break;
                }
                break;
            }
            case 0x90:
            case 0xE0:
                data2 = takeThird();
                message |= data2 << 16;
                size = 3;
                if (status > 0xDF)
                    store<uint16_t>(ctl + kCtlPitchBend, static_cast<uint16_t>(message >> 8));
                break;
            case 0xA0:
            {
                // with a program table the message is taken from it (and nothing more is read); without, a plain key pressure
                const uint32_t table = load<uint32_t>(track + kTrackProgramTable);
                size = 3;
                if (table == 0)
                {
                    data2 = takeThird();
                    message |= data2 << 16;
                }
                else
                {
                    const uint32_t entry = (channel | (data1 & 0xF0u)) * 2u;
                    if (entry < load<uint16_t>(table + 2))
                        message = (load<uint8_t>(table + entry + 4) | static_cast<uint32_t>(load<uint8_t>(table + entry + 5)) << 8) |
                                  (((data1 & 0xFu) << 3) | 7u) << 16;
                    else
                        size = 0;
                    data2 = 0;
                }
                break;
            }
            case 0xC0:
                store<uint8_t>(ctl + kCtlProgram, static_cast<uint8_t>(data1 & 0x7Fu));
                size = 2;
                break;
            case 0x80:
            case 0xD0:
                size = 2;
                break;
            default:
                if (errorMessages != 0)
                    imp(stub::printf, 2, at(kTextUnknownStatus), status);
                return 0;
            }
            if (size != 0)
                SendChannelMessage(env, track, outputs, message, size);
            store<uint8_t>(track + kTrackRunningFlag, static_cast<uint8_t>((data1 | data2) & 0x80u));
            ReadDeltaTime(track);
        }
        return 1;
    }

    // Sustain off and all notes off on every channel the port used.
    void ReleaseChannels(uint32_t env, uint32_t outputs)
    {
        Frame stack(frame::ReleaseChannels);
        for (uint32_t channel = 0; channel < 16; ++channel)
        {
            if ((load<uint16_t>(env + kTrack + kTrackChannelsUsed) & channelBit(channel)) != 0)
            {
                SendChannelMessage(env, env + kTrack, outputs, channel | 0x40B0u, 3);
                SendChannelMessage(env, env + kTrack, outputs, channel | 0x7BB0u, 3);
            }
        }
        store<uint16_t>(env + kTrack + kTrackChannelsUsed, 0);
    }

    // One tick of a playing port: the events of the time a call adds, a position step for each tick step it covers. At the end of the
    // sequence the port stops and its channels are released.
    void TrackTick(uint32_t env, uint32_t outputs)
    {
        Frame stack(frame::TrackTick);
        uint32_t time = load<uint32_t>(env + kTrack + kTrackLeftOver) + ticksPerCall;
        while (PlayEvents(env, env + kTrack, outputs) != 0)
        {
            const uint32_t step = load<uint32_t>(env + kTrack + kTrackTickStep);
            if (time < step)
            {
                store<uint32_t>(env + kTrack + kTrackLeftOver, time);
                return;
            }
            time -= step;
            store<uint32_t>(env + kEnvPosition, load<uint32_t>(env + kEnvPosition) + 1);
        }
        store<uint32_t>(env + kEnvStatus, load<uint32_t>(env + kEnvStatus) & ~kStatusPlaying);
        ReleaseChannels(env, outputs);
        store<uint32_t>(env + kTrack + kTrackLeftOver, 0);
    }

    // The sequencer's tick: every playing port.
    int32_t sceMidi_ATick(uint32_t context)
    {
        Frame stack(frame::sceMidi_ATick);
        const uint32_t group = load<uint32_t>(context + 4);
        for (int32_t index = 1; index < load<int32_t>(group); index += 2)
        {
            const uint32_t env = groupBuffer(group, static_cast<uint32_t>(index));
            if ((load<uint32_t>(env + kEnvStatus) & kStatusPlaying) != 0)
                TrackTick(env, group + 8);
            if ((load<uint32_t>(env + kEnvStatus) & 0x100u) != 0)
                call(at(offset::ExtendedTick), context, static_cast<uint32_t>(index / 2), env);
        }
        return 0;
    }

    // The volume of a channel as heard, sent while the port plays.
    void SendChannelVolume(uint32_t env, uint32_t track, uint32_t outputs, uint32_t channel)
    {
        Frame stack(frame::SendChannelVolume);
        if ((load<uint32_t>(env + kEnvStatus) & kStatusPlaying) != 0)
            SendChannelMessage(env, track, outputs, channel | ChannelVolume(track, channel & 0xFFu) << 16 | 0x7B0u, 3);
    }

    // Every controller and program a channel had (as remembered), sent again: bank, program, modulation, breath, portamento time,
    // volume, pan, expression, sustain, portamento, pitch bend.
    void RestoreControllers(uint32_t env, uint32_t outputs)
    {
        Frame stack(frame::RestoreControllers);
        const uint32_t track = env + kTrack;
        auto controller = [env, track, outputs](uint32_t channel, uint32_t value, uint32_t number)
        {
            if ((value & 0x80u) == 0)
                SendChannelMessage(env, track, outputs, channel | value << 16 | number << 8 | 0xB0u, 3);
        };
        for (uint32_t channel = 0; channel < 16; ++channel)
        {
            const uint32_t ctl = controllers(track, channel);
            controller(channel, load<uint8_t>(ctl + kCtlBank), 0x00);
            if ((load<uint8_t>(ctl + kCtlProgram) & 0x80u) == 0)
                SendChannelMessage(env, track, outputs, channel | static_cast<uint32_t>(load<uint8_t>(ctl + kCtlProgram)) << 8 | 0xC0u, 2);
            controller(channel, load<uint8_t>(ctl + kCtlModulation), 0x01);
            controller(channel, load<uint8_t>(ctl + kCtlBreath), 0x02);
            controller(channel, load<uint8_t>(ctl + kCtlPortamentoTime), 0x05);
            if ((load<uint8_t>(ctl + kCtlVolume) & 0x80u) == 0)
            {
                store<uint8_t>(track + kTrackVolume + channel, load<uint8_t>(ctl + kCtlVolume));
                SendChannelVolume(env, track, outputs, channel);
            }
            controller(channel, load<uint8_t>(ctl + kCtlPan), 0x0A);
            controller(channel, load<uint8_t>(ctl + kCtlExpression), 0x0B);
            controller(channel, load<uint8_t>(ctl + kCtlSustain), 0x40);
            controller(channel, load<uint8_t>(ctl + kCtlPortamento), 0x41);
            const uint32_t bend = load<uint16_t>(ctl + kCtlPitchBend);
            if ((bend & 0x8080u) == 0)
                SendChannelMessage(env, track, outputs, channel | bend << 8 | 0xE0u, 3);
        }
    }

    // Play (1) or stop (0) a port: stopping releases its channels; playing needs a loaded, not ended sequence and resends the controllers.
    int32_t sceMidi_MidiPlaySwitch(uint32_t context, int32_t port, int32_t on)
    {
        Frame stack(frame::sceMidi_MidiPlaySwitch);
        if (context == 0)
            return -1;
        const uint32_t group = load<uint32_t>(context + 4);
        const uint32_t index = static_cast<uint32_t>(port) * 2u + 1u;
        if (index >= load<uint32_t>(group))
            return -1;
        const uint32_t env = groupBuffer(group, index);
        if (on == 0)
        {
            if ((load<uint32_t>(env + kEnvStatus) & kStatusPlaying) == 0)
                return 0;
            ReleaseChannels(env, group + 8);
            store<uint32_t>(env + kEnvStatus, load<uint32_t>(env + kEnvStatus) & ~kStatusPlaying);
            return 0;
        }
        if (on != 1)
            return 0;
        if ((load<uint32_t>(env + kEnvStatus) & (kStatusLoaded | kStatusEnded)) != kStatusLoaded)
            return -1;
        if (load<int32_t>(env + kEnvMidiNum) == -1)
            return -1;
        RestoreControllers(env, group + 8);
        store<uint32_t>(env + kEnvStatus, load<uint32_t>(env + kEnvStatus) | kStatusPlaying);
        return 0;
    }

    // Back to the sequence's start: position 0, the tempo's tick step, all channel volumes 127 and controllers forgotten, the first
    // delta time read.
    int32_t ResetPlayState(uint32_t env)
    {
        Frame stack(frame::ResetPlayState);
        const uint32_t track = env + kTrack;
        store<uint32_t>(env + kEnvPosition, 0);
        store<uint32_t>(track + kTrackNextTick, 0);
        store<uint32_t>(track + kTrackLeftOver, 0);
        store<uint32_t>(track + kTrackTickStep, 0);
        store<uint8_t>(track + kTrackRunning, 0);
        store<uint8_t>(track + kTrackRunningFlag, 0);
        store<uint8_t>(track + 0x34, 0xFF);
        store<uint8_t>(track + 0x33, 0xFF);
        store<uint32_t>(track + kTrackCursor, load<uint32_t>(track + kTrackStart));
        for (uint32_t channel = 0; channel < 16; ++channel)
        {
            store<uint8_t>(track + kTrackVolume + channel, 0x7F);
            const uint32_t ctl = controllers(track, channel);
            for (uint32_t i = 0; i < 10; ++i)
                store<uint8_t>(ctl + i, 0xFF);
            store<uint16_t>(ctl + kCtlPitchBend, 0xFFFF);
        }
        UpdateTickStep(track);
        ReadDeltaTime(track);
        return 1;
    }

    // The environment of `port` (its track is + 0x54); 0 without a context or for a port the context lacks.
    static uint32_t findEnvironment(uint32_t context, int32_t port)
    {
        if (context == 0)
            return 0;
        const uint32_t group = load<uint32_t>(context + 4);
        const uint32_t index = static_cast<uint32_t>(port) * 2u + 1u;
        if (index >= load<uint32_t>(group))
            return 0;
        return groupBuffer(group, index);
    }

    uint32_t FindPort(uint32_t context, int32_t port, uint32_t envOut, uint32_t trackOut)
    {
        const uint32_t env = findEnvironment(context, port);
        if (env == 0)
            return 0;
        store<uint32_t>(envOut, env);
        store<uint32_t>(trackOut, env + kTrack);
        return 1;
    }

    // Selects sequence `midiNum` of the port's file: the port stops, the sequence's data, division and default tempo (120 bpm) are set
    // and it goes back to its start. -1 for a port without a file or a sequence it lacks.
    int32_t sceMidi_SelectMidi(uint32_t context, int32_t port, uint32_t midiNum)
    {
        Frame stack(frame::sceMidi_SelectMidi);
        const uint32_t env = findEnvironment(context, port);
        if (env == 0)
            return -1;
        const uint32_t track = env + kTrack;
        const uint32_t midi = load<uint32_t>(track + kTrackMidi);
        if ((load<uint32_t>(env + kEnvStatus) & kStatusPlaying) != 0)
            sceMidi_MidiPlaySwitch(context, port, 0);
        const uint32_t status = load<uint32_t>(env + kEnvStatus);
        store<uint32_t>(env + kEnvStatus, status & ~(kStatusPlaying | kStatusEnded));
        store<int32_t>(env + kEnvMidiNum, -1);
        if ((status & kStatusLoaded) == 0 || midi == 0 || load<uint32_t>(midi + 0xC) < midiNum)
            return -1;
        const uint32_t data = midi + load<uint32_t>(midi + midiNum * 4u + 0x10u);
        // a program table follows the sequence's header when it is marked as such
        store<uint32_t>(track + kTrackProgramTable, data + 6);
        if (load<int16_t>(data + 6) != 1 || load<int16_t>(data + 8) == 0 || load<uint32_t>(data) < 0xC)
            store<uint32_t>(track + kTrackProgramTable, 0);
        for (uint32_t i = 0; i < 8; ++i)
        {
            store<uint8_t>(track + 0x174 + i * 12u, 0xFF);
            store<uint8_t>(track + 0x175 + i * 12u, 0xFF);
        }
        store<uint32_t>(track + kTrackStart, data + load<uint32_t>(data));
        store<uint32_t>(track + kTrackQuarterNote, 500000);
        store<uint32_t>(track + kTrackTempoScale, 0x100);
        store<uint32_t>(track + kTrackDivision, load<uint32_t>(data + 4) & 0xFFFFu);
        if (ResetPlayState(env) == 0)
            return -1;
        store<uint32_t>(env + kEnvMidiNum, midiNum);
        return 0;
    }

    // Moves the port to tick `location`: from the start when it lies before the position, then through the events (sent nowhere).
    // -1 when the sequence ends first.
    int32_t sceMidi_MidiSetLocation(uint32_t context, int32_t port, uint32_t location)
    {
        Frame stack(frame::sceMidi_MidiSetLocation);
        const uint32_t env = findEnvironment(context, port);
        if (env == 0)
            return -1;
        const uint32_t track = env + kTrack;
        if (location < load<uint32_t>(env + kEnvPosition) && ResetPlayState(env) == 0)
            return -1;
        for (;;)
        {
            if (location <= load<uint32_t>(env + kEnvPosition))
                break;
            if ((load<uint32_t>(env + kEnvStatus) & kStatusEnded) != 0)
                return -1;
            if (location <= load<uint32_t>(track + kTrackNextTick))
            {
                store<uint32_t>(env + kEnvPosition, location);
                break;
            }
            store<uint32_t>(env + kEnvPosition, load<uint32_t>(track + kTrackNextTick));
            if (PlayEvents(env, track, 0) == 0)
                break;
        }
        return load<uint32_t>(env + kEnvPosition) == location ? 0 : -1;
    }

    // A channel's volume (or every channel's, 0xFF), 127 when the high bit is set; sent at once while the port plays.
    int32_t sceMidi_MidiVolumeChange(uint32_t context, int32_t port, uint32_t channelArgument, uint32_t volumeArgument)
    {
        Frame stack(frame::sceMidi_MidiVolumeChange);
        const uint32_t env = findEnvironment(context, port);
        if (env == 0)
            return -1;
        const uint32_t track = env + kTrack;
        const uint32_t outputs = load<uint32_t>(context + 4) + 8u;
        const uint32_t channel = channelArgument & 0xFFu;
        const uint8_t volume = (volumeArgument & 0x80u) != 0 ? uint8_t{0x7F} : static_cast<uint8_t>(volumeArgument);
        auto set = [env, track, outputs, volume](uint32_t which)
        {
            store<uint8_t>(track + kTrackVolume + which, volume);
            store<uint8_t>(controllers(track, which) + kCtlVolume, volume);
            SendChannelVolume(env, track, outputs, which);
        };
        if (channel < 16)
        {
            set(channel);
            return 0;
        }
        if (channel != 0xFF)
            return -1;
        for (uint32_t which = 0; which < 16; ++which)
            set(which);
        return 0;
    }

    // The tempo in beats a minute (20 to 255) of the port's sequence; 0 without one.
    uint32_t sceMidi_MidiGetAbsoluteTempo(uint32_t context, int32_t port)
    {
        Frame stack(frame::sceMidi_MidiGetAbsoluteTempo);
        const uint32_t env = findEnvironment(context, port);
        if (env == 0 || load<int32_t>(env + kEnvMidiNum) == -1)
            return 0;
        const uint32_t quarter = load<uint32_t>(env + kTrack + kTrackQuarterNote);
        if (quarter == 0)
            return 0;
        const uint32_t bpm = 60000000u / quarter;
        return bpm < 20 ? 20u : (bpm < 0x100 ? bpm : 0xFFu);
    }

    // A new tempo in beats a minute (the low byte of `tempo`): the quarter note and the tick step change. -1 for a bad port.
    int32_t sceMidi_MidiSetAbsoluteTempo(uint32_t context, int32_t port, uint32_t tempo)
    {
        Frame stack(frame::sceMidi_MidiSetAbsoluteTempo);
        const uint32_t env = findEnvironment(context, port);
        if (env == 0)
            return -1;
        if ((tempo & 0xFFu) == 0)
            divisionByZero("MODMIDI: a tempo of zero beats a minute");
        store<uint32_t>(env + kTrack + kTrackQuarterNote, 60000000u / (tempo & 0xFFu));
        UpdateTickStep(env + kTrack);
        return 0;
    }

    // Whether a chunk's 8 bytes (`first`, `second`, read as words) spell the ids at `id1` and `id2` (stored backwards). With the debug
    // option the chunk's id is printed.
    uint32_t ChunkIdMatches(uint32_t first, uint32_t second, uint32_t id1, uint32_t id2)
    {
        Frame stack(frame::ChunkIdMatches);
        if (debugMessages != 0)
        {
            auto byte = [](uint32_t word, unsigned index) { return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(word >> (index * 8)))); };
            const uint32_t rest[5] = {byte(first, 0), byte(second, 3), byte(second, 2), byte(second, 1), byte(second, 0)};
            g_context->stackArguments(rest, 5);
            imp(stub::printf, 4, at(kTextChunkId), byte(first, 3), byte(first, 2), byte(first, 1));
        }
        for (uint32_t i = 0; i < 4; ++i)
        {
            if (static_cast<uint8_t>(first >> (i * 8)) != load<uint8_t>(id1 + 3 - i))
                return 0;
            if (static_cast<uint8_t>(second >> (i * 8)) != load<uint8_t>(id2 + 3 - i))
                return 0;
        }
        return 1;
    }

    // Loads the port's file: the environment is reset (no sequence, controllers and volumes neutral), then the file's chunks are found.
    // -1 when a chunk is missing.
    int32_t sceMidi_Load(uint32_t context, int32_t port)
    {
        Frame stack(frame::sceMidi_Load);
        if (context == 0)
            return -1;
        const uint32_t group = load<uint32_t>(context + 4);
        if (static_cast<uint32_t>(port) * 2u + 1u >= load<uint32_t>(group))
            return -1;
        const uint32_t env = groupBuffer(group, static_cast<uint32_t>(port) * 2u + 1u);
        store<int32_t>(env + 0x00, -1);
        store<int32_t>(env + kEnvMidiNum, -1);
        store<uint32_t>(env + kEnvPosition, 0);
        store<uint32_t>(env + kEnvStatus, 0);
        store<uint32_t>(env + kTrack + kTrackHeader, 0);
        store<uint32_t>(env + kTrack + kTrackMidi, 0);
        store<uint32_t>(env + kTrack + kTrackSong, 0);
        store<uint16_t>(env + kTrack + kTrackChannelsUsed, 0);
        for (uint32_t channel = 0; channel < 16; ++channel)
            store<uint8_t>(env + kTrack + kTrackVolume2 + channel, 0x80);
        store<uint8_t>(env + kTrack + kTrackMasterVolume, 0x80);
        const uint32_t file = groupBuffer(group, static_cast<uint32_t>(port) * 2u);
        if (file == 0)
            return -1;
        if (ChunkIdMatches(load<uint32_t>(file), load<uint32_t>(file + 4), at(kIdSony), at(kIdVersion)) == 0)
            return -1;
        const uint32_t header = file + load<uint32_t>(file + 8);
        if (ChunkIdMatches(load<uint32_t>(header), load<uint32_t>(header + 4), at(kIdSony), at(kIdHeader)) == 0)
            return -1;
        uint32_t song = file + load<uint32_t>(header + 0x10);
        if (load<int32_t>(header + 0x10) == -1 || ChunkIdMatches(load<uint32_t>(song), load<uint32_t>(song + 4), at(kIdSony), at(kIdSong)) == 0)
            song = 0;
        const uint32_t midi = file + load<uint32_t>(header + 0x14);
        if (load<int32_t>(header + 0x14) == -1)
            return -1;
        if (ChunkIdMatches(load<uint32_t>(midi), load<uint32_t>(midi + 4), at(kIdSony), at(kIdMidi)) == 0)
            return -1;
        store<uint32_t>(env + kTrack + kTrackHeader, header);
        store<uint32_t>(env + kTrack + kTrackMidi, midi);
        store<uint32_t>(env + kTrack + kTrackSong, song);
        store<uint32_t>(env + kEnvStatus, kStatusLoaded);
        return 0;
    }

    // Checks the context and prepares every port: all channels to output port 0, no callbacks, its file loaded; the output buffers
    // emptied. The clock sets the ticks a call adds. -1 for a context that lacks a part.
    int32_t sceMidi_Init(uint32_t context, uint32_t clock)
    {
        Frame stack(frame::sceMidi_Init);
        ticksPerCall = clock << 7;
        if (context == 0 || load<int32_t>(context) < 2)
            return -1;
        const uint32_t groups = load<uint32_t>(context + 4);
        if (groups == 0)
            return -1;
        uint32_t pairs = load<uint32_t>(groups + 4);
        if (load<int32_t>(groups) < 2 || pairs == 0)
            return -1;
        int32_t port = 0;
        for (int32_t index = 1; index < load<int32_t>(groups); index += 2)
        {
            const uint32_t env = load<uint32_t>(pairs + 0xC);
            if (env == 0)
                return -1;
            for (uint32_t channel = 0; channel < 16; ++channel)
                store<uint16_t>(env + kEnvOutPort + channel * 2u, 1);
            store<uint16_t>(env + kEnvExcOutPort, 1);
            store<uint32_t>(env + kEnvChMsgCallBack, 0);
            store<uint32_t>(env + kEnvMetaMsgCallBack, 0);
            store<uint32_t>(env + kEnvExcMsgCallBack, 0);
            store<uint32_t>(env + kEnvRepeatCallBack, 0);
            sceMidi_Load(context, port);
            pairs += 0x10;
            ++port;
        }
        const int32_t outputs = load<int32_t>(groups + 8);
        uint32_t outputPairs = load<uint32_t>(groups + 0xC);
        if (outputs == 0 || outputPairs == 0)
            return -1;
        for (int32_t i = 0; i < outputs; ++i)
        {
            const uint32_t buffer = load<uint32_t>(outputPairs + 4);
            if (buffer == 0)
                return -1;
            outputPairs += 8;
            store<uint32_t>(buffer + 4, 0);
        }
        return 0;
    }

    // The module's entry: options ("name=value" for each of the module's options), then the library registered. 0 keeps it resident.
    int32_t MidiStart(int32_t argc, uint32_t argv)
    {
        Frame stack(frame::MidiStart);
        for (int32_t i = 1; i < argc; ++i)
        {
            uint32_t text = load<uint32_t>(argv + static_cast<uint32_t>(i) * 4u);
            if (imp(stub::strlen, 1, text) == 0)
                continue;
            while ((imp(stub::look_ctype_table, 1, static_cast<uint32_t>(static_cast<int32_t>(load<int8_t>(text)))) & 8u) != 0)
                ++text;
            for (uint32_t option = at(kOptions); load<int32_t>(option + 4) > 0; option += 12)
            {
                const uint32_t length = load<uint32_t>(option + 4);
                if (imp(stub::strncmp, 3, text, load<uint32_t>(option), length) == 0)
                {
                    store<uint32_t>(load<uint32_t>(option + 8), imp(stub::strtol, 3, text + length + 1, 0, 10));
                    break;
                }
            }
        }
        const uint32_t state = stack.address(0x10);
        imp(stub::CpuSuspendIntr, 1, state);
        const int32_t registered = static_cast<int32_t>(imp(stub::RegisterLibraryEntries, 1, at(kExportTable)));
        imp(stub::CpuResumeIntr, 1, load<uint32_t>(state));
        return registered != 0 ? 1 : 0;
    }

    void SendChannelMessageEntry(uint32_t env, uint32_t track, uint32_t outputs, uint32_t message)
    {
        SendChannelMessage(env, track, outputs, message, static_cast<int32_t>(stackArgument(0)));
    }
}

IOP_FN(modmidi, MidiStart)
IOP_FN(modmidi, sceMidi_Init)
IOP_FN(modmidi, ChunkIdMatches)
IOP_FN(modmidi, sceMidi_Load)
IOP_FN(modmidi, sceMidi_ATick)
IOP_FN(modmidi, UpdateTickStep)
IOP_FN(modmidi, ReadVariableLength)
IOP_FN(modmidi, ReadDeltaTime)
IOP_FN(modmidi, MetaEvent)
IOP_FN(modmidi, OutputBuffer)
IOP_FN_ENTRY(modmidi, SendChannelMessage, SendChannelMessageEntry)
IOP_FN(modmidi, ChannelVolume)
IOP_FN(modmidi, PlayEvents)
IOP_FN(modmidi, ReleaseChannels)
IOP_FN(modmidi, TrackTick)
IOP_FN(modmidi, RestoreControllers)
IOP_FN(modmidi, sceMidi_MidiPlaySwitch)
IOP_FN(modmidi, ResetPlayState)
IOP_FN(modmidi, sceMidi_SelectMidi)
IOP_FN(modmidi, sceMidi_MidiSetLocation)
IOP_FN(modmidi, SendChannelVolume)
IOP_FN(modmidi, sceMidi_MidiVolumeChange)
IOP_FN(modmidi, sceMidi_MidiGetAbsoluteTempo)
IOP_FN(modmidi, FindPort)
IOP_FN(modmidi, FindLoop)
IOP_FN_ENTRY(modmidi, RegisteredParameter, RegisteredParameterEntry)
IOP_FN(modmidi, SysExContinued)
IOP_FN(modmidi, SysExEvent)
IOP_FN(modmidi, sceMidi_MidiSetAbsoluteTempo)
