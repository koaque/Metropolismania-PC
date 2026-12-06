// MODHSYN.IRX (Sony's hardware synthesizer module of the CSL, the component sound library) as readable C++, written from what the
// module does (plan Z-A4, the middle path: see sdrdrv.cpp). It plays the messages MODMIDI and MODSEIN leave in its input buffers on
// the SPU2's 48 voices (24 per core) through LIBSD: a bank (the "IECS" chunks Head, Prog, Sset, Smpl, Vagi) maps a channel's program
// and a note to splits and samples; a note takes a free voice (or steals one), sets its address, pitch, envelope and volume, and keys
// it on; every tick the voices' LFOs, pitch and volume are updated and finished voices freed.
//
// Layouts (from what the code reads and writes; offsets in bytes):
//   port (the environment of an input pair): +0 the first priority, +1 voice limit, +2 flags (bit 0: sound effects), +3 kind,
//     +0x14 the port volume (sceHSyn_SetVolume), +0x16 voices in use, +0x18 16 channels of 0x38 bytes, +0x398 16 banks of 0x1C bytes
//     (the Head chunk's body, Prog, Sset, Smpl, Vagi, an extra chunk, the samples' SPU2 address).
//   channel: three voice lists with heads at -8 (playing), 0 (sustained) and +8 (released); +0x18 the program, +0x1C the port,
//     +0x20 the bank, +0x24 the portamento source, +0x26 the pitch bend, +0x28 a portamento value, +0x2A the bank number, +0x2B
//     volume, +0x2C expression, +0x2D breath, +0x2E modulation, +0x2F/+0x30 portamento notes, +0x31 pan, +0x32 sustain, +0x33/+0x34
//     portamento, +0x35 to +0x37 the parameter number state.
//   voice (0x128 bytes, 24 per core from 0x58E10, 0x1BC0 a core): +0 a global list (free, starting, playing), +8 its channel's list,
//     +0x10 flags, +0x14 priority, +0x16 the volume, +0x18 the volume after expression, +0x1A/+0x1C the last left/right volumes,
//     +0x1E/+0x20/+0x22 pan and pitch depths, +0x24/+0x26 pitch LFO depths, +0x28 a portamento value, +0x2C a fixed pitch, +0x30 the
//     last pitch, +0x34 the bend, +0x38 the portamento offset, +0x3C the sample rate ratio, +0x40 the core, +0x41 the voice,
//     +0x42 the program (sound effects), +0x43 the note, +0x44 the id, +0x48 the velocity, +0x49 the exclusive group, +0x4A the
//     split's priority, +0x4B a key on countdown, +0x4C/+0x4D the pan gains, +0x4E the pan mode, +0x4F/+0x50 the volume LFO depths,
//     +0x51/+0x52 their bases, +0x53 the phase, +0x54 the expression, +0x55/+0x56 pan and pan source, +0x57 the kind (0 MIDI, 1 a
//     sound effect, 0xFF free), +0x58 the sound effect's bank, +0x59 the port kind, +0x5A the pan sent, +0x5C the port's volume,
//     +0x60 the channel, +0x64 the split, +0x68 the program, +0x6C the sample set, +0x70 the sample, +0x74 the bank's SPU2 address,
//     +0x78 and +0xA0 two LFOs (0x28 bytes), +0xC8/+0xDC/+0xF0 three sweeps of the sound effects.
//
// Tables of the module (velocity curves, LFO waves, message lengths) are read where the module is loaded; nothing of Sony's code or
// data is copied. Functions the game never reaches stay the original's code (call(at(...))).

#include "iop_port.h"
#include "modhsyn_functions.h"

namespace iop::modhsyn
{
    namespace
    {
        constexpr uint32_t at(uint32_t moduleOffset) { return kBase + moduleOffset; }

        uint32_t imp(uint32_t stubOffset, unsigned arguments, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0)
        {
            return callImport(at(stubOffset), arguments, a0, a1, a2, a3);
        }
        // a guest function with arguments after the fourth (on the stack)
        uint32_t callWith(uint32_t function, std::initializer_list<uint32_t> arguments)
        {
            uint32_t a[4] = {0, 0, 0, 0};
            uint32_t rest[8] = {};
            unsigned i = 0, extra = 0;
            for (const uint32_t value : arguments)
            {
                if (i < 4)
                    a[i++] = value;
                else
                    rest[extra++] = value;
            }
            if (extra != 0)
                g_context->stackArguments(rest, extra);
            return call(function, a[0], a[1], a[2], a[3]);
        }

        template <typename T> T get(uint32_t address, uint32_t offset) { return load<T>(address + offset); }
        template <typename T> void put(uint32_t address, uint32_t offset, T value) { store<T>(address + offset, value); }
        uint32_t u8(uint32_t address, uint32_t offset) { return load<uint8_t>(address + offset); }
        int32_t s8(uint32_t address, uint32_t offset) { return load<int8_t>(address + offset); }
        uint32_t u16(uint32_t address, uint32_t offset) { return load<uint16_t>(address + offset); }
        int32_t s16(uint32_t address, uint32_t offset) { return load<int16_t>(address + offset); }
        uint32_t u32(uint32_t address, uint32_t offset) { return load<uint32_t>(address + offset); }
        int32_t s32(uint32_t address, uint32_t offset) { return load<int32_t>(address + offset); }

        // ---- the module's variables (offsets in its image)
        constexpr uint32_t kExportTable = 0xB030;
        constexpr uint32_t kRandomSeed = 0xB820;          // the LFOs' random generator
        constexpr uint32_t kTrace = 0xB830;               // a ring the libsd calls are noted in (0: none)
        constexpr uint32_t kFreeVoices = 0xB880;          // per core, a list head (8 bytes) of free voices
        constexpr uint32_t kTicksPerTick = 0xB890;        // sceHSyn_Init's clock << 8 / 1000
        constexpr uint32_t kKeyOn = 0xB898;               // per core, the voices being keyed on (24 bits)
        constexpr uint32_t kKeyOnSent = 0xB8A0;           // per core, the voices keyed on this tick
        constexpr uint32_t kKeyOnMicroseconds = 0xB8A8;   // the time of the last key on: its microseconds (seconds at 0xF0A4)
        constexpr uint32_t kVoiceLimitCheck = 0xB8B0;     // per core, the voices whose output switches change
        constexpr uint32_t kStartingVoices = 0xB8C0;      // per core, a list head of voices keyed on and playing
        constexpr uint32_t kVoiceStats = 0xB8D0;          // sceHSyn_SetVoiceStatBuffer's buffer (0: none)
        constexpr uint32_t kReclaimAllowed = 0xB8D4;      // ReclaimVoices may run on this tick
        constexpr uint32_t kKeyOff = 0xB8D8;              // per core, the voices to key off
        constexpr uint32_t kOutputDryLeft = 0xB8E0;       // per core, 8 bytes apart: the voices' dry left switch bits, +4 dry right
        constexpr uint32_t kLastKeyOnCore = 0xB900, kLastKeyOnVoice = 0xB901; // 0xFF: none waiting for the spacing
        constexpr uint32_t kSeVoiceLimit = 0xB902;        // sceHSyn_SESetMaxVoices (0: no limit)
        constexpr uint32_t kVoices = 0xB910;              // 2 cores x 24 voices x 0x128 bytes
        constexpr uint32_t kMessageLengths = 0xB5E0;      // per status (0x80 to 0xEF) >> 4: a third byte follows
        constexpr uint32_t kChunkIds = 0xB240;            // the chunk ids: "IECS", then Vers, Head, Prog, Sset, Smpl, Vagi, Vags
        constexpr uint32_t kVelocityCurves = 0xB640;      // two-argument curves by kind
        constexpr uint32_t kVelocityCurves1 = 0xB668;     // one-argument curves by kind
        constexpr uint32_t kLfoTable = 0xB690;            // the sine of LFO wave 6
        constexpr uint32_t kTextUnknownSeCommand = 0xB470;
        constexpr uint32_t kPlayingVoices = 0xF090;       // per core, a list head of voices playing
        constexpr uint32_t kSeVoices = 0xF0A0;            // sound effect voices in use
        constexpr uint32_t kKeyOnSeconds = 0xF0A4;
        constexpr uint32_t kFreeCount = 0xF0A8;           // per core (bytes), the free voices
        constexpr uint32_t kOutputWetLeft = 0xF0B0;       // per core, 8 bytes apart: the voices' wet left switch bits, +4 wet right
        constexpr uint32_t kPanLock = 0xF0C0;             // 1: pan is not applied
        constexpr uint32_t kMidiVoices = 0xF0C1;          // MIDI voices in use

        constexpr uint32_t kVoiceSize = 0x128, kCoreVoices = 0x1BC0;
        uint32_t voiceAt(uint32_t core, uint32_t index) { return at(kVoices) + core * kCoreVoices + index * kVoiceSize; }
        uint32_t freeList(uint32_t core) { return at(kFreeVoices) + core * 8u; }
        uint32_t startingList(uint32_t core) { return at(kStartingVoices) + core * 8u; }
        uint32_t playingList(uint32_t core) { return at(kPlayingVoices) + core * 8u; }
        uint32_t bit(uint32_t voice) { return 1u << (u8(voice, 0x41) & 31u); }
        uint32_t core(uint32_t voice) { return u8(voice, 0x40); }
        uint32_t corePair(uint32_t voice) { return core(voice) | u8(voice, 0x41) << 1; }

        // the voice status buffer (sceHSyn_SetVoiceStatBuffer): a byte per voice from +8, 0x18 a core
        void markVoiceStatus(uint32_t voice, uint8_t keep, uint8_t set)
        {
            const uint32_t stats = u32(at(kVoiceStats), 0);
            if (stats == 0)
                return;
            const uint32_t entry = stats + core(voice) * 0x18u + 8u + u8(voice, 0x41);
            store<uint8_t>(entry, static_cast<uint8_t>((load<uint8_t>(entry) & keep) | set));
        }

        [[noreturn]] void divisionByZero(const char *where) { fatal(where, 0); }
    }


    // (the module's functions call each other in every direction)
    void TraceBegin(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    int32_t SeSweepReset(uint32_t);
    int32_t SePitchSweepReset(uint32_t);
    int32_t SeVolumeSweepReset(uint32_t);
    void SetVoiceBend(uint32_t, uint32_t);
    void UpdateVoiceVolume(uint32_t);
    void SetVoiceBreath(uint32_t, uint32_t);
    void SetVoiceModulation(uint32_t, uint32_t);
    void SetVoicePan(uint32_t, uint32_t);
    void SetSustain(uint32_t, uint32_t);
    void AllNotesOff(uint32_t);
    void NoteOn(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    void NoteOff(uint32_t, uint32_t, uint32_t);
    void PlaySeMessages(uint32_t, uint32_t, uint32_t, uint32_t);
    int32_t StartVoices();
    int32_t VoiceTick();
    int32_t KeyOnSpacingElapsed();
    int32_t SeVoiceOn(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    void SeNoteOff(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    void SetPortamentoTime(uint32_t, uint32_t);
    void SetPortamentoControl(uint32_t, uint32_t);
    void SetRpnValue(uint32_t, uint32_t);
    void SetNrpnValue(uint32_t, uint32_t);
    void AllSoundOff(uint32_t);
    void SysExMessage();
    void SdSetCoreAttr(uint32_t, uint32_t);
    uint32_t AdjustEnvelopeField(uint32_t, int32_t, int32_t, uint32_t, uint32_t);
    void StartPortamento(uint32_t);
    int32_t ReclaimVoices();
    int32_t StealVoiceInRange(uint32_t, uint32_t);
    uint32_t StealReleasingVoice(uint32_t, uint32_t);
    uint32_t StealVoice(uint32_t, uint32_t);
    uint32_t SeStealVoice(uint32_t, uint32_t, int32_t, int32_t);
    uint32_t SeStealReleasingVoice(uint32_t, uint32_t);
    uint32_t SeStealOldest(uint32_t, uint32_t);
    void SeReleaseVoice(uint32_t);

    // ---- the libsd calls, each noted in the trace ring when there is one

    // The next slot of the trace ring (7 words; the ring's first word its length, +8 the next index), 0 without a ring.
    uint32_t TraceSlot()
    {
        const uint32_t ring = u32(at(kTrace), 0);
        if (ring == 0)
            return 0;
        const uint32_t index = u32(ring, 8);
        put<uint32_t>(ring, 8, index + 1);
        if (u32(ring, 0) <= index + 1)
            put<uint32_t>(ring, 8, 0);
        return ring + index * 28u + 12u;
    }

    void TraceBegin(uint32_t slot, uint32_t call, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e)
    {
        if (slot == 0)
            return;
        put<uint32_t>(slot, 0, call | 0x80000000u);
        put<uint32_t>(slot, 8, a);
        put<uint32_t>(slot, 12, b);
        put<uint32_t>(slot, 16, c);
        put<uint32_t>(slot, 20, d);
        put<uint32_t>(slot, 24, e);
    }

    void TraceEnd(uint32_t slot, uint32_t result)
    {
        if (slot == 0)
            return;
        put<uint32_t>(slot, 4, result);
        put<uint32_t>(slot, 0, u32(slot, 0) & 0x7FFFFFFFu);
    }

    void SdSetParam(uint32_t entry, uint32_t value)
    {
        Frame stack(frame::SdSetParam);
        const uint32_t slot = TraceSlot();
        TraceBegin(slot, 1, entry & 0xFFFFu, value & 0xFFFFu, 0, 0, 0);
        imp(stub::sceSdSetParam, 2, entry & 0xFFFFu, value & 0xFFFFu);
        TraceEnd(slot, 0);
    }

    uint32_t SdGetParam(uint32_t entry)
    {
        Frame stack(frame::SdGetParam);
        const uint32_t slot = TraceSlot();
        TraceBegin(slot, 2, entry & 0xFFFFu, 0, 0, 0, 0);
        const uint32_t value = imp(stub::sceSdGetParam, 1, entry & 0xFFFFu) & 0xFFFFu;
        TraceEnd(slot, value);
        return value;
    }

    void SdSetSwitch(uint32_t entry, uint32_t value)
    {
        Frame stack(frame::SdSetSwitch);
        const uint32_t slot = TraceSlot();
        TraceBegin(slot, 3, entry & 0xFFFFu, value, 0, 0, 0);
        imp(stub::sceSdSetSwitch, 2, entry & 0xFFFFu, value);
        TraceEnd(slot, 0);
    }

    uint32_t SdGetSwitch(uint32_t entry)
    {
        Frame stack(frame::SdGetSwitch);
        const uint32_t slot = TraceSlot();
        TraceBegin(slot, 4, entry & 0xFFFFu, 0, 0, 0, 0);
        const uint32_t value = imp(stub::sceSdGetSwitch, 1, entry & 0xFFFFu);
        TraceEnd(slot, value);
        return value;
    }

    void SdSetAddr(uint32_t entry, uint32_t value)
    {
        Frame stack(frame::SdSetAddr);
        const uint32_t slot = TraceSlot();
        TraceBegin(slot, 5, entry & 0xFFFFu, value, 0, 0, 0);
        imp(stub::sceSdSetAddr, 2, entry & 0xFFFFu, value);
        TraceEnd(slot, 0);
    }

    uint32_t SdNote2Pitch(uint32_t centerNote, uint32_t centerFine, uint32_t note, int32_t fine)
    {
        Frame stack(frame::SdNote2Pitch);
        const uint32_t slot = TraceSlot();
        const uint32_t fine16 = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(fine)));
        TraceBegin(slot, 9, centerNote & 0xFFFFu, centerFine & 0xFFFFu, note & 0xFFFFu, fine16, 0);
        const uint32_t pitch = imp(stub::sceSdNote2Pitch, 4, centerNote & 0xFFFFu, centerFine & 0xFFFFu, note & 0xFFFFu, fine16) & 0xFFFFu;
        TraceEnd(slot, pitch);
        return pitch;
    }

    int32_t SdVoiceTrans(int32_t channel, uint32_t mode, uint32_t iopAddress, uint32_t spuAddress, uint32_t size)
    {
        Frame stack(frame::SdVoiceTrans);
        const uint32_t slot = TraceSlot();
        const uint32_t channel16 = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(channel)));
        TraceBegin(slot, 0xD, channel16, mode & 0xFFFFu, iopAddress, spuAddress, size);
        g_context->stackArguments(&size, 1);
        const int32_t result = static_cast<int32_t>(imp(stub::sceSdVoiceTrans, 4, channel16, mode & 0xFFFFu, iopAddress, spuAddress));
        TraceEnd(slot, static_cast<uint32_t>(result));
        return result;
    }

