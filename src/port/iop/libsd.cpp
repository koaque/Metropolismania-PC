// LIBSD.IRX (Sony's low level sound library, export table version 1.5) as readable C++, written from what the module does (plan Z-A4,
// the middle path: see sdrdrv.cpp). LIBSD drives the SPU2: voice and core registers, the reverb ("effect") area, and the DMA transfers
// of sound data between IOP RAM and the SPU2's memory (channels 4 and 7, one per core), with an interrupt handler for each.
//
// Every hardware access goes through hwRead16/hwWrite16/hwRead32/hwWrite32 in the original's order, so PS2X_IOP_VERIFY compares them one
// by one with the original's. The original's waits (countdowns, polls of a status register) are passTime() with the instructions they
// take, so the SPU2 and the DMA controller move on as they did. Tables of the module (register addresses, pitch tables, reverb presets)
// are read from the module where it is loaded: nothing of Sony's data or code is copied here. The functions the game never reaches stay
// the original's code and are called as such (call(at(...))).

#include "iop_port.h"
#include "libsd_functions.h"

namespace iop::libsd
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
        uint32_t u(int32_t value) { return static_cast<uint32_t>(value); }

        // ---- the module's variables (offsets in its image), per core where there are two
        constexpr uint32_t kRegisterTable = 0x4040;      // uint32[]: the register of each parameter, by parameter >> 8
        constexpr uint32_t kEffectWorkSizes = 0x4158;    // uint32[10]: the size of each reverb mode's work area, in 8 byte units
        constexpr uint32_t kEffectPresets = 0x4180;      // 10 records of 0x44 bytes: a mask, then 32 register values
        constexpr uint32_t kZeroBlock = 0x4430;          // zeros, sent to clear the reverb work area
        Var<uint32_t> spu2Base{at(0x4840)};              // the SPU2's registers (0xBF900000)
        ArrayVar<int32_t, 2> autoTransfer{at(0x4844)};   // 1: the core's voice transfer is an AutoDMA stream
        ArrayVar<int32_t, 2> transferIdle{at(0x484C)};   // 1: no voice transfer running on the core
        constexpr uint32_t kSemitoneTable = 0x4860;      // uint16[12]: the pitch of each semitone of an octave
        constexpr uint32_t kFineTable = 0x4878;          // uint16[128]: the fine tuning steps within a semitone
        Var<int32_t> spdifMode{at(0x4980)};              // the last SPDIF output mode (core attribute 10)
        constexpr uint32_t kCoreAttrBits = 0x4982;       // int16[], by attribute & 0xE: the ATTR bit of core attributes 2, 4 and 6
        constexpr uint32_t kEffectState = 0x4990;        // per core, 0x14 bytes: mode +4, delay +0xC, feedback +0x10
        ArrayVar<int32_t, 2> transferDone{at(0x49B8)};   // 1: a voice transfer finished with nobody to tell
        ArrayVar<int32_t, 2> eventFlag{at(0x49C0)};      // the event flag each core's transfers set
        Var<int32_t> initialized{at(0x49C8)};
        Var<uint32_t> spu2IrqArgument{at(0x49D4)};
        ArrayVar<uint32_t, 2> transferCallback{at(0x49D8)}; // sceSdSetTransCallback's functions
        constexpr uint32_t kDmaInfo = 0x49E0;            // per core, 8 bytes: the transfer's kind and the callback's argument
        constexpr uint32_t kInitialFifoData = 0x49F0;    // uint16[8]
        ArrayVar<int32_t, 2> blockHalf{at(0x4A00)};      // which half of a looping block transfer the DMA is on
        ArrayVar<uint32_t, 2> blockAddress{at(0x4A08)};
        ArrayVar<int32_t, 2> blockSize{at(0x4A10)};
        ArrayVar<uint32_t, 2> transferHandler{at(0x4A30)}; // sceSdSetTransIntrHandler's functions
        ArrayVar<uint32_t, 2> effectStart{at(0x4A38)};   // the start of each core's reverb work area

        uint32_t effectState(uint32_t core, uint32_t field) { return at(kEffectState) + core * 0x14u + field; }
        uint32_t dmaInfo(uint32_t core) { return at(kDmaInfo) + core * 8u; }

        // ---- hardware: the SPU2 (two cores, 0x400 apart), the DMA controller's channels 4 and 7 (0x440 apart)
        constexpr uint32_t kSpu2 = 0xBF900000u;
        constexpr uint32_t kDmaMadr = 0xBF8010C0u, kDmaBcrSize = 0xBF8010C4u, kDmaBcrCount = 0xBF8010C6u, kDmaChcr = 0xBF8010C8u;
        constexpr uint32_t kDmaChannelStep = 0x440u;
        constexpr uint32_t kCoreStep = 0x400u;
        constexpr uint32_t kAttr = 0x19A, kTsaHigh = 0x1A8, kTsaLow = 0x1AA, kFifo = 0x1AC, kAdmas = 0x1B0, kStatx = 0x344, kEea = 0x33C;
        constexpr uint32_t kEsaHigh = 0x2E0, kEsaLow = 0x2E2;
        constexpr uint32_t kSpdifOut = 0x7C0, kSpdifMode = 0x7C6, kSpdifMedia = 0x7C8, kSpdifProtect = 0x7CA;
        constexpr uint32_t kDmaBusy = 0x1000000u;

        // A register of `core` through the module's own pointer to the SPU2 (some functions use it, some the fixed address).
        uint32_t coreReg(uint32_t core, uint32_t offset) { return spu2Base + core * kCoreStep + offset; }
        uint32_t fixedCoreReg(uint32_t core, uint32_t offset) { return kSpu2 + core * kCoreStep + offset; }
        uint32_t dmaReg(uint32_t core, uint32_t reg) { return reg + core * kDmaChannelStep; }

        // DMA blocks of 64 bytes for a transfer of `size` bytes.
        int32_t blocksOf(int32_t size)
        {
            const int32_t rounded = (size < 0 ? size + 63 : size) >> 6;
            return rounded + ((size - (rounded << 6)) > 0 ? 1 : 0);
        }
        uint32_t roundUp64(uint32_t size) { return (size & ~0x3Fu) + ((size & 0x3Fu) != 0 ? 0x40u : 0u); }

        // SetEventFlag or iSetEventFlag, ClearEventFlag or iClearEventFlag, as the context allows
        void setFlag(uint32_t flag)
        {
            if (imp(stub::QueryIntrContext, 0) == 0)
                imp(stub::SetEventFlag, 2, flag, 1);
            else
                imp(stub::iSetEventFlag, 2, flag, 1);
        }
        void clearFlag(uint32_t flag)
        {
            if (imp(stub::QueryIntrContext, 0) == 0)
                imp(stub::ClearEventFlag, 2, flag, 0xFFFFFFFEu);
            else
                imp(stub::iClearEventFlag, 2, flag, 0xFFFFFFFEu);
        }

        // Polls of the original: 8 instructions a round, up to `limit` rounds after the first look.
        bool waitStatxDone(uint32_t statx)
        {
            if ((hwRead16(statx) & 0x80u) != 0)
                return true;
            for (uint32_t round = 1; round <= 0x1000000u; ++round)
            {
                passTime(8);
                if ((hwRead16(statx) & 0x80u) != 0)
                    return true;
            }
            return false;
        }
        // After ATTR's DMA bits were cleared: up to 0xF00 more looks until they read as clear.
        void waitAttrDmaOff(uint32_t attr)
        {
            if ((hwRead16(attr) & 0x30u) == 0)
                return;
            for (uint32_t round = 1; round < 0xF01u; ++round)
            {
                passTime(8);
                if ((hwRead16(attr) & 0x30u) == 0)
                    return;
            }
        }
    }

    // ---- waits

    // A countdown of 120 rounds (1,932 instructions).
    void Delay() { passTime(1932); }

    void DelayTimes(int32_t times)
    {
        Frame stack(frame::DelayTimes);
        passTime(12);
        for (int32_t i = 0; i < times; ++i)
        {
            passTime(6);
            Delay();
        }
    }

    // ---- registers

    void NoOp() {}

    // The parameter registers: a parameter names the register (>> 8), the core (bit 0, the second core 0x400 further, or 0x28 for the
    // core level registers, bit 0x80) and the voice (bits 1 to 5, 16 bytes a voice).
    static uint32_t paramRegister(uint32_t entry)
    {
        const uint32_t table = load<uint32_t>(at(kRegisterTable) + (entry >> 8) * 4u);
        const uint32_t coreOffset = (entry & 1u) * ((entry & 0x80u) != 0 ? 0x28u : 0x400u);
        return table + coreOffset + (entry & 0x3Eu) * 8u;
    }

    void sceSdSetParam(uint32_t entry, uint32_t value) { hwWrite16(paramRegister(entry), value); }

    uint32_t sceSdGetParam(uint32_t entry) { return hwRead16(paramRegister(entry)); }

    // The switches (key on, key off...): 24 bits, one per voice, in two registers.
    static uint32_t switchRegister(uint32_t entry)
    {
        return load<uint32_t>(at(kRegisterTable) + (entry >> 8) * 4u) + (entry & 1u) * kCoreStep;
    }

    void sceSdSetSwitch(uint32_t entry, uint32_t value)
    {
        const uint32_t reg = switchRegister(entry);
        hwWrite16(reg, value);
        hwWrite16(reg + 2, (value >> 16) & 0xFFu);
    }

    uint32_t sceSdGetSwitch(uint32_t entry)
    {
        const uint32_t reg = switchRegister(entry);
        const uint32_t low = hwRead16(reg);
        const uint32_t high = hwRead16(reg + 2);
        return low | (high << 16);
    }

    // The SPU2 memory addresses (12 bytes a voice): the high register gets the address >> 17, the low one its bits 1 to 15 (8 aligned);
    // the end address of the effect area has only the high one.
    void sceSdSetAddr(uint32_t entry, uint32_t value)
    {
        const uint32_t reg = load<uint32_t>(at(kRegisterTable) + (entry >> 8) * 4u) + (entry & 1u) * kCoreStep + (entry & 0x3Eu) * 6u;
        hwWrite16(reg, value >> 17);
        if ((entry & 0xFF00u) != 0x1D00u)
            hwWrite16(reg + 2, (value >> 1) & 0xFFF8u);
    }

    // The pitch register value for `note` (and `fine`, 1/128 of a semitone) on a sample recorded at `centerNote` (and `centerFine`):
    // 0x1000 plays the sample as it is. Semitone and fine tables of the module; octaves below shift right, with rounding.
    uint32_t sceSdNote2Pitch(int32_t centerNote, uint32_t centerFine, int32_t note, uint32_t fineArgument)
    {
        int32_t fine = static_cast<int32_t>(static_cast<int16_t>(fineArgument)) + static_cast<int32_t>(centerFine & 0xFFFFu);
        const int32_t carry = (fine < 0 ? fine + 127 : fine) >> 7;
        const int32_t semitones = static_cast<int16_t>(note + carry - centerNote);
        const int32_t octaves = semitones / 12;
        fine -= carry * 128;
        int32_t shift = octaves - 2;
        int32_t semitone = semitones - octaves * 12;
        const int16_t semitone16 = static_cast<int16_t>(semitone);
        bool borrow = semitone16 < 0 || (semitone16 == 0 && fine < 0);
        if (borrow)
        {
            semitone += 12;
            shift = octaves - 3;
        }
        if (semitone16 != 0 || borrow)
        {
            if (fine < 0)
            {
                // (the original adds the octave carry here as well)
                semitone = semitone - 1 + carry;
                fine += (carry + 1) * 128;
            }
        }
        const int32_t semitoneIndex = static_cast<int16_t>(semitone);
        const uint32_t base = load<uint16_t>(at(kSemitoneTable) + static_cast<uint32_t>(semitoneIndex * 2));
        const uint32_t step = load<uint16_t>(at(kFineTable) + static_cast<uint32_t>(fine * 2));
        uint32_t pitch = static_cast<uint32_t>(static_cast<int32_t>(base * step) >> 16);
        const int32_t octaveShift = static_cast<int16_t>(shift);
        if (octaveShift < 0)
        {
            const uint32_t right = static_cast<uint32_t>(-octaveShift);
            pitch = (pitch + (1u << ((right - 1) & 31u))) >> (right & 31u);
        }
        return pitch & 0xFFFFu;
    }

    // ---- core attributes and the SPDIF output

    // The SPDIF output (core attribute 10): low 4 bits the output (0 PCM, 1 bitstream, 2 bypass, 3 PCM with bitstream...), 0x80 copy
    // protection, 0x400/0x800 the media. -100 for an unknown output.
    int32_t SetSpdifMode(uint32_t mode)
    {
        Frame stack(frame::SetSpdifMode);
        uint32_t out = hwRead16(kSpu2 + kSpdifOut) & 0xFE57u;
        uint32_t media = hwRead16(kSpu2 + kSpdifMode) & 0xFFFDu;
        switch (mode & 0xFu)
        {
        case 0: out |= 0x20u; break;
        case 1: out |= 0x100u; media |= 2u; break;
        case 2: break;
        case 3: out |= 0x100u; break;
        default: return -100;
        }
        media = (mode & 0x80u) != 0 ? (media | 0x8000u) : (media & 0x7FFFu);
        if ((mode & 0xF00u) == 0x800u)
        {
            hwWrite16(kSpu2 + kSpdifMedia, 0x200);
            media |= 0x1800u;
        }
        else if ((mode & 0xF00u) == 0x400u)
        {
            hwWrite16(kSpu2 + kSpdifMedia, 0);
            media &= 0xE7FFu;
        }
        else
        {
            hwWrite16(kSpu2 + kSpdifMedia, 0x200);
            media = (media & 0xE7FFu) | 0x800u;
        }
        hwWrite16(kSpu2 + kSpdifOut, out);
        hwWrite16(kSpu2 + kSpdifMode, media);
        spdifMode = static_cast<int32_t>(mode);
        return 0;
    }

    // One ATTR bit (core attributes 2, 4, 6: the bit from the module's table).
    void SetCoreAttrBit(uint32_t attribute, uint32_t value, uint32_t current)
    {
        Frame stack(frame::SetCoreAttrBit);
        const int32_t bit = load<int16_t>(at(kCoreAttrBits) + (attribute & 0xEu));
        const uint32_t mask = 1u << (static_cast<uint32_t>(bit) & 31u);
        sceSdSetParam((attribute & 1u) | 0x2300u, ((current & ~mask) | ((value & 1u) << (static_cast<uint32_t>(bit) & 31u))) & 0xFFFFu);
    }

    // Core attributes: 8 is the noise clock (ATTR bits 8 to 13), 10 the SPDIF output, the others single ATTR bits.
    void sceSdSetCoreAttr(uint32_t attribute, uint32_t value)
    {
        Frame stack(frame::sceSdSetCoreAttr);
        const uint32_t attr = (attribute & 1u) | 0x2300u;
        const uint32_t current = sceSdGetParam(attr);
        const uint32_t kind = attribute & 0xFFFEu;
        if (kind == 10)
            SetSpdifMode(value);
        else if (kind == 8)
            sceSdSetParam(attr, (current & 0xC0FFu) | ((value & 0x3Fu) << 8));
        else
            SetCoreAttrBit(attribute, value, current);
    }

    // ---- the reverb

    // An address register pair of the reverb: the high register gets bits 14 and up of the value, the low one the value << 2.
    void WriteEffectAddress(uint32_t core, uint32_t reg, uint32_t value)
    {
        const uint32_t address = (core * 0x200u + reg) * 2u + spu2Base;
        const uint32_t shifted = value << 2;
        hwWrite16(address, shifted >> 16);
        hwWrite16(address + 2, shifted);
    }

    // The reverb registers from a preset record: a mask (0: all) and 32 values in register order. Values 2 to 9, 30 and 31 are plain
    // registers of the core (0x28 apart), the others address pairs.
    void SetEffectRegisters(uint32_t core, uint32_t preset)
    {
        Frame stack(frame::SetEffectRegisters);
        const uint32_t mask = load<uint32_t>(preset);
        for (uint32_t k = 0; k < 32; ++k)
        {
            if (mask != 0 && (mask & (1u << k)) == 0)
                continue;
            const uint32_t value = load<uint16_t>(preset + 4u + k * 2u);
            if (k >= 2 && k <= 9)
                hwWrite16(spu2Base + core * 0x28u + 0x774u + (k - 2) * 2u, value);
            else if (k >= 30)
                hwWrite16(spu2Base + core * 0x28u + 0x784u + (k - 30) * 2u, value);
            else
                WriteEffectAddress(core, k < 2 ? 0x172u + k * 2u : 0x176u + (k - 10) * 2u, value);
        }
    }

    // The last byte address of the core's reverb area (its end register).
    uint32_t EffectAreaEnd(uint32_t core)
    {
        return (static_cast<uint32_t>(hwRead16(coreReg(core, kEea))) << 17) | 0x1FFFFu;
    }

    void CopyBytes(uint32_t destination, uint32_t source, int32_t count)
    {
        for (int32_t i = 0; i < count; ++i)
            store<uint8_t>(destination + static_cast<uint32_t>(i), load<uint8_t>(source + static_cast<uint32_t>(i)));
    }

    // ---- DMA between IOP RAM and the SPU2

    // Clears the bits 24 to 27 of the core's bus delay register.
    void ClearDmaDelayBits(uint32_t core)
    {
        const uint32_t reg = 0xBF801014u + core * 0x400u;
        hwWrite32(reg, hwRead32(reg) & 0xF0FFFFFFu);
    }

    // The DMA control of a core (`operation` = core << 4 | what): 2 sets the transfer address (`a`), 4 asks whether a transfer runs (-1
    // if so), 5 and 6 start a read or write of `b` bytes at IOP address `a` (giving the bytes rounded to 64), 10 stops a transfer and
    // gives where it was. Others: 0.
    uint32_t DmaControl(uint32_t operation, uint32_t a, uint32_t b)
    {
        const uint32_t core = static_cast<uint32_t>(static_cast<int32_t>(operation) >> 4);
        const uint32_t chcr = dmaReg(core, kDmaChcr);
        switch ((operation & 0xFu) - 2u)
        {
        case 0:
        {
            const uint32_t low = (a >> 1) & 0xFFFFFFF8u;
            const uint32_t base = coreReg(core, 0);
            hwWrite16(base + kTsaLow, low);
            hwWrite16(base + kTsaHigh, low >> 16);
            hwRead16(base + kTsaHigh);
            return 0;
        }
        case 2:
        {
            if ((hwRead16(coreReg(core, kAttr)) & 0x30u) != 0 || (hwRead32(chcr) & kDmaBusy) != 0 || hwRead16(fixedCoreReg(core, kAdmas)) != 0)
                return 0xFFFFFFFFu;
            return 0;
        }
        case 3:
        case 4:
        {
            const uint32_t attr = coreReg(core, kAttr);
            const uint32_t value = hwRead16(attr);
            uint32_t control;
            if ((operation & 0xFu) == 5)
            {
                hwWrite16(attr, value | 0x30u);
                call(at(offset::SetDmaReadBits), core);
                control = 0x1000200u;
            }
            else
            {
                hwWrite16(attr, (value & 0xFFCFu) | 0x20u);
                ClearDmaDelayBits(core);
                control = 0x1000201u;
            }
            const uint32_t blocks = (b >> 6) + ((b & 0x3Fu) != 0 ? 1u : 0u);
            hwWrite32(dmaReg(core, kDmaMadr), a);
            hwWrite16(dmaReg(core, kDmaBcrSize), 0x10);
            hwWrite16(dmaReg(core, kDmaBcrCount), blocks);
            hwWrite32(chcr, control);
            hwRead32(chcr);
            return blocks << 6;
        }
        case 8:
        {
            uint32_t half = 0, where = 0;
            if ((hwRead32(chcr) & kDmaBusy) != 0)
            {
                // where the DMA is: two looks, the first one kept when only the address moved in between
                const int32_t halfBefore = blockHalf[core];
                const uint32_t first = hwRead32(dmaReg(core, kDmaMadr));
                half = static_cast<uint32_t>(blockHalf[core]);
                where = hwRead32(dmaReg(core, kDmaMadr));
                if (static_cast<uint32_t>(halfBefore) == half && first != where)
                    where = first;
                hwWrite32(chcr, hwRead32(chcr) & ~kDmaBusy);
                if ((hwRead16(coreReg(core, kAttr)) & 0x30u) != 0)
                    waitStatxDone(fixedCoreReg(core, kStatx));
            }
            const uint32_t attr = coreReg(core, kAttr);
            const uint32_t value = hwRead16(attr);
            if ((value & 0x30u) != 0)
            {
                hwWrite16(attr, value & 0xFFCFu);
                waitAttrDmaOff(attr);
            }
            bool streaming = false;
            const uint32_t admas = fixedCoreReg(core, kAdmas);
            if ((hwRead16(admas) & 7u) != 0)
            {
                streaming = true;
                hwWrite16(admas, 0);
            }
            setFlag(static_cast<uint32_t>(eventFlag[core]));
            transferDone[core] = 0;
            transferIdle[core] = 1;
            if (where == 0)
                return 0;
            return (where & 0xFFFFFFu) | (streaming ? half << 24 : 0u);
        }
        default:
            return 0;
        }
    }

    // A voice transfer between IOP RAM (`iopAddress`) and SPU2 memory (`spuAddress`) on `channel` (its core): mode bits 0 to 1 are the
    // direction (0 write, 1 read), bit 3 an AutoDMA stream. Gives the bytes (rounded to 64) or an error: -210 busy, -201 a transfer still
    // unfinished, -100 a bad mode.
    int32_t sceSdVoiceTrans(int32_t channel, uint32_t mode, uint32_t iopAddress, uint32_t spuAddress, uint32_t size)
    {
        Frame stack(frame::sceSdVoiceTrans);
        const uint32_t core = static_cast<uint32_t>(channel) & 1u;
        if (DmaControl(core << 4 | 4u, 0, 0) != 0)
            return -210;
        if (transferIdle[core] != 1)
            return -201;
        uint32_t operation;
        if ((mode & 3u) == 0)
        {
            store<uint32_t>(dmaInfo(core), core | 0x500u);
            if ((mode & 8u) != 0)
            {
                autoTransfer[core] = 1;
                DmaControl(core << 4 | 2u, spuAddress, 0);
                const uint32_t bytes = roundUp64(size);
                call(at(offset::StartAutoVoiceTransfer), iopAddress, bytes, core);
                return static_cast<int32_t>(bytes);
            }
            autoTransfer[core] = 0;
            operation = core << 4 | 6u;
        }
        else if ((mode & 3u) == 1)
        {
            store<uint32_t>(dmaInfo(core), core | 0x900u);
            autoTransfer[core] = 0;
            operation = core << 4 | 5u;
        }
        else
            return -100;
        DmaControl(core << 4 | 2u, spuAddress, 0);
        clearFlag(static_cast<uint32_t>(eventFlag[core]));
        transferIdle[core] = 0;
        return static_cast<int32_t>(DmaControl(operation, iopAddress, roundUp64(size)));
    }

    int32_t sceSdVoiceTransEntry(int32_t channel, uint32_t mode, uint32_t iopAddress, uint32_t spuAddress)
    {
        return sceSdVoiceTrans(channel, mode, iopAddress, spuAddress, stackArgument(0));
    }

    // Whether the channel's voice transfer is over (1) or not (0); `wait` 1 waits for it (-202 in interrupt context).
    int32_t sceSdVoiceTransStatus(int32_t channel, int32_t wait)
    {
        Frame stack(frame::sceSdVoiceTransStatus);
        const size_t core = static_cast<size_t>(static_cast<int16_t>(channel));
        if (autoTransfer[core] == 1 || transferIdle[core] == 1)
            return 1;
        const int16_t how = static_cast<int16_t>(wait);
        if (how == 0)
        {
            if (transferDone[core] == 0)
                return transferIdle[core];
        }
        else if (how == 1)
        {
            if (imp(stub::QueryIntrContext, 0) != 0)
                return -202;
            imp(stub::WaitEventFlag, 4, static_cast<uint32_t>(eventFlag[core]), 1, 0, stack.address(0x10));
        }
        else
            return transferIdle[core];
        transferDone[core] = 0;
        transferIdle[core] = 1;
        return transferIdle[core];
    }

    // A block write of `size` bytes from `address` to the core's sound input (once, or looping over two halves with `start` the half to
    // begin in): the bus is set up and the DMA started in 64 byte blocks of 1 KB rounding. -100 if `start` lies outside.
    int32_t StartBlockTransfer(uint32_t address, uint32_t size, int32_t channel, uint32_t mode, uint32_t start)
    {
        Frame stack(frame::StartBlockTransfer);
        const uint32_t core = static_cast<uint32_t>(channel) & 1u;
        blockAddress[core] = address;
        blockHalf[core] = 0;
        blockSize[core] = static_cast<int32_t>(size);
        uint32_t from = address;
        int32_t bytes = static_cast<int32_t>(size);
        if (start != 0)
        {
            uint32_t offset = start - address;
            if (offset >= size)
            {
                offset -= size;
                if ((mode & 0x10u) == 0 || offset >= size)
                    return -100;
                blockHalf[core] = blockHalf[core] + 1;
            }
            bytes = static_cast<int32_t>(size - offset);
            const int32_t kilobytes = (bytes < 0 ? bytes + 0x3FF : bytes) >> 10;
            if (bytes - (kilobytes << 10) > 0)
            {
                // the transfer begins on a 1 KB boundary before `start`
                const int32_t rounded = (kilobytes + 1) << 10;
                from = address + static_cast<uint32_t>(blockHalf[core]) * size + size - static_cast<uint32_t>(rounded);
                bytes = rounded;
            }
            else
                from = start;
        }
        const uint32_t attr = fixedCoreReg(core, kAttr);
        hwWrite16(attr, hwRead16(attr) & 0xFFCFu);
        hwWrite16(fixedCoreReg(core, kTsaHigh), 0);
        hwWrite16(fixedCoreReg(core, kTsaLow), 0);
        hwWrite16(fixedCoreReg(core, kAdmas), 1u << core);
        ClearDmaDelayBits(core);
        hwWrite32(dmaReg(core, kDmaMadr), from);
        hwWrite16(dmaReg(core, kDmaBcrSize), 0x10);
        hwWrite16(dmaReg(core, kDmaBcrCount), u(blocksOf(bytes)));
        hwWrite32(dmaReg(core, kDmaChcr), 0x1000201u);
        hwRead32(dmaReg(core, kDmaChcr));
        return static_cast<int32_t>(size);
    }

    int32_t StartBlockTransferEntry(uint32_t address, uint32_t size, int32_t channel, uint32_t mode)
    {
        return StartBlockTransfer(address, size, channel, mode, stackArgument(0));
    }

    // A block transfer on `channel`: mode bits 0 to 1 are 0 write once, 1 read, 2 stop, 3 write looping; bit 4 halves the size (two
    // halves of a looping buffer). -210 busy, -100 a bad mode.
    int32_t sceSdBlockTrans(int32_t channel, uint32_t mode, uint32_t address, uint32_t size, uint32_t start)
    {
        const uint32_t core = static_cast<uint32_t>(channel) & 1u;
        const bool busy = DmaControl(core << 4 | 4u, 0, 0) != 0;
        const uint32_t kind = mode & 3u;
        int32_t result;
        if (kind == 2)
        {
            store<uint32_t>(dmaInfo(core), core);
            return static_cast<int32_t>(DmaControl(core << 4 | 10u, 0, 0));
        }
        if (kind > 3)
            return -100;
        if (busy)
            return -210;
        const bool halves = (mode & 0x10u) != 0;
        if (kind == 1)
        {
            store<uint32_t>(dmaInfo(core), core | (halves ? 0x1A00u : 0xA00u));
            result = static_cast<int32_t>(call(at(offset::StartBlockRead), address, halves ? size >> 1 : size, core, mode & 0xFFFFu));
        }
        else
        {
            store<uint32_t>(dmaInfo(core), core | (halves ? 0x1600u : 0x600u));
            result = StartBlockTransfer(address, halves ? size >> 1 : size, static_cast<int16_t>(channel), mode & 0xFFFFu, kind == 0 ? 0u : start);
        }
        if (result < 0)
            store<uint32_t>(dmaInfo(core), core);
        return result;
    }

    int32_t sceSdBlockTransEntry(int32_t channel, uint32_t mode, uint32_t address, uint32_t size)
    {
        return sceSdBlockTrans(channel, mode, address, size, stackArgument(0));
    }

    // Where a block transfer is: the half (bits 24 and up) and the DMA's address, 0 when no AutoDMA runs.
    uint32_t BlockTransPosition(int32_t channel)
    {
        const size_t core = static_cast<size_t>(channel);
        const int32_t halfBefore = blockHalf[core];
        const uint32_t first = hwRead32(dmaReg(static_cast<uint32_t>(channel), kDmaMadr));
        const int32_t halfAfter = blockHalf[core];
        const uint32_t second = hwRead32(dmaReg(static_cast<uint32_t>(channel), kDmaMadr));
        uint32_t where = halfBefore != halfAfter ? second : first;
        if ((hwRead16(fixedCoreReg(static_cast<uint32_t>(channel), kAdmas)) & 7u) == 0)
            where = 0;
        return (static_cast<uint32_t>(blockHalf[core]) << 24) | (where & 0xFFFFFFu);
    }

    uint32_t sceSdBlockTransStatus(int32_t channel) { return BlockTransPosition(static_cast<int16_t>(channel)); }

    // The interrupt of DMA channel 4 or 7 (`info`: the transfer's kind and the callback's argument). A voice transfer: wait for the SPU2
    // to finish, end its DMA mode, set the event flag, then the callback, the handler or a note that it finished. A looping block write:
    // the next half starts. Gives 1 (the interrupt stays on).
    int32_t DmaInterrupt(uint32_t info)
    {
        Frame stack(frame::DmaInterrupt);
        const uint32_t direction = load<uint32_t>(info) & 0xC00u;
        uint32_t toDevice;
        if (direction == 0x400u)
            toDevice = 1;
        else if (direction == 0x800u)
            toDevice = 0;
        else
            return 1;
        const uint32_t kind = load<uint32_t>(info);
        const uint32_t core = kind & 0xFFu;
        if ((kind & 0x300u) == 0x100u)
        {
            waitStatxDone(fixedCoreReg(core, kStatx));
            const uint32_t attr = coreReg(core, kAttr);
            hwWrite16(attr, hwRead16(attr) & 0xFFCFu);
            waitAttrDmaOff(attr);
            if (toDevice == 0)
                imp(stub::FlushDcache, 0);
            imp(stub::iSetEventFlag, 2, static_cast<uint32_t>(eventFlag[core]), 1);
            if (transferCallback[core] != 0)
            {
                transferIdle[core] = 1;
                call(transferCallback[core], core, load<uint32_t>(info + 4));
            }
            else if (transferHandler[core] != 0)
            {
                transferIdle[core] = 1;
                call(transferHandler[core], core, load<uint32_t>(info + 4));
            }
            else
                transferDone[core] = 1;
            return 1;
        }
        if ((kind & 0x300u) != 0x200u)
            return 1;
        if ((kind & 0x1000u) == 0)
        {
            const uint32_t attr = fixedCoreReg(core, kAttr);
            hwWrite16(attr, hwRead16(attr) & 0xFFCFu);
            hwWrite16(fixedCoreReg(core, kAdmas), 0);
            hwRead16(fixedCoreReg(core, kAdmas));
        }
        else
        {
            const int32_t next = 1 - blockHalf[core];
            const uint32_t address = blockAddress[core] + static_cast<uint32_t>(next * blockSize[core]);
            hwWrite16(dmaReg(core, kDmaBcrCount), u(blocksOf(blockSize[core])));
            blockHalf[core] = next;
            hwWrite32(dmaReg(core, kDmaMadr), address);
            hwWrite32(dmaReg(core, kDmaChcr), toDevice | 0x1000200u);
            hwRead32(dmaReg(core, kDmaChcr));
        }
        if (toDevice == 0)
            imp(stub::FlushDcache, 0);
        if (transferCallback[core] != 0)
            call(transferCallback[core], core, load<uint32_t>(info + 4));
        else if (transferHandler[core] != 0)
            call(transferHandler[core], core, load<uint32_t>(info + 4));
        return 1;
    }

    // Zeros over the reverb work area of `mode` at the end of the core's SPU2 memory, by voice transfers on `channel` (the callbacks
    // held back meanwhile). 0, or the transfer's error; -100 a bad mode, -210 busy, -201 a transfer unfinished, -202 in interrupt context.
    int32_t sceSdClearEffectWorkArea(uint32_t core, int32_t channel, uint32_t modeArgument)
    {
        Frame stack(frame::sceSdClearEffectWorkArea);
        const uint32_t mode = modeArgument & 0xFFu;
        if (mode > 9)
            return -100;
        if (mode == 0)
            return 0;
        const size_t index = static_cast<size_t>(channel);
        if (DmaControl(static_cast<uint32_t>(channel) << 4 | 4u, 0, 0) != 0)
            return -210;
        if (transferIdle[index] != 1)
            return -201;
        if (imp(stub::QueryIntrContext, 0) != 0)
            return -202;
        const uint32_t units = load<uint32_t>(at(kEffectWorkSizes) + mode * 4u);
        uint32_t bytes = units * 8u;
        uint32_t address = (EffectAreaEnd(core) - (bytes - 1u)) >> 1;
        uint32_t aligned = 0;
        if ((bytes & 0x3Fu) != 0)
        {
            bytes = ((units & 0x1FFFFFFFu) >> 3) * 0x40u;
            aligned = (EffectAreaEnd(core) - (bytes - 1u)) >> 1;
        }
        const uint32_t savedCallback = transferCallback[index];
        const uint32_t savedHandler = transferHandler[index];
        transferCallback[index] = 0;
        transferHandler[index] = 0;
        const int32_t channel16 = static_cast<int16_t>(channel);
        int32_t result = 0;
        bool failed = false;
        if (aligned != 0)
        {
            result = sceSdVoiceTrans(channel16, 0, at(kZeroBlock), address << 1, 0x40);
            if (result >= 0)
                result = sceSdVoiceTransStatus(channel16, 1);
            address = aligned;
            failed = result < 0;
        }
        if (!failed)
        {
            bool more = true;
            do
            {
                uint32_t chunk = 0x400;
                if (bytes < 0x401u)
                {
                    more = false;
                    chunk = bytes;
                }
                result = sceSdVoiceTrans(channel16, 0, at(kZeroBlock), address << 1, chunk);
                if (result < 0)
                    break;
                result = sceSdVoiceTransStatus(channel16, 1);
                bytes -= 0x400u;
                if (result < 0)
                    break;
                address += 0x200u;
            } while (more);
            if (result >= 0)
                result = 0;
        }
        transferCallback[index] = savedCallback;
        transferHandler[index] = savedHandler;
        NoOp();
        return result;
    }

    // The reverb of a core: `attributes` holds the mode (+4; 0x100 also clears the work area), the depths (+8, +0xA), and for modes 7
    // and 8 (echo, delay) the delay (+0xC) and feedback (+0x10). The preset of the mode goes to the registers with the reverb off.
    int32_t sceSdSetEffectAttr(uint32_t core, uint32_t attributes)
    {
        Frame stack(frame::sceSdSetEffectAttr);
        uint32_t mode = load<uint32_t>(attributes + 4);
        const bool clear = (mode & 0x100u) != 0;
        uint32_t previousMode = 0;
        if (clear)
        {
            mode &= ~0x100u;
            previousMode = load<uint32_t>(effectState(core, 4));
        }
        if (mode >= 10)
            return -100;
        store<uint32_t>(effectState(core, 4), mode);
        effectStart[core] = EffectAreaEnd(core) - (load<uint32_t>(at(kEffectWorkSizes) + mode * 4u) * 8u - 1u);
        // the preset, copied to a record of the frame (as the original does) and adjusted for echo and delay
        const uint32_t preset = stack.address(0x10);
        CopyBytes(preset, at(kEffectPresets) + load<uint32_t>(effectState(core, 4)) * 0x44u, 0x44);
        if (mode == 7)
        {
            store<uint32_t>(effectState(core, 0x10), 0x80);
            store<uint32_t>(effectState(core, 0xC), 0x80);
        }
        else if (mode == 8)
        {
            store<uint32_t>(effectState(core, 0x10), 0);
            store<uint32_t>(effectState(core, 0xC), 0x80);
        }
        else
        {
            store<uint32_t>(effectState(core, 0x10), 0);
            store<uint32_t>(effectState(core, 0xC), 0);
        }
        if (mode == 7 || mode == 8)
        {
            const uint32_t delay = load<uint32_t>(attributes + 0xC);
            store<uint32_t>(effectState(core, 0xC), delay);
            const uint32_t length = delay + 1u;
            const uint32_t half = length << 5;
            auto field = [preset](uint32_t offset) { return static_cast<uint32_t>(load<uint16_t>(preset + offset)); };
            store<uint16_t>(preset + 0x18, static_cast<uint16_t>((length << 6) - field(0x04)));
            store<uint16_t>(preset + 0x1A, static_cast<uint16_t>(half - field(0x06)));
            store<uint16_t>(preset + 0x24, static_cast<uint16_t>(field(0x26) + half));
            store<uint16_t>(preset + 0x1C, static_cast<uint16_t>(field(0x1E) + half));
            store<uint16_t>(preset + 0x3A, static_cast<uint16_t>(field(0x3E) + half));
            store<uint16_t>(preset + 0x38, static_cast<uint16_t>(field(0x3C) + half));
            const uint32_t feedback = load<uint32_t>(attributes + 0x10);
            store<uint32_t>(effectState(core, 0x10), feedback);
            store<uint16_t>(preset + 0x12, static_cast<uint16_t>(feedback * 0x102u));
        }
        // the reverb goes off while its registers change, and back on afterwards
        const uint32_t attr = coreReg(core, kAttr);
        const bool wasOn = ((hwRead16(attr) >> 7) & 1u) != 0;
        if (wasOn)
            hwWrite16(attr, hwRead16(attr) & 0xFF7Fu);
        int32_t result = 0;
        bool failed = false;
        if (wasOn && clear)
        {
            result = sceSdClearEffectWorkArea(core, 0, previousMode);
            failed = result < 0;
        }
        if (!failed)
        {
            hwWrite16(kSpu2 + 0x764u + core * 0x28u, load<uint16_t>(attributes + 8));
            hwWrite16(kSpu2 + 0x766u + core * 0x28u, load<uint16_t>(attributes + 0xA));
            SetEffectRegisters(core, preset);
            hwWrite16(kSpu2 + kEsaHigh + core * kCoreStep, effectStart[core] >> 17);
            hwWrite16(kSpu2 + kEsaLow + core * kCoreStep, effectStart[core] >> 1);
            hwRead16(kSpu2 + kEsaLow + core * kCoreStep);
            result = clear ? sceSdClearEffectWorkArea(core, 0, mode) : 0;
        }
        if (wasOn)
        {
            hwWrite16(attr, hwRead16(attr) | 0x80u);
            hwRead16(attr);
        }
        NoOp();
        return result;
    }

    // ---- start-up

    // The bus: the SPU2's two address windows, DMA channels 4 and 7 enabled (DPCR bits), the SPU2's bus timing.
    void SetupBus()
    {
        Frame stack(frame::SetupBus);
        hwWrite32(0xBF801404u, kSpu2);
        hwWrite32(0xBF80140Cu, 0xBF900800u);
        const uint32_t state = stack.address(0x10);
        imp(stub::CpuSuspendIntr, 1, state);
        hwWrite32(0xBF8010F0u, hwRead32(0xBF8010F0u) | 0x80000u);
        hwWrite32(0xBF801570u, hwRead32(0xBF801570u) | 8u);
        imp(stub::CpuResumeIntr, 1, load<uint32_t>(state));
        hwWrite32(0xBF801014u, 0x200B31E1u);
        hwWrite32(0xBF801414u, 0x200B31E1u);
    }

    void SetSpdifDefaults(int32_t mediaOff)
    {
        hwWrite16(kSpu2 + kSpdifMode, 0x900);
        hwWrite16(kSpu2 + kSpdifMedia, 0x200);
        if (mediaOff != 0)
            hwWrite16(kSpu2 + kSpdifMedia, 0);
        hwWrite16(kSpu2 + kSpdifProtect, 8);
    }

    void InitHardware()
    {
        Frame stack(frame::InitHardware);
        SetupBus();
        SetSpdifDefaults(0);
    }

    // A full reset of the SPU2 (sceSdInit's flag 0): SPDIF off, both cores off and on again, waits for their status to settle (up to
    // 0xF00 rounds), all voices' keys off, pitch modulation and noise off.
    int32_t ResetSpu2()
    {
        Frame stack(frame::ResetSpu2);
        hwWrite16(kSpu2 + kSpdifOut, 0);
        DelayTimes(2);
        hwWrite16(kSpu2 + kSpdifOut, 0x8000);
        DelayTimes(1);
        auto clearVolumes = []()
        {
            hwWrite16(kSpu2 + 0x760, 0);
            hwWrite16(kSpu2 + 0x762, 0);
            hwWrite16(kSpu2 + 0x788, 0);
            hwWrite16(kSpu2 + 0x78A, 0);
        };
        clearVolumes();
        hwWrite16(kSpu2 + kAdmas, 0);
        hwWrite16(kSpu2 + kCoreStep + kAdmas, 0);
        hwWrite16(kSpu2 + kAttr, 0);
        hwWrite16(kSpu2 + kCoreStep + kAttr, 0);
        DelayTimes(1);
        hwWrite16(kSpu2 + kAttr, 0x8000);
        hwWrite16(kSpu2 + kCoreStep + kAttr, 0x8000);
        clearVolumes();
        for (uint32_t round = 0;; ++round)
        {
            if ((hwRead16(kSpu2 + kStatx) & 0x7FFu) == 0 && (hwRead16(kSpu2 + kCoreStep + kStatx) & 0x7FFu) == 0)
                break;
            if (round + 1 >= 0xF01u)
                break;
            DelayTimes(1);
        }
        hwWrite16(kSpu2 + 0x1A4, 0xFFFF);
        hwWrite16(kSpu2 + 0x1A6, 0xFF);
        hwWrite16(kSpu2 + 0x5A4, 0xFFFF);
        hwWrite16(kSpu2 + 0x5A6, 0xFF);
        hwWrite16(kSpu2 + 0x180, 0);
        hwWrite16(kSpu2 + 0x182, 0);
        hwWrite16(kSpu2 + 0x580, 0);
        hwWrite16(kSpu2 + 0x582, 0);
        hwWrite16(kSpu2 + 0x184, 0);
        hwWrite16(kSpu2 + 0x186, 0);
        hwWrite16(kSpu2 + 0x584, 0);
        hwWrite16(kSpu2 + 0x586, 0);
        return 0;
    }

    // The library's state: transfers idle, the event flags made (or set), the reverb state cleared; a full reset (flag 0) also resets
    // the SPU2 and places both reverb areas at the end of SPU2 memory. The interrupt handlers are released (sceSdInit registers them
    // again). -301 when an event flag cannot be made.
    int32_t InitState(uint32_t flag)
    {
        Frame stack(frame::InitState);
        if ((flag & 0xFu) == 0)
            ResetSpu2();
        transferIdle[0] = 1;
        transferIdle[1] = 1;
        transferDone[0] = 0;
        transferDone[1] = 0;
        const uint32_t param = stack.address(0x10);
        store<uint32_t>(param + 0, 2);
        store<uint32_t>(param + 8, 1);
        store<uint32_t>(param + 4, 0);
        for (size_t core = 0; core < 2; ++core)
        {
            if (eventFlag[core] < 1)
            {
                eventFlag[core] = impInt(stub::CreateEventFlag, 1, param);
                if (eventFlag[core] < 1)
                    return -301;
            }
            else
                setFlag(static_cast<uint32_t>(eventFlag[core]));
        }
        autoTransfer[0] = 0;
        autoTransfer[1] = 0;
        transferHandler[0] = 0;
        transferHandler[1] = 0;
        store<uint32_t>(at(0x49D0), 0);
        transferCallback[0] = 0;
        transferCallback[1] = 0;
        store<uint32_t>(at(0x49CC), 0);
        spu2IrqArgument = 0;
        store<uint32_t>(dmaInfo(0), 0);
        store<uint32_t>(dmaInfo(1), 1);
        store<uint32_t>(dmaInfo(0) + 4, 0);
        store<uint32_t>(dmaInfo(1) + 4, 0);
        imp(stub::bzero, 2, at(kEffectState), 0x28);
        if ((flag & 0xFu) == 0)
        {
            effectStart[0] = 0x1DFFF0u;
            effectStart[1] = 0x1FFFF0u;
            hwWrite16(kSpu2 + kEsaHigh, 0xE);
            hwWrite16(kSpu2 + kEsaLow, 0xFFF8);
            hwWrite16(kSpu2 + kCoreStep + kEsaHigh, 0xF);
            hwWrite16(kSpu2 + kCoreStep + kEsaLow, 0xFFF8);
        }
        const uint32_t state = stack.address(0x20);
        imp(stub::DisableIntr, 2, 0x24, state);
        imp(stub::DisableIntr, 2, 0x28, state);
        imp(stub::DisableIntr, 2, 9, state);
        imp(stub::ReleaseIntrHandler, 1, 0x24);
        imp(stub::ReleaseIntrHandler, 1, 0x28);
        imp(stub::ReleaseIntrHandler, 1, 9);
        return 0;
    }

    // All voices silent: the sound input FIFO gets the module's 8 words with the transfer address at 0x2800, the cores wait for a DMA
    // to finish, then every voice of both cores is zeroed (volumes, pitch 0x3FFF, envelope; start addresses 0x2800), keys off on all.
    void ResetVoices()
    {
        Frame stack(frame::ResetVoices);
        hwWrite16(kSpu2 + kTsaHigh, 0);
        hwWrite16(kSpu2 + kTsaLow, 0x2800);
        for (uint32_t i = 0; i < 8; ++i)
            hwWrite16(kSpu2 + kFifo, load<uint16_t>(at(kInitialFifoData) + i * 2u));
        hwWrite16(kSpu2 + kAttr, (hwRead16(kSpu2 + kAttr) & 0xFFCFu) | 0x10u);
        while ((hwRead16(kSpu2 + kStatx) & 0x400u) != 0)
            DelayTimes(1);
        hwWrite16(kSpu2 + kAttr, hwRead16(kSpu2 + kAttr) & 0xFFCFu);
        // each value is written to the second core's register, read back, and written to the first core's
        auto both = [](uint32_t first, uint32_t second, uint32_t value)
        {
            hwWrite16(second, value);
            hwWrite16(first, hwRead16(second));
        };
        for (uint32_t voice = 0; voice < 24; ++voice)
        {
            const uint32_t params = kSpu2 + voice * 0x10u;
            both(params + 0, params + kCoreStep + 0, 0);
            both(params + 2, params + kCoreStep + 2, 0);
            both(params + 4, params + kCoreStep + 4, 0x3FFF);
            both(params + 6, params + kCoreStep + 6, 0);
            both(params + 8, params + kCoreStep + 8, 0);
            const uint32_t addresses = kSpu2 + 0x1C0u + voice * 12u;
            both(addresses + 0, addresses + kCoreStep + 0, 0);
            both(addresses + 2, addresses + kCoreStep + 2, 0x2800);
        }
        both(kSpu2 + 0x1A0, kSpu2 + 0x5A0, 0xFFFF);
        both(kSpu2 + 0x1A2, kSpu2 + 0x5A2, 0xFF);
        DelayTimes(3);
        both(kSpu2 + 0x1A4, kSpu2 + 0x5A4, 0xFFFF);
        both(kSpu2 + 0x1A6, kSpu2 + 0x5A6, 0xFF);
        DelayTimes(3);
        both(kSpu2 + 0x340, kSpu2 + 0x342, 0);
    }

    // The cores' registers after a reset: SPDIF, core on (with or without the reverb registers, `keep`), voice mixing all on, the master
    // volumes; a full init (0) also clears the master, reverb depth and effect end registers.
    void InitCoreRegisters(int32_t keep)
    {
        Frame stack(frame::InitCoreRegisters);
        hwWrite16(kSpu2 + kSpdifOut, 0xC032);
        if (keep == 0)
        {
            hwWrite16(kSpu2 + kAttr, 0xC000);
            hwWrite16(kSpu2 + kCoreStep + kAttr, 0xC001);
        }
        else
        {
            hwWrite16(kSpu2 + kAttr, 0xC080);
            hwWrite16(kSpu2 + kCoreStep + kAttr, 0xC081);
        }
        static constexpr uint32_t kMixRegisters[] = {0x188, 0x190, 0x18C, 0x194, 0x588, 0x590, 0x58C, 0x594};
        for (const uint32_t reg : kMixRegisters)
        {
            hwWrite16(kSpu2 + reg, 0xFFFF);
            hwWrite16(kSpu2 + reg + 2, 0xFF);
        }
        hwWrite16(kSpu2 + 0x198, 0xFF0);
        hwWrite16(kSpu2 + 0x598, 0xFFC);
        if (keep == 0)
        {
            static constexpr uint32_t kCleared[] = {0x760, 0x762, 0x788, 0x78A, 0x764, 0x766, 0x78C, 0x78E};
            for (const uint32_t reg : kCleared)
                hwWrite16(kSpu2 + reg, 0);
            hwWrite16(kSpu2 + kEea, 0xE);
            hwWrite16(kSpu2 + kCoreStep + kEea, 0xF);
        }
        hwWrite16(kSpu2 + 0x768, 0);
        hwWrite16(kSpu2 + 0x76A, 0);
        hwWrite16(kSpu2 + 0x790, 0x7FFF);
        hwWrite16(kSpu2 + 0x792, 0x7FFF);
        hwWrite16(kSpu2 + 0x76C, 0);
        hwWrite16(kSpu2 + 0x76E, 0);
        hwWrite16(kSpu2 + 0x794, 0);
        hwWrite16(kSpu2 + 0x796, 0);
    }

    void ResetFlags()
    {
        initialized = 0;
        eventFlag[0] = 0;
        eventFlag[1] = 0;
    }

    // Initializes the library and the SPU2: flag 0 resets everything, 1 keeps the reverb and SPU2 memory. The DMA interrupts (0x24 and
    // 0x28, channels 4 and 7) and the SPU2's (9) get their handlers.
    int32_t sceSdInit(uint32_t flag)
    {
        Frame stack(frame::sceSdInit);
        InitHardware();
        const int32_t result = InitState(flag);
        if (result < 0)
            return result;
        ResetVoices();
        InitCoreRegisters(static_cast<int32_t>(flag & 0xFu));
        imp(stub::EnableIntr, 1, 0x24);
        imp(stub::EnableIntr, 1, 0x28);
        imp(stub::EnableIntr, 1, 9);
        imp(stub::RegisterIntrHandler, 4, 0x24, 1, at(offset::DmaInterrupt), dmaInfo(0));
        imp(stub::RegisterIntrHandler, 4, 0x28, 1, at(offset::DmaInterrupt), dmaInfo(1));
        imp(stub::RegisterIntrHandler, 4, 9, 1, at(offset::Spu2Interrupt), spu2IrqArgument);
        initialized = 1;
        NoOp();
        return 0;
    }

    // The module's entry: registers the library, sets up the bus and clears the flags. 0 keeps the module resident.
    int32_t LibsdStart()
    {
        Frame stack(frame::LibsdStart);
        const uint32_t state = stack.address(0x10);
        imp(stub::CpuSuspendIntr, 1, state);
        const int32_t registered = impInt(stub::RegisterLibraryEntries, 1, at(0));
        imp(stub::CpuResumeIntr, 1, load<uint32_t>(state));
        if (registered == 0)
        {
            SetupBus();
            ResetFlags();
        }
        return registered != 0 ? 1 : 0;
    }
}

