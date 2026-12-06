// SDRDRV.IRX (Sony's sound remote driver, version 4.0.1) as readable C++, written from what the module does (plan Z-A4, the middle
// path: the sound modules rewritten inside the emulated IOP first, checked against the original by PS2X_IOP_VERIFY, then moved out of
// the IOP together). The module serves the EE's libsd remote calls (RPC 0x80000701): each command names one libsd function and its
// arguments, which it calls with the same values; commands 0x9000 to 0x90F0 go to functions a module registered; command 0xE620 starts
// a thread that tells the EE (RPC 0x80000704) about finished transfers and SPU2 interrupts.
//
// No symbols: the function names are ours (config/iop/sdrdrv_names.csv); the export names are the open ps2sdk API names. Nothing of
// Sony's code or text is copied: strings are passed by their address in the module, as the original passes them.

#include "iop_port.h"
#include "sdrdrv_functions.h"

namespace iop::sdrdrv
{
    namespace
    {
        constexpr uint32_t at(uint32_t moduleOffset) { return kBase + moduleOffset; }

        uint32_t imp(uint32_t stubOffset, unsigned arguments, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0)
        {
            return callImport(at(stubOffset), arguments, a0, a1, a2, a3);
        }
        int32_t impInt(uint32_t stubOffset, unsigned arguments, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0)
        {
            return static_cast<int32_t>(imp(stubOffset, arguments, a0, a1, a2, a3));
        }
        // A libsd call with five arguments: the fifth goes on the caller's stack.
        uint32_t imp5(uint32_t stubOffset, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
        {
            g_context->stackArguments(&a4, 1);
            return imp(stubOffset, 4, a0, a1, a2, a3);
        }

        // ---- the module's variables
        Var<uint32_t> reply{at(0xFE0)};                   // what the RPC call returns to the EE (16 bytes: a result, or GetEffectAttr's record)
        ArrayVar<uint32_t, 16> userCommands{at(0xFF0)};   // the functions for commands 0x9000 to 0x90F0, by (command & 0xF0) >> 4
        Var<int32_t> callbackKind{at(0x1030)};            // the message to the EE: 0xB/0xC transfer of core 0/1 done, 0xD SPU2 interrupt (0: none)
        Var<uint32_t> callbackArgument{at(0x1034)};       // the interrupt's argument (the message block is 0x40 bytes from callbackKind)
        Var<int32_t> mainPriority{at(0x1070)};            // the RPC thread's priority
        Var<int32_t> callbackPriority{at(0x1074)};        // the callback thread's priority
        Var<int32_t> rpcThread{at(0x1078)};
        constexpr uint32_t kReceiveBuffer = 0x1080;       // the RPC's receive buffer
        Var<int32_t> callbackThread{at(0x10E4)};
        constexpr uint32_t kCallbackClient = 0x10F0;      // the client data of the callback RPC; its server pointer is at +0x24
        constexpr uint32_t kExportTable = 0xC00;
        constexpr uint32_t kSpinForever = 0xBB4;           // the original's endless loop after a failed bind

        // ---- strings of the module, by offset (the original passes them to printf)
        constexpr uint32_t kTextVersion = 0xE6C;
        constexpr uint32_t kTextPriorityOption = 0xE90;   // "thpri=", 6 characters
        constexpr uint32_t kTextInvalidPriority = 0xE98;
        constexpr uint32_t kTextError = 0xEC0;
        constexpr uint32_t kTextCallbackAboveMain = 0xED4;
        constexpr uint32_t kTextPriorities = 0xF10;       // two %d: main, callback
        constexpr uint32_t kTextResident = 0xF44;
        constexpr uint32_t kTextCallbackCreated = 0xF60;
        constexpr uint32_t kTextUnknownCommand = 0xF80;   // %x: the command
        constexpr uint32_t kTextBindError = 0xFB0;

        constexpr int32_t kDefaultPriority = 0x18;
        constexpr int32_t kIllegalPriority = -403;

        // The thread priorities the module accepts: 9 to 123.
        bool validPriority(int32_t priority) { return static_cast<uint32_t>(priority - 9) < 0x73; }

        bool isDigit(uint32_t address)
        {
            // look_ctype_table takes the character sign extended, as the original's lb gives it
            const int32_t character = static_cast<int8_t>(load<uint8_t>(address));
            return (imp(stub::look_ctype_table, 1, static_cast<uint32_t>(character)) & 4u) != 0;
        }

        uint32_t threadId(const Var<int32_t> &thread) { return static_cast<uint32_t>(thread.get()[0]); }

        // A thread of the module: attribute 0x2000000, no option, 0x800 bytes of stack, built at `param` (the caller's frame).
        int32_t createThread(uint32_t param, uint32_t entry, int32_t priority)
        {
            store<uint32_t>(param + 0x00, 0x2000000u);
            store<uint32_t>(param + 0x04, 0u);
            store<uint32_t>(param + 0x08, entry);
            store<uint32_t>(param + 0x0C, 0x800u);
            store<int32_t>(param + 0x10, priority);
            return impInt(stub::CreateThread, 1, param);
        }
    }

