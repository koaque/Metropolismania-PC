// The game's models as the renderer keeps them. See render_mesh.h.

#include "render_mesh.h"

#include "render_vu1.h"

#include "runtime/ps2_guest_snapshot.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <utility>

namespace mm::render
{
    namespace
    {
        constexpr uint32_t kRamBytes = 32u << 20;
        constexpr uint32_t kPage = static_cast<uint32_t>(ps2x::snapshot::kPageBytes);

        uint32_t wordAt(const std::vector<uint8_t> &bytes, size_t at)
        {
            uint32_t w;
            std::memcpy(&w, bytes.data() + at, 4);
            return w;
        }
    }

    // The stream's VIF codes, one after the other. Anything but what the game's meshes are made of ends it: STCYCL, STMASK, STROW,
    // DIRECT, the flushes, an MSCNT, and the UNPACKs of a batch: its header (V4-32, two qwords at TOPS), then into every fourth
    // qword after it positions and normals (V4-16, signed), colours (V4-8) and, for a textured one, S and T (V2-32 with Z and W
    // from ROW).
    bool readMesh(Mesh &mesh)
    {
        const std::vector<uint8_t> &s = mesh.stream;
        mesh.vertices.clear();
        mesh.batches.clear();
        mesh.parts.clear();
        MeshBatch batch;
        uint32_t have = 0;       // the batch's UNPACKs met: 1 header, 2 position, 4 normal, 8 colour, 16 S and T
        uint32_t vectors = 0;    // vertices each of them brings
        size_t from[5] = {};     // and where
        bool cycle = false;      // STCYCL met
        size_t pos = 0;
        while (pos + 4 <= s.size())
        {
            const uint32_t code = wordAt(s, pos);
            pos += 4;
            const uint32_t imm = code & 0xFFFF, num = (code >> 16) & 0xFF, cmd = (code >> 24) & 0x7F;
            if (cmd >= 0x60)
            {
                const uint32_t vn = (cmd >> 2) & 3, vl = cmd & 3, count = num != 0 ? num : 256;
                const bool masked = (cmd & 0x10) != 0;
                if (!cycle || vl == 3)
                    return false;
                const size_t bytes = (static_cast<size_t>(count) * (vn + 1) * ((32u >> vl) / 8u) + 3u) & ~static_cast<size_t>(3);
                if (pos + bytes > s.size())
                    return false;
                const uint32_t place = imm & 0x3FF, high = imm & 0xC000;
                uint32_t field = 5;
                if (mesh.cl == 1 && mesh.wl == 1)
                    field = !masked && vn == 3 && vl == 0 && count == 2 && place == 0 && high == 0x8000 ? 0 : 5;
                else if (mesh.cl == 4 && mesh.wl == 1)
                {
                    if (!masked && vn == 3 && vl == 1 && high == 0x8000 && (place == 2 || place == 3))
                        field = place - 1;
                    else if (!masked && vn == 3 && vl == 2 && (high & 0x8000) != 0 && place == 4)
                        field = 3, batch.signedColour = (high & 0x4000) == 0;
                    else if (masked && vn == 1 && vl == 0 && high == 0x8000 && place == 5 && mesh.setsMask && mesh.setsRow &&
                             (mesh.mask & 0xFFu) == 0x50u)
                        field = 4, batch.q = mesh.row[2], batch.w = mesh.row[3];
                }
                if (field == 5 || (have & (1u << field)) != 0 || (field >= 1 && (have & ~1u) != 0 && count != vectors) || (field >= 1 && have == 0))
                    return false;
                if (field >= 1)
                    vectors = count;
                have |= 1u << field;
                from[field] = pos;
                pos += bytes;
                continue;
            }
            switch (cmd)
            {
            case 0x00: // NOP
                if (code != 0 && num != 0)
                    return false; // a mark
                break;
            case 0x10: case 0x11: case 0x13: // FLUSHE, FLUSH, FLUSHA
                break;
            case 0x01: // STCYCL
                mesh.cl = imm & 0xFF, mesh.wl = (imm >> 8) & 0xFF;
                cycle = true;
                break;
            case 0x20: // STMASK
                if (pos + 4 > s.size() || have != 0)
                    return false;
                mesh.mask = wordAt(s, pos), mesh.setsMask = true;
                pos += 4;
                break;
            case 0x30: // STROW
                if (pos + 16 > s.size() || have != 0)
                    return false;
                std::memcpy(mesh.row, s.data() + pos, 16);
                mesh.setsRow = true;
                pos += 16;
                break;
            case 0x50: case 0x51: // DIRECT, DIRECTHL
            {
                pos = (pos + 15) & ~static_cast<size_t>(15);
                const size_t bytes = static_cast<size_t>(imm != 0 ? imm : 65536) * 16u;
                if (pos + bytes > s.size() || have != 0)
                    return false;
                mesh.parts.push_back({static_cast<uint32_t>(pos), static_cast<uint32_t>(bytes), static_cast<uint32_t>(mesh.batches.size()), 0});
                pos += bytes;
                break;
            }
            case 0x17: // MSCNT: the batch is whole
            {
                if ((have & 15u) != 15u)
                    return false;
                std::memcpy(batch.header, s.data() + from[0], sizeof(batch.header));
                const int32_t count = static_cast<int16_t>(batch.header[4]);
                if (count < 0 || count > static_cast<int32_t>(vectors)) // a strip reads its own vertices and no others
                    return false;
                batch.count = static_cast<uint32_t>(count);
                batch.brought = vectors;
                batch.textured = (have & 16u) != 0;
                // PRE and PRIM's TME (bit 4) in a tag's upper word
                constexpr uint32_t kPre = 1u << 14, kTextured = 1u << 19;
                if (!batch.textured && ((batch.header[1] & batch.header[5] & kPre) == 0 || ((batch.header[1] | batch.header[5]) & kTextured) != 0))
                    return false; // it would draw with whatever S and T an earlier batch left there
                batch.at = static_cast<uint32_t>(mesh.vertices.size());
                const size_t sizes[5] = {0, 8, 8, 4, 8};
                for (uint32_t field = 1; field < (batch.textured ? 5u : 4u); ++field)
                {
                    batch.from[field - 1] = static_cast<uint32_t>(from[field]);
                    mesh.vertices.insert(mesh.vertices.end(), s.begin() + static_cast<std::ptrdiff_t>(from[field]),
                                         s.begin() + static_cast<std::ptrdiff_t>(from[field] + sizes[field] * batch.count));
                }
                if (mesh.parts.empty())
                    mesh.parts.push_back({});
                if (mesh.batches.empty())
                    mesh.lowestColour = mesh.highestColour = batch.colour();
                mesh.lowestColour = std::min(mesh.lowestColour, batch.colour());
                mesh.highestColour = std::max(mesh.highestColour, batch.colour());
                mesh.most = std::max(mesh.most, batch.brought);
                ++mesh.parts.back().batches;
                mesh.batches.push_back(batch);
                batch = {};
                have = 0;
                break;
            }
            default:
                return false;
            }
        }
        return have == 0 && !mesh.batches.empty();
    }

