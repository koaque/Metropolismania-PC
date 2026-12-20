// The sound command queue: each function fills the next entry of the ring for the YYSOUND driver (SoundCmd) and
// returns that entry's index. Which fields a command uses, and their widths, differ per command, so each writes exactly
// its own. From +0x10 the commands on one track hold the driver's own argument block (YYSOUND.IRX's ST_* structs,
// config/iop/yysound_types.h), sent as it is: the request id the driver reports back, then the track (an effect voice
// or a sequence slot) and the file (a bank) where the command has them; the others are rebuilt when sent.

#include "game_functions.h"
#include "game_globals.h"
#include "sdk.h"

#include <cstddef>

namespace mm
{
    namespace
    {
        // SoundCmd.command, named as the driver (YYSOUND) names what mm_SoundCmd_Flush sends for them.
        enum : int32_t
        {
            kRetired = 0,
            kWaveOpen = 1,
            kWaveClose = 2,
            kWavePlay = 3,
            kWaveStop = 4,
            kWaveFade = 5,
            kWaveSetVolume = 6,
            kWaveSetTrackVolume = 7,
            kWaveSetPitch = 8,
            kMidiOpen = 9,
            kSqOpen = 10,
            kMidiClose = 11,
            kMidiPlay = 12,
            kMidiStop = 13,
            kMidiFade = 14,
            kMidiSetVolume = 15,
            kMidiSetTrackVolume = 16,
            kMidiSetTempo = 17,
            kSetCheckId = 18,
            kVoiceFile = 19,
            kVoicePlay = 20,
            kCopyJointSpu = 21,
            kClearJointSpu = 22,
            kCommand2 = 23,
            kSetLoadPause = 24,
        };

        // What the driver is sent to open files (YYSOUND's ST_WAVE_OPEN and ST_MIDI_OPEN).
        struct WaveOpenRequest
        {
            uint16_t id;               // +0x00
            uint8_t target;            // +0x02 the bank, track or slot
            uint8_t type;              // +0x03
            char hdPath[0x40];         // +0x04
            char bdPath[0x40];         // +0x44
        };
        struct MidiOpenRequest
        {
            uint16_t id;               // +0x00
            uint8_t target;            // +0x02
            char sqPath[0x40];         // +0x03
            char hdPath[0x40];         // +0x43
            char bdPath[0x40];         // +0x83
            uint8_t unk_C3;
            uint8_t unk_C4;
        };
        static_assert(offsetof(WaveOpenRequest, hdPath) == 4 && offsetof(WaveOpenRequest, bdPath) == 0x44 && offsetof(MidiOpenRequest, sqPath) == 3 &&
                      offsetof(MidiOpenRequest, hdPath) == 0x43 && offsetof(MidiOpenRequest, bdPath) == 0x83 && offsetof(MidiOpenRequest, unk_C4) == 0xC4);
        struct SqOpenArguments
        {
            GuestPtr<char> sqName;     // +0x00
            uint32_t slot;             // +0x04 its low byte is sent
            uint32_t id;               // +0x08 its low half is sent
        };
    }

    namespace
    {
        // The ring's entry `index`.
        GuestPtr<SoundCmd> entryAt(int32_t index) { return globals::soundCmds + index; }

        // Moves the write index on (wrapping at 256) and returns the old one, as the original does in v0.
        int advance(int32_t index)
        {
            const int32_t next = index + 1;
            globals::soundCmdIndex = next > 255 ? 0 : next;
            return index;
        }

        // The common start of most commands: the command, and the state and both words at +8/+0xC cleared.
        void begin(GuestPtr<SoundCmd> cmd, int32_t command)
        {
            cmd->command = command;
            cmd->sent = 0;
            cmd->openFile = 0;
            cmd->kept = 0;
        }