    int32_t SdVoiceTransStatus(int32_t channel, int32_t wait)
    {
        Frame stack(frame::SdVoiceTransStatus);
        const uint32_t slot = TraceSlot();
        const uint32_t channel16 = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(channel)));
        const uint32_t wait16 = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(wait)));
        TraceBegin(slot, 0xF, channel16, wait16, 0, 0, 0);
        const int32_t result = static_cast<int32_t>(imp(stub::sceSdVoiceTransStatus, 2, channel16, wait16));
        TraceEnd(slot, static_cast<uint32_t>(result));
        return result;
    }

    // ---- lists: a node's +0 is the next, +4 the previous (the global lists); a voice's channel node is at +8 (next) and +0xC (prev)

    // Inserts `node` after the list head `head` (at the front).
    void ListPushFront(uint32_t node, uint32_t head)
    {
        put<uint32_t>(node, 4, head);
        const uint32_t first = u32(head, 0);
        put<uint32_t>(node, 0, first);
        put<uint32_t>(head, 0, node);
        put<uint32_t>(first, 4, node);
    }

    // Inserts `node` before the list head `head` (at the back).
    void ListPushBack(uint32_t node, uint32_t head)
    {
        put<uint32_t>(node, 0, head);
        const uint32_t last = u32(head, 4);
        put<uint32_t>(node, 4, last);
        put<uint32_t>(head, 4, node);
        put<uint32_t>(last, 0, node);
    }

    void ListRemove(uint32_t node)
    {
        put<uint32_t>(u32(node, 0), 4, u32(node, 4));
        put<uint32_t>(u32(node, 4), 0, u32(node, 0));
    }

    // A voice into a channel list (`head` is the list's +8: its next field).
    void ChannelListAdd(uint32_t voice, uint32_t head)
    {
        put<uint32_t>(voice, 0xC, head - 8u);
        const uint32_t first = u32(head, 0);
        put<uint32_t>(voice, 8, first);
        put<uint32_t>(head, 0, voice);
        put<uint32_t>(first, 0xC, voice);
    }

    void ChannelListRemove(uint32_t voice)
    {
        put<uint32_t>(u32(voice, 8), 0xC, u32(voice, 0xC));
        put<uint32_t>(u32(voice, 0xC), 8, u32(voice, 8));
    }

    // The three voice lists of a channel: playing (-8), sustained (0), released (+8).
    template <typename Each>
    void forChannelVoices(uint32_t channel, unsigned lists, Each each)
    {
        const uint32_t heads[3] = {channel - 8u, channel, channel + 8u};
        for (unsigned i = 0; i < lists; ++i)
        {
            for (uint32_t voice = u32(heads[i], 8); voice != heads[i]; voice = u32(voice, 8))
                each(voice);
        }
    }

    // ---- small helpers

    int32_t ClampShort(int32_t base, int32_t a, int32_t b)
    {
        int32_t value = static_cast<int16_t>(base) + a + b;
        if (value >= 0x8000)
            value = 0x7FFF;
        else if (value < -0x8000)
            value = -0x8000;
        return static_cast<int16_t>(value);
    }

    int32_t ClampChar(int32_t base, int32_t a, int32_t b)
    {
        int32_t value = static_cast<int8_t>(base) + a + b;
        if (value >= 0x80)
            value = 0x7F;
        else if (value < -0x80)
            value = -0x80;
        return static_cast<int8_t>(value);
    }

    // The LFOs' random numbers: a linear congruential generator, its high half.
    int32_t Random()
    {
        const uint32_t seed = u32(at(kRandomSeed), 0) * 0x41C64E6Du + 0x3039u;
        put<uint32_t>(at(kRandomSeed), 0, seed);
        return static_cast<int32_t>(seed) >> 16;
    }

    // Whether a chunk's 8 bytes spell the ids at `id1` and `id2` (stored backwards).
    uint32_t HsynChunkIdMatches(uint32_t first, uint32_t second, uint32_t id1, uint32_t id2)
    {
        for (uint32_t i = 0; i < 4; ++i)
        {
            if (static_cast<uint8_t>(first >> (i * 8)) != load<uint8_t>(id1 + 3 - i) ||
                static_cast<uint8_t>(second >> (i * 8)) != load<uint8_t>(id2 + 3 - i))
                return 0;
        }
        return 1;
    }

    // ---- start-up, banks

    // The module's entry: registers the library. 0 keeps it resident.
    int32_t HsynStart()
    {
        Frame stack(frame::HsynStart);
        const uint32_t state = stack.address(0x10);
        imp(stub::CpuSuspendIntr, 1, state);
        const int32_t registered = static_cast<int32_t>(imp(stub::RegisterLibraryEntries, 1, at(kExportTable)));
        imp(stub::CpuResumeIntr, 1, load<uint32_t>(state));
        return registered != 0 ? 1 : 0;
    }

    // A channel: its three voice lists empty, the controllers at rest, of port `port`.
    void InitChannel(uint32_t channel, uint32_t port)
    {
        put<uint32_t>(channel, 4, channel - 8u);
        put<uint32_t>(channel, 0, channel - 8u);
        put<uint32_t>(channel, 0x14, channel + 8u);
        put<uint32_t>(channel, 0x10, channel + 8u);
        put<uint8_t>(channel, 0x2B, 0x80);
        put<uint8_t>(channel, 0x2C, 0x80);
        put<uint32_t>(channel, 0xC, channel);
        put<uint32_t>(channel, 8, channel);
        put<uint32_t>(channel, 0x18, 0);
        put<uint32_t>(channel, 0x1C, port);
        put<uint32_t>(channel, 0x20, 0);
        put<uint8_t>(channel, 0x32, 0);
        put<uint16_t>(channel, 0x26, 0);
        put<uint16_t>(channel, 0x24, 0);
        put<uint16_t>(channel, 0x28, 0xFFFF);
        put<uint8_t>(channel, 0x2A, 0);
        put<uint8_t>(channel, 0x2D, 0);
        put<uint8_t>(channel, 0x2F, 0xFF);
        put<uint8_t>(channel, 0x30, 0xFF);
        put<uint8_t>(channel, 0x2E, 0);
        put<uint8_t>(channel, 0x31, 0);
        put<uint8_t>(channel, 0x33, 0xFF);
        put<uint8_t>(channel, 0x37, 0xFF);
        put<uint8_t>(channel, 0x36, 0xFF);
        put<uint8_t>(channel, 0x35, 0xFF);
    }

    // All voices free (each in its core's free list, in voice order), every list empty, all output switches off.
    void InitVoices()
    {
        Frame stack(frame::InitVoices);
        for (const uint32_t head : {0xB8F0u, 0xB8F8u, 0xB8C0u, 0xB8C8u, 0xF090u, 0xF098u, 0xB880u, 0xB888u})
        {
            put<uint32_t>(at(head), 4, at(head));
            put<uint32_t>(at(head), 0, at(head));
        }
        for (uint32_t c = 0; c < 2; ++c)
        {
            for (uint32_t index = 0; index < 24; ++index)
            {
                const uint32_t voice = voiceAt(c, index);
                put<uint16_t>(voice, 0x28, 0xFFFF);
                put<uint16_t>(voice, 0x10, 0);
                for (uint32_t offset = 0x5C; offset <= 0x74; offset += 4)
                    put<uint32_t>(voice, offset, 0);
                put<uint16_t>(voice, 0x12, 0);
                put<uint32_t>(voice, 0x38, 0);
                put<uint16_t>(voice, 0x14, 0);
                put<uint8_t>(voice, 0x40, static_cast<uint8_t>(c));
                put<uint8_t>(voice, 0x41, static_cast<uint8_t>(index));
                put<uint8_t>(voice, 0x55, 0xFF);
                put<uint8_t>(voice, 0x56, 0x80);
                put<uint32_t>(voice, 0x44, 0xFF);
                put<uint8_t>(voice, 0x57, 0xFF);
                put<uint8_t>(voice, 0x58, 0xFF);
                put<uint16_t>(voice, 0x2C, 0);
                SeSweepReset(voice);
                SePitchSweepReset(voice);
                SeVolumeSweepReset(voice);
                ListPushBack(voice, freeList(c));
            }
        }
        put<uint8_t>(at(kFreeCount), 1, 0x18);
        put<uint8_t>(at(kFreeCount), 0, 0x18);
        for (const uint32_t offset : {kKeyOff + 4, kKeyOff, kKeyOnSent + 4, kKeyOnSent, kKeyOn + 4, kKeyOn})
            put<uint32_t>(at(offset), 0, 0);
        for (const uint32_t offset : {kOutputDryLeft + 0xC, kOutputDryLeft + 8, kOutputDryLeft + 4, kOutputDryLeft,
                                      kOutputWetLeft + 0xC, kOutputWetLeft + 8, kOutputWetLeft + 4, kOutputWetLeft})
            put<uint32_t>(at(offset), 0, 0);
    }

    // Checks the context and prepares every port that has an input buffer: no voices, volume 0x100, its banks empty, its channels at
    // rest; then all voices free. The clock sets the time a tick covers. -1 for a context that lacks a part or an odd buffer count.
    int32_t sceHSyn_Init(uint32_t context, uint32_t clock)
    {
        Frame stack(frame::sceHSyn_Init);
        put<uint32_t>(at(kVoiceStats), 0, 0);
        put<uint32_t>(at(kTicksPerTick), 0, (clock << 8) / 1000u);
        if (context == 0)
            return -1;
        const uint32_t group = u32(context, 4);
        if (u32(context, 0) == 0 || group == 0)
            return -1;
        uint32_t pairs = u32(group, 4);
        if ((u32(group, 0) & 1u) != 0 || pairs == 0)
            return -1;
        for (int32_t index = 1; index < s32(group, 0); index += 2, pairs += 0x10)
        {
            if (u32(pairs, 4) == 0)
                continue;
            const uint32_t port = u32(pairs, 0xC);
            if (port == 0)
                continue;
            put<uint8_t>(port, 1, 0x30);
            put<uint8_t>(port, 0, 0);
            put<uint8_t>(port, 2, 0);
            put<uint8_t>(port, 3, 0);
            for (uint32_t offset = 4; offset <= 0x10; offset += 4)
                put<uint32_t>(port, offset, 0);
            put<uint16_t>(port, 0x14, 0x100);
            put<uint8_t>(port, 0x16, 0);
            for (uint32_t bank = 0; bank < 16; ++bank)
            {
                for (uint32_t word = 0; word < 7; ++word)
                    put<uint32_t>(port, 0x398 + bank * 0x1C + word * 4u, 0);
            }
            for (uint32_t channel = 0; channel < 16; ++channel)
                InitChannel(port + 0x18 + channel * 0x38, port);
        }
        InitVoices();
        put<uint8_t>(at(kLastKeyOnVoice), 0, 0xFF);
        put<uint32_t>(at(kVoiceLimitCheck), 4, 0);
        put<uint32_t>(at(kVoiceLimitCheck), 0, 0);
        put<uint8_t>(at(kPanLock), 0, 0);
        put<uint32_t>(at(kReclaimAllowed), 0, 1);
        put<uint8_t>(at(kSeVoiceLimit), 0, 0);
        put<uint8_t>(at(kSeVoices), 0, 0);
        put<uint8_t>(at(kMidiVoices), 0, 0);
        return 0;
    }

    // A bank of `port` (bank 0 for a port of kind 1): the header file at `head` (IOP memory) and its samples at `body` (SPU2 memory);
    // 0 for either clears the bank. -1 when a chunk's id is wrong (the bank is then cleared) or for a bad port or bank.
    int32_t sceHSyn_Load(uint32_t context, int32_t port, uint32_t body, uint32_t head, uint32_t bankArgument)
    {
        Frame stack(frame::sceHSyn_Load);
        uint32_t bank = bankArgument;
        if (context == 0 || bank >= 16)
            return -1;
        const uint32_t group = u32(context, 4);
        const uint32_t index = static_cast<uint32_t>(port) * 2u + 1u;
        if (index >= u32(group, 0))
            return -1;
        const uint32_t env = u32(u32(group, 4) + index * 8u, 4);
        if (u8(env, 3) == 1)
            bank = 0;
        const uint32_t slot = env + 0x398 + bank * 0x1C;
        auto clear = [slot]()
        {
            for (uint32_t word = 0; word < 7; ++word)
                put<uint32_t>(slot, word * 4u, 0);
        };
        if (body == 0 || head == 0)
        {
            clear();
            return 0;
        }
        put<uint32_t>(slot, 0, head + 0x10);
        if (s32(head, 0x24) != -1)
            put<uint32_t>(slot, 4, head + u32(head, 0x24));
        const uint32_t header = u32(slot, 0);
        if (s32(header, 0x18) != -1)
            put<uint32_t>(slot, 8, head + u32(header, 0x18));
        if (s32(header, 0x1C) != -1)
            put<uint32_t>(slot, 0xC, head + u32(header, 0x1C));
        if (s32(header, 0x20) != -1)
            put<uint32_t>(slot, 0x10, head + u32(header, 0x20));
        if (u8(head, 0xE) > 1 && s32(header, 0x24) != -1)
            put<uint32_t>(slot, 0x14, head + u32(header, 0x24));
        const uint32_t sony = at(kChunkIds);
        auto matches = [sony](uint32_t chunk, uint32_t id) { return HsynChunkIdMatches(u32(chunk, 0), u32(chunk, 4), sony, at(id)) != 0; };
        bool good = matches(head, 0xB248) && matches(u32(slot, 0), 0xB250);
        static constexpr uint32_t kIds[5] = {0xB258, 0xB260, 0xB268, 0xB270, 0xB278};
        for (uint32_t i = 0; good && i < 5; ++i)
        {
            const uint32_t chunk = u32(slot, 4 + i * 4u);
            if (chunk != 0 && !matches(chunk, kIds[i]))
                good = false;
        }
        if (!good)
        {
            clear();
            return -1;
        }
        put<uint32_t>(slot, 0x18, body);
        return 0;
    }

    // A transfer of sample data to SPU2 memory on `channel`, waiting before and after. -1 when not all of it (rounded to 64) went.
    int32_t sceHSyn_VoiceTrans(int32_t channel, uint32_t iopAddress, uint32_t spuAddress, uint32_t size)
    {
        Frame stack(frame::sceHSyn_VoiceTrans);
        const uint32_t rounded = (size & ~0x3Fu) + ((size & 0x3Fu) != 0 ? 0x40u : 0u);
        const int32_t channel16 = static_cast<int16_t>(channel);
        SdVoiceTransStatus(channel16, 1);
        const uint32_t sent = static_cast<uint32_t>(SdVoiceTrans(channel16, 0, iopAddress, spuAddress, size));
        SdVoiceTransStatus(channel16, 1);
        return sent != rounded ? -1 : 0;
    }

    // ---- channels

    // The channel's program from its bank (bank number +0x2A) and the program number; none when the bank lacks it.
    void SelectProgram(uint32_t base, uint32_t channel, uint32_t program)
    {
        Frame stack(frame::SelectProgram);
        uint32_t chosen = 0, bank = 0;
        if (u8(channel, 0x2A) < 16)
        {
            bank = base + u8(channel, 0x2A) * 0x1Cu + 900u;
            const uint32_t programs = u32(bank, 4);
            if (programs != 0 && (program & 0xFFu) <= u32(programs, 0xC))
            {
                const int32_t offset = s32(programs, (program & 0xFFu) * 4u + 0x10u);
                if (offset != -1)
                {
                    chosen = programs + static_cast<uint32_t>(offset);
                    if (u8(chosen, 4) == 0)
                        chosen = 0;
                }
            }
        }
        put<uint32_t>(channel, 0x18, chosen);
        put<uint32_t>(channel, 0x20, chosen != 0 ? bank : 0u);
    }

    void SetPitchBend(uint32_t channel, uint32_t msb, uint32_t lsb)
    {
        Frame stack(frame::SetPitchBend);
        const int32_t bend = static_cast<int32_t>((lsb & 0xFFu) + (msb & 0xFFu) * 0x80u) - 0x2000;
        const int32_t bend16 = static_cast<int16_t>(bend);
        if (s16(channel, 0x26) == bend16)
            return;
        put<uint16_t>(channel, 0x26, static_cast<uint16_t>(bend));
        forChannelVoices(channel, 3, [bend16](uint32_t voice) { SetVoiceBend(voice, static_cast<uint32_t>(bend16)); });
    }

    // Every voice of the channel: its volume again (with the channel's expression first when `expression`).
    void RefreshChannelVoices(uint32_t channel, int32_t expression)
    {
        Frame stack(frame::RefreshChannelVoices);
        forChannelVoices(channel, 3, [channel, expression](uint32_t voice)
        {
            if (expression != 0)
                put<uint8_t>(voice, 0x54, static_cast<uint8_t>(u8(channel, 0x2C)));
            UpdateVoiceVolume(voice);
        });
    }

    void SetChannelVolume(uint32_t channel, uint32_t value)
    {
        Frame stack(frame::SetChannelVolume);
        const uint32_t volume = ((value & 0xFFu) * 0x80u) / 0x7Fu;
        if (u8(channel, 0x2B) != (volume & 0xFFu))
        {
            put<uint8_t>(channel, 0x2B, static_cast<uint8_t>(volume));
            RefreshChannelVoices(channel, 0);
        }
    }

    void SetChannelExpression(uint32_t channel, uint32_t value)
    {
        Frame stack(frame::SetChannelExpression);
        const uint32_t expression = ((value & 0xFFu) * 0x80u) / 0x7Fu;
        if (u8(channel, 0x2C) != (expression & 0xFFu))
        {
            put<uint8_t>(channel, 0x2C, static_cast<uint8_t>(expression));
            RefreshChannelVoices(channel, 1);
        }
    }

    // Breath (controller 2) and modulation (1): applied to every voice's LFO depths. (These compare the stored byte with the whole
    // scaled value, so 127 always sends again.)
    void SetBreath(uint32_t channel, uint32_t value)
    {
        Frame stack(frame::SetBreath);
        const uint32_t breath = ((value & 0xFFu) * 0x80u) / 0x7Fu;
        if (u8(channel, 0x2D) != breath)
        {
            put<uint8_t>(channel, 0x2D, static_cast<uint8_t>(breath));
            forChannelVoices(channel, 3, [breath](uint32_t voice) { SetVoiceBreath(voice, breath & 0xFFu); });
        }
    }

    void SetModulation(uint32_t channel, uint32_t value)
    {
        Frame stack(frame::SetModulation);
        const uint32_t modulation = ((value & 0xFFu) * 0x80u) / 0x7Fu;
        if (u8(channel, 0x2E) != modulation)
        {
            put<uint8_t>(channel, 0x2E, static_cast<uint8_t>(modulation));
            forChannelVoices(channel, 3, [modulation](uint32_t voice) { SetVoiceModulation(voice, modulation & 0xFFu); });
        }
    }

    void SetPortamento(uint32_t channel, uint32_t on)
    {
        if (static_cast<uint8_t>(on) == 0)
            put<uint8_t>(channel, 0x33, 0xFF);
        else if (u8(channel, 0x33) == 0xFF)
        {
            put<uint8_t>(channel, 0x33, 0x80);
            put<uint8_t>(channel, 0x34, 0x80);
        }
    }

    // Pan (controller 10): -63 to 63 around the centre, applied to every voice.
    void SetPan(uint32_t channel, uint32_t value)
    {
        Frame stack(frame::SetPan);
        int32_t pan = static_cast<int8_t>(value - 0x40u);
        if (pan < -0x3F)
            pan = -0x3F;
        if (s8(channel, 0x31) == pan)
            return;
        put<uint8_t>(channel, 0x31, static_cast<uint8_t>(pan));
        forChannelVoices(channel, 3, [pan](uint32_t voice) { SetVoicePan(voice, static_cast<uint32_t>(pan)); });
    }

    // Reset all controllers (controller 121).
    void ResetControllers(uint32_t channel)
    {
        Frame stack(frame::ResetControllers);
        SetSustain(channel, 0);
        SetPitchBend(channel, 0x40, 0);
        SetBreath(channel, 0);
        SetModulation(channel, 0);
        SetChannelVolume(channel, 0x7F);
        SetPan(channel, 0x40);
        SetChannelExpression(channel, 0x7F);
        SetPortamento(channel, 0);
    }

    void ControlChange(uint32_t base, uint32_t channel, uint32_t number, uint32_t valueArgument)
    {
        Frame stack(frame::ControlChange);
        const uint32_t value = valueArgument & 0xFFu;
        switch (number & 0xFFu)
        {
        case 0x00: put<uint8_t>(channel, 0x2A, static_cast<uint8_t>(value)); break;
        case 0x01: SetModulation(channel, value); break;
        case 0x02: SetBreath(channel, value); break;
        case 0x05: SetPortamentoTime(channel, value); break;
        case 0x06:
            // data entry for the parameter number chosen with 0x62/0x63
            put<uint8_t>(channel, 0x37, static_cast<uint8_t>(value));
            if (u8(channel, 0x36) != 0xFF)
            {
                if (u8(channel, 0x35) == 2)
                    SetRpnValue(u8(channel, 0x36), u8(channel, 0x37));
                else if (u8(channel, 0x35) == 3)
                    SetNrpnValue(u8(channel, 0x36), u8(channel, 0x37));
            }
            put<uint8_t>(channel, 0x37, 0xFF);
            put<uint8_t>(channel, 0x36, 0xFF);
            put<uint8_t>(channel, 0x35, 0xFF);
            break;
        case 0x07: SetChannelVolume(channel, value); break;
        case 0x0A: SetPan(channel, value); break;
        case 0x0B: SetChannelExpression(channel, value); break;
        case 0x40: SetSustain(channel, value); break;
        case 0x41: SetPortamento(channel, value); break;
        case 0x54: SetPortamentoControl(channel, value); break;
        case 0x62: put<uint8_t>(channel, 0x36, static_cast<uint8_t>(value)); break;
        case 0x63:
            put<uint8_t>(channel, 0x35, static_cast<uint8_t>(value));
            put<uint8_t>(channel, 0x37, 0xFF);
            put<uint8_t>(channel, 0x36, 0xFF);
            break;
        case 0x78: AllSoundOff(channel); break;
        case 0x79: ResetControllers(channel); break;
        case 0x7B: AllNotesOff(channel); break;
        default: break;
        }
    }

    void ChannelMessageImpl(uint32_t port, uint32_t portIndex, uint32_t status, uint32_t data1, uint32_t data2)
    {
        const uint32_t base = port + 0x14;
        const uint32_t channel = base + (status & 0xFu) * 0x38u + 4u;
        switch (status & 0xF0u)
        {
        case 0xB0: ControlChange(base, channel, data1, data2); break;
        case 0x90:
            if (static_cast<uint8_t>(data2) != 0)
            {
                NoteOn(port, channel, portIndex, data1 & 0xFFu, data2 & 0xFFu, 0xFF);
                break;
            }
            NoteOff(channel, data1, 0xFF);
            break;
        case 0x80: NoteOff(channel, data1, 0xFF); break;
        case 0xC0: SelectProgram(base, channel, data1); break;
        case 0xE0: SetPitchBend(channel, data2, data1); break;
        default: break;
        }
    }

    void ChannelMessage(uint32_t port, uint32_t portIndex, uint32_t status, uint32_t data1)
    {
        const uint32_t data2 = stackArgument(0) & 0xFFu; // (the caller's stack: read before this frame moves the stack pointer)
        Frame stack(frame::ChannelMessage);
        ChannelMessageImpl(port, portIndex, status, data1, data2);
    }

    // The MIDI messages of a port's input buffer (from `start` to `end`), each to its channel; system exclusive and the few system
    // messages to the original's handlers. A message cut by the end is dropped.
    void PlayMidiMessages(uint32_t port, uint32_t portIndex, uint32_t start, uint32_t end)
    {
        Frame stack(frame::PlayMidiMessages);
        uint32_t cursor = start;
        bool more;
        do
        {
            const uint32_t status = load<uint8_t>(cursor);
            const uint32_t next = cursor + 1;
            if ((status & 0x80u) == 0)
            {
                more = next < end;
                cursor = next;
            }
            else if (status < 0xF0)
            {
                if (end <= next)
                    return;
                uint32_t after = cursor + 2;
                uint32_t data2 = 0;
                if (load<uint8_t>(at(kMessageLengths) + ((status - 0x80u) >> 4)) != 0)
                {
                    if (end <= after)
                        return;
                    data2 = load<uint8_t>(after);
                    after = cursor + 3;
                }
                ChannelMessageImpl(port, portIndex, status, load<uint8_t>(next), data2);
                more = after < end;
                cursor = after;
            }
            else if (status == 0xF0)
            {
                if (end <= next)
                    return;
                int32_t length = 0;
                uint32_t byte = load<uint8_t>(next);
                cursor = cursor + 2;
                while (byte != 0xF7)
                {
                    ++length;
                    if (end <= cursor)
                        return;
                    byte = load<uint8_t>(cursor++);
                }
                SysExMessage();
                more = cursor < end;
            }
            else
            {
                uint32_t length = 4;
                if (status != 0xF9)
                {
                    more = next < end;
                    cursor = next;
                    if (status != 0xFD)
                        continue; // (the loop's condition: one byte skipped)
                    length = 6;
                }
                cursor = next + length;
                more = cursor < end;
                if (cursor <= end)
                {
                    call(at(offset::SystemMessage), port, portIndex, status, next); // (not reachable in this game: nothing sends 0xF9 or 0xFD)
                    more = cursor < end;
                }
            }
        } while (more);
    }

    // Every port's input buffer: MIDI ports play MIDI messages, sound effect ports their messages; the buffer is emptied.
    void PortTick(uint32_t pairs, int32_t count)
    {
        Frame stack(frame::PortTick);
        uint32_t portIndex = 0;
        for (int32_t index = 1; index < count; index += 2, pairs += 0x10, ++portIndex)
        {
            const uint32_t buffer = u32(pairs, 4);
            const uint32_t env = u32(pairs + 8, 4);
            if (buffer == 0 || env == 0)
                continue;
            const uint32_t start = buffer + 8;
            const uint32_t end = buffer + u32(buffer, 4) + 8;
            if (start >= end)
                continue;
            put<uint32_t>(buffer, 4, 0);
            if ((u8(env, 2) & 1u) == 0)
                PlayMidiMessages(env, portIndex, start, end);
            else
                PlaySeMessages(env, portIndex, start, end);
        }
    }

    // The synthesizer's tick: the output switches of voices that changed hands are read back, the ports' messages played, waiting
    // voices keyed on, then every voice's LFOs, pitch and volume updated (the counts go to the voice status buffer).
    int32_t sceHSyn_ATick(uint32_t context)
    {
        Frame stack(frame::sceHSyn_ATick);
        if (u8(at(kLastKeyOnVoice), 0) != 0xFF && KeyOnSpacingElapsed() != 0)
            put<uint8_t>(at(kLastKeyOnVoice), 0, 0xFF);
        for (uint32_t c = 0; c < 2; ++c)
        {
            const uint32_t limit = u32(at(kVoiceLimitCheck), c * 4u);
            const uint32_t dryLeft = at(kOutputDryLeft) + c * 8u, dryRight = dryLeft + 4;
            const uint32_t wetLeft = at(kOutputWetLeft) + c * 8u, wetRight = wetLeft + 4;
            for (const uint32_t mask : {dryLeft, dryRight, wetLeft, wetRight})
                put<uint32_t>(mask, 0, u32(mask, 0) & ~limit);
            const uint32_t now = u32(at(kVoiceLimitCheck), c * 4u);
            if (now != 0)
            {
                put<uint32_t>(dryLeft, 0, u32(dryLeft, 0) | (SdGetSwitch(c | 0x1800u) & now));
                put<uint32_t>(dryRight, 0, u32(dryRight, 0) | (SdGetSwitch(c | 0x1A00u) & now));
                put<uint32_t>(wetLeft, 0, u32(wetLeft, 0) | (SdGetSwitch(c | 0x1900u) & now));
                put<uint32_t>(wetRight, 0, u32(wetRight, 0) | (SdGetSwitch(c | 0x1B00u) & now));
            }
        }
        const uint32_t group = u32(context, 4);
        PortTick(u32(group, 4), s32(group, 0));
        const int32_t started = StartVoices();
        const int32_t playing = VoiceTick();
        const uint32_t stats = u32(at(kVoiceStats), 0);
        if (stats != 0)
        {
            put<int32_t>(stats, 0, started);
            put<int32_t>(stats, 4, playing);
        }
        return 0;
    }

    // ---- the exports for the game's driver

    // The environment of `port` (written to `envOut`) and its volume field (+0x14, to `baseOut`); 0 for a bad context or port.
    uint32_t HsynFindPort(uint32_t context, int32_t port, uint32_t envOut, uint32_t baseOut)
    {
        if (context == 0)
            return 0;
        const uint32_t group = u32(context, 4);
        const uint32_t index = static_cast<uint32_t>(port) * 2u + 1u;
        if (index >= u32(group, 0))
            return 0;
        const uint32_t env = u32(u32(group, 4) + index * 8u, 4);
        store<uint32_t>(envOut, env);
        store<uint32_t>(baseOut, env + 0x14);
        return 1;
    }

    static uint32_t findEnvironment(uint32_t context, int32_t port)
    {
        if (context == 0)
            return 0;
        const uint32_t group = u32(context, 4);
        const uint32_t index = static_cast<uint32_t>(port) * 2u + 1u;
        if (index >= u32(group, 0))
            return 0;
        return u32(u32(group, 4) + index * 8u, 4);
    }

    int32_t sceHSyn_SetVolume(uint32_t context, int32_t port, uint32_t volume)
    {
        Frame stack(frame::sceHSyn_SetVolume);
        const uint32_t env = findEnvironment(context, port);
        if (env == 0)
            return -1;
        put<uint16_t>(env, 0x14, static_cast<uint16_t>(volume));
        return 0;
    }

    int32_t sceHSyn_ResetAllControler(uint32_t context, int32_t port)
    {
        Frame stack(frame::sceHSyn_ResetAllControler);
        const uint32_t env = findEnvironment(context, port);
        if (env == 0)
            return -1;
        for (uint32_t channel = 0; channel < 16; ++channel)
            ResetControllers(env + 0x18 + channel * 0x38);
        return 0;
    }

    int32_t sceHSyn_SetVoiceStatBuffer(uint32_t buffer)
    {
        put<uint32_t>(at(kVoiceStats), 0, buffer);
        return 0;
    }

    // At most `voices` (0 to 48) sound effect voices at once; 0: no limit.
    int32_t sceHSyn_SESetMaxVoices(uint32_t voices)
    {
        if ((voices & 0xFFu) >= 0x31)
            return -1;
        put<uint8_t>(at(kSeVoiceLimit), 0, static_cast<uint8_t>(voices));
        return 0;
    }

    // The voices (core * 24 + voice) playing sound effect `id` on a sound effect port, at most `limit`, to `out`. Their count; -1
    // for a bad port or one that is not for sound effects.
    int32_t SeRetrieveVoices(uint32_t context, int32_t port, uint32_t id, uint32_t out, int32_t limit)
    {
        const uint32_t env = findEnvironment(context, port);
        if (env == 0)
            return -1;
        if ((u8(env, 2) & 1u) == 0)
            return -1;
        int32_t count = 0;
        for (const uint32_t head : {env + 0x10, env + 0x18, env + 0x20})
        {
            for (uint32_t voice = u32(head, 0xC); voice != head; voice = u32(voice, 0xC))
            {
                if (u32(voice, 0x44) == id)
                {
                    store<uint8_t>(out + static_cast<uint32_t>(count), static_cast<uint8_t>(u8(voice, 0x41) + u8(voice, 0x40) * 0x18u));
                    ++count;
                    if (static_cast<int8_t>(limit) <= count)
                        return count;
                }
            }
        }
        return count;
    }

    int32_t sceHSyn_SERetrieveVoiceNumberByID(uint32_t context, int32_t port, uint32_t id, uint32_t out)
    {
        const int32_t limit = static_cast<int32_t>(stackArgument(0));
        Frame stack(frame::sceHSyn_SERetrieveVoiceNumberByID);
        return SeRetrieveVoices(context, port, id, out, limit);
    }

    // ---- velocity curves (the module's tables of functions, by the curve's kind in the low four bits)

    int32_t VelocityLinear(uint32_t a, uint32_t b) { return static_cast<int32_t>(((a & 0xFFu) - (b & 0xFFu)) * 0x10000u) / 0x7E; }

    uint32_t VelocitySquare(uint32_t value)
    {
        const uint32_t square = (value & 0xFFu) * (value & 0xFFu);
        const uint32_t third = square / 0x7Fu;
        const uint32_t result = (third + ((square - third) >> 1)) >> 6;
        return result != 0 ? (result & 0xFFu) : 1u;
    }

    // A two-argument curve of `kind` over `a` and `b`, the velocity first mapped through the port's table `kind >> 4` (when present).
    uint32_t VelocityModulationCurve(uint32_t aArgument, uint32_t bArgument, uint32_t kind, uint32_t table, int32_t tables)
    {
        Frame stack(frame::VelocityModulationCurve);
        uint32_t a = aArgument & 0xFFu, b = bArgument & 0xFFu;
        if (a == 0)
            a = 1;
        const int32_t which = static_cast<int32_t>((kind & 0xFFu) >> 4) - 1;
        if (which != -1 && which < tables)
        {
            const uint32_t row = table + static_cast<uint32_t>(which) * 0x7Eu;
            a = load<uint8_t>(a + row - 1);
            b = load<uint8_t>(b + row - 1);
        }
        const uint32_t index = (kind & 0xFu) > 10 ? 0u : (kind & 0xFu);
        return call(load<uint32_t>(at(kVelocityCurves) + index * 4u), a, b);
    }

    uint32_t VelocityCurve(uint32_t velocityArgument, uint32_t kind, uint32_t table, int32_t tables)
    {
        Frame stack(frame::VelocityCurve);
        uint32_t velocity = velocityArgument & 0xFFu;
        if (velocity == 0)
            velocity = 1;
        const int32_t which = static_cast<int32_t>((kind & 0xFFu) >> 4) - 1;
        if (which != -1 && which < tables)
            velocity = load<uint8_t>(velocity + table + static_cast<uint32_t>(which) * 0x7Eu - 1);
        const uint32_t index = (kind & 0xFu) > 10 ? 0u : (kind & 0xFu);
        return call(load<uint32_t>(at(kVelocityCurves1) + index * 4u), velocity) & 0xFFu;
    }

    // ---- LFOs (0x28 bytes: +0 the state, +1 keyed, +2 the delay, +4 its countdown, +8 the fade level, +0xC the fade step, +0x10
    // the output, +0x14 the wave function, +0x18 the phase, +0x1C its step, +0x20 a wave table, +0x24 its length)

    void EnvelopeStart(uint32_t lfo)
    {
        if (s16(lfo, 2) != 0)
        {
            put<uint8_t>(lfo, 0, 1);
            put<uint16_t>(lfo, 4, u16(lfo, 2));
            return;
        }
        if (u32(lfo, 0xC) != 0)
        {
            put<uint8_t>(lfo, 0, 2);
            put<uint32_t>(lfo, 8, 0);
            return;
        }
        put<uint8_t>(lfo, 0, 3);
    }

    // One LFO step: the phase moves on and the wave gives the output, faded in (state 2) or out (state 5) after the delays (1, 4).
    int32_t EnvelopeTick(uint32_t lfo)
    {
        Frame stack(frame::EnvelopeTick);
        const uint32_t state = u8(lfo, 0);
        uint32_t output = 0;
        if (state != 0 && state <= 5)
        {
            if (state > 1)
            {
                int32_t phase = s32(lfo, 0x18) + s32(lfo, 0x1C);
                const bool wrapped = phase > 0xFFFF;
                if (wrapped)
                    phase -= 0x10000;
                put<int32_t>(lfo, 0x18, phase);
                output = call(u32(lfo, 0x14), lfo, wrapped ? 1u : 0u);
            }
            switch (state)
            {
            case 1:
            case 4:
            {
                const int16_t left = static_cast<int16_t>(s16(lfo, 4) - 1);
                put<int16_t>(lfo, 4, left);
                if (left != 0)
                {
                    put<int16_t>(lfo, 0x10, static_cast<int16_t>(output));
                    return static_cast<int16_t>(output);
                }
                if (u32(lfo, 0xC) == 0)
                    put<uint8_t>(lfo, 0, state == 1 ? 3 : 6);
                else
                {
                    put<uint32_t>(lfo, 8, state == 1 ? 0u : 0x10000u);
                    put<uint8_t>(lfo, 0, state == 1 ? 2 : 5);
                }
                break;
            }
            case 2:
            case 5:
            {
                int32_t scaled = static_cast<int16_t>(output) * s32(lfo, 8);
                if (scaled < 0)
                    scaled += 0xFFFF;
                output = static_cast<uint32_t>(scaled) >> 16;
                const int32_t level = state == 2 ? s32(lfo, 8) + s32(lfo, 0xC) : s32(lfo, 8) - s32(lfo, 0xC);
                put<int32_t>(lfo, 8, level);
                if (state == 2 ? level > 0xFFFF : level < 1)
                    put<uint8_t>(lfo, 0, state == 2 ? 3 : 6);
                break;
            }
            default:
                break;
            }
        }
        put<int16_t>(lfo, 0x10, static_cast<int16_t>(output));
        return static_cast<int16_t>(output);
    }

    // A key's release: a keyed LFO goes to its release delay or fade out (state 6 when it has none).
    void EnvelopeRelease(uint32_t lfo)
    {
        Frame stack(frame::EnvelopeRelease);
        if (u8(lfo, 1) == 0)
            return;
        const uint32_t state = u8(lfo, 0);
        if (state == 0)
        {
            EnvelopeStart(lfo);
            return;
        }
        if (state == 1 || state >= 4)
        {
            put<uint8_t>(lfo, 0, 6);
            return;
        }
        if (s16(lfo, 2) != 0)
        {
            put<uint8_t>(lfo, 0, 4);
            put<uint16_t>(lfo, 4, u16(lfo, 2));
            return;
        }
        if (u32(lfo, 0xC) != 0)
        {
            put<uint8_t>(lfo, 0, 5);
            put<uint32_t>(lfo, 8, 0x10000);
            return;
        }
        put<uint8_t>(lfo, 0, 6);
    }

    // An LFO from the program's settings (`which` 0: pitch, 1: volume): its wave (or a table wave of the port), depth delay and fade
    // in ticks of `ticks`, a random start phase.
    void SetupEnvelope(uint32_t lfo, uint32_t program, uint32_t tables, int32_t tableCount, uint32_t mode, uint32_t delay, uint32_t rate,
                       uint32_t ticks, int32_t which)
    {
        Frame stack(frame::SetupEnvelope);
        put<uint8_t>(lfo, 1, 0);
        put<uint8_t>(lfo, 0, 0);
        put<uint16_t>(lfo, 0x10, 0);
        if ((mode & 0x77u) == 0)
            return;
        put<uint32_t>(lfo, 0x20, 0);
        const uint32_t wave = which == 0 ? u8(program, 0xE) : u8(program, 0xF);
        if ((wave & 0x80u) == 0)
        {
            static constexpr uint32_t kWaves[7] = {0, 0x9070, 0x9088, 0x90A8, 0x90E4, 0x9178, 0x9104};
            if (wave == 0 || wave > 6)
                return;
            put<uint32_t>(lfo, 0x14, at(kWaves[wave]));
            if (wave == 6)
            {
                put<uint32_t>(lfo, 0x20, at(kLfoTable));
                put<uint16_t>(lfo, 0x24, 200);
            }
        }
        else
        {
            for (int32_t i = 0; i < tableCount; ++i, tables += 8)
            {
                if (load<uint8_t>(tables) == (wave & 0x80u))
                {
                    put<uint32_t>(lfo, 0x20, u32(tables, 4));
                    put<uint32_t>(lfo, 0x14, at(0x9104));
                    put<uint16_t>(lfo, 0x24, u16(tables, 2));
                    break;
                }
            }
            if (u32(lfo, 0x20) == 0 && s16(lfo, 0x24) == 0)
                return;
        }
        if (ticks == 0)
            divisionByZero("MODHSYN: LFO with no tick length");
        const uint32_t fade = ((rate & 0xFFFFu) * 0x100u + (ticks >> 1)) / ticks;
        put<uint16_t>(lfo, 2, static_cast<uint16_t>(((delay & 0xFFFFu) * 0x100u + (ticks >> 1)) / ticks));
        uint32_t step = 0;
        if (fade != 0)
        {
            step = 0x10000u / fade;
            if (step == 0)
                step = 1;
        }
        put<uint32_t>(lfo, 0xC, step);
        const uint32_t phaseRandom = which == 0 ? u8(program, 0x12) : u8(program, 0x13);
        const uint32_t phaseBase = which == 0 ? u8(program, 0x10) : u8(program, 0x11);
        put<uint32_t>(lfo, 0x18, phaseRandom << 8);
        int32_t scaled = s32(lfo, 0x18) * Random();
        if (scaled < 0)
            scaled += 0xFFFF;
        put<int32_t>(lfo, 0x18, scaled >> 16);
        put<uint32_t>(lfo, 0x18, static_cast<uint32_t>(scaled >> 16) + phaseBase * 0x100u);
        const uint32_t period = which == 0 ? u16(program, 0x14) : u16(program, 0x16);
        int32_t phase = s32(lfo, 0x18);
        if (phase < 0)
            put<int32_t>(lfo, 0x18, phase + 0x10000);
        else if (phase > 0xFFFF)
            put<int32_t>(lfo, 0x18, phase - 0x10000);
        const uint32_t cycle = (period * 0x100u + (ticks >> 1)) / ticks;
        if (cycle == 0)
            divisionByZero("MODHSYN: LFO with a period of zero");
        put<uint32_t>(lfo, 0x1C, 0x10000u / cycle);
        if ((mode & 0x66u) != 0)
            put<uint8_t>(lfo, 1, 1);
        if ((mode & 0x55u) != 0)
            EnvelopeStart(lfo);
    }

    void SetupEnvelopeEntry(uint32_t lfo, uint32_t program, uint32_t tables, int32_t tableCount)
    {
        SetupEnvelope(lfo, program, tables, tableCount, stackArgument(0), stackArgument(1), stackArgument(2), stackArgument(3),
                      static_cast<int32_t>(stackArgument(4)));
    }

    // ---- the sound effects' sweeps (volume +0xC8, pitch +0xDC, a volume curve +0xF0)

    int32_t SeSweepReset(uint32_t voice)
    {
        put<uint8_t>(voice, 0xC8, 0);
        put<uint16_t>(voice, 0xCC, 0);
        put<uint16_t>(voice, 0xCA, 0);
        put<uint16_t>(voice, 0xCE, 0);
        put<uint32_t>(voice, 0xD0, 0);
        put<uint32_t>(voice, 0xD4, 0);
        put<uint32_t>(voice, 0xD8, 0);
        return 0;
    }

    int32_t SePitchSweepReset(uint32_t voice)
    {
        put<uint8_t>(voice, 0xDC, 0);
        put<uint16_t>(voice, 0xE0, 0);
        put<uint16_t>(voice, 0xDE, 0);
        put<uint16_t>(voice, 0xE2, 0);
        put<uint32_t>(voice, 0xE4, 0);
        put<uint32_t>(voice, 0xE8, 0);
        put<uint32_t>(voice, 0xEC, 0);
        return 0;
    }

    int32_t SeVolumeSweepReset(uint32_t voice)
    {
        put<int32_t>(voice, 0xF4, -1);
        put<uint32_t>(voice, 0x11C, 0x80);
        put<uint32_t>(voice, 0x120, 0x80);
        put<uint32_t>(voice, 0x124, 1);
        for (uint32_t offset = 0xF0; offset <= 0x118; offset += 4)
        {
            if (offset != 0xF4)
                put<uint32_t>(voice, offset, 0);
        }
        return 0;
    }

    // A sweep (`sweep` at +0xC8 of the voice): from its start to its end in its steps.
    int32_t SeSweepTick(uint32_t sweep)
    {
        if (u8(sweep, 0) != 1)
            return 0;
        const uint32_t step = u32(sweep, 0x10);
        if (step < u32(sweep, 0xC))
        {
            put<uint32_t>(sweep, 0x10, step + 1);
            put<int16_t>(sweep, 2, static_cast<int16_t>(s16(sweep, 4) + static_cast<int16_t>((s32(sweep, 8) * step) >> 8)));
        }
        else
        {
            put<uint8_t>(sweep, 0, 2);
            put<int16_t>(sweep, 2, static_cast<int16_t>(s16(sweep, 4) + s16(sweep, 6)));
            put<uint32_t>(sweep, 0x10, u32(sweep, 0x10) + 1);
        }
        return 0;
    }

    int32_t SePitchSweepTick(uint32_t voice)
    {
        if (u8(voice, 0xDC) != 1)
            return 0;
        const uint32_t step = u32(voice, 0xEC);
        if (step < u32(voice, 0xE8))
        {
            put<uint32_t>(voice, 0xEC, step + 1);
            put<int16_t>(voice, 0xDE, static_cast<int16_t>(s16(voice, 0xE0) + static_cast<int16_t>((s32(voice, 0xE4) * step) >> 16)));
        }
        else
        {
            put<int16_t>(voice, 0xDE, static_cast<int16_t>(s16(voice, 0xE0) + s16(voice, 0xE2)));
            put<uint8_t>(voice, 0xDC, 2);
            put<uint32_t>(voice, 0xEC, u32(voice, 0xEC) + 1);
        }
        return 0;
    }

    int32_t SeVolumeSweepTick(uint32_t voice)
    {
        Frame stack(frame::SeVolumeSweepTick);
        if (s32(voice, 0xF0) != 1)
            return 0;
        int32_t level;
        if (u32(voice, 0x108) <= u32(voice, 0x114))
        {
            put<uint32_t>(voice, 0x114, 0);
            if (u32(voice, 0x10C) != 0)
            {
                const uint32_t repeats = u32(voice, 0x10C) - 1;
                put<uint32_t>(voice, 0x10C, repeats);
                if (repeats == 0)
                {
                    if (u32(voice, 0x110) == 0)
                    {
                        put<int32_t>(voice, 0x10C, -1);
                        put<uint32_t>(voice, 0x114, u32(voice, 0x108));
                    }
                    else
                    {
                        put<uint32_t>(voice, 0x10C, 1);
                        put<uint32_t>(voice, 0x110, 0);
                        put<uint32_t>(voice, 0x108, u32(voice, 0x118));
                    }
                }
            }
            if (u32(voice, 0x108) <= u32(voice, 0x114))
            {
                level = s32(voice, 0x100);
                put<uint32_t>(voice, 0xF0, 2);
                put<int32_t>(voice, 0xF8, level << 12);
                put<uint32_t>(voice, 0x114, u32(voice, 0x114) + 1);
                call(at(0xA960), voice + 0x11C, u8(voice, 0x4E), static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(level))));
                return 0;
            }
        }
        int32_t value = s32(voice, 0xFC) + s32(voice, 0x104) * s32(voice, 0x114);
        if (value > 0x7F000)
            value -= 0xFF000;
        else if (value < -0x7FFFF)
            value += 0xFF000;
        put<int32_t>(voice, 0xF8, value);
        if (value < 0)
            value += 0xFFF;
        level = value >> 12;
        put<uint32_t>(voice, 0x114, u32(voice, 0x114) + 1);
        call(at(0xA960), voice + 0x11C, u8(voice, 0x4E), static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(level))));
        return 0;
    }

    // ---- voice parameters

    // The depth of a velocity-sensitive setting: the curve's output (0x10000 = full) times `amount`.
    int32_t VelocityModulation(uint32_t voice, int32_t amount, uint32_t a, uint32_t b)
    {
        Frame stack(frame::VelocityModulation);
        const uint32_t port = u32(u32(voice, 0x60), 0x1C);
        const int32_t curve = static_cast<int32_t>(VelocityModulationCurve(u8(voice, 0x48), a, b, u32(port, 0x10), s32(port, 0xC)));
        int32_t value = curve * static_cast<int8_t>(amount);
        if (value < 0)
            value += 0xFFFF;
        return value >> 16;
    }

    // The voice's bend from the channel's pitch bend (the split's up and down ranges).
    void SetVoiceBend(uint32_t voice, uint32_t bendArgument)
    {
        const uint32_t split = u32(voice, 0x68);
        if (split == 0)
            return;
        const int32_t bend = static_cast<int16_t>(bendArgument);
        const uint32_t range = bend < 0 ? u16(split, 6) : u16(split, 8);
        int32_t value = static_cast<int32_t>(range) * bend;
        if (value < 0)
            value += 0x1FFF;
        put<int32_t>(voice, 0x34, value >> 13);
    }

    void UpdateVoiceVolume(uint32_t voice)
    {
        put<uint16_t>(voice, 0x18, static_cast<uint16_t>((u8(u32(voice, 0x60), 0x2B) * u8(voice, 0x54) * u16(voice, 0x16)) >> 14));
    }

    // Breath and modulation scale the volume LFO depths (+0x4F/+0x50) and the pitch LFO depths (+0x20/+0x22) from the program's.
    void SetVoiceBreath(uint32_t voice, uint32_t breath)
    {
        Frame stack(frame::SetVoiceBreath);
        const uint32_t program = u32(voice, 0x64);
        for (uint32_t i = 0; i < 2; ++i)
        {
            int32_t value = static_cast<int32_t>(breath & 0xFFu) * s8(program, 0x22 + i);
            if (value < 0)
                value += 0x7F;
            value = (value >> 7) + s8(voice, 0x51 + i);
            value = value >= 0x80 ? 0x7F : (value < -0x80 ? -0x80 : value);
            put<int8_t>(voice, 0x4F + i, static_cast<int8_t>(value));
        }
    }

    void SetVoiceModulation(uint32_t voice, uint32_t modulation)
    {
        Frame stack(frame::SetVoiceModulation);
        const uint32_t program = u32(voice, 0x64);
        for (uint32_t i = 0; i < 2; ++i)
        {
            int32_t value = static_cast<int32_t>(modulation & 0xFFu) * s16(program, 0x1C + i * 2u);
            if (value < 0)
                value += 0x7F;
            value = (value >> 7) + s16(voice, 0x24 + i * 2u);
            value = value >= 0x8000 ? 0x7FFF : (value < -0x8000 ? -0x8000 : value);
            put<int16_t>(voice, 0x20 + i * 2u, static_cast<int16_t>(value));
        }
    }

    // The voice's pan base from the program, split and sample pans and their key follow; a surround mode (+0x4E) wraps around.
    void SetVoicePanBase(uint32_t voice, int32_t follow)
    {
        Frame stack(frame::SetVoicePanBase);
        int32_t programPan = s8(u32(voice, 0x64), 7);
        int32_t splitPan = s8(u32(voice, 0x68), 0x11);
        int32_t samplePan = s8(u32(voice, 0x6C), 0xD);
        int32_t pan;
        if (u8(voice, 0x4E) == 0)
        {
            programPan = programPan < 0 ? -programPan : programPan;
            splitPan = splitPan < 0 ? -splitPan : splitPan;
            samplePan = samplePan < 0 ? -samplePan : samplePan;
            pan = programPan - 0x80 + splitPan + samplePan + follow;
            pan = pan < 0 ? 0 : (pan > 0x7F ? 0x7F : pan);
            put<uint8_t>(voice, 0x53, 1);
        }
        else
        {
            for (pan = programPan - 0x80 + splitPan + samplePan + follow; pan > 0x7F; pan -= 0xFF)
            {
            }
            while (pan < -0x80)
                pan += 0xFF;
        }
        put<int16_t>(voice, 0x1E, static_cast<int16_t>(pan));
    }

    // The pan gains (+0x4C left, +0x4D right) from the base and the channel's pan; nothing while panning is locked.
    void SetVoicePan(uint32_t voice, uint32_t panArgument)
    {
        Frame stack(frame::SetVoicePan);
        put<uint8_t>(voice, 0x4D, 0x80);
        put<uint8_t>(voice, 0x4C, 0x80);
        put<uint8_t>(voice, 0x5A, 0);
        if (u8(at(kPanLock), 0) != 0)
            return;
        int32_t pan = static_cast<int8_t>(panArgument);
        pan = pan >= 0x40 ? 0x3F : (pan < -0x3F ? -0x3F : pan);
        int32_t position;
        if (u8(voice, 0x4E) == 0)
            position = pan + s16(voice, 0x1E);
        else
        {
            position = s16(voice, 0x1E);
            bool front = position >= 0;
            if (!front)
                position = -position;
            position += pan;
            if (position < 0)
            {
                front = !front;
                position = -position;
            }
            else if (position > 0x7F)
            {
                front = !front;
                position = 0x100 - position;
            }
            put<uint8_t>(voice, 0x53, front ? 1 : 0);
        }
        const int32_t offset = position - 0x40;
        if (offset >= 1)
        {
            if (offset < 0x3F)
                put<int8_t>(voice, 0x4C, static_cast<int8_t>(((0x3F - offset) * 0x80) / 0x3F));
            else
                put<uint8_t>(voice, 0x4C, 0);
        }
        else if (offset < 0)
        {
            if (offset < -0x3E)
                put<uint8_t>(voice, 0x4D, 0);
            else
                put<int8_t>(voice, 0x4D, static_cast<int8_t>(((position - 1) * 0x80) / 0x3F));
        }
        put<int8_t>(voice, 0x5A, static_cast<int8_t>(offset));
    }

    // The volume's velocity and key follow (0x10000 = none): ramps over the bottom and top of the sample's velocity range and the
    // split's key range (the range bytes +2 and +4 with the high bit set mark a ramp, +3 is the range's start).
    static bool rampOf(uint32_t value, uint32_t range, int32_t &numerator, uint32_t &span)
    {
        const uint32_t start = u8(range, 3);
        if (value < start)
        {
            if ((u8(range, 2) & 0x80u) == 0 || (u8(range, 2) & 0x7Fu) == start)
                return false;
            const int32_t origin = static_cast<int32_t>(u8(range, 2) & 0x7Fu) - 1;
            numerator = static_cast<int32_t>(value) - origin;
            span = static_cast<uint32_t>(static_cast<int32_t>(start) - origin);
            return true;
        }
        if ((u8(range, 4) & 0x80u) == 0 || (u8(range, 4) & 0x7Fu) == start)
            return false;
        const int32_t origin = static_cast<int32_t>(u8(range, 4) & 0x7Fu) + 1;
        numerator = origin - static_cast<int32_t>(value);
        span = static_cast<uint32_t>(origin - static_cast<int32_t>(start));
        return true;
    }

    uint32_t KeyFollow(uint32_t voice)
    {
        uint32_t scale = 0x10000;
        int32_t numerator;
        uint32_t span;
        if (rampOf(u8(voice, 0x48), u32(voice, 0x6C), numerator, span))
        {
            if (span == 0)
                divisionByZero("MODHSYN: velocity follow over an empty range");
            scale = (static_cast<uint32_t>(numerator) << 16) / span;
        }
        if (!rampOf(u8(voice, 0x43), u32(voice, 0x68), numerator, span))
            return scale;
        if (span == 0)
            divisionByZero("MODHSYN: key follow over an empty range");
        return (scale * static_cast<uint32_t>(numerator)) / span;
    }

    // The pitch register: the note against the split's or sample's centre (and the program's tuning), the bend, the portamento and
    // the pitch LFO; written only when it changed. A fixed pitch (+0x2C) overrides it.
    void UpdatePitch(uint32_t voice)
    {
        Frame stack(frame::UpdatePitch);
        const int32_t depth = s16(voice, 0x88) < 0 ? s16(voice, 0x22) : s16(voice, 0x20);
        int32_t offset = depth * s16(voice, 0x88);
        if (offset < 0)
            offset += 0x3FFF;
        offset = (offset >> 14) + s32(voice, 0x34) + s32(voice, 0x38);
        if (u8(voice, 0x57) == 1 && u8(voice, 0xC8) != 0)
            offset += s16(voice, 0xCA);
        if (offset == s32(voice, 0x30))
            return;
        uint32_t pitch;
        if (s16(voice, 0x2C) == 0 || (u16(voice, 0x10) & 0x400u) != 0)
        {
            put<int32_t>(voice, 0x30, offset);
            uint32_t centre, fine, note, tune;
            if (u8(voice, 0x59) == 0 || u8(voice, 0x59) != 1)
            {
                const uint32_t sample = u32(voice, 0x6C);
                centre = u8(sample, 0xB);
                fine = static_cast<uint32_t>(s8(sample, 0xC));
                note = u8(voice, 0x43) + static_cast<uint32_t>(s8(u32(voice, 0x64), 8)) + static_cast<uint32_t>(s8(u32(voice, 0x68), 0x12));
                tune = static_cast<uint32_t>(s8(u32(voice, 0x64), 9)) + fine + static_cast<uint32_t>(s8(u32(voice, 0x68), 0x13));
            }
            else
            {
                centre = u8(voice, 0x43);
                tune = static_cast<uint32_t>(s8(u32(voice, 0x64), 6));
                note = centre + static_cast<uint32_t>(s8(u32(voice, 0x64), 5));
                fine = tune;
            }
            if (s16(voice, 0x2C) != 0)
            {
                const uint32_t calculated = call(at(offset::SdPitchCalc), centre, fine & 0xFFFFu, static_cast<uint32_t>(s16(voice, 0x2C)));
                note = (calculated & 0xFFFFu) >> 8;
                tune = calculated & 0xFFu;
            }
            int32_t total = offset + static_cast<int32_t>(tune);
            if (total < 0)
            {
                const int32_t octaves = (total + 0x7F) >> 7;
                note += static_cast<uint32_t>(octaves);
                total -= octaves * 0x80;
                if (total != 0)
                {
                    total += 0x80;
                    note -= 1;
                }
            }
            pitch = SdNote2Pitch(centre, 0, note & 0xFFFFu, static_cast<int16_t>(total));
            pitch = ((pitch & 0xFFFFu) * u32(voice, 0x3C)) >> 16;
        }
        else
        {
            pitch = u16(voice, 0x2C);
            put<uint32_t>(voice, 0x30, pitch);
        }
        if (pitch > 0x3FFF)
            pitch = 0x3FFF;
        SdSetParam(corePair(voice) | 0x200u, pitch);
    }

    // The volume registers (left +0, right +0x100 of the voice's parameters): the volume after expression and the volume LFO, times
    // the pan gains; written only when changed, phase inverted (negative) for a voice behind the listener.
    void UpdateVolume(uint32_t voice)
    {
        Frame stack(frame::UpdateVolume);
        uint32_t volume = u16(voice, 0x18);
        if (u8(voice, 0x57) == 1 && u8(voice, 0xDC) != 0)
            volume += static_cast<uint32_t>(s16(voice, 0xDE));
        int32_t level = static_cast<int32_t>(volume * u16(u32(voice, 0x5C), 0));
        if (level < 0)
            level += 0xFF;
        const int32_t lfo = s16(voice, 0xB0);
        int32_t lfoDepth = lfo < 0 ? lfo * s8(voice, 0x50) : lfo * s8(voice, 0x4F);
        if (lfoDepth < 0)
            lfoDepth += 0x7F;
        level = (level >> 8) * ((lfoDepth >> 7) + 0x4000);
        if (level < 0)
            level += 0x3FFF;
        level >>= 14;
        if (level < 0)
            level = 0;
        const bool sweep = u8(voice, 0x57) == 1 && u32(voice, 0xF0) != 0;
        uint32_t left = (sweep ? u32(voice, 0x11C) : u8(voice, 0x4C)) * static_cast<uint32_t>(level) >> 7;
        if (left > 0x3FFF)
            left = 0x3FFF;
        uint32_t right = (sweep ? u32(voice, 0x120) : u8(voice, 0x4D)) * static_cast<uint32_t>(level) >> 7;
        if (right > 0x3FFF)
            right = 0x3FFF;
        if (left == u16(voice, 0x1A) && right == u16(voice, 0x1C))
            return;
        put<uint16_t>(voice, 0x1A, static_cast<uint16_t>(left));
        put<uint16_t>(voice, 0x1C, static_cast<uint16_t>(right));
        const uint32_t pair = corePair(voice);
        const uint32_t phase = sweep ? u8(voice, 0x124) : u8(voice, 0x53);
        if (phase == 0)
        {
            SdSetParam(pair, (0u - left) & 0x7FFFu);
            right = (0u - right) & 0x7FFFu;
        }
        else
        {
            SdSetParam(pair, left & 0xFFFFu);
            right &= 0xFFFFu;
        }
        SdSetParam(pair | 0x100u, right);
    }

    // The ADSR registers from the sample's, adjusted by the key for its key follow settings (the adjustment is the original's code).
    uint32_t EnvelopeAdsr1(uint32_t key, uint32_t sample)
    {
        Frame stack(frame::EnvelopeAdsr1);
        uint32_t value = u16(sample, 0x12);
        auto adjust = [&value, key, sample](uint32_t amountAt, uint32_t centreAt, uint32_t mask, uint32_t shift)
        {
            if (s8(sample, amountAt) != 0)
                value = AdjustEnvelopeField(value, s8(sample, amountAt), static_cast<int32_t>(key - u8(sample, centreAt)), mask, shift);
        };
        adjust(0x16, 0x17, 0x7F, 8);
        adjust(0x18, 0x19, 0xF, 4);
        adjust(0x1E, 0x1F, 0xF, 0);
        return value & 0xFFFFu;
    }

    uint32_t EnvelopeAdsr2(uint32_t key, uint32_t sample)
    {
        Frame stack(frame::EnvelopeAdsr2);
        uint32_t value = u16(sample, 0x14);
        if (s8(sample, 0x1A) != 0)
            value = AdjustEnvelopeField(value, s8(sample, 0x1A), static_cast<int32_t>(key - u8(sample, 0x1B)), 0x7F, 6);
        if (s8(sample, 0x1C) != 0)
            value = AdjustEnvelopeField(value, s8(sample, 0x1C), static_cast<int32_t>(key - u8(sample, 0x1D)), 0x1F, 0);
        return value & 0xFFFFu;
    }

    // ---- voices

    // A voice's settings at its note: both LFOs, the pitch LFO's and volume LFO's depths (with key and velocity follow), breath and
    // modulation, the volume (program, split and sample levels, velocity curve, key follow), pan, expression; then its bend.
    void SetupVoice(uint32_t voice)
    {
        Frame stack(frame::SetupVoice);
        const uint32_t channel = u32(voice, 0x60);
        const uint32_t program = u32(voice, 0x64);
        const uint32_t sample = u32(voice, 0x6C);
        const uint32_t split = u32(voice, 0x68);
        const uint32_t port = u32(channel, 0x1C);
        const uint32_t ticks = u32(at(kTicksPerTick), 0);
        const uint32_t key = u8(voice, 0x43);
        SetupEnvelope(voice + 0x78, program, u32(port, 8), s32(port, 4), u8(sample, 0x28) & 7u, u16(sample, 0x20), u16(sample, 0x22), ticks, 0);
        int32_t follow = static_cast<int32_t>((key - u8(split, 0xB)) * static_cast<uint32_t>(s8(split, 0xA))) / 12;
        int32_t velocity = VelocityModulation(voice, s8(sample, 5), u8(sample, 6), u8(sample, 7));
        put<int16_t>(voice, 0x24, static_cast<int16_t>(ClampShort(s16(program, 0x18), follow, velocity)));
        put<int16_t>(voice, 0x26, static_cast<int16_t>(ClampShort(s16(program, 0x1A), follow, velocity)));
        SetupEnvelope(voice + 0xA0, program, u32(port, 8), s32(port, 4), u8(sample, 0x28) & 0x70u, u16(sample, 0x24), u16(sample, 0x26), ticks, 1);
        follow = static_cast<int32_t>((key - u8(split, 0xD)) * static_cast<uint32_t>(s8(split, 0xC))) / 12;
        velocity = VelocityModulation(voice, s8(sample, 8), u8(sample, 9), u8(sample, 10));
        put<int8_t>(voice, 0x51, static_cast<int8_t>(ClampChar(s8(program, 0x20), follow, velocity)));
        put<int8_t>(voice, 0x52, static_cast<int8_t>(ClampChar(s8(program, 0x21), follow, velocity)));
        SetVoiceBreath(voice, u8(channel, 0x2D));
        SetVoiceModulation(voice, u8(channel, 0x2E));
        const uint32_t curve = VelocityCurve(u8(voice, 0x48), u8(voice, 0x4A), u32(port, 0x10), s32(port, 0xC));
        int32_t level = static_cast<int32_t>(u8(program, 6) * u8(split, 0x10) * u8(sample, 0x10) * (curve & 0xFFu));
        if (level < 0)
            level += 0x3FFF;
        const uint32_t scale = KeyFollow(voice);
        put<uint16_t>(voice, 0x16, static_cast<uint16_t>((static_cast<uint32_t>(level >> 14) * scale) >> 16));
        put<uint8_t>(voice, 0x4E, static_cast<uint8_t>(u8(program, 0xC) & 1u));
        SetVoicePanBase(voice, static_cast<int32_t>((key - u8(split, 0xF)) * static_cast<uint32_t>(s8(split, 0xE)) +
                                                    (key - u8(program, 0xB)) * static_cast<uint32_t>(s8(program, 0xA))) / 12);
        int32_t pan;
        if ((s8(voice, 0x56) & 0x80) == 0)
        {
            pan = static_cast<int8_t>(u8(voice, 0x56) - 0x40u);
            if (pan < -0x3F)
                pan = -0x3F;
        }
        else
            pan = s8(channel, 0x31);
        SetVoicePan(voice, static_cast<uint32_t>(pan));
        int32_t expression = s8(voice, 0x55);
        if (expression == -1)
            expression = s8(channel, 0x2C);
        put<int8_t>(voice, 0x54, static_cast<int8_t>(expression));
        UpdateVoiceVolume(voice);
        put<uint16_t>(voice, 0x1C, 0xFFFF);
        put<uint16_t>(voice, 0x1A, 0xFFFF);
        const uint32_t vag = u32(voice, 0x70);
        if (vag != 0)
        {
            put<uint32_t>(voice, 0x30, 0x7FFFFFFF);
            put<uint32_t>(voice, 0x3C, static_cast<uint32_t>((static_cast<uint64_t>(u16(vag, 4)) * 0x10000u) / 48000u));
            const int32_t bend = (s16(voice, 0x28) & 0x8000) == 0 ? static_cast<int32_t>((u16(voice, 0x28) - 0x2000u) * 0x10000u)
                                                                    : static_cast<int32_t>(u16(channel, 0x26) << 16);
            SetVoiceBend(voice, static_cast<uint32_t>(bend >> 16));
        }
    }

    // Keys a voice on: volume, then (with a sample) pitch, start address and envelope, or (without, a noise voice) the noise clock;
    // the output switches from the sample's routing, the key on bit for the next tick, and the time noted for the key on spacing.
    void KeyOnVoice(uint32_t voice)
    {
        Frame stack(frame::KeyOnVoice);
        const uint32_t sample = u32(voice, 0x6C);
        const uint32_t c = core(voice);
        const uint32_t pair = corePair(voice);
        const uint32_t mask = bit(voice);
        UpdateVolume(voice);
        const uint32_t keyOn = at(kKeyOn) + c * 4u;
        const uint32_t vag = u32(voice, 0x70);
        if (vag == 0)
        {
            uint32_t clock = u8(voice, 0x43);
            if (clock > 0x3F)
                clock = 0x3F;
            SdSetCoreAttr(c | 8u, clock);
            put<uint32_t>(keyOn, 0, u32(keyOn, 0) | mask);
        }
        else
        {
            put<uint32_t>(keyOn, 0, u32(keyOn, 0) & ~mask);
            UpdatePitch(voice);
            SdSetAddr(pair | 0x2040u, u32(voice, 0x74) + u32(vag, 0));
            SdSetParam(pair | 0x300u, EnvelopeAdsr1(u8(voice, 0x43), sample));
            SdSetParam(pair | 0x400u, EnvelopeAdsr2(u8(voice, 0x43), sample));
            if ((u8(vag, 6) & 1u) == 0)
                put<uint16_t>(voice, 0x10, static_cast<uint16_t>(u16(voice, 0x10) | 1u));
        }
        SdSetSwitch(c | 0x1400u, u32(keyOn, 0));
        const uint32_t routing = u8(sample, 0x29);
        const uint32_t outputs[4] = {at(kOutputDryLeft) + c * 8u, at(kOutputDryLeft) + c * 8u + 4u, at(kOutputWetLeft) + c * 8u, at(kOutputWetLeft) + c * 8u + 4u};
        for (uint32_t i = 0; i < 4; ++i)
            put<uint32_t>(outputs[i], 0, (routing & (1u << i)) != 0 ? (u32(outputs[i], 0) | mask) : (u32(outputs[i], 0) & ~mask));
        SdSetSwitch(c | 0x1800u, u32(outputs[0], 0));
        SdSetSwitch(c | 0x1A00u, u32(outputs[1], 0));
        SdSetSwitch(c | 0x1900u, u32(outputs[2], 0));
        SdSetSwitch(c | 0x1B00u, u32(outputs[3], 0));
        put<uint32_t>(at(kKeyOnSent), c * 4u, u32(at(kKeyOnSent), c * 4u) | mask);
        put<uint8_t>(at(kLastKeyOnCore), 0, static_cast<uint8_t>(c));
        put<uint8_t>(at(kLastKeyOnVoice), 0, static_cast<uint8_t>(u8(voice, 0x41)));
        const uint32_t clock = stack.address(0x10);
        imp(stub::GetSystemTime, 1, clock);
        imp(stub::SysClock2USec, 3, clock, at(kKeyOnSeconds), at(kKeyOnMicroseconds));
        put<uint8_t>(voice, 0x4B, 3);
        put<uint16_t>(voice, 0x10, static_cast<uint16_t>(u16(voice, 0x10) & 0xFFF7u));
        markVoiceStatus(voice, 0x8F, 0x20);
    }

    // Whether 20 microseconds have passed since the last key on (the SPU2 needs that much between two).
    int32_t KeyOnSpacingElapsed()
    {
        Frame stack(frame::KeyOnSpacingElapsed);
        const uint32_t clock = stack.address(0x10);
        const uint32_t seconds = stack.address(0x18);
        const uint32_t microseconds = stack.address(0x1C);
        imp(stub::GetSystemTime, 1, clock);
        imp(stub::SysClock2USec, 3, clock, seconds, microseconds);
        int32_t elapsed;
        if (s32(seconds, 0) == s32(at(kKeyOnSeconds), 0))
            elapsed = s32(microseconds, 0) - s32(at(kKeyOnMicroseconds), 0);
        else
        {
            if (s32(seconds, 0) - 1 == s32(at(kKeyOnSeconds), 0))
                return 1;
            elapsed = s32(microseconds, 0) + 1000000 - s32(at(kKeyOnMicroseconds), 0);
        }
        return elapsed > 0x14 ? 1 : 0;
    }

    // Keys off what is to be keyed off, then keys on every starting voice whose previous sound has faded (envelope level 999 or
    // less): they move to the playing list. The count of voices still waiting.
    int32_t StartVoices()
    {
        Frame stack(frame::StartVoices);
        for (uint32_t c = 0; c < 2; ++c)
        {
            const uint32_t keyOff = at(kKeyOff) + c * 4u;
            if (u32(keyOff, 0) != 0)
            {
                SdSetSwitch(c | 0x1600u, u32(keyOff, 0));
                put<uint32_t>(keyOff, 0, 0);
            }
        }
        int32_t waiting = 0;
        for (uint32_t c = 0; c < 2; ++c)
        {
            const uint32_t head = playingList(c);
            for (uint32_t voice = u32(head, 4); voice != head; voice = u32(voice, 4))
            {
                if ((u8(voice, 0x57) == 1 && s8(voice, 0x43) == -1) || SdGetParam(c | u8(voice, 0x41) << 1 | 0x500u) > 999)
                {
                    ++waiting;
                    continue;
                }
                const uint32_t next = u32(voice, 0);
                if (u8(voice, 0x59) == 0)
                    KeyOnVoice(voice);
                else if (u8(voice, 0x59) == 1)
                    call(at(offset::KeyOnStreamVoice), voice);
                ListRemove(voice);
                ListPushFront(voice, startingList(c));
                voice = next;
            }
            const uint32_t keyOnSent = at(kKeyOnSent) + c * 4u;
            if (u32(keyOnSent, 0) != 0)
            {
                SdSetSwitch(c | 0x1500u, u32(keyOnSent, 0));
                put<uint32_t>(keyOnSent, 0, 0);
            }
        }
        return waiting;
    }

    // The voice returns to its core's free list (its port, kind and status counts down).
    static void returnVoice(uint32_t voice)
    {
        put<uint16_t>(voice, 0x10, 0);
        const uint32_t users = u32(voice, 0x5C) + 2;
        if (load<uint8_t>(users) != 0)
            store<uint8_t>(users, static_cast<uint8_t>(load<uint8_t>(users) - 1));
        if (u8(voice, 0x57) == 0)
        {
            if (u8(at(kMidiVoices), 0) != 0)
                put<uint8_t>(at(kMidiVoices), 0, static_cast<uint8_t>(u8(at(kMidiVoices), 0) - 1));
        }
        else if (u8(voice, 0x57) == 1 && u8(at(kSeVoices), 0) != 0)
            put<uint8_t>(at(kSeVoices), 0, static_cast<uint8_t>(u8(at(kSeVoices), 0) - 1));
        ListRemove(voice);
        put<uint8_t>(at(kFreeCount), core(voice), static_cast<uint8_t>(u8(at(kFreeCount), core(voice)) + 1));
        ListPushFront(voice, freeList(core(voice)));
        markVoiceStatus(voice, 0x8F, 0);
        put<uint32_t>(voice, 0x44, 0xFF);
        put<uint8_t>(voice, 0x57, 0xFF);
        put<uint8_t>(voice, 0x58, 0xFF);
    }

    void ReleaseVoice(uint32_t voice)
    {
        Frame stack(frame::ReleaseVoice);
        returnVoice(voice);
    }

    void FreeVoice(uint32_t voice)
    {
        Frame stack(frame::FreeVoice);
        ChannelListRemove(voice);
        returnVoice(voice);
        put<uint8_t>(voice, 200, 0);
        put<uint8_t>(voice, 0xDC, 0);
        put<uint32_t>(voice, 0xF0, 0);
    }

    // A voice's key goes up: its LFOs release, it is keyed off on the next tick and moves to the channel's released list.
    static void releaseKey(uint32_t voice, uint32_t releasedHead)
    {
        EnvelopeRelease(voice + 0x78);
        EnvelopeRelease(voice + 0xA0);
        put<uint32_t>(at(kKeyOff), core(voice) * 4u, u32(at(kKeyOff), core(voice) * 4u) | bit(voice));
        ChannelListAdd(voice, releasedHead);
    }

    // Every tick: each starting voice that has ended (ENDX, envelope 0) is freed; the others' portamento, LFOs, sweeps, pitch and
    // volume are updated. The count of voices updated.
    int32_t VoiceTick()
    {
        Frame stack(frame::VoiceTick);
        int32_t updated = 0;
        for (uint32_t c = 0; c < 2; ++c)
        {
            const uint32_t ended = SdGetSwitch(c | 0x1700u);
            const uint32_t head = startingList(c);
            uint32_t voice = u32(head, 4);
            while (voice != head)
            {
                uint32_t current = voice;
                const uint32_t flags = u16(voice, 0x10);
                bool update = true;
                if (u32(at(kReclaimAllowed), 0) != 0)
                {
                    int32_t level = static_cast<int16_t>(SdGetParam(c | u8(voice, 0x41) << 1 | 0x500u));
                    bool free = false;
                    if ((flags & 0x300u) != 0)
                    {
                        if (u8(voice, 0x4B) == 0)
                            free = (ended & bit(voice)) != 0 && level == 0;
                        else
                        {
                            if ((ended & bit(voice)) == 0)
                                put<uint8_t>(voice, 0x4B, 0);
                            else
                                put<uint8_t>(voice, 0x4B, static_cast<uint8_t>(u8(voice, 0x4B) - 1));
                            level = 0x7FFF;
                        }
                    }
                    else
                        free = level == 0;
                    if (free)
                    {
                        current = u32(voice, 0);
                        FreeVoice(voice);
                        markVoiceStatus(voice, 0x8F, 0);
                        update = false;
                    }
                    else
                    {
                        const uint32_t stats = u32(at(kVoiceStats), 0);
                        if (stats != 0)
                            store<int16_t>(stats + u8(voice, 0x41) * 2u + core(voice) * 0x30u + 0x38u, static_cast<int16_t>(level));
                    }
                }
                if (update)
                {
                    if (u32(voice, 0x70) != 0)
                    {
                        if ((flags & 6u) != 0)
                        {
                            if ((flags & 2u) == 0)
                            {
                                const int32_t left = s32(voice, 0x38) - static_cast<int32_t>(u16(voice, 0x2A));
                                put<int32_t>(voice, 0x38, left);
                                if (left < 1)
                                {
                                    put<uint32_t>(voice, 0x38, 0);
                                    put<uint16_t>(voice, 0x10, static_cast<uint16_t>(u16(voice, 0x10) & 0xFFFBu));
                                }
                            }
                            else
                            {
                                const int32_t left = s32(voice, 0x38) + static_cast<int32_t>(u16(voice, 0x2A));
                                put<int32_t>(voice, 0x38, left);
                                if (left >= 0)
                                {
                                    put<uint32_t>(voice, 0x38, 0);
                                    put<uint16_t>(voice, 0x10, static_cast<uint16_t>(u16(voice, 0x10) & 0xFFFDu));
                                }
                            }
                        }
                        EnvelopeTick(voice + 0x78);
                        if (u8(voice, 0x57) == 1)
                            SeSweepTick(voice + 0xC8);
                        UpdatePitch(voice);
                    }
                    EnvelopeTick(voice + 0xA0);
                    if (u8(voice, 0x57) == 1)
                    {
                        SeVolumeSweepTick(voice);
                        SePitchSweepTick(voice);
                    }
                    UpdateVolume(voice);
                    ++updated;
                }
                voice = u32(current, 4);
            }
        }
        put<uint32_t>(at(kReclaimAllowed), 0, 1);
        return updated;
    }

    // Note off on a channel: every playing voice of the note (and id, 0xFF any) releases, or holds while the sustain pedal is down.
    void NoteOff(uint32_t channel, uint32_t note, uint32_t id)
    {
        Frame stack(frame::NoteOff);
        if (u8(channel, 0x33) < 0x81)
            put<uint8_t>(channel, 0x33, static_cast<uint8_t>(note));
        const uint32_t head = channel - 8u;
        uint32_t voice = u32(channel, 4);
        while (voice != head)
        {
            uint32_t current = voice;
            if (u8(voice, 0x43) == (note & 0xFFu) && (u32(voice, 0x44) == id || id == 0xFF))
            {
                current = u32(voice, 8);
                ChannelListRemove(voice);
                const uint32_t flags = u16(voice, 0x10);
                put<uint16_t>(voice, 0x10, static_cast<uint16_t>(flags & 0xFCFFu));
                if (u8(channel, 0x32) == 0)
                {
                    if ((flags & 8u) == 0)
                    {
                        releaseKey(voice, channel + 0x10);
                        markVoiceStatus(voice, 0x8F, 0x30);
                    }
                    else
                        ReleaseVoice(voice);
                }
                else
                {
                    put<uint16_t>(voice, 0x10, static_cast<uint16_t>((flags & 0xFCFFu) | 0x100u));
                    ChannelListAdd(voice, channel + 8u);
                }
            }
            voice = u32(current, 0xC);
        }
    }

    // The sustain pedal (controller 64): up releases every sustained voice.
    void SetSustain(uint32_t channel, uint32_t on)
    {
        Frame stack(frame::SetSustain);
        if (static_cast<uint8_t>(on) != 0)
        {
            put<uint8_t>(channel, 0x32, static_cast<uint8_t>(on));
            return;
        }
        if (u8(channel, 0x32) == 0)
            return;
        put<uint8_t>(channel, 0x32, 0);
        for (uint32_t voice = u32(channel, 8); voice != channel; voice = u32(channel, 8))
        {
            ChannelListRemove(voice);
            if ((u16(voice, 0x10) & 8u) == 0)
            {
                releaseKey(voice, channel + 0x10);
                put<uint16_t>(voice, 0x10, static_cast<uint16_t>(u16(voice, 0x10) & 0xFCFFu));
                markVoiceStatus(voice, 0x8F, 0x30);
            }
            else
                ReleaseVoice(voice);
        }
    }

    // All notes off (controller 123): playing and sustained voices go to the released list (keyed off), not yet keyed ones are freed.
    void AllNotesOff(uint32_t channel)
    {
        Frame stack(frame::AllNotesOff);
        for (const uint32_t head : {channel - 8u, channel})
        {
            for (uint32_t voice = u32(head, 0xC); voice != head; voice = u32(head, 0xC))
            {
                ChannelListRemove(voice);
                if ((u16(voice, 0x10) & 8u) == 0)
                {
                    put<uint16_t>(voice, 0x10, static_cast<uint16_t>(u16(voice, 0x10) & 0xFCFFu));
                    put<uint32_t>(at(kKeyOff), core(voice) * 4u, u32(at(kKeyOff), core(voice) * 4u) | bit(voice));
                    ChannelListAdd(voice, channel + 0x10);
                    markVoiceStatus(voice, 0x8F, 0x30);
                }
                else
                    ReleaseVoice(voice);
            }
        }
    }

    // A free voice of the core the sample asks for (0x10 core 0, 0x20 core 1, otherwise the core with more free voices); 0 if none.
    uint32_t TakeFreeVoice(uint32_t kind)
    {
        uint32_t c;
        if ((kind & 0x30u) == 0x10u)
            c = 0;
        else if ((kind & 0x30u) == 0x20u)
            c = 1;
        else
            c = u8(at(kFreeCount), 0) < u8(at(kFreeCount), 1) ? 1u : 0u;
        if (u8(at(kFreeCount), c) == 0)
            return 0;
        put<uint8_t>(at(kFreeCount), c, static_cast<uint8_t>(u8(at(kFreeCount), c) - 1));
        const uint32_t voice = u32(freeList(c), 4);
        ListRemove(voice);
        return voice;
    }

    // Every voice of the channel in exclusive group `group` stops at once (a hi-hat cuts the last one).
    void ExclusiveGroupOff(uint32_t channel, uint32_t group)
    {
        Frame stack(frame::ExclusiveGroupOff);
        const uint32_t heads[3] = {channel - 8u, channel, channel + 8u};
        for (uint32_t i = 0; i < 3; ++i)
        {
            const uint32_t head = heads[i];
            uint32_t voice = u32(head, 0xC);
            while (voice != head)
            {
                uint32_t current = voice;
                if (s8(voice, 0x49) == static_cast<int8_t>(group))
                {
                    current = u32(voice, 8);
                    if ((u16(voice, 0x10) & 8u) == 0)
                    {
                        if (i < 2)
                            put<uint32_t>(at(kKeyOff), core(voice) * 4u, u32(at(kKeyOff), core(voice) * 4u) | bit(voice));
                        SdSetParam(corePair(voice) | 0x400u, 0xC021);
                        FreeVoice(voice);
                    }
                    else
                    {
                        ChannelListRemove(voice);
                        ReleaseVoice(voice);
                    }
                }
                voice = u32(current, 0xC);
            }
        }
    }

    // The splits of a program that a note and velocity fall in, and for each the samples of its sample set: `each` gets the split,
    // the sample set entry, the sample and its VAG entry (0 when out of range).
    template <typename Each>
    static bool forEachSample(uint32_t program, uint32_t bank, uint32_t note, uint32_t velocity, Each each)
    {
        uint32_t split = program + u32(program, 0);
        const uint32_t sets = u32(bank, 8), samples = u32(bank, 0xC), vags = u32(bank, 0x10);
        for (int32_t left = static_cast<int32_t>(u8(program, 4)); left > 0; --left, split += 20)
        {
            if ((u8(split, 2) & 0x7Fu) > note || note > (u8(split, 4) & 0x7Fu) || u16(split, 0) > u32(sets, 0xC))
                continue;
            const uint32_t set = sets + u32(sets, u16(split, 0) * 4u + 0x10u);
            if (u8(set, 1) > velocity || velocity > u8(set, 2) || u8(set, 3) == 0)
                continue;
            for (uint32_t i = 0; i < u8(set, 3); ++i)
            {
                const uint32_t index = u16(set, 4 + i * 2u);
                if (index > u32(samples, 0xC))
                    continue;
                const uint32_t sample = samples + u32(samples, index * 4u + 0x10u);
                if ((u8(sample, 2) & 0x7Fu) > velocity || velocity > (u8(sample, 4) & 0x7Fu))
                    continue;
                uint32_t vag = 0;
                if (u32(vags, 0xC) >= u16(sample, 0))
                {
                    vag = vags + u32(vags, u16(sample, 0) * 4u + 0x10u);
                    if (s32(vag, 0) == -1)
                        continue;
                }
                if (!each(split, set, sample, vag))
                    return false;
            }
        }
        return true;
    }

    // A note on a MIDI channel: a voice for each sample its splits give (a free one, reclaimed or stolen), set up and queued to key on.
    void NoteOn(uint32_t port, uint32_t channel, uint32_t portIndex, uint32_t note, uint32_t velocity, uint32_t id)
    {
        Frame stack(frame::NoteOn);
        const uint32_t program = u32(channel, 0x18);
        const uint32_t bank = u32(channel, 0x20);
        if (program == 0)
            return;
        bool started = false;
        const uint8_t status = static_cast<uint8_t>(portIndex | 0x90u);
        forEachSample(program, bank, note, velocity, [&](uint32_t split, uint32_t set, uint32_t sample, uint32_t vag)
        {
            if (u8(sample, 0xE) != 0)
                ExclusiveGroupOff(channel, u8(sample, 0xE));
            const uint32_t priority = (u8(sample, 0xF) + u8(port, 0)) & 0xFFFFu;
            if (u8(port, 1) <= u8(port, 0x16) && StealVoiceInRange(port + 0x14, static_cast<uint32_t>(static_cast<int16_t>(priority))) == 0)
                return false;
            uint32_t voice = TakeFreeVoice(u8(sample, 0x29));
            if (voice == 0)
            {
                if (u32(at(kReclaimAllowed), 0) != 0)
                {
                    put<uint32_t>(at(kReclaimAllowed), 0, 0);
                    if (ReclaimVoices() != 0)
                        voice = TakeFreeVoice(u8(sample, 0x29));
                }
                if (voice == 0)
                    voice = StealReleasingVoice(static_cast<uint32_t>(static_cast<int16_t>(priority)), u8(sample, 0x29));
                if (voice == 0)
                    voice = StealVoice(static_cast<uint32_t>(static_cast<int16_t>(priority)), u8(sample, 0x29));
                if (voice == 0)
                    return true;
            }
            put<uint16_t>(voice, 0x10, 0x208);
            put<uint32_t>(voice, 0x5C, port + 0x14);
            put<uint32_t>(voice, 0x60, channel);
            put<uint32_t>(voice, 0x64, program);
            put<uint32_t>(voice, 0x6C, sample);
            put<uint32_t>(voice, 0x70, vag);
            put<uint32_t>(voice, 0x68, split);
            put<uint16_t>(voice, 0x12, 0);
            put<uint32_t>(voice, 0x38, 0);
            put<uint16_t>(voice, 0x14, static_cast<uint16_t>(priority));
            put<uint8_t>(voice, 0x43, static_cast<uint8_t>(note));
            put<uint32_t>(voice, 0x44, id);
            put<uint16_t>(voice, 0x2C, 0);
            put<uint32_t>(voice, 0x74, u32(bank, 0x18));
            put<uint8_t>(voice, 0x48, static_cast<uint8_t>(velocity));
            put<uint8_t>(voice, 0x49, static_cast<uint8_t>(u8(sample, 0xE)));
            put<uint8_t>(voice, 0x4A, static_cast<uint8_t>(u8(set, 0)));
            put<uint16_t>(voice, 0x28, static_cast<uint16_t>(u16(channel, 0x28)));
            put<uint8_t>(voice, 0x55, static_cast<uint8_t>(u8(channel, 0x2F)));
            put<uint8_t>(voice, 0x57, 0);
            put<uint8_t>(voice, 0x56, static_cast<uint8_t>(u8(channel, 0x30)));
            put<uint8_t>(voice, 0x59, static_cast<uint8_t>(u8(port, 3)));
            SeSweepReset(voice);
            SePitchSweepReset(voice);
            SeVolumeSweepReset(voice);
            put<uint8_t>(port, 0x16, static_cast<uint8_t>(u8(port, 0x16) + 1));
            put<uint8_t>(at(kMidiVoices), 0, static_cast<uint8_t>(u8(at(kMidiVoices), 0) + 1));
            ChannelListAdd(voice, channel);
            started = true;
            if ((u8(channel, 0x33) & 0x80u) == 0 && s16(channel, 0x24) != 0)
                StartPortamento(voice);
            SetupVoice(voice);
            ListPushFront(voice, playingList(core(voice)));
            const uint32_t stats = u32(at(kVoiceStats), 0);
            if (stats != 0)
                store<uint8_t>(stats + u8(voice, 0x41) + core(voice) * 0x18u + 8u, status);
            return true;
        });
        if (started)
        {
            put<uint16_t>(channel, 0x28, 0xFFFF);
            put<uint8_t>(channel, 0x2F, 0xFF);
            put<uint8_t>(channel, 0x30, 0xFF);
        }
    }

    // A sound effect's note on (bank `bank`, program, note, velocity; pan, a fixed pitch and the effect's id): as NoteOn on the
    // port's first channel, within the sound effect voice limit. -1 for a program the bank lacks (or no voice in the port's range).
    int32_t SeNoteOn(uint32_t port, uint32_t portIndex, uint32_t bank, uint32_t program, uint32_t note, uint32_t velocity, uint32_t pan,
                     uint32_t pitch, uint32_t id)
    {
        Frame stack(frame::SeNoteOn);
        const uint32_t base = port + 0x14;
        const uint32_t channel = port + 0x18;
        const uint32_t slot = base + bank * 0x1Cu;
        uint32_t entry = 0;
        const uint32_t programs = u32(slot, 0x388);
        if (programs != 0 && (program & 0xFFu) <= u32(programs, 0xC))
        {
            const int32_t offset = s32(programs, (program & 0xFFu) * 4u + 0x10u);
            if (offset != -1)
            {
                entry = programs + static_cast<uint32_t>(offset);
                if (u8(entry, 4) == 0)
                    entry = 0;
            }
        }
        if (entry == 0)
            return -1;
        put<uint32_t>(port, 0x30, entry);
        // the bank's chunks for the splits: Sset +0x38C, Smpl +0x390, Vagi +0x394 of the slot (relative to `base`)
        const uint32_t chunks = slot + 0x388 - 4u;
        bool started = false;
        bool failed = false;
        const uint8_t status = static_cast<uint8_t>(portIndex | 0x90u);
        forEachSample(entry, chunks, note & 0xFFu, velocity & 0xFFu, [&](uint32_t split, uint32_t set, uint32_t sample, uint32_t vag)
        {
            if (u8(sample, 0xE) != 0)
                ExclusiveGroupOff(channel, u8(sample, 0xE));
            const uint32_t priority = (u8(sample, 0xF) + u8(port, 0)) & 0xFFFFu;
            const uint32_t priority16 = static_cast<uint32_t>(static_cast<int16_t>(priority));
            if (u8(port, 1) <= u8(port, 0x16) && call(at(offset::SeStealVoiceInRange), base, priority16) == 0)
            {
                failed = true;
                return false;
            }
            uint32_t voice = 0;
            const uint32_t limit = u8(at(kSeVoiceLimit), 0);
            if (limit == 0 || u8(at(kSeVoices), 0) < limit)
            {
                voice = TakeFreeVoice(u8(sample, 0x29));
                if (voice == 0)
                {
                    if (u32(at(kReclaimAllowed), 0) != 0)
                    {
                        put<uint32_t>(at(kReclaimAllowed), 0, 0);
                        if (ReclaimVoices() != 0)
                            voice = TakeFreeVoice(u8(sample, 0x29));
                    }
                    if (voice == 0)
                        voice = SeStealReleasingVoice(priority16, u8(sample, 0x29));
                    if (voice == 0)
                        voice = SeStealOldest(priority16, u8(sample, 0x29));
                }
            }
            else
                voice = SeStealVoice(priority16, u8(sample, 0x29), 1, 1);
            if (voice == 0)
                return true;
            put<uint16_t>(voice, 0x10, (u8(port, 2) & 2u) != 0 ? 0x608 : 0x208);
            put<uint32_t>(voice, 0x5C, base);
            put<uint32_t>(voice, 0x60, channel);
            put<uint32_t>(voice, 0x64, entry);
            put<uint32_t>(voice, 0x6C, sample);
            put<uint32_t>(voice, 0x70, vag);
            put<uint32_t>(voice, 0x68, split);
            put<uint16_t>(voice, 0x12, 0);
            put<uint32_t>(voice, 0x38, 0);
            put<uint16_t>(voice, 0x14, static_cast<uint16_t>(priority));
            put<uint8_t>(voice, 0x42, static_cast<uint8_t>(program));
            put<uint8_t>(voice, 0x43, static_cast<uint8_t>(note));
            put<uint32_t>(voice, 0x44, id);
            put<uint8_t>(voice, 0x48, static_cast<uint8_t>(velocity));
            put<uint32_t>(voice, 0x74, u32(slot, 0x39C));
            put<uint16_t>(voice, 0x2C, static_cast<uint16_t>(pitch));
            put<uint8_t>(voice, 0x49, static_cast<uint8_t>(u8(sample, 0xE)));
            put<uint8_t>(voice, 0x4A, static_cast<uint8_t>(u8(set, 0)));
            put<uint16_t>(voice, 0x28, static_cast<uint16_t>(u16(port, 0x40)));
            put<uint8_t>(voice, 0x56, static_cast<uint8_t>(pan));
            put<uint8_t>(voice, 0x57, 1);
            put<uint8_t>(voice, 0x55, static_cast<uint8_t>(u8(port, 0x47)));
            put<uint8_t>(voice, 0x58, static_cast<uint8_t>(bank));
            put<uint8_t>(voice, 0x59, static_cast<uint8_t>(u8(port, 3)));
            SeSweepReset(voice);
            SePitchSweepReset(voice);
            SeVolumeSweepReset(voice);
            put<uint8_t>(port, 0x16, static_cast<uint8_t>(u8(port, 0x16) + 1));
            put<uint8_t>(at(kSeVoices), 0, static_cast<uint8_t>(u8(at(kSeVoices), 0) + 1));
            ChannelListAdd(voice, channel);
            started = true;
            if ((u8(port, 0x4B) & 0x80u) == 0 && s16(port, 0x3C) != 0)
                StartPortamento(voice);
            SetupVoice(voice);
            ListPushFront(voice, playingList(core(voice)));
            const uint32_t stats = u32(at(kVoiceStats), 0);
            if (stats != 0)
                store<uint8_t>(stats + u8(voice, 0x41) + core(voice) * 0x18u + 8u, status);
            return true;
        });
        if (failed)
            return -1;
        if (started)
        {
            put<uint8_t>(port, 0x40, 0xFF);
            put<uint8_t>(port, 0x41, 0xFF);
            put<uint8_t>(port, 0x47, 0xFF);
            put<uint8_t>(port, 0x48, 0xFF);
        }
        return 0;
    }

    // A sound effect's note on, by the port's kind: 0 voices from banks, 1 a streamed one (the original's code).
    int32_t SeVoiceOn(uint32_t port, uint32_t portIndex, uint32_t bank, uint32_t program, uint32_t note, uint32_t velocity, uint32_t pan,
                      uint32_t pitch, uint32_t id)
    {
        Frame stack(frame::SeVoiceOn);
        const uint32_t pan8 = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(pan)));
        if (u8(port, 3) == 0)
            return SeNoteOn(port, portIndex, bank, program & 0xFFu, note & 0xFFu, velocity & 0xFFu, pan8, pitch & 0xFFFFu, id);
        if (u8(port, 3) == 1)
            return static_cast<int32_t>(callWith(at(offset::SeNoteOnStream),
                                                 {port, portIndex, bank, program & 0xFFu, note & 0xFFu, velocity & 0xFFu, pan8, pitch & 0xFFFFu, id}));
        return -1;
    }

    // A sound effect's note off: its voices (by bank, program, note and id, 0xFF any) release.
    void SeNoteOff(uint32_t port, uint32_t portIndex, uint32_t bank, uint32_t program, uint32_t note, uint32_t unused, uint32_t id)
    {
        Frame stack(frame::SeNoteOff);
        (void)portIndex;
        (void)unused;
        const uint32_t head = port + 0x10;
        uint32_t voice = u32(port, 0x1C);
        while (voice != head)
        {
            uint32_t current = voice;
            if ((u32(voice, 0x44) == id || id == 0xFF) && u8(voice, 0x58) == bank && s8(voice, 0x42) == static_cast<int8_t>(program) &&
                s8(voice, 0x43) == static_cast<int8_t>(note))
            {
                current = u32(voice, 8);
                ChannelListRemove(voice);
                const uint32_t flags = u16(voice, 0x10);
                put<uint16_t>(voice, 0x10, static_cast<uint16_t>(flags & 0xFCFFu));
                if ((flags & 8u) == 0)
                {
                    releaseKey(voice, port + 0x28);
                    markVoiceStatus(voice, 0x8F, 0x30);
                }
                else
                    SeReleaseVoice(voice);
            }
            voice = u32(current, 0xC);
        }
    }

    // The sound effect messages of a port's input buffer (MODSEIN's: 0xFE, a version byte, the effect's id, then a channel message):
    // note on and off (0x90/0xA0), commands (0xB0: volume, pan, pitch sweeps and the like, the original's code) and stops (0xC0).
    void PlaySeMessages(uint32_t port, uint32_t portIndex, uint32_t start, uint32_t end)
    {
        const uint32_t cursorSlot = reg(29) + 8; // the original keeps its read position in its third argument's home slot
        Frame stack(frame::PlaySeMessages);
        store<uint32_t>(cursorSlot, start);
        auto readWord = [cursorSlot]() { return call(at(offset::ReadSeWord), cursorSlot); };
        auto word = [](uint32_t address)
        {
            return static_cast<uint32_t>(load<uint8_t>(address)) | static_cast<uint32_t>(load<uint8_t>(address + 1)) << 8 |
                   static_cast<uint32_t>(load<uint8_t>(address + 2)) << 16 | static_cast<uint32_t>(load<uint8_t>(address + 3)) << 24;
        };
        for (;;)
        {
            uint32_t q = load<uint32_t>(cursorSlot);
            uint32_t byte = load<uint8_t>(q);
            while (q = q + 1, byte != 0xFE)
            {
                if (end <= q)
                    return;
                byte = load<uint8_t>(q);
            }
            if (end <= q)
                return;
            uint32_t next = q + 6;
            if (end <= next)
                return;
            const uint32_t id = word(q + 1);
            const uint32_t status = load<uint8_t>(q + 5);
            const uint32_t channel = status & 0xFu;
            const uint32_t kind = status & 0xF0u;
            if (kind == 0x90 || kind == 0xA0)
            {
                const uint32_t length = load<uint8_t>(q) != 0 ? 6u : 5u;
                if (next + length <= end)
                {
                    uint32_t cursor = q + 9;
                    uint32_t pan = 0x80;
                    if (load<uint8_t>(q) != 0)
                    {
                        pan = load<uint8_t>(q + 9);
                        cursor = q + 10;
                    }
                    const uint32_t low = load<uint8_t>(cursor);
                    const uint32_t high = load<uint8_t>(cursor + 1);
                    cursor += 2;
                    if (kind == 0x90 || load<uint8_t>(q + 8) != 0)
                        SeVoiceOn(port, portIndex, channel, load<uint8_t>(next), load<uint8_t>(q + 7), load<uint8_t>(q + 8),
                                  static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(pan))), low | high << 7, id);
                    else
                        SeNoteOff(port, portIndex, channel, load<uint8_t>(next), load<uint8_t>(q + 7), 0, id);
                    next = cursor;
                }
            }
            else if (kind == 0xC0)
            {
                const uint32_t command = load<uint8_t>(next);
                next = q + 7;
                switch (command)
                {
                case 0x1E:
                {
                    const uint32_t a = word(q + 7);
                    next = q + 0xF;
                    call(at(offset::SeStopById), port, id, a, word(q + 0xB));
                    break;
                }
                case 0x1F: call(at(offset::SeStopAll), port, id); break;
                case 0x00: case 0x11: case 0x12: next = q + 10; break;
                case 0x10: next = q + 0xD; break;
                case 0x13: next = q + 0xB; break;
                case 0x20: case 0x30: next = q + 9; break;
                case 0x31: store<uint32_t>(cursorSlot, next); readWord(); next = load<uint32_t>(cursorSlot) + 2; break;
                default: break;
                }
            }
            else if (kind == 0xB0)
            {
                store<uint32_t>(cursorSlot, q + 9);
                if (load<uint32_t>(cursorSlot) < end)
                {
                    const uint32_t a = load<uint8_t>(q + 6), b = load<uint8_t>(q + 7), command = load<uint8_t>(q + 8);
                    auto takeByte = [cursorSlot]() { return static_cast<uint32_t>(load<uint8_t>(load<uint32_t>(cursorSlot))); };
                    switch (command)
                    {
                    case 0: case 1: case 3: case 4:
                    {
                        const uint32_t value = readWord();
                        const uint32_t c1 = takeByte();
                        const uint32_t c2 = load<uint8_t>(load<uint32_t>(cursorSlot) + 1);
                        store<uint32_t>(cursorSlot, load<uint32_t>(cursorSlot) + 2);
                        callWith(at(offset::SeControlCommand), {port, portIndex, command, value, channel, a, b, c1, c2, 0, id});
                        break;
                    }
                    case 2: callWith(at(offset::SeControlCommand), {port, portIndex, command, 0, channel, a, b, 0, 0, 0, id}); break;
                    case 5:
                    {
                        const uint32_t c2 = takeByte();
                        store<uint32_t>(cursorSlot, q + 0xB);
                        callWith(at(offset::SeControlCommand), {port, portIndex, command, 0, channel, a, b, 0, c2, 0, id});
                        break;
                    }
                    case 7:
                    {
                        const uint32_t value = readWord();
                        const uint32_t c1 = takeByte();
                        store<uint32_t>(cursorSlot, load<uint32_t>(cursorSlot) + 2);
                        callWith(at(offset::SeVolumeCommand), {port, portIndex, value, channel, a, b, c1, id});
                        break;
                    }
                    case 10: readWord(); store<uint32_t>(cursorSlot, load<uint32_t>(cursorSlot) + 2); break;
                    case 0xC: case 0xD:
                    {
                        const uint32_t value = readWord();
                        const uint32_t c2 = takeByte();
                        store<uint32_t>(cursorSlot, load<uint32_t>(cursorSlot) + 2);
                        callWith(at(offset::SeControlCommand), {port, portIndex, command, value, channel, a, b, 0, c2, 0, id});
                        break;
                    }
                    case 0xE: case 0xF:
                    {
                        const uint32_t value = readWord();
                        const uint32_t half = load<uint16_t>(load<uint32_t>(cursorSlot));
                        store<uint32_t>(cursorSlot, load<uint32_t>(cursorSlot) + 2);
                        callWith(at(0x2324), {port, portIndex, command, value, channel, a, b, half, id});
                        break;
                    }
                    case 0x10: case 0x11: case 0x20: case 0x21:
                    {
                        const uint32_t lo = takeByte();
                        const uint32_t hi = load<uint8_t>(q + 10);
                        store<uint32_t>(cursorSlot, q + 0xB);
                        const uint32_t which = command >= 0x20 ? 1u : 0u;
                        const uint32_t target = (command & 1u) == 0 ? 0x2450u : 0x2538u;
                        callWith(at(target), {which, port, portIndex, channel, a, b, (hi << 8 | lo) & 0xFFFFu, id});
                        break;
                    }
                    case 0x12: case 0x22:
                    {
                        const uint32_t value = readWord();
                        callWith(at(0x2620), {command == 0x22 ? 1u : 0u, port, portIndex, channel, a, b, value & 0xFFFFu, id});
                        break;
                    }
                    default: imp(stub::printf, 2, at(kTextUnknownSeCommand), command); break;
                    }
                    next = load<uint32_t>(cursorSlot);
                }
            }
            store<uint32_t>(cursorSlot, next);
            if (end <= next)
                return;
        }
    }

    // ---- batch 2: the paths the first coverage run did not reach (controllers, system messages, stealing, curves, LFO waves)

    // Portamento time (controller 5): +0x24 of the channel, 20 a step.
    void SetPortamentoTime(uint32_t channel, uint32_t value) { put<uint16_t>(channel, 0x24, static_cast<uint16_t>((value & 0xFFu) * 0x14u)); }

    // Portamento control (controller 84): the note to glide from.
    void SetPortamentoControl(uint32_t channel, uint32_t value) { put<uint8_t>(channel, 0x34, static_cast<uint8_t>(value)); }

    uint32_t SdSetEffectAttr(uint32_t core, uint32_t attributes)
    {
        Frame stack(frame::SdSetEffectAttr);
        const uint32_t slot = TraceSlot();
        TraceBegin(slot, 0x13, core, attributes, 0, 0, 0);
        const uint32_t result = imp(stub::sceSdSetEffectAttr, 2, core, attributes);
        TraceEnd(slot, result);
        return result;
    }

    void SdGetEffectAttr(uint32_t core, uint32_t attributes)
    {
        Frame stack(frame::SdGetEffectAttr);
        const uint32_t slot = TraceSlot();
        TraceBegin(slot, 0x14, core, attributes, 0, 0, 0);
        imp(stub::sceSdGetEffectAttr, 2, core, attributes);
        TraceEnd(slot, 0);
    }

    void SdSetCoreAttr(uint32_t attribute, uint32_t value)
    {
        Frame stack(frame::SdSetCoreAttr);
        const uint32_t slot = TraceSlot();
        TraceBegin(slot, 7, attribute & 0xFFFFu, value & 0xFFFFu, 0, 0, 0);
        imp(stub::sceSdSetCoreAttr, 2, attribute & 0xFFFFu, value & 0xFFFFu);
        TraceEnd(slot, 0);
    }

    // Registered parameter (MSB 0 or 0x10: the reverb of core 0 or 1): its mode, by the data entry value (0 to 9).
    void SetRpnValue(uint32_t number, uint32_t value)
    {
        Frame stack(frame::SetRpnValue);
        if ((value & 0xFFu) >= 10 || ((number & 0xFFu) != 0 && (number & 0xFFu) != 0x10))
            return;
        const uint32_t core = (number & 0x10u) != 0 ? 1u : 0u;
        const uint32_t attributes = stack.address(0x10);
        SdGetEffectAttr(core, attributes);
        store<uint32_t>(attributes + 4, (value & 0xFFu) | 0x100u);
        SdSetEffectAttr(core, attributes);
    }

    // Non-registered parameter (bits 5 to 7 clear; 0x10 the core): the reverb's depth (0 up, 1 down: both sides), delay (2) or
    // feedback (3).
    void SetNrpnValue(uint32_t number, uint32_t value)
    {
        Frame stack(frame::SetNrpnValue);
        if ((number & 0xE0u) != 0)
            return;
        const uint32_t core = (number & 0x10u) != 0 ? 1u : 0u;
        const uint32_t attributes = stack.address(0x10);
        SdGetEffectAttr(core, attributes);
        switch (number & 0xFu)
        {
        case 0:
        case 1:
        {
            const int16_t depth = static_cast<int16_t>((number & 0xFu) == 0 ? (value & 0xFFu) << 8 : (value & 0xFFu) * 0xFF00u);
            store<int16_t>(attributes + 8, depth);
            store<int16_t>(attributes + 0xA, depth);
            break;
        }
        case 2: store<uint32_t>(attributes + 0xC, value & 0xFFu); break;
        case 3: store<uint32_t>(attributes + 0x10, value & 0xFFu); break;
        default: break;
        }
        SdSetEffectAttr(core, attributes);
    }

    // A system exclusive message to the synthesizer: nothing.
    void SysExMessage() {}

    // The glide from the channel's last note: the offset in 1/128 semitones (+0x38) and its step a tick (+0x2A, from the
    // portamento time), the direction in the voice's flags (2 down, 4 up).
    void StartPortamento(uint32_t voice)
    {
        const uint32_t channel = u32(voice, 0x60);
        const int32_t semitones = static_cast<int32_t>(u8(channel, 0x33)) - static_cast<int32_t>(u8(voice, 0x43));
        int32_t distance = semitones * 0x80;
        put<int32_t>(voice, 0x38, distance);
        if (distance < 0)
        {
            distance = semitones * -0x80;
            put<uint16_t>(voice, 0x10, static_cast<uint16_t>(u16(voice, 0x10) | 2u));
        }
        else
            put<uint16_t>(voice, 0x10, static_cast<uint16_t>(u16(voice, 0x10) | 4u));
        const uint32_t time = u16(channel, 0x24);
        if (time == 0)
            divisionByZero("MODHSYN: portamento with no time");
        uint32_t step = (static_cast<uint32_t>(distance) * u32(at(kTicksPerTick), 0)) / time;
        if (static_cast<int32_t>(step) < 0)
            step += 0xFF;
        put<uint16_t>(voice, 0x2A, static_cast<uint16_t>(step >> 8));
    }

    // Frees every starting voice that has ended (by ENDX and its envelope), as VoiceTick does, when no voice is free. 1 if any.
    int32_t ReclaimVoices()
    {
        Frame stack(frame::ReclaimVoices);
        int32_t freed = 0;
        for (uint32_t c = 0; c < 2; ++c)
        {
            const uint32_t ended = SdGetSwitch(c | 0x1700u);
            const uint32_t head = startingList(c);
            for (uint32_t voice = u32(head, 4); voice != head; voice = u32(voice, 4))
            {
                const uint32_t flags = u16(voice, 0x10);
                const int16_t level = static_cast<int16_t>(SdGetParam(c | u8(voice, 0x41) << 1 | 0x500u));
                put<int16_t>(voice, 0x12, level);
                bool free = false;
                if ((flags & 0x300u) == 0)
                    free = level == 0;
                else if (u8(voice, 0x4B) == 0)
                    free = (ended & bit(voice)) != 0 && level == 0;
                else
                {
                    if ((ended & bit(voice)) == 0)
                        put<uint8_t>(voice, 0x4B, 0);
                    else
                        put<uint8_t>(voice, 0x4B, static_cast<uint8_t>(u8(voice, 0x4B) - 1));
                    put<uint16_t>(voice, 0x12, 0x7FFF);
                }
                if (free)
                {
                    const uint32_t next = u32(voice, 0);
                    FreeVoice(voice);
                    markVoiceStatus(voice, 0x8F, 0);
                    freed = 1;
                    voice = next;
                }
            }
        }
        return freed;
    }

    // A voice taken from another note: keyed off at once (release rate maximum) and freed.
    static void cutVoice(uint32_t voice)
    {
        put<uint32_t>(at(kKeyOff), core(voice) * 4u, u32(at(kKeyOff), core(voice) * 4u) | bit(voice));
        SdSetParam(corePair(voice) | 0x400u, 0xC021);
        FreeVoice(voice);
    }

    // When the port's voice limit is reached: the port's released voice (then any playing one) of the lowest priority, at most
    // `priority`, is cut. 0 when none qualifies.
    int32_t StealVoiceInRange(uint32_t base, uint32_t priorityArgument)
    {
        Frame stack(frame::StealVoiceInRange);
        uint32_t priority = priorityArgument & 0xFFFFu;
        uint32_t victim = 0;
        for (uint32_t channel = 0; channel < 16; ++channel)
        {
            const uint32_t head = base + 4 + channel * 0x38u + 8u;
            for (uint32_t voice = u32(head, 8); voice != head; voice = u32(voice, 8))
            {
                if (u16(voice, 0x14) <= priority)
                {
                    victim = voice;
                    priority = u16(voice, 0x14);
                }
            }
        }
        if (victim == 0)
        {
            for (uint32_t channel = 0; channel < 16; ++channel)
            {
                const uint32_t lists = base + 4 + channel * 0x38u;
                for (const uint32_t head : {lists - 8u, lists})
                {
                    for (uint32_t voice = u32(head, 8); voice != head; voice = u32(voice, 8))
                    {
                        if (u16(voice, 0x14) <= priority)
                        {
                            victim = voice;
                            priority = u16(voice, 0x14);
                        }
                    }
                }
            }
            if (victim == 0)
                return 0;
        }
        cutVoice(victim);
        return 1;
    }

    // Which voices a steal may take, by their owner (+0x57: 0 MIDI, 1 sound effect, 0xFF none).
    enum class Owner { Any, Midi, NotEffect, Effect };
    static bool ownerMatches(uint32_t voice, Owner owner)
    {
        switch (owner)
        {
        case Owner::Midi: return u8(voice, 0x57) == 0;
        case Owner::NotEffect: return u8(voice, 0x57) != 1;
        case Owner::Effect: return u8(voice, 0x57) == 1;
        default: return true;
        }
    }

    // A voice taken from the starting lists (core order 1 then 0, as the sample allows): the voice with the least held keys, then
    // the lowest priority (at most `priority`), then the lowest envelope level.
    static uint32_t takeStartingVoice(uint32_t priorityArgument, uint32_t kind, Owner owner)
    {
        uint32_t limit = priorityArgument & 0xFFFFu;
        uint32_t heldLimit = 0x300, levelLimit = 0xFFFF, best = limit;
        uint32_t victim = 0;
        if ((kind & 0x30u) == 0)
            kind = 0x30;
        for (int32_t c = 1; c >= 0; --c)
        {
            if ((kind & load<uint8_t>(at(0xB630) + static_cast<uint32_t>(c))) == 0)
                continue;
            const uint32_t head = startingList(static_cast<uint32_t>(c));
            for (uint32_t voice = u32(head, 4); voice != head; voice = u32(voice, 4))
            {
                if (!ownerMatches(voice, owner))
                    continue;
                const uint32_t held = u16(voice, 0x10) & 0x300u;
                const uint32_t priority = u16(voice, 0x14);
                if (held < heldLimit)
                {
                    if (priority <= limit)
                    {
                        best = priority;
                        heldLimit = held;
                        levelLimit = u16(voice, 0x12);
                        victim = voice;
                    }
                }
                else if (held == heldLimit)
                {
                    if (priority == best)
                    {
                        if (u16(voice, 0x12) < levelLimit)
                        {
                            levelLimit = u16(voice, 0x12);
                            victim = voice;
                        }
                    }
                    else if (priority < best)
                    {
                        best = priority;
                        heldLimit = held;
                        levelLimit = u16(voice, 0x12);
                        victim = voice;
                    }
                }
            }
        }
        return victim;
    }

    // A voice taken from the playing lists: the lowest priority, at most `priority`.
    static uint32_t takePlayingVoice(uint32_t priorityArgument, uint32_t kind, Owner owner)
    {
        uint32_t below = (priorityArgument + 1u) & 0xFFFFu;
        uint32_t victim = 0;
        if ((kind & 0x30u) == 0)
            kind = 0x30;
        for (int32_t c = 1; c >= 0; --c)
        {
            if ((kind & load<uint8_t>(at(0xB630) + static_cast<uint32_t>(c))) == 0)
                continue;
            const uint32_t head = playingList(static_cast<uint32_t>(c));
            for (uint32_t voice = u32(head, 4); voice != head; voice = u32(voice, 4))
            {
                if (ownerMatches(voice, owner) && u16(voice, 0x14) < below)
                {
                    victim = voice;
                    below = u16(voice, 0x14);
                }
            }
        }
        return victim;
    }

    // The taken voice leaves its lists and counts, keyed off when it came from the starting lists.
    static void detachVoice(uint32_t voice, bool keyOff)
    {
        if (keyOff)
            put<uint32_t>(at(kKeyOff), core(voice) * 4u, u32(at(kKeyOff), core(voice) * 4u) | bit(voice));
        const uint32_t users = u32(voice, 0x5C) + 2;
        if (load<uint8_t>(users) != 0)
            store<uint8_t>(users, static_cast<uint8_t>(load<uint8_t>(users) - 1));
        if (u8(voice, 0x57) == 0)
        {
            if (u8(at(kMidiVoices), 0) != 0)
                put<uint8_t>(at(kMidiVoices), 0, static_cast<uint8_t>(u8(at(kMidiVoices), 0) - 1));
        }
        else if (u8(voice, 0x57) == 1 && u8(at(kSeVoices), 0) != 0)
            put<uint8_t>(at(kSeVoices), 0, static_cast<uint8_t>(u8(at(kSeVoices), 0) - 1));
        ChannelListRemove(voice);
        ListRemove(voice);
        put<uint16_t>(voice, 0x10, 0);
        put<uint32_t>(voice, 0x44, 0xFF);
        put<uint8_t>(voice, 0x57, 0xFF);
        put<uint8_t>(voice, 0x58, 0xFF);
    }

    uint32_t StealReleasingVoice(uint32_t priority, uint32_t kind)
    {
        Frame stack(frame::StealReleasingVoice);
        const uint32_t victim = takeStartingVoice(priority, kind, Owner::Midi);
        if (victim != 0)
            detachVoice(victim, true);
        return victim;
    }

    uint32_t StealVoice(uint32_t priority, uint32_t kind)
    {
        Frame stack(frame::StealVoice);
        const uint32_t victim = takePlayingVoice(priority, kind, Owner::Midi);
        if (victim != 0)
            detachVoice(victim, false);
        return victim;
    }

    // Sound effects: the same; under a sound effect voice limit (`limited`) only sound effect voices when at it, else only others.
    uint32_t SeStealVoice(uint32_t priority, uint32_t kind, int32_t limited, int32_t atLimit)
    {
        Frame stack(frame::SeStealVoice);
        const uint32_t victim = takeStartingVoice(priority, kind, limited == 0 ? Owner::Any : atLimit != 0 ? Owner::Effect : Owner::NotEffect);
        if (victim != 0)
            detachVoice(victim, true);
        return victim;
    }

    uint32_t SeStealReleasingVoice(uint32_t priority, uint32_t kind)
    {
        Frame stack(frame::SeStealReleasingVoice);
        const uint32_t limit = u8(at(kSeVoiceLimit), 0);
        const int32_t limited = limit == 0 ? 0 : 1;
        const int32_t atLimit = limit != 0 && limit <= u8(at(kSeVoices), 0) ? 1 : 0;
        return SeStealVoice(priority & 0xFFFFu, kind & 0xFFu, limited, atLimit);
    }

    uint32_t SeStealOldest(uint32_t priority, uint32_t kind)
    {
        Frame stack(frame::SeStealOldest);
        const uint32_t victim = takePlayingVoice(priority, kind, Owner::Any);
        if (victim != 0)
            detachVoice(victim, false);
        return victim;
    }

    void SeReleaseVoice(uint32_t voice)
    {
        Frame stack(frame::SeReleaseVoice);
        ReleaseVoice(voice);
    }

    // All sound off (controller 120): every voice of the channel is cut.
    void AllSoundOff(uint32_t channel)
    {
        Frame stack(frame::AllSoundOff);
        for (const uint32_t head : {channel - 8u, channel, channel + 8u})
        {
            for (uint32_t voice = u32(head, 0xC); voice != head; voice = u32(head, 0xC))
                cutVoice(voice);
        }
    }

    // One field of an ADSR register (`mask` << `shift`) moved by the key's distance times the sensitivity / 12, kept in range.
    uint32_t AdjustEnvelopeField(uint32_t value, int32_t sensitivity, int32_t distance, uint32_t mask, uint32_t shift)
    {
        const int32_t delta = (distance * static_cast<int8_t>(sensitivity)) / 12;
        if (delta == 0)
            return value & 0xFFFFu;
        const uint32_t field = mask & 0xFFFFu;
        int32_t moved = static_cast<int32_t>(((static_cast<int32_t>(value & 0xFFFFu) >> (shift & 31u)) & field)) + delta;
        if (moved < 0)
            moved = 0;
        else if (static_cast<int32_t>(field) < moved)
            moved = static_cast<int32_t>(field);
        return ((value & ~((mask & 0xFFFFu) << (shift & 31u))) | (static_cast<uint32_t>(moved) << (shift & 31u))) & 0xFFFFu;
    }

    uint32_t AdjustEnvelopeFieldEntry(uint32_t value, int32_t sensitivity, int32_t distance, uint32_t mask)
    {
        return AdjustEnvelopeField(value, sensitivity, distance, mask, stackArgument(0));
    }

    // ---- the other velocity curves (two arguments: the velocity and the curve's centre, 0x10000 = full)

    static int32_t scaled(uint32_t value) { return static_cast<int32_t>(((value & 0xFFu) - 1u) * 0x8000u) / 0x7E; }
    static int32_t square14(int32_t value)
    {
        int32_t product = static_cast<int32_t>(static_cast<uint32_t>(value) * static_cast<uint32_t>(value));
        if (product < 0)
            product += 0x3FFF;
        return product >> 14;
    }

    int32_t VelocityLinearReversed(uint32_t a, uint32_t b) { return static_cast<int32_t>(((b & 0xFFu) - (a & 0xFFu)) * 0x10000u) / 0x7E; }

    int32_t VelocityQuadratic(uint32_t a, uint32_t b)
    {
        const int32_t x = scaled(a), y = scaled(b);
        int32_t value = static_cast<int32_t>(static_cast<uint32_t>(x) * static_cast<uint32_t>(x) - static_cast<uint32_t>(y) * static_cast<uint32_t>(y));
        if (value < 0)
            value += 0x3FFF;
        return value >> 14;
    }

    int32_t VelocityQuadraticInverse(uint32_t a, uint32_t b) { return (0x10000 - square14(scaled(a))) - (0x10000 - square14(scaled(b))); }

    int32_t VelocityQuadraticMirror(uint32_t a, uint32_t b)
    {
        return (0x10000 - square14(0x10000 - scaled(a))) - (0x10000 - square14(0x10000 - scaled(b)));
    }

    int32_t VelocityQuadraticReversed(uint32_t a, uint32_t b) { return square14(0x10000 - scaled(a)) - square14(0x10000 - scaled(b)); }

    static int32_t divideChecked(int32_t numerator, int32_t denominator)
    {
        if (denominator == 0)
            divisionByZero("MODHSYN: velocity curve over an empty range");
        return numerator / denominator;
    }

    int32_t VelocitySplitLinear(uint32_t aArgument, uint32_t bArgument)
    {
        const uint32_t a = aArgument & 0xFFu, b = bArgument & 0xFFu;
        if (a == b)
            return 0;
        const int32_t range = b < a ? static_cast<int32_t>(0x7F - b) : static_cast<int32_t>(b - 1);
        return divideChecked(static_cast<int32_t>((a - b) * 0x10000u), range);
    }

    int32_t VelocitySplitLinearReversed(uint32_t aArgument, uint32_t bArgument)
    {
        const uint32_t a = aArgument & 0xFFu, b = bArgument & 0xFFu;
        if (a == b)
            return 0;
        const int32_t range = b < a ? static_cast<int32_t>(0x7F - b) : static_cast<int32_t>(b - 1);
        return divideChecked(static_cast<int32_t>((b - a) * 0x10000u), range);
    }

    int32_t VelocitySplitQuadratic(uint32_t aArgument, uint32_t bArgument)
    {
        const uint32_t a = aArgument & 0xFFu, b = bArgument & 0xFFu;
        if (a == b)
            return 0;
        const int32_t difference = static_cast<int32_t>((a - b) * 0x8000u);
        if (b < a)
        {
            const int32_t step = divideChecked(difference, static_cast<int32_t>(0x7F - b));
            return square14(step);
        }
        const int32_t step = divideChecked(difference, static_cast<int32_t>(b - 1));
        return -square14(step);
    }

    int32_t VelocitySplitQuadraticMirror(uint32_t aArgument, uint32_t bArgument)
    {
        const uint32_t a = aArgument & 0xFFu, b = bArgument & 0xFFu;
        if (a == b)
            return 0;
        const int32_t difference = static_cast<int32_t>((a - b) * 0x8000u);
        if (b < a)
            return 0x10000 - square14(0x8000 - divideChecked(difference, static_cast<int32_t>(0x7F - b)));
        return square14(divideChecked(difference, static_cast<int32_t>(b - 1)) + 0x8000) - 0x10000;
    }

    // One-argument curves (the velocity as heard): as it is, inverted, squared and their mirrors.
    uint32_t VelocityIdentity(uint32_t velocity) { return velocity & 0xFFu; }
    uint32_t VelocityInverse(uint32_t velocity) { return (0x80u - velocity) & 0xFFu; }
    uint32_t VelocitySquareInverse(uint32_t velocity)
    {
        Frame stack(frame::VelocitySquareInverse);
        return (0x80u - VelocitySquare(velocity & 0xFFu)) & 0xFFu;
    }
    uint32_t VelocitySquareMirror(uint32_t velocity)
    {
        Frame stack(frame::VelocitySquareMirror);
        return (0x80u - VelocitySquare((0x80u - velocity) & 0xFFu)) & 0xFFu;
    }
    uint32_t VelocitySquareReversed(uint32_t velocity)
    {
        Frame stack(frame::VelocitySquareReversed);
        return VelocitySquare((0x80u - velocity) & 0xFFu) & 0xFFu;
    }

    // ---- LFO waves (an LFO's phase, +0x18, 0 to 0xFFFF)

    int32_t LfoSawUp(uint32_t lfo) { return static_cast<int32_t>((u32(lfo, 0x18) - 0x8000u) << 15) >> 16; }
    int32_t LfoSawDown(uint32_t lfo) { return static_cast<int32_t>((0xFFFFu - u32(lfo, 0x18) - 0x8000u) << 15) >> 16; }

    int32_t LfoTriangle(uint32_t lfo)
    {
        int32_t value = s32(lfo, 0x18);
        if (value > 0xBFFF)
            value -= 0x10000;
        else if (value >= 0x4001)
            value = 0x8000 - value;
        return static_cast<int16_t>(value);
    }

    int32_t LfoSquare(uint32_t lfo) { return s32(lfo, 0x18) > 0x7FFF ? 0x4000 : -0x4000; }

    // A wave from a table of samples (+0x20, +0x24 long), interpolated.
    int32_t LfoWaveTable(uint32_t lfo)
    {
        const uint32_t length = u16(lfo, 0x24);
        const uint32_t position = u32(lfo, 0x18) * length;
        uint32_t index = position >> 16;
        const uint32_t table = u32(lfo, 0x20);
        int32_t value = load<int16_t>(table + index * 2u);
        uint32_t next = index + 1;
        if (next >= length)
            next = 0;
        const int32_t following = load<int16_t>(table + next * 2u);
        value += static_cast<int32_t>(static_cast<uint32_t>(following - value) * (position & 0xFFFFu)) >> 16;
        const uint32_t rounded = static_cast<uint32_t>(value) + (static_cast<uint32_t>(value) >> 31);
        return static_cast<int32_t>(rounded << 15) >> 16;
    }

    // Random steps: a new random value each time the phase wraps.
    int32_t LfoRandom(uint32_t lfo, uint32_t wrapped)
    {
        Frame stack(frame::LfoRandom);
        if (wrapped == 0)
            return s16(lfo, 0x10);
        return static_cast<int32_t>(static_cast<uint32_t>(Random()) << 16) >> 18;
    }

    // ---- entries of functions with more than four arguments (the rest from the caller's stack)

    void TraceBeginEntry(uint32_t slot, uint32_t which, uint32_t a, uint32_t b)
    {
        TraceBegin(slot, which, a, b, stackArgument(0), stackArgument(1), stackArgument(2));
    }

    int32_t SdVoiceTransEntry(int32_t channel, uint32_t mode, uint32_t iopAddress, uint32_t spuAddress)
    {
        return SdVoiceTrans(channel, mode, iopAddress, spuAddress, stackArgument(0));
    }

    int32_t sceHSyn_LoadEntry(uint32_t context, int32_t port, uint32_t body, uint32_t head)
    {
        return sceHSyn_Load(context, port, body, head, stackArgument(0));
    }

    uint32_t VelocityModulationCurveEntry(uint32_t a, uint32_t b, uint32_t kind, uint32_t table)
    {
        return VelocityModulationCurve(a, b, kind, table, static_cast<int32_t>(stackArgument(0)));
    }

    void NoteOnEntry(uint32_t port, uint32_t channel, uint32_t portIndex, uint32_t note)
    {
        const uint32_t velocity = stackArgument(0) & 0xFFu, id = stackArgument(1);
        NoteOn(port, channel, portIndex, note & 0xFFu, velocity, id);
    }

    int32_t SeNoteOnEntry(uint32_t port, uint32_t portIndex, uint32_t bank, uint32_t program)
    {
        return SeNoteOn(port, portIndex & 0xFFu, bank, program & 0xFFu, stackArgument(0) & 0xFFu, stackArgument(1) & 0xFFu, stackArgument(2),
                        stackArgument(3) & 0xFFFFu, stackArgument(4));
    }

    int32_t SeVoiceOnEntry(uint32_t port, uint32_t portIndex, uint32_t bank, uint32_t program)
    {
        return SeVoiceOn(port, portIndex, bank, program, stackArgument(0), stackArgument(1), stackArgument(2), stackArgument(3), stackArgument(4));
    }

    void SeNoteOffEntry(uint32_t port, uint32_t portIndex, uint32_t bank, uint32_t program)
    {
        SeNoteOff(port, portIndex, bank, program, stackArgument(0), stackArgument(1), stackArgument(2));
    }
}