    // A "thpri=main[,callback]" option: the two thread priorities, 24 each when left out or out of range. The callback thread never
    // runs above the main one.
    static void readPriorityOption(uint32_t text)
    {
        uint32_t p = text + 6;
        int32_t main = mainPriority;
        if (isDigit(p))
        {
            main = impInt(stub::strtol, 3, p, 0, 10);
            if (!validPriority(main))
            {
                imp(stub::printf, 1, at(kTextInvalidPriority));
                main = kDefaultPriority;
            }
        }
        mainPriority = main;
        while (isDigit(p))
            ++p;
        int32_t callback = callbackPriority;
        if (load<uint8_t>(p) == ',' && isDigit(p + 1))
        {
            callback = impInt(stub::strtol, 3, p + 1, 0, 10);
            if (!validPriority(callback))
            {
                imp(stub::printf, 1, at(kTextInvalidPriority));
                callback = kDefaultPriority;
            }
        }
        callbackPriority = callback;
        if (callbackPriority < mainPriority)
        {
            imp(stub::printf, 1, at(kTextError));
            imp(stub::printf, 1, at(kTextCallbackAboveMain));
            callbackPriority = mainPriority;
        }
        imp(stub::printf, 3, at(kTextPriorities), static_cast<uint32_t>(mainPriority), static_cast<uint32_t>(callbackPriority));
    }

    // The module's entry: registers the library, reads the options and starts the RPC thread. 0 keeps the module resident, 1 unloads it.
    int32_t SdrdrvStart(int32_t argc, uint32_t argv)
    {
        Frame stack(frame::SdrdrvStart);
        imp(stub::FlushDcache, 0);
        const uint32_t oldState = stack.address(0x28);
        imp(stub::CpuSuspendIntr, 1, oldState);
        const int32_t registered = impInt(stub::RegisterLibraryEntries, 1, at(kExportTable));
        imp(stub::CpuResumeIntr, 1, load<uint32_t>(oldState));
        if (registered != 0)
            return 1;
        imp(stub::printf, 1, at(kTextVersion));
        mainPriority = kDefaultPriority;
        callbackPriority = kDefaultPriority;
        rpcThread = 0;
        callbackThread = 0;
        for (int32_t i = 1; i < argc; ++i)
        {
            const uint32_t option = load<uint32_t>(argv + static_cast<uint32_t>(i) * 4u);
            if (impInt(stub::strncmp, 3, at(kTextPriorityOption), option, 6) == 0)
                readPriorityOption(option);
        }
        rpcThread = createThread(stack.address(0x10), at(offset::RpcThread), mainPriority);
        if (rpcThread < 1)
            return 1;
        imp(stub::StartThread, 2, threadId(rpcThread), 0);
        imp(stub::printf, 1, at(kTextResident));
        return 0;
    }