        // Commands with one value for a track (SoundCmdTrackValue): the track, the value `set` writes, the request id.
        template <typename Set>
        int trackCommand(int32_t command, uint8_t track, uint16_t id, Set set)
        {
            const int32_t index = globals::soundCmdIndex;
            const GuestPtr<SoundCmd> cmd = entryAt(index);
            begin(cmd, command);
            cmd->trackValue.track = track;
            set(cmd->trackValue);
            cmd->trackValue.id = id;
            return advance(index);
        }

        // Commands rebuilt when sent (SoundCmdPair): the target's low byte and the id's low half, each kept as a word.
        int pairCommand(int32_t command, uint32_t target, uint32_t id)
        {
            const int32_t index = globals::soundCmdIndex;
            const GuestPtr<SoundCmd> cmd = entryAt(index);
            cmd->command = command;
            cmd->sent = 0;
            cmd->openFile = 0;
            cmd->pair.target = target & 0xFFu;
            cmd->pair.id = id & 0xFFFFu;
            cmd->kept = 0;
            return advance(index);
        }
    }

    // Loads a wave bank: its HD and BD file names into bank `bank`; `id` is the request id.
    int SoundCmd_WaveOpen(uint32_t bank, uint32_t type, GuestPtr<char> hdName, GuestPtr<char> bdName, uint32_t id)
    {
        const int32_t index = globals::soundCmdIndex;
        const GuestPtr<SoundCmd> cmd = entryAt(index);
        cmd->command = kWaveOpen;
        cmd->sent = 0;
        cmd->openFile = bank & 0xFFu;
        cmd->waveOpen.hdName = hdName;
        cmd->waveOpen.bdName = bdName;
        cmd->waveOpen.id = id & 0xFFFFu;
        cmd->waveOpen.type = type & 0xFFu;
        cmd->kept = 0;
        return advance(index);
    }

    int SoundCmd_WaveClose(uint32_t bank, uint32_t id) { return pairCommand(kWaveClose, bank, id); }
    // Closes the sound bank set mm_Sound_ResetVoices opens (wave bank 0, file 0).
    int SoundCmd_WaveCloseBankSet() { return SoundCmd_WaveClose(0, 0); }

    // Plays sound `sound` of bank `bank` on an effect voice and marks the voice busy: with `program`, at `note` (60
    // plays it as recorded), `loop` times (0 until stopped). `kept` (+8, not sent; nothing reads it) is 1 for a voice
    // kept until stopped.
    int SoundCmd_WavePlay(uint32_t voice, uint8_t bank, uint16_t sound, uint8_t program, uint8_t note, uint8_t loop, int kept, uint16_t id)
    {
        const int32_t index = globals::soundCmdIndex;
        const GuestPtr<SoundCmd> cmd = entryAt(index);
        cmd->command = kWavePlay;
        cmd->sent = 0;
        cmd->openFile = 0;
        cmd->kept = kept;
        SoundCmdWavePlay &play = cmd->wavePlay;
        play.track = static_cast<uint8_t>(voice);
        play.file = bank;
        play.program = program;
        play.note = note;
        play.loop = loop;
        play.id = id;
        play.sound = sound;
        globals::soundVoicesQueued |= 1u << (voice & 31u);
        return advance(index);
    }

    int SoundCmd_WaveStop(uint32_t voice, uint32_t id) { return pairCommand(kWaveStop, voice, id); }

    int SoundCmd_WaveFade(uint8_t voice, uint16_t leftGoal, uint16_t rightGoal, uint16_t leftStep, uint16_t rightStep, uint16_t id)
    {
        const int32_t index = globals::soundCmdIndex;
        const GuestPtr<SoundCmd> cmd = entryAt(index);
        begin(cmd, 5);
        SoundCmdWaveFade &fade = cmd->waveFade;
        fade.track = voice;
        fade.leftGoal = leftGoal;
        fade.rightGoal = rightGoal;
        fade.leftStep = leftStep;
        fade.rightStep = rightStep;
        fade.id = id;
        return advance(index);
    }