IOP_FN(modhsyn, HsynStart)
IOP_FN(modhsyn, sceHSyn_Init)
IOP_FN_BLOCKING(modhsyn, sceHSyn_VoiceTrans)
IOP_FN(modhsyn, HsynChunkIdMatches)
IOP_FN_ENTRY(modhsyn, sceHSyn_Load, sceHSyn_LoadEntry)
IOP_FN(modhsyn, InitChannel)
IOP_FN(modhsyn, SelectProgram)
IOP_FN(modhsyn, SetPitchBend)
IOP_FN(modhsyn, RefreshChannelVoices)
IOP_FN(modhsyn, SetChannelVolume)
IOP_FN(modhsyn, SetChannelExpression)
IOP_FN(modhsyn, SetBreath)
IOP_FN(modhsyn, SetModulation)
IOP_FN(modhsyn, SetPortamento)
IOP_FN(modhsyn, SetPan)
IOP_FN(modhsyn, ResetControllers)
IOP_FN(modhsyn, ControlChange)
IOP_FN(modhsyn, ChannelMessage)
IOP_FN(modhsyn, PlayMidiMessages)
IOP_FN(modhsyn, PortTick)
IOP_FN(modhsyn, sceHSyn_ATick)
IOP_FN(modhsyn, HsynFindPort)
IOP_FN(modhsyn, sceHSyn_SetVolume)
IOP_FN(modhsyn, sceHSyn_ResetAllControler)
IOP_FN(modhsyn, sceHSyn_SetVoiceStatBuffer)
IOP_FN(modhsyn, PlaySeMessages)
IOP_FN(modhsyn, sceHSyn_SESetMaxVoices)
IOP_FN(modhsyn, sceHSyn_SERetrieveVoiceNumberByID)
IOP_FN(modhsyn, InitVoices)
IOP_FN(modhsyn, ListPushFront)
IOP_FN(modhsyn, ListPushBack)
IOP_FN(modhsyn, ListRemove)
IOP_FN(modhsyn, ChannelListAdd)
IOP_FN(modhsyn, ChannelListRemove)
IOP_FN(modhsyn, StartVoices)
IOP_FN(modhsyn, ClampShort)
IOP_FN(modhsyn, ClampChar)
IOP_FN(modhsyn, EnvelopeAdsr1)
IOP_FN(modhsyn, EnvelopeAdsr2)
IOP_FN(modhsyn, SetupVoice)
IOP_FN(modhsyn, KeyOnVoice)
IOP_FN(modhsyn, UpdatePitch)
IOP_FN(modhsyn, SetVoiceBend)
IOP_FN(modhsyn, UpdateVolume)
IOP_FN(modhsyn, UpdateVoiceVolume)
IOP_FN(modhsyn, VelocityModulation)
IOP_FN(modhsyn, SetVoiceBreath)
IOP_FN(modhsyn, SetVoiceModulation)
IOP_FN(modhsyn, SetVoicePanBase)
IOP_FN(modhsyn, SetVoicePan)
IOP_FN(modhsyn, KeyFollow)
IOP_FN(modhsyn, VoiceTick)
IOP_FN(modhsyn, KeyOnSpacingElapsed)
IOP_FN(modhsyn, NoteOff)
IOP_FN(modhsyn, ReleaseVoice)
IOP_FN(modhsyn, SetSustain)
IOP_FN(modhsyn, AllNotesOff)
IOP_FN(modhsyn, FreeVoice)
IOP_FN_ENTRY(modhsyn, NoteOn, NoteOnEntry)
IOP_FN(modhsyn, TakeFreeVoice)
IOP_FN(modhsyn, ExclusiveGroupOff)
IOP_FN_ENTRY(modhsyn, SeNoteOff, SeNoteOffEntry)
IOP_FN_ENTRY(modhsyn, SeNoteOn, SeNoteOnEntry)
IOP_FN_ENTRY(modhsyn, SeVoiceOn, SeVoiceOnEntry)
IOP_FN(modhsyn, VelocityLinear)
IOP_FN_ENTRY(modhsyn, VelocityModulationCurve, VelocityModulationCurveEntry)
IOP_FN(modhsyn, VelocitySquare)
IOP_FN(modhsyn, VelocityCurve)
IOP_FN(modhsyn, EnvelopeTick)
IOP_FN(modhsyn, EnvelopeStart)
IOP_FN_ENTRY(modhsyn, SetupEnvelope, SetupEnvelopeEntry)
IOP_FN(modhsyn, EnvelopeRelease)
IOP_FN(modhsyn, Random)
IOP_FN(modhsyn, TraceSlot)
IOP_FN_ENTRY(modhsyn, TraceBegin, TraceBeginEntry)
IOP_FN(modhsyn, TraceEnd)
IOP_FN(modhsyn, SdSetParam)
IOP_FN(modhsyn, SdGetParam)
IOP_FN(modhsyn, SdSetSwitch)
IOP_FN(modhsyn, SdGetSwitch)
IOP_FN(modhsyn, SdSetAddr)
IOP_FN(modhsyn, SdSetEffectAttr)
IOP_FN(modhsyn, SdGetEffectAttr)
IOP_FN(modhsyn, SdSetCoreAttr)
IOP_FN(modhsyn, SetPortamentoTime)
IOP_FN(modhsyn, SetPortamentoControl)
IOP_FN(modhsyn, SetRpnValue)
IOP_FN(modhsyn, SetNrpnValue)
IOP_FN(modhsyn, SysExMessage)
IOP_FN(modhsyn, StartPortamento)
IOP_FN(modhsyn, ReclaimVoices)
IOP_FN(modhsyn, StealVoiceInRange)
IOP_FN(modhsyn, StealReleasingVoice)
IOP_FN(modhsyn, StealVoice)
IOP_FN(modhsyn, SeStealVoice)
IOP_FN(modhsyn, SeStealReleasingVoice)
IOP_FN(modhsyn, SeStealOldest)
IOP_FN(modhsyn, SeReleaseVoice)
IOP_FN(modhsyn, AllSoundOff)
IOP_FN_ENTRY(modhsyn, AdjustEnvelopeField, AdjustEnvelopeFieldEntry)
IOP_FN(modhsyn, VelocityLinearReversed)
IOP_FN(modhsyn, VelocityQuadratic)
IOP_FN(modhsyn, VelocityQuadraticInverse)
IOP_FN(modhsyn, VelocityQuadraticMirror)
IOP_FN(modhsyn, VelocityQuadraticReversed)
IOP_FN(modhsyn, VelocitySplitLinear)
IOP_FN(modhsyn, VelocitySplitLinearReversed)
IOP_FN(modhsyn, VelocitySplitQuadratic)
IOP_FN(modhsyn, VelocitySplitQuadraticMirror)
IOP_FN(modhsyn, VelocityIdentity)
IOP_FN(modhsyn, VelocityInverse)
IOP_FN(modhsyn, VelocitySquareInverse)
IOP_FN(modhsyn, VelocitySquareMirror)
IOP_FN(modhsyn, VelocitySquareReversed)
IOP_FN(modhsyn, LfoSawUp)
IOP_FN(modhsyn, LfoSawDown)
IOP_FN(modhsyn, LfoTriangle)
IOP_FN(modhsyn, LfoSquare)
IOP_FN(modhsyn, LfoWaveTable)
IOP_FN(modhsyn, LfoRandom)
IOP_FN(modhsyn, SdNote2Pitch)
IOP_FN_ENTRY_BLOCKING(modhsyn, SdVoiceTrans, SdVoiceTransEntry)
IOP_FN_BLOCKING(modhsyn, SdVoiceTransStatus)
IOP_FN(modhsyn, SeSweepTick)
IOP_FN(modhsyn, SeSweepReset)
IOP_FN(modhsyn, SePitchSweepTick)
IOP_FN(modhsyn, SePitchSweepReset)
IOP_FN(modhsyn, SeVolumeSweepTick)
IOP_FN(modhsyn, SeVolumeSweepReset)