    // Exported: new priorities for the RPC and callback threads (9 to 123; the callback thread never above the main one). The module
    // raises its own thread to 8 while it changes them and goes back afterwards; a failed change returns the kernel's error and leaves
    // it at 8. The main priority it remembers stays as it was; the callback priority is remembered only while that thread does not exist.
    int32_t sceSdrChangeThreadPriority(int32_t main, int32_t callback)
    {
        Frame stack(frame::sceSdrChangeThreadPriority);
        if (!validPriority(main) || !validPriority(callback))
            return kIllegalPriority;
        if (callback < main)
        {
            imp(stub::printf, 1, at(kTextError));
            callback = main;
            imp(stub::printf, 1, at(kTextCallbackAboveMain));
        }
        const uint32_t status = stack.address(0x10);
        imp(stub::ReferThreadStatus, 2, 0, status);
        imp(stub::ChangeThreadPriority, 2, 0, 8);
        if (rpcThread > 0)
        {
            const int32_t result = impInt(stub::ChangeThreadPriority, 2, threadId(rpcThread), static_cast<uint32_t>(main));
            if (result < 0)
                return result;
        }
        if (callbackThread > 0)
        {
            const int32_t result = impInt(stub::ChangeThreadPriority, 2, threadId(callbackThread), static_cast<uint32_t>(callback));
            if (result < 0)
                return result;
        }
        else
            callbackPriority = callback;
        // the thread's own priority before, from the status record (currentPriority)
        imp(stub::ChangeThreadPriority, 2, 0, load<uint32_t>(status + 0x20));
        return 0;
    }

    // The RPC thread: serves 0x80000701 with RpcDispatch, the user command table cleared first. Does not return.
    void RpcThread()
    {
        Frame stack(frame::RpcThread);
        stack.keep();
        store<uint32_t>(stack.address(0x80), reg(31));
        const uint32_t queue = stack.address(0x20);
        const uint32_t serve = stack.address(0x38);
        imp(stub::sceSifInitRpc, 1, 0);
        const uint32_t thread = imp(stub::GetThreadId, 0);
        imp(stub::sceSifSetRpcQueue, 2, queue, thread);
        const uint32_t rest[3] = {0, 0, queue};
        g_context->stackArguments(rest, 3);
        imp(stub::sceSifRegisterRpc, 4, serve, 0x80000701u, at(offset::RpcDispatch), at(kReceiveBuffer));
        for (size_t i = 0; i < userCommands.size(); ++i)
            userCommands[i] = 0;
        setReg(4, queue);
        setReg(31, at(0x400)); // the original's return address after the loop call; the loop does not return
        jump(at(stub::sceSifRpcLoop));
    }

