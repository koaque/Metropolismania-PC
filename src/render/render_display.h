// Whether the display follows the game (frame_rate = auto, docs/RENDERER.md "Any frame rate"). A display with adaptive sync
// (FreeSync, G-Sync, VRR) refreshes when a picture is presented, as long as they come no faster than it can: then pictures belong
// just under its rate, and each is shown whole the moment it is there. Any other refreshes in a rhythm of its own, and there
// pictures a little above its rate keep what it shows newest.
//
// No interface of Windows says which it is while a game runs: a display may have it switched off, or not take it for a window. So
// it is measured: with the pictures 2% under the display's rate, its refreshes are counted, and they come as often as the
// pictures or as often as ever.

#pragma once

#include <cstdint>
#include <memory>

namespace mm::render
{
    class DisplaySync
    {
    public:
        // Once a present, on the window thread, while pictures are shown at `rate` (under the display's `hz`) or, once it is known
        // that the display does not follow, above it. Starts over when the window goes to another display or in or out of fullscreen.
        void step(double hz, double rate, double now);
        // Whether the display keeps its own rhythm. False until that is measured, and where it cannot be.
        bool keepsOwnRhythm() const { return m_state == State::Own; }

    private:
        enum class State
        {
            Unknown,
            Follows,
            Own,
        };
        // One count of refreshes, on a thread of its own: shared with it, since waiting for one has no end when a display goes off.
        struct Count;

        State m_state = State::Unknown;
        std::shared_ptr<Count> m_count;
        uint64_t m_window = 0;      // the display and the kind of window, as of the last step
        double m_since = 0.0;       // when the pictures began to come as they do
        double m_hz = 0.0, m_rate = 0.0;
        double m_countFrom = 0.0;
        uint32_t m_presents = 0;    // since m_countFrom
    };
}