    // Whether the chain at `address` starts as a mesh does: with a CNT that brings a material (FLUSHE, DIRECT) or a header. An
    // instance slot, a light set or a microcode packet does not.
    bool MeshCache::startsMesh(uint32_t address) const
    {
        address &= kRamBytes - 1u;
        if (address + 16u > kRamBytes)
            return false;
        uint32_t tag[4];
        std::memcpy(tag, m_rdram + address, 16);
        return ((tag[0] >> 28) & 7) == 1 && ((tag[2] == 0x11000000u && (tag[3] >> 24) == 0x50u) || (tag[2] == 0x01000101u && tag[3] == 0x6C028000u));
    }

    // The chain from `address` to its RET, as walkChain (render_native.cpp) copies one a frame list calls: each tag's upper half
    // after two NOPs, then its data. Only the tags a mesh has: CNT, REF, REFS.
    bool MeshCache::walk(uint32_t address, std::vector<uint8_t> &stream, std::vector<std::pair<uint32_t, uint32_t>> &ranges) const
    {
        stream.clear();
        ranges.clear();
        for (int tags = 0; tags < 4096; ++tags)
        {
            address &= kRamBytes - 1u;
            if (address + 16u > kRamBytes)
                return false;
            uint32_t tag[4];
            std::memcpy(tag, m_rdram + address, 16);
            const uint32_t qwc = tag[0] & 0xFFFF, id = (tag[0] >> 28) & 7;
            if (id != 1 && id != 3 && id != 4 && !(id == 6 && qwc == 0))
                return false;
            const uint32_t data = id == 1 || id == 6 ? address + 16u : tag[1] & (kRamBytes - 1u) & ~15u;
            if (data + qwc * 16u > kRamBytes)
                return false;
            const uint8_t *upper = m_rdram + address + 8;
            stream.insert(stream.end(), 8, 0);
            stream.insert(stream.end(), upper, upper + 8);
            stream.insert(stream.end(), m_rdram + data, m_rdram + data + qwc * 16u);
            ranges.push_back({address, 16u});
            if (qwc != 0)
                ranges.push_back({data, qwc * 16u});
            if (id == 6)
                return true;
            address += 16u + (id == 1 ? qwc * 16u : 0u);
        }
        return false;
    }

    bool MeshCache::begin(uint8_t *rdram)
    {
        if (!ps2x::snapshot::watches() || rdram == nullptr)
            return false;
        m_rdram = rdram;
        ++m_transfer;
        if (m_watched.empty())
        {
            m_watched.assign(kRamBytes / kPage, 0);
            m_writtenAt.assign(kRamBytes / kPage, 0);
        }
        // Most of what was written since is no mesh's, and stays reported (forgetting it would cost a fault a page a frame); a
        // watched page is asked again by itself, and forgotten with that.
        m_pages.clear();
        if (!ps2x::snapshot::writtenPages(rdram, kRamBytes / kPage, false, m_pages))
            return false;
        const size_t reported = m_pages.size();
        for (size_t i = 0; i < reported; ++i)
        {
            const uint32_t page = m_pages[i];
            if (m_watched[page] == 0)
                continue;
            if (!ps2x::snapshot::writtenPages(rdram + static_cast<size_t>(page) * kPage, 1, true, m_pages))
                return false;
            m_writtenAt[page] = m_transfer;
        }
        if ((m_transfer & 1023u) == 0)
            dropUnused();
        return true;
    }