    int SoundCmd_WaveSetVolume(uint8_t voice, int left, int right, uint16_t id)
    {
        const int32_t index = globals::soundCmdIndex;
        const GuestPtr<SoundCmd> cmd = entryAt(index);
        begin(cmd, 6);
        cmd->waveVolume.track = voice;
        cmd->waveVolume.left = left;
        cmd->waveVolume.right = right;
        cmd->waveVolume.id = id;
        return advance(index);
    }

    int SoundCmd_WaveSetTrackVolume(uint8_t voice, int volume, uint16_t id)
    {
        return trackCommand(7, voice, id, [&](SoundCmdTrackValue &value) { value.volume = volume; });
    }

    int SoundCmd_WaveSetPitch(uint8_t voice, uint16_t pitch, uint16_t id)
    {
        return trackCommand(8, voice, id, [&](SoundCmdTrackValue &value) { value.pitch = pitch; });
    }

    // Loads a sound bank: SQ, HD and BD file names into slot `slot`; `id` is the request id.
    int SoundCmd_MidiOpen(uint32_t slot, GuestPtr<char> sqName, GuestPtr<char> hdName, GuestPtr<char> bdName, uint32_t id)
    {
        const int32_t index = globals::soundCmdIndex;
        const GuestPtr<SoundCmd> cmd = entryAt(index);
        cmd->command = kMidiOpen;
        cmd->sent = 0;
        cmd->openFile = slot & 0xFFu;
        cmd->midiOpen.sqName = sqName;
        cmd->midiOpen.hdName = hdName;
        cmd->midiOpen.bdName = bdName;
        cmd->midiOpen.id = id & 0xFFFFu;
        cmd->kept = 0;
        return advance(index);
    }

    int SoundCmd_MidiClose(uint32_t slot, uint32_t id) { return pairCommand(kMidiClose, slot, id); }

    // Plays the sequence of bank `file` (opened by SoundCmd_MidiOpen) in slot `slot`, `loop` times (0 until stopped),
    // and marks the slot busy; `kept` as for SoundCmd_WavePlay.
    int SoundCmd_MidiPlay(uint32_t slot, uint8_t file, uint8_t loop, int kept, uint16_t id)
    {
        const int32_t index = globals::soundCmdIndex;
        const GuestPtr<SoundCmd> cmd = entryAt(index);
        cmd->command = kMidiPlay;
        cmd->sent = 0;
        cmd->openFile = 0;
        cmd->kept = kept;
        cmd->midiPlay.track = static_cast<uint8_t>(slot);
        cmd->midiPlay.file = file;
        cmd->midiPlay.loop = loop;
        cmd->midiPlay.id = id;
        globals::soundSlotsQueued |= 1u << (slot & 31u);
        return advance(index);
    }

    int SoundCmd_MidiStop(uint32_t voice, uint32_t id) { return pairCommand(kMidiStop, voice, id); }

    int SoundCmd_MidiFade(uint8_t voice, uint16_t target, uint16_t time, uint16_t id)
    {
        const int32_t index = globals::soundCmdIndex;
        const GuestPtr<SoundCmd> cmd = entryAt(index);
        begin(cmd, 0xE);
        cmd->midiFade.track = voice;
        cmd->midiFade.goal = target;
        cmd->midiFade.step = time;
        cmd->midiFade.id = id;
        return advance(index);
    }

    int SoundCmd_MidiSetVolume(uint8_t voice, int volume, uint16_t id)
    {
        return trackCommand(0xF, voice, id, [&](SoundCmdTrackValue &value) { value.volume = volume; });
    }

    int SoundCmd_MidiSetTrackVolume(uint8_t voice, int volume, uint16_t id)
    {
        return trackCommand(0x10, voice, id, [&](SoundCmdTrackValue &value) { value.volume = volume; });
    }

