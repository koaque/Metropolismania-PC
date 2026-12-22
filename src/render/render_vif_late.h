#pragma once

// UNPACKs put off. A model's vertices come as four UNPACKs, each into every fourth qword of the batch: position and normal
// (V4-16), colour (V4-8), texture coordinates (V2-32, with Q from ROW). When the strip they make is put off for the GPU
// (render_vu1.h StripJob) it takes them as they are, 28 bytes a vertex rather than 64, and nothing else ever reads them: so
// the renderer's VIF1 keeps such UNPACKs aside, in order, and does them only when something is about to look at that memory.
// What VU1 memory holds for whoever reads it is always what the hardware would have there.
//
// A mesh drawn whole (render_mesh.h) would have filled the same memory with each of its batches in turn: it is kept here in
// their place, and of thousands of batches only those are laid out whose qwords no later one writes over.

#include "render_mesh.h"
#include "render_vif_unpack.h"
#include "render_vu1.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <vector>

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
            if (m_count == std::size(m_late) && !m_meshes.empty())
                settle(memory);
            if (m_count == std::size(m_late)) // no room: the first of them done
            {
                done(memory, m_late[0]);
                std::move(m_late + 1, m_late + m_count, m_late);
                --m_count;
            }
            Late &late = m_late[m_count++];
            late.job = job;
            late.vn = vn, late.vl = vl, late.lanes = lanes, late.order = m_order++;
            std::copy(job.row, job.row + 4, late.row);
            std::copy(job.col, job.col + 4, late.col);
        }

        // The place of VU1 memory each of a mesh's batches goes to: VIF1's TOPS, then its two buffers in turn.
        struct Buffers
        {
            uint32_t tops = 0, base = 0, offset = 0;
            bool second = false; // DBF
            uint32_t top(uint32_t batch) const
            {
                if (batch == 0)
                    return tops & 0x3FFu;
                return (((batch & 1u) != 0) == second ? base : base + offset) & 0x3FFu;
            }
            uint32_t low() const { return std::min({top(0), top(1), top(2)}); }
            uint32_t high() const { return std::max({top(0), top(1), top(2)}); }
        };
        // `mesh`, drawn from its own copy of the data, as if its batches had been unpacked there.
        void add(const Mesh &mesh, const Buffers &buffers)
        {
            m_meshes.push_back({&mesh, buffers, m_order++});
            m_meshLow = std::min(m_meshLow, buffers.low());
            m_meshHigh = std::max(m_meshHigh, buffers.high() + 1u + 4u * mesh.most);
        }

        bool empty() const { return m_count == 0 && m_meshes.empty(); }
        // The lowest qword they write.
        uint32_t low() const
        {
            uint32_t low = m_meshLow;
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
            return !m_meshes.empty() && m_meshLow <= end && m_meshHigh >= first;
        }
        // All of them done, in order.
        void settle(VuMemory &memory)
        {
            if (m_meshes.empty())
            {
                for (uint32_t i = 0; i < m_count; ++i)
                    done(memory, m_late[i]);
                m_count = 0;
                return;
            }
            // From the last batch of the last mesh back: the one needed when it reaches further than every later one at the same
            // place. S and T apart, since an untextured batch leaves them as they were.
            struct Reach
            {
                uint32_t top, plain, textured;
            } reach[8];
            uint32_t places = 0;
            const auto reachAt = [&](uint32_t top) -> Reach * {
                for (uint32_t i = 0; i < places; ++i)
                    if (reach[i].top == top)
                        return &reach[i];
                if (places == std::size(reach))
                    return nullptr;
                reach[places] = {top, 0, 0};
                return &reach[places++];
            };
            m_needed.clear();
            for (size_t m = m_meshes.size(); m-- > 0;)
            {
                const LateMesh &late = m_meshes[m];
                bool within = true; // all of the mesh within what later ones reach
                for (uint32_t batch = 0; batch < 3 && within; ++batch)
                    if (const Reach *r = reachAt(late.buffers.top(batch)); r == nullptr || std::min(r->plain, r->textured) < late.mesh->most)
                        within = false;
                if (within)
                    continue;
                for (uint32_t b = static_cast<uint32_t>(late.mesh->batches.size()); b-- > 0;)
                {
                    const MeshBatch &batch = late.mesh->batches[b];
                    Reach *r = reachAt(late.buffers.top(b));
                    if (r != nullptr && batch.brought <= r->plain && (!batch.textured || batch.brought <= r->textured))
                        continue;
                    m_needed.push_back({static_cast<uint32_t>(m), b});
                    if (r == nullptr)
                        continue;
                    r->plain = std::max(r->plain, batch.brought);
                    if (batch.textured)
                        r->textured = std::max(r->textured, batch.brought);
                }
            }
            // Then those, first to last, the UNPACKs among them in their place.
            uint32_t next = 0;
            for (size_t n = m_needed.size(); n-- > 0;)
            {
                const LateMesh &late = m_meshes[m_needed[n].first];
                while (next < m_count && m_late[next].order < late.order)
                    done(memory, m_late[next++]);
                layOut(memory, late.buffers.top(m_needed[n].second), *late.mesh, late.mesh->batches[m_needed[n].second]);
            }
            while (next < m_count)
                done(memory, m_late[next++]);
            m_count = 0;
            m_meshes.clear();
            m_meshLow = kVuQwords, m_meshHigh = 0;
            m_order = 0;
        }
        // Every one of them done in order, for a check of settle().
        void settleAll(VuMemory &memory)
        {
            uint32_t next = 0;
            for (const LateMesh &late : m_meshes)
            {
                while (next < m_count && m_late[next].order < late.order)
                    done(memory, m_late[next++]);
                for (uint32_t b = 0; b < late.mesh->batches.size(); ++b)
                    layOut(memory, late.buffers.top(b), *late.mesh, late.mesh->batches[b]);
            }
            while (next < m_count)
                done(memory, m_late[next++]);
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
                if (f == nullptr || (!m_meshes.empty() && f->order < m_meshes.back().order))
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
            uint32_t vn, vl, lanes, order;
            uint32_t row[4], col[4]; // as they were
        };
        static void done(VuMemory &memory, Late &late)
        {
            late.job.memory = memory.qword(0);
            late.job.row = late.row, late.job.col = late.col;
            unpack::general(late.job, late.vn, late.vl, 0);
        }
        struct LateMesh
        {
            const Mesh *mesh;
            Buffers buffers;
            uint32_t order;
        };
        // A mesh's batch as its UNPACKs leave it at `top`.
        static void layOut(VuMemory &memory, uint32_t top, const Mesh &mesh, const MeshBatch &batch)
        {
            std::memcpy(memory.qword(top), batch.header, 16);
            std::memcpy(memory.qword(top + 1), batch.header + 4, 16);
            const uint8_t *const stream = mesh.stream.data();
            const uint8_t *position = stream + batch.from[0], *normal = stream + batch.from[1], *colour = stream + batch.from[2], *st = stream + batch.from[3];
            const auto shorts = [](const uint8_t *from, uint32_t *to) {
                int16_t four[4];
                std::memcpy(four, from, sizeof(four));
                for (int i = 0; i < 4; ++i)
                    to[i] = static_cast<uint32_t>(static_cast<int32_t>(four[i]));
            };
            for (uint32_t j = 0; j < batch.brought; ++j)
            {
                const uint32_t at = top + 2u + 4u * j;
                shorts(position + 8u * j, memory.qword(at));
                shorts(normal + 8u * j, memory.qword(at + 1u));
                for (uint32_t i = 0; i < 4; ++i)
                    memory.qword(at + 2u)[i] = batch.signedColour ? static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(colour[4u * j + i]))) : colour[4u * j + i];
                if (!batch.textured)
                    continue;
                uint32_t *const last = memory.qword(at + 3u);
                std::memcpy(last, st + 8u * j, 8);
                last[2] = batch.q, last[3] = batch.w;
            }
        }
        static uint32_t last(const unpack::Job &job) { return job.address + 4u * (job.count - 1u); }

        Late m_late[16];
        uint32_t m_count = 0;
        std::vector<LateMesh> m_meshes;
        uint32_t m_meshLow = kVuQwords, m_meshHigh = 0;
        uint32_t m_order = 0;
        std::vector<std::pair<uint32_t, uint32_t>> m_needed; // settle()'s: mesh, batch
    };
}
