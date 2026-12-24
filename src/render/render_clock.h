// When pictures are shown (frame_rate in the settings, docs/RENDERER.md "Any frame rate"). The game makes its frames at its own
// 59.94 a second; the window thread shows pictures on a clock of its own, each at some moment between two of those frames.
//
// Every frame carries the vertical blank its list went out after. That is its place on the game's timeline: an even one, whatever
// a frame took to be made. A picture due at time `due` shows the timeline `delay` earlier: far enough back that the frame after
// that moment is there already, and no farther. A frame is there once it is made, which takes it some milliseconds from its
// blank (its lateness), so the delay is a frame's length plus the lateness of late, and follows it slowly enough not to be seen.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace mm::render
{
    class PictureClock
    {
    public:
        // `period`: from one vertical blank to the next, in seconds.
        void setPeriod(double period) { m_period = period; }

        // The next frame in order: its blank by number and by the clock, and when it was made (seconds, any origin). Its place on the
        // timeline. A blank is noted a little late at times, never early, so the timeline goes on from the frame before by whole
        // periods and only creeps later, while a blank noted earlier than that sets it back at once.
        double place(uint64_t tick, double blank, double made)
        {
            if (m_any && tick >= m_tick && tick - m_tick < kGap)
            {
                const double expected = m_blank + static_cast<double>(tick - m_tick) * m_period;
                const double off = blank - expected;
                if (std::fabs(off) < 0.05)
                    blank = off < 0.0 ? expected + off * 0.5 : expected + std::min(off, m_period * kCreep);
                else
                    restart();
            }
            else
                restart();
            m_any = true;
            m_tick = tick;
            m_blank = blank;
            m_late[m_count++ % m_late.size()] = std::clamp(made - blank, 0.0, 2.0 * m_period);
            return blank;
        }

        // The moment of the timeline a picture due at `due` shows. Called once a picture, in order.
        double moment(double due)
        {
            const double wanted = std::min(m_period + lateness(), kMostDelay * m_period);
            if (m_delay == 0.0)
                m_delay = wanted;
            else
            {
                // later by at most a twentieth of the time gone by, sooner by a hundredth
                const double gone = std::clamp(due - m_due, 0.0, m_period);
                m_delay += std::clamp(wanted - m_delay, -0.01 * gone, 0.05 * gone);
            }
            m_due = due;
            return due - m_delay;
        }

        double delay() const { return m_delay; }

    private:
        static constexpr uint64_t kGap = 8;          // blanks without a frame after which the timeline starts anew
        static constexpr double kCreep = 0.002;      // of a period: how much later the timeline moves a frame, at most
        static constexpr double kMostDelay = 2.0;    // periods

        void restart()
        {
            m_count = 0;
            m_delay = 0.0;
        }
        // How late frames have been lately: nearly the latest of the last 64 (one in sixteen may be later).
        double lateness() const
        {
            const size_t n = std::min(m_count, m_late.size());
            if (n == 0)
                return 0.0;
            std::array<double, 64> sorted = m_late;
            const size_t at = n - 1 - n / 16;
            std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(at), sorted.begin() + static_cast<std::ptrdiff_t>(n));
            return sorted[at];
        }

        double m_period = 1.001 / 60.0;
        bool m_any = false;
        uint64_t m_tick = 0;
        double m_blank = 0.0, m_due = 0.0, m_delay = 0.0;
        std::array<double, 64> m_late{};
        size_t m_count = 0;
    };
}
