#pragma once

// UNPACKs put off. A model's vertices come as four UNPACKs, each into every fourth qword of the batch: position and normal
// (V4-16), colour (V4-8), texture coordinates (V2-32, with Q from ROW). When the strip they make is put off for the GPU
// (render_vu1.h StripJob) it takes them as they are, 28 bytes a vertex rather than 64, and nothing else ever reads them: so
// the renderer's VIF1 keeps such UNPACKs aside, in order, and does them only when something is about to look at that memory.
// What VU1 memory holds for whoever reads it is always what the hardware would have there.

#include "render_vif_unpack.h"
#include "render_vu1.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>

namespace mm::render
{
    class LateUnpacks
    {
    public:
        // Whether this UNPACK is of the kind put off: every fourth qword written, from the data alone (no STMOD), not past the end
        // of VU1 memory.
        static bool takes(const unpack::Job &job, uint32_t vl, uint32_t mode)
        {
            return job.cl == 4 && job.wl == 1 && mode == 0 && vl != 3 && job.sourceVectors == job.count && last(job) < kVuQwords;
        }

        // `job` put off, its data where it lies. Those before it that it writes over whole are dropped.
        void add(VuMemory &memory, const unpack::Job &job, uint32_t vn, uint32_t vl)
        {
            uint32_t lanes = 0xF; // those it writes
            if (job.masked)
                for (uint32_t lane = 0; lane < 4; ++lane)
                    if (((job.mask >> (2 * lane)) & 3u) == 3u)
                        lanes &= ~(1u << lane);
            m_count = static_cast<uint32_t>(std::remove_if(m_late, m_late + m_count, [&](const Late &old) {
                                                return old.job.address == job.address && old.job.count <= job.count && (old.lanes & ~lanes) == 0;
                                            }) - m_late);
            if (m_count == std::size(m_late)) // no room: the first of them done
            {
                done(memory, m_late[0]);
                std::move(m_late + 1, m_late + m_count, m_late);
                --m_count;
            }
            Late &late = m_late[m_count++];
            late.job = job;
            late.vn = vn, late.vl = vl, late.lanes = lanes;
            std::copy(job.row, job.row + 4, late.row);
            std::copy(job.col, job.col + 4, late.col);
        }

        bool empty() const { return m_count == 0; }
        // The lowest qword they write.
        uint32_t low() const
        {
            uint32_t low = kVuQwords;
            for (uint32_t i = 0; i < m_count; ++i)
                low = std::min(low, m_late[i].job.address);
            return low;
        }
        // Whether one of them writes among the qwords `first` to `end`, or between ones it writes there.
        bool touches(uint32_t first, uint32_t end) const
        {
            for (uint32_t i = 0; i < m_count; ++i)
                if (m_late[i].job.address <= end && last(m_late[i].job) >= first)
                    return true;
            return false;
        }
        // All of them done, in order.
        void settle(VuMemory &memory)
        {
            for (uint32_t i = 0; i < m_count; ++i)
                done(memory, m_late[i]);
            m_count = 0;
        }

        // The batch of `count` vertices at `base` as its four UNPACKs brought it, when all of it is put off and in the formats
        // the shader knows.
        bool batch(uint32_t base, uint32_t count, PackedBatch &out) const
        {
            const Late *fields[4] = {};
            for (uint32_t field = 0; field < 4; ++field)
                for (uint32_t i = 0; i < m_count; ++i)
                    if (const unpack::Job &job = m_late[i].job; job.address <= base + field + 4u * (count - 1u) && last(job) >= base + field &&
                                                                 (job.address - base - field) % 4u == 0)
                        fields[field] = job.address == base + field && job.count >= count ? &m_late[i] : nullptr; // the last to write there
            for (const Late *f : fields)
                if (f == nullptr)
                    return false;
            const auto whole = [](const Late &f, uint32_t vl) { return f.vn == 3 && f.vl == vl && !f.job.masked; };
            const Late &st = *fields[3];
            if (!whole(*fields[0], 1) || fields[0]->job.zeroExtend || !whole(*fields[1], 1) || fields[1]->job.zeroExtend || !whole(*fields[2], 2) ||
                st.vn != 1 || st.vl != 0 || !st.job.masked || (st.job.mask & 0x3Fu) != 0x10u) // S and T from the data, Q from ROW
                return false;
            out.position = fields[0]->job.data;
            out.normal = fields[1]->job.data;
            out.colour = fields[2]->job.data;
            out.st = st.job.data;
            out.q = st.row[2];
            out.signedColour = !fields[2]->job.zeroExtend;
            return true;
        }

    private:
        struct Late
        {
            unpack::Job job;
            uint32_t vn, vl, lanes;
            uint32_t row[4], col[4]; // as they were
        };
        static void done(VuMemory &memory, Late &late)
        {
            late.job.memory = memory.qword(0);
            late.job.row = late.row, late.job.col = late.col;
            unpack::general(late.job, late.vn, late.vl, 0);
        }
        static uint32_t last(const unpack::Job &job) { return job.address + 4u * (job.count - 1u); }

        Late m_late[16];
        uint32_t m_count = 0;
    };
}