    // One remote call from the EE: `command` names the libsd function (its low four bits a core or channel where one is needed), `data`
    // holds the arguments one word apiece from +4. The result goes to `reply`, whose address is what the EE receives.
    uint32_t RpcDispatch(uint32_t command, uint32_t data)
    {
        const uint32_t entryA2 = reg(6);
        Frame stack(frame::RpcDispatch);
        auto word = [data](uint32_t index) { return load<uint32_t>(data + index * 4u); };
        auto half = [data](uint32_t index) { return static_cast<uint32_t>(load<uint16_t>(data + index * 4u)); };
        auto signedHalf = [data](uint32_t index) { return static_cast<uint32_t>(static_cast<int32_t>(load<int16_t>(data + index * 4u))); };
        reply = 0;
        const uint32_t kind = command & 0xFFF0u;
        switch (kind)
        {
        case 0x8000: reply = imp(stub::sceSdInit, 1, word(1)); break;
        case 0x8010: imp(stub::sceSdSetParam, 2, half(1), half(2)); break;
        case 0x8020: reply = imp(stub::sceSdGetParam, 1, half(1)) & 0xFFFFu; break;
        case 0x8030: imp(stub::sceSdSetSwitch, 2, half(1), word(2)); break;
        case 0x8040: reply = imp(stub::sceSdGetSwitch, 1, half(1)); break;
        case 0x8050: imp(stub::sceSdSetAddr, 2, half(1), word(2)); break;
        case 0x8060: reply = imp(stub::sceSdGetAddr, 1, half(1)); break;
        case 0x8070: imp(stub::sceSdSetCoreAttr, 2, half(1), half(2)); break;
        case 0x8080: reply = imp(stub::sceSdGetCoreAttr, 1, half(1)) & 0xFFFFu; break;
        case 0x8090: reply = imp(stub::sceSdNote2Pitch, 4, half(1), half(2), half(3), signedHalf(4)) & 0xFFFFu; break;
        case 0x80A0: reply = imp(stub::sceSdPitch2Note, 3, half(1), half(2), half(3)) & 0xFFFFu; break;
        case 0x80B0: reply = imp(stub::sceSdProcBatch, 3, word(1), word(2), word(3)); break;
        case 0x80C0: reply = imp(stub::sceSdProcBatchEx, 4, word(1), word(2), word(3), word(4)); break;
        case 0x80D0: reply = imp5(stub::sceSdVoiceTrans, signedHalf(1), half(2), word(3), word(4), word(5)); break;
        case 0x80E0: reply = imp5(stub::sceSdBlockTrans, signedHalf(1), half(2), word(3), word(4), word(5)); break;
        case 0x80F0: reply = imp(stub::sceSdVoiceTransStatus, 2, signedHalf(1), signedHalf(2)); break;
        case 0x8100: reply = imp(stub::sceSdBlockTransStatus, 2, signedHalf(1), signedHalf(2)); break;
        case 0x8130: reply = imp(stub::sceSdSetEffectAttr, 2, command & 0xFu, data); break;
        case 0x8140: imp(stub::sceSdGetEffectAttr, 2, command & 0xFu, reply.address); break;
        case 0x8150: reply = imp(stub::sceSdClearEffectWorkArea, 3, word(1), word(2), word(3)); break;
        case 0x8160:
        {
            // the EE's transfer interrupt handler for a channel: its message goes to the EE by the callback thread
            const bool channel1 = word(1) != 0;
            reply = imp(stub::sceSdSetTransIntrHandler, 3, channel1 ? 1u : 0u, at(channel1 ? offset::TransferDoneCore1 : offset::TransferDoneCore0), 0);
            break;
        }
        case 0x8170: reply = imp(stub::sceSdSetSpu2IntrHandler, 2, at(offset::SdrSpu2Interrupt), 0); break;
        case 0x8F10: reply = static_cast<uint32_t>(sceSdrChangeThreadPriority(static_cast<int32_t>(word(1)), static_cast<int32_t>(word(2)))); break;
        case 0x9000: case 0x9010: case 0x9020: case 0x9030: case 0x9040: case 0x9050: case 0x9060: case 0x9070:
        case 0x9080: case 0x9090: case 0x90A0: case 0x90B0: case 0x90C0: case 0x90D0: case 0x90E0: case 0x90F0:
        {
            const uint32_t function = userCommands[(command & 0xF0u) >> 4];
            if (function != 0)
                reply = call(function, command, data, entryA2, data);
            break;
        }
        case 0xE620:
        {
            callbackThread = createThread(stack.address(0x18), at(offset::CallbackThread), callbackPriority);
            imp(stub::StartThread, 2, threadId(callbackThread), 0);
            imp(stub::printf, 1, at(kTextCallbackCreated));
            break;
        }
        default: imp(stub::printf, 2, at(kTextUnknownCommand), word(0)); break;
        }
        return reply.address;
    }

