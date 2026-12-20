// The functions of the game's sound driver (YYSOUND, the module on the IOP) by the number the game calls them with
// (mm_SoundCmd_Flush sends them, iop/yysound.cpp answers them).

#pragma once

#include <cstdint>

namespace driver_command
{
    // Music: a sequence with its sound bank.
    inline constexpr uint32_t
        kMidiOpen = 0x1001,
        kMidiClose = 0x1003,
        kMidiPlay = 0x1010,
        kMidiStop = 0x1011,
        kMidiSetVolume = 0x1020,
        kMidiFade = 0x1021,
        kMidiSetTrackVolume = 0x1025,
        kMidiSetTempo = 0x1026;

    // Sounds, recorded speech, and the sound processor's memory.
    inline constexpr uint32_t
        kWaveOpen = 0x2001,
        kSqOpen = 0x2002,
        kWaveClose = 0x2003,
        kWavePlay = 0x2010,
        kWaveStop = 0x2011,
        kWaveSetVolume = 0x2020,
        kWaveFade = 0x2021,
        kWaveSetPitch = 0x2022,
        kWaveSetTrackVolume = 0x2025,
        kVoiceFile = 0x2100,
        kVoicePlay = 0x2101,
        kCopyJointSpu = 0x2200,
        kClearJointSpu = 0x2201;

    // The driver itself.
    inline constexpr uint32_t
        kSetCheckId = 0x3000,
        kSetLoadPause = 0x3001;
}