    int SoundCmd_MidiSetTempo(uint8_t voice, uint16_t tempo, uint16_t id)
    {
        return trackCommand(0x11, voice, id, [&](SoundCmdTrackValue &value) { value.tempo = tempo; });
    }

    // Tells the driver the disc is busy (1) or free (0); only the command and that word are written.
    int SoundCmd_SetLoadPause(uint32_t busy)
    {
        const int32_t index = globals::soundCmdIndex;
        const GuestPtr<SoundCmd> cmd = entryAt(index);
        cmd->command = kSetLoadPause;
        cmd->loadPause = busy & 0xFFu;
        return advance(index);
    }

    // Removes the WavePlay commands (3) not yet sent from the ring, moving the later entries up over them, and sets
    // the write index after the last one kept. It matches the voice against byte 3 of the command word, which is
    // 0 for every command, rather than the voice byte (wavePlay.track): called with 0, it drops every queued WavePlay.
    void SoundCmd_CancelWavePlay(char voice)
    {
        const int32_t end = globals::soundCmdIndex;
        int32_t kept = globals::soundCmdSent;
        for (int32_t index = kept; index != end;)
        {
            const GuestPtr<SoundCmd> cmd = entryAt(index);
            const uint8_t commandByte3 = static_cast<uint8_t>(static_cast<uint32_t>(cmd->command) >> 24);
            const bool cancel = cmd->command == 3 && commandByte3 == static_cast<uint8_t>(voice);
            if (!cancel)
            {
                if (kept != index)
                    *entryAt(kept) = *cmd;
                if (!(++kept < 256))
                    kept = 0;
            }
            if (!(++index < 256))
                index = 0;
        }
        globals::soundCmdIndex = kept;
    }

    PORT_FN(SoundCmd_WaveOpen);
    PORT_FN(SoundCmd_WaveClose);
    PORT_FN(SoundCmd_WaveCloseBankSet);
    PORT_FN(SoundCmd_WavePlay);
    PORT_FN(SoundCmd_WaveStop);
    PORT_FN(SoundCmd_WaveFade);
    PORT_FN(SoundCmd_WaveSetVolume);
    PORT_FN(SoundCmd_WaveSetTrackVolume);
    PORT_FN(SoundCmd_WaveSetPitch);
    PORT_FN(SoundCmd_MidiOpen);
    PORT_FN(SoundCmd_MidiClose);
    PORT_FN(SoundCmd_MidiPlay);
    PORT_FN(SoundCmd_MidiStop);
    PORT_FN(SoundCmd_MidiFade);
    PORT_FN(SoundCmd_MidiSetVolume);
    PORT_FN(SoundCmd_MidiSetTrackVolume);
    PORT_FN(SoundCmd_MidiSetTempo);
    PORT_FN(SoundCmd_SetLoadPause);
    PORT_FN(SoundCmd_CancelWavePlay);

