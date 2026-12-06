// MODSEIN.IRX (Sony's sound effect input module of the CSL, the component sound library) as readable C++, written from what the module
// does (plan Z-A4, the middle path: see sdrdrv.cpp). It takes sound effect requests and appends them as messages to an output buffer
// of the CSL context, which the hardware synthesizer (MODHSYN) reads on its next tick.
//
// The CSL's context (sceCslCtx) holds a count and a pointer to its buffer groups; a group holds a count and a pointer to pairs of
// words, the second of each pair a buffer: its capacity in bytes, the bytes in use, then the data. Layouts as config/iop/yysound_types.h.

#include "iop_port.h"
#include "modsein_functions.h"

namespace iop::modsein
{
    namespace
    {
        constexpr uint32_t at(uint32_t moduleOffset) { return kBase + moduleOffset; }
        constexpr uint32_t kExportTable = 0x1BA0;

        // The buffer of `port` in the context's output group (`context` + 4 is the group: +8 its count, +0xC its buffer pairs).
        uint32_t groupOf(uint32_t context) { return load<uint32_t>(context + 4); }
        uint32_t bufferOf(uint32_t group, uint32_t port) { return load<uint32_t>(load<uint32_t>(group + 0xC) + port * 8u + 4u); }
    }

    // The module's entry: registers the library. 0 keeps the module resident.
    int32_t SeinStart()
    {
        Frame stack(frame::SeinStart);
        const uint32_t state = stack.address(0x14);
        callImport(at(stub::CpuSuspendIntr), 1, state);
        const int32_t registered = static_cast<int32_t>(callImport(at(stub::RegisterLibraryEntries), 1, at(kExportTable)));
        callImport(at(stub::CpuResumeIntr), 1, load<uint32_t>(state));
        return registered != 0 ? 1 : 0;
    }

    // Checks a context: at least two groups, an output group with buffers, each buffer present and of 8 bytes or more. 0, or -1.
    int32_t sceSEIn_Init(uint32_t context)
    {
        Frame stack(frame::sceSEIn_Init);
        if (context == 0)
            return -1;
        const uint32_t group = groupOf(context);
        if (load<int32_t>(context) < 2 || group == 0)
            return -1;
        const int32_t count = load<int32_t>(group + 8);
        if (count == 0 || load<uint32_t>(group + 0xC) == 0)
            return -1;
        for (int32_t port = 0; port < count; ++port)
        {
            const uint32_t buffer = bufferOf(group, static_cast<uint32_t>(port));
            if (buffer == 0 || load<uint32_t>(buffer) < 8)
                return -1;
        }
        return 0;
    }

    // Nothing to do per tick.
    int32_t sceSEIn_ATick() { return 0; }

    // Appends a message to `port`'s buffer: 0xFE, 1, the sound's id (4 bytes, low first), then `size` bytes of `data`. -1 without a
    // context, for a port the group lacks, or when the buffer has no room (it keeps 8 bytes spare).
    int32_t SeinWrite(uint32_t context, uint32_t port, uint32_t id, uint32_t data, int32_t size)
    {
        Frame stack(frame::SeinWrite);
        if (context == 0)
            return -1;
        const uint32_t group = groupOf(context);
        if (port >= load<uint32_t>(group + 8))
            return -1;
        const uint32_t buffer = bufferOf(group, port);
        const uint32_t used = load<uint32_t>(buffer + 4);
        if (load<uint32_t>(buffer) < static_cast<uint32_t>(size) + 0xEu + used)
            return -1;
        uint32_t out = buffer + used + 8u;
        store<uint8_t>(out + 0, 0xFE);
        store<uint8_t>(out + 1, 1);
        for (uint32_t i = 0; i < 4; ++i)
            store<uint8_t>(out + 2 + i, static_cast<uint8_t>(id >> (i * 8)));
        out += 6;
        for (int32_t i = 0; i < size; ++i)
            store<uint8_t>(out + static_cast<uint32_t>(i), load<uint8_t>(data + static_cast<uint32_t>(i)));
        store<uint32_t>(buffer + 4, used + static_cast<uint32_t>(size) + 6u);
        return 0;
    }

    int32_t SeinWriteEntry(uint32_t context, uint32_t port, uint32_t id, uint32_t data)
    {
        return SeinWrite(context, port, id, data, static_cast<int32_t>(stackArgument(0)));
    }

    // A sound effect request: `message`'s four bytes (low first; the first is the status, 0xA0 to 0xAF) and the first three bytes of
    // the fifth argument (on the caller's stack) make a 7 byte message for `port`. -1 for another status.
    int32_t sceSEIn_PutMsg(uint32_t context, uint32_t port, uint32_t id, uint32_t message)
    {
        const uint32_t fifth = reg(29) + 0x10;
        Frame stack(frame::sceSEIn_PutMsg);
        if ((message & 0xF0u) != 0xA0u)
            return -1;
        // the message is built in the frame, as the original builds it
        const uint32_t buffer = stack.address(0x28);
        for (uint32_t i = 0; i < 4; ++i)
            store<uint8_t>(buffer + i, static_cast<uint8_t>(message >> (i * 8)));
        for (uint32_t i = 0; i < 3; ++i)
            store<uint8_t>(buffer + 4 + i, load<uint8_t>(fifth + i));
        return SeinWrite(context, port, id, buffer, 7);
    }
}

IOP_FN(modsein, SeinStart)
IOP_FN(modsein, sceSEIn_Init)
IOP_FN(modsein, sceSEIn_ATick)
IOP_FN_ENTRY(modsein, SeinWrite, SeinWriteEntry)
IOP_FN(modsein, sceSEIn_PutMsg)