    // From here on writes to these pages are told. Before their content is read, so no write falls in between.
    void MeshCache::watch(const std::vector<std::pair<uint32_t, uint32_t>> &pages)
    {
        for (const auto &[first, count] : pages)
            for (uint32_t page = first; page < first + count; ++page)
                if (m_watched[page] == 0)
                {
                    m_watched[page] = 1;
                    m_writtenAt[page] = m_transfer;
                    m_pages.clear();
                    ps2x::snapshot::writtenPages(m_rdram + static_cast<size_t>(page) * kPage, 1, true, m_pages);
                }
    }

    bool MeshCache::written(const Entry &entry) const
    {
        for (const auto &[first, count] : entry.pages)
            for (uint32_t page = first; page < first + count; ++page)
                if (m_writtenAt[page] > entry.readAt)
                    return true;
        return false;
    }

    const Mesh *MeshCache::find(uint32_t address)
    {
        if (!startsMesh(address))
            return nullptr;
        Entry &entry = m_entries[address];
        entry.foundAt = m_transfer;
        if (entry.readAt == 0 || written(entry))
        {
            // where it lies, those pages watched, and then what is there
            std::vector<std::pair<uint32_t, uint32_t>> pages;
            const auto pagesOf = [&] {
                pages.clear();
                if (m_ranges.empty())
                    m_ranges.push_back({address & (kRamBytes - 1u) & ~15u, 16u});
                std::sort(m_ranges.begin(), m_ranges.end());
                for (const auto &[at, bytes] : m_ranges)
                {
                    const uint32_t first = at / kPage, last = (at + bytes - 1u) / kPage;
                    if (!pages.empty() && first < pages.back().first + pages.back().second)
                        pages.back().second = std::max(pages.back().second, last - pages.back().first + 1u);
                    else
                        pages.push_back({first, last - first + 1u});
                }
            };
            walk(address, m_stream, m_ranges);
            pagesOf();
            watch(pages);
            const bool whole = walk(address, m_stream, m_ranges);
            entry.pages = pages;
            entry.readAt = m_transfer;
            if (whole && entry.mesh != nullptr && entry.mesh->stream == m_stream)
                ++m_counts.again;
            else
            {
                std::shared_ptr<Mesh> mesh;
                if (whole)
                {
                    mesh = std::make_shared<Mesh>();
                    mesh->stream = m_stream;
                    if (!readMesh(*mesh))
                        mesh.reset();
                }
                ++(mesh != nullptr ? m_counts.read : m_counts.refused);
                entry.mesh = std::move(mesh);
                if (entry.used) // the one before may be in use since takeUsed: it was handed over by reference
                    entry.used = false;
            }
        }
        if (entry.mesh == nullptr)
            return nullptr;
        // MMPC_MESH_VERIFY=1: what memory holds now compared with what is kept, every time
        static const bool s_verify = [] {
            const char *v = std::getenv("MMPC_MESH_VERIFY");
            return v != nullptr && v[0] == '1';
        }();
        if (s_verify)
        {
            static uint64_t s_checked = 0, s_stale = 0;
            if (!walk(address, m_stream, m_ranges) || m_stream != entry.mesh->stream)
                if (++s_stale <= 10)
                    std::cerr << "[render] mesh verify: the one at 0x" << std::hex << address << std::dec << " is not what memory holds" << std::endl;
            if (++s_checked % 500000u == 0u)
                std::cerr << "[render] mesh verify: " << s_checked << " checked, " << s_stale << " stale" << std::endl;
        }
        ++m_counts.found;
        if (!entry.used)
        {
            entry.used = true;
            m_usedMeshes.push_back(entry.mesh);
            m_used.push_back(&entry);
        }
        return entry.mesh.get();
    }

    std::vector<std::shared_ptr<const Mesh>> MeshCache::takeUsed()
    {
        for (Entry *entry : m_used)
            entry->used = false;
        m_used.clear();
        return std::exchange(m_usedMeshes, {});
    }

    // Those not found for about a minute (the scene they belong to is over).
    void MeshCache::dropUnused()
    {
        std::erase_if(m_entries, [this](const auto &item) { return !item.second.used && item.second.foundAt + 4096u < m_transfer; });
        std::fill(m_watched.begin(), m_watched.end(), uint8_t{0});
        for (const auto &[address, entry] : m_entries)
            for (const auto &[first, count] : entry.pages)
                std::fill_n(m_watched.begin() + first, count, uint8_t{1});
    }
}