    // Sends the queued sound commands to the IOP driver, one per call and only while the RPC client is idle. The bits
    // the driver's status block (SoundStatus at 0x20B7C0) reports in use, sequence slots (midiPlaying), wave voices
    // (wavePlaying) and the tracks spoken voices use (speechTracks), leave the queued masks (the driver has taken those
    // commands); with the queue empty the counters restart (and the masks clear, unless the driver reports itself
    // busy). A command is a SoundCmd entry of the ring (the next to send is 0x1BDD48 and the next free 0x1BDD44): a sent
    // one waits for the driver's reply word (0x20B800) and is then retired; a new one is copied (or, for the commands
    // with names, built with the path prefixes of 0x1B9D50 to 0x1B9DB0 and ".." at 0x1B9D68) into the send buffer at
    // 0x20B6C0 and called as RPC function 0x1001 to 0x3001 (command 0x17: function 2). None of the queue functions
    // above writes commands 10 or 0x12 to 0x17; their arguments are read as words from +0x10. With 192 commands or more
    // waiting, the ring is compacted to the commands that must not be lost (1, 2, 4, 5, 7, 9 to 0x10, 0x17 and 0x18) with
    // a log line, and a second line says when it is still that full.
    void SoundCmd_Flush()
    {
        const auto waiting = [&]() {
            int32_t count = globals::soundCmdIndex - globals::soundCmdSent;
            if (count < 0)
                count += 0x100;
            return count;
        };
        sdk::FlushCache(0);
        const uint32_t slots = globals::soundSlotsQueued, voices = globals::soundVoicesQueued, speech = globals::soundSpeechQueued;
        const GuestPtr<SoundStatus> status{globals::soundStatus};
        globals::soundSlotsQueued = slots & (slots ^ status->midiPlaying);
        globals::soundSpeechQueued = speech & (speech ^ status->speechTracks);
        globals::soundVoicesQueued = voices & (voices ^ status->wavePlaying);
        if (globals::soundCmdSent == globals::soundCmdIndex)
        {
            const bool driverBusy = status->busy != 0;
            globals::soundCmdIndex = 0;
            globals::soundCmdSent = 0;
            if (driverBusy)
                return;
            globals::soundVoicesQueued = 0;
            globals::soundSlotsQueued = 0;
            globals::soundSpeechQueued = 0;
            return;
        }
        if (sdk::sceSifCheckStatRpc(globals::soundRpcClient) == 0)
        {
            const GuestPtr<SoundCmd> cmd = entryAt(globals::soundCmdSent);
            if (cmd->sent != 0)
            {
                sdk::FlushCache(0);
                if (*globals::soundRpcReply != 0)
                {
                    cmd->command = kRetired;
                    cmd->sent = 0;
                    ++globals::soundCmdSent;
                    if (globals::soundCmdSent > 255)
                        globals::soundCmdSent = 0;
                }
            }
            else
            {
                const GuestPtr<uint8_t> args = cmd.field(&SoundCmd::args);
                const auto call = [&](int number) {
                    sdk::FlushCache(0);
                    sdk::FlushCache(0);
                    sdk::sceSifCallRpc(globals::soundRpcClient, number, 1, globals::soundRpcSend, 0x100, globals::soundRpcReply,
                                       64, 0u, 0u);
                };
                const auto copyArguments = [&](uint32_t bytes, int number) {
                    sdk::memcpy(globals::soundRpcSend, args, bytes);
                    call(number);
                };
                const GuestPtr<WaveOpenRequest> wave = globals::soundRpcSend.as<WaveOpenRequest>();
                const GuestPtr<MidiOpenRequest> midi = globals::soundRpcSend.as<MidiOpenRequest>();
                // A track or a file and the request's id, from a SoundCmdPair: every request begins with them.
                const auto sendPair = [&](int number) {
                    wave->target = static_cast<uint8_t>(cmd->pair.target);
                    wave->id = static_cast<uint16_t>(cmd->pair.id);
                    call(number);
                };
                // A path: the folder, the file's name, then ";1".
                const auto path = [](char (&out)[0x40], GuestPtr<char> folder, GuestPtr<char> name) {
                    const GuestPtr<char> at = GuestPtr<char>::of(out[0]);
                    sdk::strcpy(at, folder);
                    sdk::strcat(at, name);
                    sdk::strcat(at, globals::kSoundPathVersion);
                };
                switch (cmd->command)
                {
                case kWaveOpen:
                    path(wave->hdPath, globals::kSoundPathRoot, cmd->waveOpen.hdName);
                    path(wave->bdPath, globals::kSoundPathRoot, cmd->waveOpen.bdName);
                    wave->target = static_cast<uint8_t>(cmd->openFile);
                    wave->id = static_cast<uint16_t>(cmd->waveOpen.id);
                    wave->type = static_cast<uint8_t>(cmd->waveOpen.type);
                    call(0x2001);
                    break;
                case kWaveClose:
                    sendPair(0x2003);
                    break;
                case kWavePlay:
                    copyArguments(10, 0x2010);
                    break;
                case kWaveStop:
                    sendPair(0x2011);
                    break;
                case kWaveFade:
                    copyArguments(12, 0x2021);
                    break;
                case kWaveSetVolume:
                    copyArguments(12, 0x2020);
                    break;
                case kWaveSetTrackVolume:
                    copyArguments(8, 0x2025);
                    break;
                case kWaveSetPitch:
                    copyArguments(6, 0x2022);
                    break;
                case kMidiOpen:
                    path(midi->sqPath, globals::kSoundPathSq, cmd->midiOpen.sqName);
                    path(midi->hdPath, globals::kSoundPathHd, cmd->midiOpen.hdName);
                    path(midi->bdPath, globals::kSoundPathBd, cmd->midiOpen.bdName);
                    midi->target = static_cast<uint8_t>(cmd->openFile);
                    midi->unk_C4 = 0;
                    midi->id = static_cast<uint16_t>(cmd->midiOpen.id);
                    call(0x1001);
                    break;
                case kSqOpen:
                    path(midi->sqPath, globals::kSoundPathSq, args.as<SqOpenArguments>()->sqName);
                    midi->hdPath[0] = static_cast<char>(args.as<SqOpenArguments>()->slot); // the byte after the one path
                    midi->id = static_cast<uint16_t>(args.as<SqOpenArguments>()->id);
                    call(0x2002);
                    break;
                case kMidiClose:
                    sendPair(0x1003);
                    break;
                case kMidiPlay:
                    copyArguments(6, 0x1010);
                    break;
                case kMidiStop:
                    sendPair(0x1011);
                    break;
                case kMidiFade:
                    copyArguments(8, 0x1021);
                    break;
                case kMidiSetVolume:
                    copyArguments(8, 0x1020);
                    break;
                case kMidiSetTrackVolume:
                    copyArguments(8, 0x1025);
                    break;
                case kMidiSetTempo:
                    copyArguments(6, 0x1026);
                    break;
                case kSetCheckId:
                    wave->id = *args.as<uint16_t>();
                    call(0x3000);
                    break;
                case kVoiceFile:
                    copyArguments(3, 0x2100);
                    break;
                case kVoicePlay:
                    copyArguments(0xC6, 0x2101);
                    break;
                case kCopyJointSpu:
                    copyArguments(6, 0x2200);
                    break;
                case kClearJointSpu:
                    copyArguments(6, 0x2201);
                    break;
                case kCommand2:
                    globals::soundRpcSend[0] = args[0];
                    call(2);
                    break;
                case kSetLoadPause:
                    globals::soundRpcSend[0] = static_cast<uint8_t>(cmd->loadPause);
                    call(0x3001);
                    break;
                default:
                    break;
                }
                entryAt(globals::soundCmdSent)->sent = 1;
            }
        }
        if (waiting() >= 192)
        {
            sdk::printf(globals::kSoundTextUrgentCut);
            const int32_t start = globals::soundCmdSent;
            int32_t read = start, write = start;
            while (read != globals::soundCmdIndex)
            {
                const GuestPtr<SoundCmd> from = entryAt(read);
                const uint32_t command = from->command;
                if (command == 1 || command == 2 || command - 4u < 2u || command == 0x18 || command == 7 || command - 9u < 8u ||
                    command == 0x17)
                {
                    if (write != read)
                        *entryAt(write) = *from;
                    ++write;
                    if (write > 255)
                        write = 0;
                }
                ++read;
                if (read > 255)
                    read = 0;
            }
            int32_t kept = write - start;
            if (kept < 0)
                kept += 0x100;
            globals::soundCmdIndex = write;
            sdk::printf(globals::kSoundTextNumber, kept);
        }
        if (waiting() >= 192)
            sdk::printf(globals::kSoundTextManyRequests);
    }

    PORT_FN(SoundCmd_Flush);
}