IOP_FN(libsd, LibsdStart)
IOP_FN(libsd, WriteEffectAddress)
IOP_FN(libsd, SetEffectRegisters)
IOP_FN_BLOCKING(libsd, sceSdClearEffectWorkArea)
IOP_FN(libsd, CopyBytes)
IOP_FN_BLOCKING(libsd, sceSdSetEffectAttr)
IOP_FN(libsd, EffectAreaEnd)
IOP_FN(libsd, SetupBus)
IOP_FN(libsd, SetSpdifDefaults)
IOP_FN(libsd, InitHardware)
IOP_FN(libsd, InitCoreRegisters)
IOP_FN_ENTRY(libsd, sceSdVoiceTrans, sceSdVoiceTransEntry)
IOP_FN_BLOCKING(libsd, sceSdVoiceTransStatus)
IOP_FN_ENTRY(libsd, sceSdBlockTrans, sceSdBlockTransEntry)
IOP_FN(libsd, sceSdBlockTransStatus)
IOP_FN(libsd, NoOp)
IOP_FN(libsd, ResetSpu2)
IOP_FN(libsd, ClearDmaDelayBits)
IOP_FN(libsd, Delay)
IOP_FN(libsd, DelayTimes)
IOP_FN(libsd, DmaControl)
IOP_FN(libsd, DmaInterrupt)
IOP_FN(libsd, BlockTransPosition)
IOP_FN_ENTRY(libsd, StartBlockTransfer, StartBlockTransferEntry)
IOP_FN(libsd, sceSdSetParam)
IOP_FN(libsd, sceSdGetParam)
IOP_FN(libsd, sceSdSetSwitch)
IOP_FN(libsd, sceSdGetSwitch)
IOP_FN(libsd, sceSdSetAddr)
IOP_FN(libsd, sceSdNote2Pitch)
IOP_FN(libsd, SetSpdifMode)
IOP_FN(libsd, SetCoreAttrBit)
IOP_FN(libsd, sceSdSetCoreAttr)
IOP_FN(libsd, ResetVoices)
IOP_FN_BLOCKING(libsd, InitState)
IOP_FN(libsd, ResetFlags)
IOP_FN_BLOCKING(libsd, sceSdInit)