    // Exported: the function for user command `command` (0x9000 to 0x90F0); gives the one it replaces, -1 for another command.
    uint32_t sceSdrSetUserCommandFunction(uint32_t command, uint32_t function)
    {
        if (command - 0x9000u > 0xF0u)
            return 0xFFFFFFFFu;
        const size_t slot = (command & 0xF0u) >> 4;
        const uint32_t previous = userCommands[slot];
        userCommands[slot] = function;
        return previous;
    }

    // The callback thread's loop: a waiting message goes to the EE (0x40 bytes), then the thread sleeps until an interrupt handler wakes
    // it, and goes on at CallbackLoop_resume (the original's instruction after its SleepThread call).
    static void callbackLoopStep()
    {
        if (callbackKind != 0)
        {
            const uint32_t rest[5] = {0x40, 0, 0, 0, 0};
            g_context->stackArguments(rest, 5);
            imp(stub::sceSifCallRpc, 4, at(kCallbackClient), 0, 0, callbackKind.address);
            callbackKind = 0;
        }
        setReg(31, at(offset::CallbackLoop_resume));
        jump(at(stub::SleepThread));
    }

    void CallbackLoop()
    {
        Frame stack(frame::CallbackLoop);
        stack.keep();
        store<uint32_t>(stack.address(0x30), reg(31));
        callbackLoopStep();
    }

    void CallbackLoop_resume()
    {
        const Frame stack(Frame::Resumed{}, frame::CallbackLoop);
        callbackLoopStep();
    }

    // Interrupt handlers (interrupt context): note what happened and wake the callback thread. 1 keeps the interrupt enabled.
    int32_t TransferDoneCore0()
    {
        callbackKind = 0xB;
        imp(stub::iWakeupThread, 1, threadId(callbackThread));
        return 1;
    }

    int32_t TransferDoneCore1()
    {
        callbackKind = 0xC;
        imp(stub::iWakeupThread, 1, threadId(callbackThread));
        return 1;
    }

    int32_t SdrSpu2Interrupt(uint32_t argument)
    {
        callbackKind = 0xD;
        callbackArgument = argument;
        imp(stub::iWakeupThread, 1, threadId(callbackThread));
        return 1;
    }

    // The callback thread: binds the EE's callback server (0x80000704), waiting until it is there, then runs the loop. A failed bind
    // ends in the original's endless loop.
    void CallbackThread()
    {
        Frame stack(frame::CallbackThread);
        stack.keep();
        store<uint32_t>(stack.address(0x10), reg(31));
        callbackKind = 0;
        do
        {
            if (impInt(stub::sceSifBindRpc, 3, at(kCallbackClient), 0x80000704u, 0) < 0)
            {
                imp(stub::printf, 1, at(kTextBindError));
                jump(at(kSpinForever));
                return;
            }
            // (the original waits a little here, counting down 10,000 times)
        } while (load<uint32_t>(at(kCallbackClient) + 0x24) == 0);
        setReg(31, at(0xBE8)); // the original's return address after its call of the loop, which does not return
        CallbackLoop();
    }
}

IOP_FN(sdrdrv, SdrdrvStart)
IOP_FN(sdrdrv, sceSdrChangeThreadPriority)
IOP_FN_THREAD(sdrdrv, RpcThread, stub::sceSifRpcLoop, false)
IOP_FN_BLOCKING(sdrdrv, RpcDispatch)
IOP_FN(sdrdrv, sceSdrSetUserCommandFunction)
IOP_FN(sdrdrv, TransferDoneCore0)
IOP_FN(sdrdrv, TransferDoneCore1)
IOP_FN(sdrdrv, SdrSpu2Interrupt)
IOP_FN_THREAD(sdrdrv, CallbackLoop, stub::SleepThread, true)
IOP_FN_THREAD(sdrdrv, CallbackLoop_resume, stub::SleepThread, true)
IOP_FN_THREAD(sdrdrv, CallbackThread, stub::SleepThread, true)
