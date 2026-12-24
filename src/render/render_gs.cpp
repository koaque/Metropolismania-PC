// The native renderer's GS: GIF packets in, a frame's draw list out. See render_gs.h.

#include "render_gs.h"

#include "render_mesh.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>

// The per-vertex steps of a VU1 packet: inlined into their loops (a call per vertex, with the stack check a copied VuVertex
// brings, cost more than the drawing they do).
#if defined(_MSC_VER)
#define MM_GS_INLINE __forceinline
#else
#define MM_GS_INLINE inline __attribute__((always_inline))
#endif

namespace mm::render
{
    namespace
    {
        constexpr uint32_t PRIM = 0x00, RGBAQ = 0x01, ST = 0x02, UV = 0x03, XYZF2 = 0x04, XYZ2 = 0x05, TEX0_1 = 0x06, TEX0_2 = 0x07,
                           CLAMP_1 = 0x08, CLAMP_2 = 0x09, FOG = 0x0A, XYZF3 = 0x0C, XYZ3 = 0x0D, TEX1_1 = 0x14, TEX1_2 = 0x15,
                           XYOFFSET_1 = 0x18, XYOFFSET_2 = 0x19, PRMODECONT = 0x1A, PRMODE = 0x1B, TEXCLUT = 0x1C, TEXA = 0x3B,
                           FOGCOL = 0x3D, SCISSOR_1 = 0x40, SCISSOR_2 = 0x41, ALPHA_1 = 0x42, ALPHA_2 = 0x43, TEST_1 = 0x47,
                           TEST_2 = 0x48, FBA_1 = 0x4A, FBA_2 = 0x4B, FRAME_1 = 0x4C, FRAME_2 = 0x4D, ZBUF_1 = 0x4E, ZBUF_2 = 0x4F, BITBLTBUF = 0x50, TRXPOS = 0x51,
                           TRXREG = 0x52, TRXDIR = 0x53;

        uint64_t mix(uint64_t h, uint64_t v)
        {
            h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
            return h;
        }

        void warnOnce(const char *what)
        {
            static std::unordered_map<std::string, bool> s_seen;
            if (s_seen.emplace(what, true).second)
                std::cerr << "[render] " << what << std::endl;
        }
    }

    bool DrawState::operator==(const DrawState &o) const
    {
        return topology == o.topology && textured == o.textured && tfx == o.tfx && tcc == o.tcc && linear == o.linear &&
               wms == o.wms && wmt == o.wmt && snap == o.snap && hud == o.hud && late == o.late && std::memcmp(region, o.region, sizeof(region)) == 0 &&
               blend == o.blend && fixAlpha == o.fixAlpha && alphaTest == o.alphaTest &&
               alphaRef == o.alphaRef && alphaFail == o.alphaFail && depthTest == o.depthTest && depthWrite == o.depthWrite &&
               colorWrite == o.colorWrite && fog == o.fog && fogColor == o.fogColor && texture == o.texture &&
               std::memcmp(scissor, o.scissor, sizeof(scissor)) == 0;
    }

    // ---- GIF packets ----

    void Gs::gif(const uint8_t *data, size_t bytes)
    {
        size_t pos = 0;
        uint8_t qword[16];
        while (pos < bytes)
        {
            // gather one quadword
            const uint8_t *q;
            if (!m_pending.empty() || bytes - pos < 16)
            {
                const size_t take = std::min<size_t>(16 - m_pending.size(), bytes - pos);
                m_pending.insert(m_pending.end(), data + pos, data + pos + take);
                pos += take;
                if (m_pending.size() < 16)
                    return;
                std::memcpy(qword, m_pending.data(), 16);
                m_pending.clear();
                q = qword;
            }
            else
            {
                q = data + pos;
                pos += 16;
            }
            uint64_t lo, hi;
            std::memcpy(&lo, q, 8);
            std::memcpy(&hi, q + 8, 8);

            if (!m_inPacket)
            {
                m_tagLo = lo;
                m_tagHi = hi;
                m_loops = static_cast<uint32_t>(lo & 0x7FFF);
                const bool pre = ((lo >> 46) & 1) != 0;
                m_mode = static_cast<uint32_t>((lo >> 58) & 3);
                if (m_mode == 3)
                    m_mode = 2;
                m_nreg = static_cast<uint32_t>((lo >> 60) & 0xF);
                if (m_nreg == 0)
                    m_nreg = 16;
                m_regIndex = 0;
                if (pre && m_mode != 2)
                    write(PRIM, (lo >> 47) & 0x7FF);
                m_inPacket = m_loops != 0;
                continue;
            }

            if (m_mode == 2) // IMAGE: the transfer's data
            {
                m_vram.image(q, 16);
                if (--m_loops == 0)
                    m_inPacket = false;
                continue;
            }

            if (m_mode == 1) // REGLIST: two 64-bit register values per quadword
            {
                for (int half = 0; half < 2 && m_inPacket; ++half)
                {
                    const uint32_t reg = static_cast<uint32_t>((m_tagHi >> (4 * m_regIndex)) & 0xF);
                    const uint64_t value = half == 0 ? lo : hi;
                    if (reg != 0xE && reg != 0xF)
                        write(reg, value);
                    if (++m_regIndex >= m_nreg)
                    {
                        m_regIndex = 0;
                        if (--m_loops == 0)
                            m_inPacket = false; // the second half of a last odd quadword is padding
                    }
                }
                continue;
            }

            // PACKED: one register per quadword
            const uint32_t reg = static_cast<uint32_t>((m_tagHi >> (4 * m_regIndex)) & 0xF);
            switch (reg)
            {
            case 0x0:
                write(PRIM, lo & 0x7FF);
                break;
            case 0x1:
            {
                if (m_tail.q)
                    resolveTail();
                const uint64_t rgba = (lo & 0xFF) | (((lo >> 32) & 0xFF) << 8) | ((hi & 0xFF) << 16) | (((hi >> 32) & 0xFF) << 24);
                uint32_t qbits;
                std::memcpy(&qbits, &m_q, 4);
                write(RGBAQ, rgba | (static_cast<uint64_t>(qbits) << 32));
                break;
            }
            case 0x2:
            {
                uint32_t qbits = static_cast<uint32_t>(hi);
                std::memcpy(&m_q, &qbits, 4);
                passTail(&Tail::q);
                write(ST, lo);
                break;
            }
            case 0x3:
                write(UV, (lo & 0x3FFF) | (((lo >> 32) & 0x3FFF) << 16));
                break;
            case 0x4: // XYZF2 (ADC: no draw)
            {
                const uint64_t value = (lo & 0xFFFF) | (((lo >> 32) & 0xFFFF) << 16) | (((hi >> 4) & 0xFFFFFF) << 32) |
                                       (((hi >> 36) & 0xFF) << 56);
                write(((hi >> 47) & 1) ? XYZF3 : XYZF2, value);
                break;
            }
            case 0x5: // XYZ2
            {
                const uint64_t value = (lo & 0xFFFF) | (((lo >> 32) & 0xFFFF) << 16) | ((hi & 0xFFFFFFFF) << 32);
                write(((hi >> 47) & 1) ? XYZ3 : XYZ2, value);
                break;
            }
            case 0x6:
            case 0x7:
            case 0x8:
            case 0x9:
                write(reg, lo);
                break;
            case 0xA:
                write(FOG, ((hi >> 36) & 0xFF) << 56);
                break;
            case 0xC:
            case 0xD:
            {
                const bool fogged = reg == 0xC;
                const uint64_t value = fogged ? ((lo & 0xFFFF) | (((lo >> 32) & 0xFFFF) << 16) | (((hi >> 4) & 0xFFFFFF) << 32) |
                                                 (((hi >> 36) & 0xFF) << 56))
                                              : ((lo & 0xFFFF) | (((lo >> 32) & 0xFFFF) << 16) | ((hi & 0xFFFFFFFF) << 32));
                write(fogged ? XYZF3 : XYZ3, value);
                break;
            }
            case 0xE:
                write(static_cast<uint32_t>(hi & 0xFF), lo);
                break;
            default:
                break;
            }
            if (++m_regIndex >= m_nreg)
            {
                m_regIndex = 0;
                if (--m_loops == 0)
                    m_inPacket = false;
            }
        }
    }

    // ---- registers ----

    void Gs::write(uint32_t reg, uint64_t value)
    {
        // a register that is not vertex data written with another value: the draw state is worked out again
        if (reg != RGBAQ && reg != ST && reg != UV && reg != FOG && reg != XYZF2 && reg != XYZ2 && reg != XYZF3 && reg != XYZ3)
        {
            if (reg >= 0x80)
                m_lastStateValid = false;
            else if (!m_writtenOnce[reg] || m_written[reg] != value)
            {
                m_written[reg] = value;
                m_writtenOnce[reg] = true;
                m_lastStateValid = false;
            }
        }
        switch (reg)
        {
        case PRIM:
            m_prim = value;
            m_queued = 0;
            m_stripIndex = 0;
            passTail(&Tail::queue);
            break;
        case RGBAQ:
            m_rgbaq = value;
            passTail(&Tail::colour);
            break;
        case ST:
            m_st = value;
            break;
        case UV:
            m_uv = value;
            break;
        case XYZF2:
        case XYZ2:
        case XYZF3:
        case XYZ3:
        {
            settle();
            const bool withFog = reg == XYZF2 || reg == XYZF3;
            if (withFog)
                m_fog = value & 0xFF00000000000000ull;
            if (m_queued < 3)
            {
                m_queue[m_queued] = makeVertex(value, withFog);
                m_betweenQueue[m_queued] = m_queue[m_queued];
                ++m_queued;
            }
            kick(reg == XYZF2 || reg == XYZ2);
            break;
        }
        case TEX0_1:
        case TEX0_2:
        {
            // The same write as the TEX0 write before it, with VRAM unchanged since: nothing to do (a palette load it asks for would
            // read the same bytes into the palette buffer, which only TEX0 writes fill). Terrain programs repeat it every quad.
            const uint64_t clock = m_vram.clock();
            if (reg == m_lastTex0Reg && value == m_lastTex0Value && clock == m_lastTex0Clock)
                break;
            m_lastTex0Reg = reg, m_lastTex0Value = value, m_lastTex0Clock = clock;
            const int ctx = reg == TEX0_2 ? 1 : 0;
            m_tex0[ctx] = value;
            const Tex0 t = Tex0::fromRegister(value);
            bool load = false;
            switch (t.cld)
            {
            case 1:
                load = true;
                break;
            case 2:
                load = true;
                m_cbp0 = t.cbp;
                break;
            case 3:
                load = true;
                m_cbp1 = t.cbp;
                break;
            case 4:
                load = t.cbp != m_cbp0;
                m_cbp0 = t.cbp;
                break;
            case 5:
                load = t.cbp != m_cbp1;
                m_cbp1 = t.cbp;
                break;
            default:
                break;
            }
            if (load && t.indexed())
            {
                // an 8-bit palette fills the whole buffer: loaded before from the same place with the same bytes, its entries
                // are taken again (a 4-bit one writes 16 entries into what is there, and is cheap)
                const bool whole = t.psm == 0x13 && (t.cpsm == 0x00 || t.cpsm == 0x01);
                uint64_t place = 0;
                if (whole)
                {
                    place = mix(mix(mix(mix(0x6C62272E07BB0142ull, t.cbp), t.cpsm), t.psm), t.csm);
                    place = mix(place, m_vram.contentHash((t.cbp / 32u) % Vram::kPages, 2u));
                    const auto found = m_cluts.find(place);
                    if (found != m_cluts.end())
                    {
                        std::memcpy(m_clut, found->second.entries, sizeof(m_clut));
                        m_clutHash = found->second.hash;
                        m_clutUnchecked = 0xFFFFu; // every block may differ from its copy now
                        break;
                    }
                }
                const uint64_t h = hashClut(m_vram.loadClut(t, m_clut));
                m_clutHash = h;
                if (whole)
                {
                    if (m_cluts.size() > 4096)
                        m_cluts.clear();
                    LoadedClut loaded;
                    std::memcpy(loaded.entries, m_clut, sizeof(m_clut));
                    loaded.hash = h;
                    m_cluts.emplace(place, loaded);
                }
            }
            break;
        }
        case CLAMP_1:
        case CLAMP_2:
            m_clamp[reg - CLAMP_1] = value;
            break;
        case FOG:
            m_fog = value;
            break;
        case TEX1_1:
        case TEX1_2:
            m_tex1[reg - TEX1_1] = value;
            break;
        case XYOFFSET_1:
        case XYOFFSET_2:
            m_xyoffset[reg - XYOFFSET_1] = value;
            break;
        case PRMODECONT:
            m_prmodecont = value;
            break;
        case PRMODE:
            m_prmode = value;
            break;
        case TEXCLUT:
            m_texclut = value;
            break;
        case TEXA:
            m_texa = value;
            break;
        case FOGCOL:
            m_fogcol = value;
            break;
        case SCISSOR_1:
        case SCISSOR_2:
            m_scissor[reg - SCISSOR_1] = value;
            break;
        case ALPHA_1:
        case ALPHA_2:
            m_alpha[reg - ALPHA_1] = value;
            break;
        case TEST_1:
        case TEST_2:
            m_test[reg - TEST_1] = value;
            break;
        case FBA_1:
        case FBA_2:
            m_fba[reg - FBA_1] = value;
            break;
        case ZBUF_1:
        case ZBUF_2:
            m_zbuf[reg - ZBUF_1] = value;
            break;
        case FRAME_1:
        case FRAME_2:
            m_frameReg[reg - FRAME_1] = value;
            break;
        case BITBLTBUF:
            m_vram.setBitbltbuf(value);
            break;
        case TRXPOS:
            m_vram.setTrxpos(value);
            break;
        case TRXREG:
            m_vram.setTrxreg(value);
            break;
        case TRXDIR:
            m_vram.setTrxdir(value);
            break;
        default:
            break;
        }
    }

    // ---- vertices and primitives ----

    Vertex Gs::makeVertex(uint64_t xyz, bool withFog)
    {
        const uint64_t attributes = (m_prmodecont & 1) ? m_prim : m_prmode;
        const int ctx = static_cast<int>((attributes >> 9) & 1);
        const uint32_t ofx = static_cast<uint32_t>(m_xyoffset[ctx] & 0xFFFF);
        const uint32_t ofy = static_cast<uint32_t>((m_xyoffset[ctx] >> 32) & 0xFFFF) & ~0xFu; // the half-line offset dropped
        const uint32_t x = static_cast<uint32_t>(xyz & 0xFFFF);
        const uint32_t y = static_cast<uint32_t>((xyz >> 16) & 0xFFFF);
        Vertex v{};
        v.x = (static_cast<float>(x) - static_cast<float>(ofx)) / 16.0f;
        v.y = (static_cast<float>(y) - static_cast<float>(ofy)) / 16.0f * 2.0f; // 224-line field -> 448-line frame
        const uint32_t z = withFog ? static_cast<uint32_t>((xyz >> 32) & 0xFFFFFF) : static_cast<uint32_t>(xyz >> 32);
        v.z = static_cast<float>(static_cast<double>(z) / 4294967296.0);
        v.rgba = static_cast<uint32_t>(m_rgbaq);
        uint32_t qbits = static_cast<uint32_t>(m_rgbaq >> 32);
        float q;
        std::memcpy(&q, &qbits, 4);
        if (((attributes >> 8) & 1) != 0) // FST: texel coordinates in UV
        {
            const Tex0 t = Tex0::fromRegister(m_tex0[ctx]);
            v.s = (static_cast<float>(m_uv & 0x3FFF) / 16.0f) / static_cast<float>(1u << std::min(t.tw, 10u));
            v.t = (static_cast<float>((m_uv >> 16) & 0x3FFF) / 16.0f) / static_cast<float>(1u << std::min(t.th, 10u));
            v.q = 1.0f;
        }
        else
        {
            uint32_t sbits = static_cast<uint32_t>(m_st), tbits = static_cast<uint32_t>(m_st >> 32);
            std::memcpy(&v.s, &sbits, 4);
            std::memcpy(&v.t, &tbits, 4);
            v.q = q != 0.0f ? q : 1.0f;
        }
        v.fog = static_cast<float>((m_fog >> 56) & 0xFF) / 255.0f;
        if (m_tintExtras) // MMPC_EXTRAS_DEBUG: what the extras pass draws, magenta and without fog
            v.rgba = (v.rgba & 0xFF000000u) | 0x00FF00FFu, v.fog = 1.0f;
        return v;
    }

    // A vertex from a native VU1 program: as makeVertex, from the float values the program had before the GS's fixed point.
    MM_GS_INLINE Vertex Gs::makeVertex(const VuVertex &in)
    {
        const uint64_t attributes = (m_prmodecont & 1) ? m_prim : m_prmode;
        const int ctx = static_cast<int>((attributes >> 9) & 1);
        Vertex v = frameVertex(in, offsetX(ctx), offsetY(ctx));
        if (m_tintExtras) // MMPC_EXTRAS_DEBUG: what the extras pass draws, magenta and without fog
            v.rgba = (v.rgba & 0xFF000000u) | 0x00FF00FFu, v.fog = 1.0f;
        return v;
    }

    void Gs::vuPacket(const VuPacket &packet, const VuPacket *between)
    {
        if (packet.mesh != nullptr)
        {
            vuMesh(packet, between);
            return;
        }
        if (packet.faces != nullptr)
        {
            vuFaces(packet, between);
            return;
        }
        if (packet.strip != nullptr)
        {
            for (const auto &reg : packet.registers)
                write(reg.first, reg.second);
            FrameStrip strip;
            strip.job = packet.strip;
            strip.between = between != nullptr ? between->strip : nullptr; // the two runs put off the same strips (render_native.cpp runVif)
            vuPutOff(packet.tagLo, packet.tagHi, strip);
            return;
        }
        m_fromVu = true;
        // the in-between run's packet: a model's by its vertices' numbers, any other slot for slot, only when it has the same
        // slots (a program that clips makes more or fewer vertices where the camera differs; then this packet's stand in)
        m_betweenPacket = m_between && between != nullptr &&
                                  (between->everyVertex || between->vertices.size() == packet.vertices.size())
                              ? between
                              : nullptr;
        if (m_between)
            (m_betweenPacket != nullptr ? m_frame.betweenPaired : m_frame.betweenAlone) += static_cast<uint32_t>(packet.vertices.size());
        m_packetBase = packet.vertices.data();
        struct Done
        {
            bool &flag;
            const VuPacket *&betweenPacket;
            ~Done()
            {
                flag = false;
                betweenPacket = nullptr;
            }
        } done{m_fromVu, m_betweenPacket};
        for (const auto &reg : packet.registers)
            write(reg.first, reg.second);
        if (((packet.tagLo >> 46) & 1) != 0) // PRE
            write(PRIM, (packet.tagLo >> 47) & 0x7FF);
        // MMPC_GS_DIRECT=0: every packet vertex by vertex (to compare with, MMPC_FRAME_HASH)
        static const bool direct = [] {
            const char *value = std::getenv("MMPC_GS_DIRECT");
            return value == nullptr || value[0] != '0';
        }();
        static const bool verify = [] {
            const char *value = std::getenv("MMPC_STRIP_VERIFY");
            return value != nullptr && value[0] == '1';
        }();
        if (!direct)
            vuVertices(packet);
        else if (verify)
            verifyStrip(packet);
        else
            vuDirect(packet);
    }

    // A strip put off (plan GG): placed in the frame, or, where the GPU does not do what it needs, worked out here and drawn as
    // any other packet.
    void Gs::vuPutOff(uint64_t tagLo, uint64_t tagHi, const FrameStrip &strip)
    {
        if (placeStrip(tagLo, strip))
            return;
        ++m_frame.stripsOnCpu;
        const auto workOut = [&](VuPacket &into, const StripConstants &constants, bool every) {
            into.tagLo = tagLo, into.tagHi = tagHi;
            into.registers.clear();
            stripVertices(strip.source(), constants, every, into);
        };
        workOut(m_late, strip.job->constants, false);
        if (strip.between != nullptr)
            workOut(m_lateBetween, strip.between->constants, true);
        vuPacket(m_late, strip.between != nullptr ? &m_lateBetween : nullptr);
    }

    // The strip's place in the frame's strip vertices, and the batch it draws in: the state is looked up and the triangles stay
    // in order as stripRun has them, but which of them draw is only known once the strip is worked out. False for what the
    // shader does not do: the frame before as a texture, the tinted extras, a primitive other than a strip.
    bool Gs::placeStrip(uint64_t tagLo, FrameStrip strip)
    {
        if (((tagLo >> 46) & 1) != 0) // PRE
            write(PRIM, (tagLo >> 47) & 0x7FF);
        const uint64_t attributes = (m_prmodecont & 1) ? m_prim : m_prmode;
        if ((m_prim & 7) != 4 || m_queued != 0 || m_tintExtras)
            return false;
        DrawState state;
        m_fromVu = true;
        const bool draws = drawStateFor(nullptr, 0, Topology::Triangles, 0, state);
        m_fromVu = false;
        if (state.textured && state.texture == kPreviousFrame)
            return false;
        const int ctx = static_cast<int>((attributes >> 9) & 1);
        const uint32_t count = strip.mesh != nullptr ? strip.mesh->batches[strip.batch].count : strip.job->count;
        strip.first = m_frame.stripVertices;
        strip.firstTriangle = m_frame.stripTriangles;
        strip.flat = ((attributes >> 3) & 1) == 0;
        strip.ofx = offsetX(ctx), strip.ofy = offsetY(ctx);
        if (draws)
        {
            m_frame.strips.push_back(strip);
            m_frame.stripVertices += count * (strip.flat ? 3u : 1u);
            m_frame.stripTriangles += count;
            addToBatch(state, strip.firstTriangle, count, true);
        }
        if (m_between)
            (strip.between != nullptr ? m_frame.betweenPaired : m_frame.betweenAlone) += count;
        m_tail = Tail{strip, true, true, true};
        m_queued = 2; // a strip put off has three vertices or more
        return true;
    }

    // A mesh drawn whole: its materials' register writes, and its strips one after the other. A strip after one with the same tag
    // draws with the same state (nothing between them writes a register but PRIM, the same), so only its place is new.
    void Gs::vuMesh(const VuPacket &packet, const VuPacket *between)
    {
        const Mesh &mesh = *packet.mesh;
        if (between != nullptr && (between->mesh != packet.mesh || between->meshJobs.size() != packet.meshJobs.size()))
            between = nullptr; // the two runs draw the same meshes with the same colours
        size_t job = 0;
        for (const MeshPart &part : mesh.parts)
        {
            if (part.gifBytes != 0)
                gif(mesh.stream.data() + part.gif, part.gifBytes);
            bool same = false; // the strip before was placed, and `tag` is its tag
            uint32_t tag = 0;
            for (uint32_t b = part.first; b < part.first + part.batches; ++b)
            {
                while (job + 1 < packet.meshJobs.size() && packet.meshJobs[job + 1].first <= b)
                    ++job;
                const MeshBatch &batch = mesh.batches[b];
                if (batch.count < 3) // the program sends nothing
                    continue;
                FrameStrip strip;
                strip.job = packet.meshJobs[job].second;
                strip.between = between != nullptr ? between->meshJobs[job].second : nullptr;
                strip.mesh = &mesh;
                strip.batch = b;
                const uint32_t upper = batch.header[(strip.job->flags & StripJob::Fog) != 0 ? 1 : 5];
                if (same && upper == tag)
                {
                    const FrameStrip &before = m_tail.strip;
                    strip.first = m_frame.stripVertices, strip.firstTriangle = m_frame.stripTriangles;
                    strip.flat = before.flat, strip.ofx = before.ofx, strip.ofy = before.ofy;
                    m_frame.strips.push_back(strip);
                    m_frame.stripVertices += batch.count * (strip.flat ? 3u : 1u);
                    m_frame.stripTriangles += batch.count;
                    m_frame.batches.back().count += batch.count;
                    if (m_between)
                        (strip.between != nullptr ? m_frame.betweenPaired : m_frame.betweenAlone) += batch.count;
                    m_tail.strip = strip;
                    continue;
                }
                const size_t placed = m_frame.strips.size();
                vuPutOff(batch.header[0] | static_cast<uint64_t>(upper) << 32, batch.header[2] | static_cast<uint64_t>(batch.header[3]) << 32, strip);
                same = m_frame.strips.size() == placed + 1 && ((upper >> 14) & 1) != 0; // it draws, from the GPU, and its tag sets PRIM
                tag = upper;
            }
        }
    }

    // A terrain batch put off: for each face the register writes the program sends ahead of it, then its place in the frame. A face
    // after one with the same TEX0 draws with the same state; the water draws each quad twice, under two PRIMs in turn, whose
    // states are looked up once (its batch writes no other register).
    void Gs::vuFaces(const VuPacket &packet, const VuPacket *between)
    {
        const StripJob &job = *packet.faces;
        const FaceRun &run = *reinterpret_cast<const FaceRun *>(job.batch());
        const StripJob *const other = between != nullptr ? between->faces : nullptr;
        const bool triangles = (run.flags & FaceRun::Triangles) != 0;
        if (((packet.tagLo >> 46) & 1) != 0) // PRE
            write(PRIM, (packet.tagLo >> 47) & 0x7FF);
        const uint32_t vertices = run.corners(), faceTriangles = triangles ? 1u : 2u;
        const auto textureOf = [&](uint32_t n) {
            return ((run.flags & FaceRun::TextureOfFace) != 0 ? run.face(n)[3] : run.tex0Low) | static_cast<uint64_t>(run.tex0High) << 32;
        };
        // what the shader does not do goes the old way: another primitive than the programs', the tinted extras, a triangle with
        // vertices of others before it, the frame before as a texture (below, found with the first state looked up)
        uint32_t here = run.count; // the first face that does
        if (m_tintExtras || (triangles ? (m_prim & 7) != 3 || m_queued != 0 : (run.prims[0] & 7) != 4 || (run.strips == 2 && (run.prims[1] & 7) != 4)))
            here = 0;
        DrawState state[2];
        bool draws[2] = {}, flat[2] = {};
        float ofx[2] = {}, ofy[2] = {};
        const auto look = [&](uint32_t strip) {
            m_fromVu = true;
            draws[strip] = drawStateFor(nullptr, 0, Topology::Triangles, 0, state[strip]);
            m_fromVu = false;
            const uint64_t attributes = (m_prmodecont & 1) ? m_prim : m_prmode;
            const int ctx = static_cast<int>((attributes >> 9) & 1);
            flat[strip] = ((attributes >> 3) & 1) == 0;
            ofx[strip] = offsetX(ctx), ofy[strip] = offsetY(ctx);
            return !(state[strip].textured && state[strip].texture == kPreviousFrame);
        };
        uint64_t texture = 0;
        for (uint32_t n = 0; n < here; ++n)
        {
            const bool again = n != 0 && ((run.flags & FaceRun::Textures) == 0 || textureOf(n) == texture);
            if (!again)
            {
                if ((run.flags & FaceRun::Textures) != 0)
                    write(TEX0_1, texture = textureOf(n));
                for (uint32_t strip = 0; strip < run.strips && here != n; ++strip)
                {
                    if (!triangles)
                        write(PRIM, run.prims[strip]);
                    if (!look(strip))
                        here = n;
                }
                if (here == n)
                    break;
            }
            for (uint32_t strip = 0; strip < run.strips; ++strip)
            {
                if (!draws[strip])
                    continue;
                if (again && run.strips == 1) // one more after the one before
                {
                    ++m_frame.faces.back().count;
                    m_frame.batches.back().count += faceTriangles;
                }
                else
                {
                    m_frame.faces.push_back({&job, other, n, 1, strip, m_frame.stripVertices, m_frame.stripTriangles, ofx[strip], ofy[strip], flat[strip]});
                    addToBatch(state[strip], m_frame.stripTriangles, faceTriangles, true);
                }
                m_frame.stripVertices += vertices;
                m_frame.stripTriangles += faceTriangles;
            }
            if (m_between)
                (other != nullptr ? m_frame.betweenPaired : m_frame.betweenAlone) += vertices * run.strips;
        }
        if (here < run.count)
            vuFacesHere(run, job, other, here);
        else if (run.count != 0)
        {
            const uint32_t strip = run.strips - 1u;
            if (run.strips == 2) // the registers as the last face left them
                write(PRIM, run.prims[strip]);
            m_tail = Tail{};
            m_tail.strip.job = &job, m_tail.strip.between = other;
            m_tail.strip.ofx = ofx[strip], m_tail.strip.ofy = ofy[strip];
            m_tail.strip.batch = run.count - 1u;
            m_tail.face = true, m_tail.faceStrip = strip;
            m_tail.queue = !triangles, m_tail.colour = m_tail.q = true;
            m_queued = triangles ? 0 : 2;
        }
        if ((run.flags & FaceRun::EndsSkipped) != 0 && !triangles)
            for (uint32_t strip = 0; strip < run.strips; ++strip)
                write(PRIM, run.prims[strip]);
    }

    // The faces from `first` on worked out here, and drawn as the program's packet of them.
    void Gs::vuFacesHere(const FaceRun &run, const StripJob &job, const StripJob *between, uint32_t first)
    {
        const uint32_t corners = run.corners();
        const auto workOut = [&](VuPacket &into, const FaceRun &from, const StripConstants &constants) {
            into.tagLo = into.tagHi = 0; // no PRE: PRIM was set from the packet's tag
            into.registers.clear();
            into.vertices.clear();
            into.everyVertex = false;
            for (uint32_t n = first; n < run.count; ++n)
                for (uint32_t strip = 0; strip < run.strips; ++strip)
                {
                    VuVertex *const v = appendVertices(into.vertices, corners);
                    faceVertices(from, n, strip, constants, v);
                    uint8_t &before = v[0].beforeCount;
                    if ((run.flags & FaceRun::Textures) != 0)
                        v[0].before[before++] = {TEX0_1, ((run.flags & FaceRun::TextureOfFace) != 0 ? run.face(n)[3] : run.tex0Low) | static_cast<uint64_t>(run.tex0High) << 32, false};
                    if ((run.flags & FaceRun::Triangles) == 0)
                        v[0].before[before++] = {PRIM, run.prims[strip], false};
                }
        };
        m_frame.stripsOnCpu += run.count - first;
        workOut(m_late, run, job.constants);
        if (between != nullptr)
            workOut(m_lateBetween, runBefore(run, *between), between->constants);
        vuPacket(m_late, between != nullptr ? &m_lateBetween : nullptr);
    }

    void Gs::resolveTail()
    {
        const Tail tail = m_tail;
        m_tail = Tail{};
        if (tail.face)
        {
            const FaceRun &run = *reinterpret_cast<const FaceRun *>(tail.strip.job->batch());
            VuVertex v[4], other[4];
            faceVertices(run, tail.strip.batch, tail.faceStrip, tail.strip.job->constants, v);
            const uint32_t last = run.corners() - 1u;
            if (tail.q)
                m_q = v[last].q;
            if (tail.colour)
            {
                uint32_t rgba, qbits;
                std::memcpy(&rgba, v[last].rgba, 4);
                std::memcpy(&qbits, &v[last].q, 4);
                m_rgbaq = rgba | (static_cast<uint64_t>(qbits) << 32);
            }
            if (!tail.queue)
                return;
            const bool between = m_between && tail.strip.between != nullptr;
            if (between)
                faceVertices(runBefore(run, *tail.strip.between), tail.strip.batch, tail.faceStrip, tail.strip.between->constants, other);
            for (uint32_t i = 0; i < 2; ++i)
            {
                const uint32_t slot = last - 1u + i;
                m_queue[i] = frameVertex(v[slot], tail.strip.ofx, tail.strip.ofy);
                m_betweenQueue[i] = between ? frameVertex(twinOf(other[slot], v[slot]), tail.strip.ofx, tail.strip.ofy) : m_queue[i]; // as betweenOf
            }
            return;
        }
        stripVertices(tail.strip.source(), tail.strip.job->constants, false, m_tailPacket); // its last two vertices are always in it
        const VuVertex *last = m_tailPacket.vertices.data() + m_tailPacket.vertices.size() - 2;
        if (tail.q)
            m_q = last[1].q;
        if (tail.colour)
        {
            uint32_t rgba, qbits;
            std::memcpy(&rgba, last[1].rgba, 4);
            std::memcpy(&qbits, &last[1].q, 4);
            m_rgbaq = rgba | (static_cast<uint64_t>(qbits) << 32);
        }
        if (!tail.queue)
            return;
        const VuVertex two[2] = {last[0], last[1]};
        for (int i = 0; i < 2; ++i)
            m_betweenQueue[i] = m_queue[i] = frameVertex(two[i], tail.strip.ofx, tail.strip.ofy);
        if (m_between && tail.strip.between != nullptr)
        {
            stripVertices(tail.strip.source(), tail.strip.between->constants, true, m_tailPacket);
            for (int i = 0; i < 2; ++i) // as betweenOf
                m_betweenQueue[i] = frameVertex(m_tailPacket.vertices[two[i].source], tail.strip.ofx, tail.strip.ofy);
        }
    }

    // MMPC_STRIP_VERIFY=1: a packet vuStrip takes is drawn by it, put back, and drawn again vertex by vertex, which is kept;
    // the frame's new vertices and batches, the queue and the registers it leaves must be the same byte for byte.
    void Gs::verifyStrip(const VuPacket &packet)
    {
        static uint64_t s_checked = 0, s_differ = 0;
        settle();
        const size_t v0 = m_frame.vertices.size(), b0 = m_frame.batches.size();
        const uint32_t c0 = b0 != 0 ? m_frame.batches.back().count : 0;
        Vertex queue0[3];
        std::memcpy(queue0, m_queue, sizeof(m_queue));
        Vertex betweenQueue0[3];
        std::memcpy(betweenQueue0, m_betweenQueue, sizeof(m_betweenQueue));
        const int queued0 = m_queued;
        const float q0 = m_q;
        const uint64_t rgbaq0 = m_rgbaq;
        if (!vuStrip(packet))
        {
            vuVertices(packet);
            return;
        }
        const size_t from = b0 != 0 ? b0 - 1 : 0;
        const std::vector<Vertex> vertices(m_frame.vertices.begin() + static_cast<std::ptrdiff_t>(v0), m_frame.vertices.end());
        const std::vector<Batch> batches(m_frame.batches.begin() + static_cast<std::ptrdiff_t>(from), m_frame.batches.end());
        Vertex queue[3];
        std::memcpy(queue, m_queue, sizeof(m_queue));
        const int queued = m_queued;
        const float q = m_q;
        const uint64_t rgbaq = m_rgbaq;
        m_frame.vertices.resize(v0);
        if (m_between)
            m_frame.betweenVertices.resize(v0);
        m_frame.batches.resize(b0);
        if (b0 != 0)
            m_frame.batches.back().count = c0;
        std::memcpy(m_queue, queue0, sizeof(m_queue));
        std::memcpy(m_betweenQueue, betweenQueue0, sizeof(m_betweenQueue));
        m_queued = queued0;
        m_q = q0;
        m_rgbaq = rgbaq0;
        vuVertices(packet);
        bool same = vertices.size() == m_frame.vertices.size() - v0 &&
                    std::memcmp(vertices.data(), m_frame.vertices.data() + v0, vertices.size() * sizeof(Vertex)) == 0 &&
                    batches.size() == m_frame.batches.size() - from && queued == m_queued &&
                    std::memcmp(queue, m_queue, sizeof(Vertex) * static_cast<size_t>(std::min(queued, 3))) == 0 &&
                    std::memcmp(&q, &m_q, sizeof(q)) == 0 && rgbaq == m_rgbaq;
        for (size_t i = 0; same && i < batches.size(); ++i)
        {
            const Batch &a = batches[i], &b = m_frame.batches[from + i];
            same = a.state == b.state && a.first == b.first && a.count == b.count;
        }
        ++s_checked;
        if (!same && s_differ++ < 10)
            std::cerr << "[render] strip verify: packet " << s_checked << " of " << packet.vertices.size()
                      << " vertices differs from vertex by vertex" << std::endl;
        if (s_checked % 20000 == 0)
            std::cerr << "[render] strip verify: " << s_checked << " strips, " << s_differ << " different" << std::endl;
    }

    // A packet's vertices one at a time through the queue and the drawing kick, as the GS takes them.
    void Gs::vuVertices(const VuPacket &packet)
    {
        for (const VuVertex &in : packet.vertices)
        {
            writeBefore(in);
            vuVertex(in);
        }
    }

    // The register writes a vertex carries ahead of it.
    MM_GS_INLINE void Gs::writeBefore(const VuVertex &in)
    {
        for (int i = 0; i < in.beforeCount; ++i)
            if (!in.before[i].stale)
                write(in.before[i].reg, in.before[i].value);
    }

    // The packets as vuVertices takes them, but each plain stretch of a triangle strip (from a vertex whose writes leave
    // the queue empty, through the vertices after it with no writes of their own, each with ST and RGBAQ) drawn in one go
    // by stripRun: the terrain's quads (TEX0 and PRIM ahead of each) as well as the models' strips.
    void Gs::vuDirect(const VuPacket &packet)
    {
        const VuVertex *v = packet.vertices.data();
        const size_t n = packet.vertices.size();
        size_t i = 0;
        while (i < n)
        {
            writeBefore(v[i]);
            if (!v[i].stale && v[i].hasSt && v[i].hasRgba && (m_prim & 7) == 4 && m_queued == 0 && !m_tintExtras)
            {
                size_t end = i + 1;
                while (end < n && v[end].beforeCount == 0 && !v[end].stale && v[end].hasSt && v[end].hasRgba)
                    ++end;
                stripRun(v + i, end - i);
                i = end;
                continue;
            }
            // sprites without a colour of their own (the snow's flakes)
            if ((m_prim & 7) == 6 && m_queued == 0 && v[i].hasSt && !v[i].hasRgba && !m_tintExtras)
            {
                size_t end = i + 1;
                while (end < n && v[end].beforeCount == 0 && v[end].hasSt && !v[end].hasRgba)
                    ++end;
                if (const size_t whole = (end - i) & ~static_cast<size_t>(1); whole != 0)
                {
                    spriteRun(v + i, whole);
                    i += whole;
                    continue;
                }
            }
            vuVertex(v[i]);
            ++i;
        }
    }

    // The GS fills the pixels from one corner rounded up to the other rounded up (x0 <= x < x1, and the
    // frame's lines likewise), so the corners go to whole pixels and the texture coordinates move with them;
    // its Q is the second corner's. False when it fills no pixel.
    static bool spriteCorners(const Vertex &a, const Vertex &b, Vertex (&tris)[6])
    {
        Vertex c[4] = {a, b, a, b};
        for (Vertex &v : c)
        {
            v.z = b.z;
            v.rgba = b.rgba;
            v.fog = b.fog;
            v.q = 1.0f;
        }
        const float q = b.q != 0.0f ? b.q : 1.0f;
        float xa = a.x, xb = b.x, ya = a.y, yb = b.y;
        float sa = a.s / q, sb = b.s / q, ta = a.t / q, tb = b.t / q;
        const auto toPixels = [](float &p0, float &p1, float &t0, float &t1)
        {
            const float n0 = std::ceil(p0), n1 = std::ceil(p1);
            if (p1 != p0)
            {
                const float k = (t1 - t0) / (p1 - p0);
                const float u0 = t0 + (n0 - p0) * k, u1 = t0 + (n1 - p0) * k;
                t0 = u0, t1 = u1;
            }
            p0 = n0, p1 = n1;
        };
        toPixels(xa, xb, sa, sb);
        toPixels(ya, yb, ta, tb);
        c[0].x = xa, c[0].y = ya, c[0].s = sa, c[0].t = ta;
        c[1].x = xb, c[1].y = ya, c[1].s = sb, c[1].t = ta;
        c[2].x = xa, c[2].y = yb, c[2].s = sa, c[2].t = tb;
        c[3].x = xb, c[3].y = yb, c[3].s = sb, c[3].t = tb;
        const Vertex order[6] = {c[0], c[1], c[2], c[1], c[3], c[2]};
        for (int i = 0; i < 6; ++i)
            tris[i] = order[i];
        return !(xa == xb || ya == yb);
    }

    // Sprites in pairs of corners, the queue empty, each with S, T and Q but the colour the GS has: what vertex by vertex through the
    // queue and kick would draw. A pair skipped by its program (both stale) or whose kick is off draws nothing; the state depends
    // on nothing of a sprite but its snap.
    void Gs::spriteRun(const VuVertex *v, size_t n)
    {
        settle(); // the colour may still be a put-off strip's
        const uint64_t attributes = (m_prmodecont & 1) ? m_prim : m_prmode;
        const int ctx = static_cast<int>((attributes >> 9) & 1);
        const float ofx = offsetX(ctx), ofy = offsetY(ctx);
        const uint32_t rgba = static_cast<uint32_t>(m_rgbaq);
        DrawState state[4];
        bool known[4] = {}, draws[4] = {};
        const auto vertex = [&](const VuVertex &in) {
            Vertex out = frameVertex(in, ofx, ofy);
            out.rgba = rgba;
            return out;
        };
        const VuVertex *const others = m_betweenPacket != nullptr && m_packetBase != nullptr && !m_betweenPacket->everyVertex
                                           ? m_betweenPacket->vertices.data() + (v - m_packetBase)
                                           : nullptr;
        for (size_t i = 0; i < n; i += 2)
        {
            const VuVertex &a = v[i], &b = v[i + 1];
            if (a.stale || b.stale)
            {
                if (a.stale && b.stale)
                    continue;
                for (size_t k = i; k < n; ++k) // not in pairs after all
                    vuVertex(v[k]);
                return;
            }
            m_q = b.q;
            if (b.adc)
                continue;
            const Vertex first = vertex(a), second = vertex(b);
            Vertex tris[6], betweenTris[6];
            if (!spriteCorners(first, second, tris))
                continue;
            if (m_between) // as betweenOf
            {
                const bool pair = others != nullptr;
                spriteCorners(pair && !others[i].stale ? vertex(twinOf(others[i], a)) : first,
                              pair && !others[i + 1].stale ? vertex(twinOf(others[i + 1], b)) : second, betweenTris);
            }
            const uint8_t snap = spriteSnap(tris);
            if (!known[snap])
            {
                known[snap] = true;
                draws[snap] = drawStateFor(tris, 6, Topology::Triangles, snap, state[snap]);
            }
            if (!draws[snap])
                continue;
            const uint32_t at = static_cast<uint32_t>(m_frame.vertices.size());
            putVertices(tris, 6, state[snap], m_between ? betweenTris : nullptr);
            addToBatch(state[snap], at, 6);
        }
    }

    // One vertex after its writes: into the queue, then the drawing kick.
    MM_GS_INLINE void Gs::vuVertex(const VuVertex &in)
    {
        if (in.stale)
            return; // a skipped slot: its kick never draws, and the next PRIM write starts the strip anew
        if (m_tail.strip.job != nullptr)
        {
            if (in.hasSt && in.hasRgba && m_queued == 0) // it writes all of it over
                m_tail = Tail{};
            else
                resolveTail();
        }
        if (in.hasSt)
            m_q = in.q;
        if (in.hasRgba)
        {
            uint32_t rgba, qbits;
            std::memcpy(&rgba, in.rgba, 4);
            std::memcpy(&qbits, &m_q, 4);
            m_rgbaq = rgba | (static_cast<uint64_t>(qbits) << 32);
        }
        if (m_queued < 3)
        {
            m_queue[m_queued] = in.hasRgba && in.hasSt ? makeVertex(in) : makeFilledVertex(in);
            if (m_between)
                m_betweenQueue[m_queued] = betweenOf(in, m_queue[m_queued]);
            ++m_queued;
        }
        kick(!in.adc);
    }

    // The in-between vertex of the packet slot `in`, made as `made` was but from the in-between packet's slot: its position,
    // depth, texture coordinates, fog and colour, with this slot's kicks and writes. The same vertex when there is no in-between
    // packet, or when its slot was skipped there.
    Vertex Gs::betweenOf(const VuVertex &in, const Vertex &made)
    {
        if (m_betweenPacket == nullptr || m_packetBase == nullptr)
            return made;
        const size_t slot = m_betweenPacket->everyVertex ? in.source : static_cast<size_t>(&in - m_packetBase);
        if (slot >= m_betweenPacket->vertices.size())
            return made;
        const VuVertex &other = m_betweenPacket->vertices[slot];
        if (other.stale)
            return made;
        const bool model = m_betweenPacket->everyVertex; // whose fog is right whether it draws or not
        if (in.hasRgba && in.hasSt && (model || !other.adc || in.adc))
            return makeVertex(other); // which reads none of the flags
        VuVertex v = model ? other : twinOf(other, in);
        v.stale = in.stale;
        v.adc = in.adc;
        v.hasSt = in.hasSt;
        v.hasRgba = in.hasRgba;
        return makeFilledVertex(v);
    }

    // A vertex without its own RGBAQ or ST takes the ones the GS has (kept out of line: the copy is the rare case).
    Vertex Gs::makeFilledVertex(const VuVertex &in)
    {
        VuVertex v = in;
        if (!in.hasRgba) // the colour the packet before set
            std::memcpy(v.rgba, &m_rgbaq, 4);
        if (!in.hasSt)
        {
            std::memcpy(&v.s, &m_st, 4);
            const uint32_t t = static_cast<uint32_t>(m_st >> 32);
            std::memcpy(&v.t, &t, 4);
            v.q = m_q;
        }
        return makeVertex(v);
    }

    // One texel to one frame pixel along an axis: the sprite is sampled at the 1x pixel centres along it.
    uint8_t Gs::spriteSnap(const Vertex (&c)[6]) const // c[0] the first corner, c[4] the second
    {
        uint8_t snap = 0;
        const uint64_t attributes = (m_prmodecont & 1) ? m_prim : m_prmode;
        if (((attributes >> 4) & 1) != 0)
        {
            const Tex0 t = Tex0::fromRegister(m_tex0[(attributes >> 9) & 1]);
            const float texels = std::fabs(c[4].s - c[0].s) * static_cast<float>(1u << std::min(t.tw, 10u));
            const float lines = std::fabs(c[4].t - c[0].t) * static_cast<float>(1u << std::min(t.th, 10u));
            const float width = std::fabs(c[4].x - c[0].x), height = std::fabs(c[4].y - c[0].y);
            if (width > 0.0f && std::fabs(texels - width) < 0.5f)
                snap |= 1;
            if (height > 0.0f && std::fabs(lines - height) < 0.5f)
                snap |= 2;
        }
        return snap;
    }

    void Gs::kick(bool draw)
    {
        const uint32_t type = static_cast<uint32_t>(m_prim & 7);
        auto shift = [&](int keep) // keep the last `keep` vertices
        {
            for (int i = 0; i < keep; ++i)
            {
                m_queue[i] = m_queue[m_queued - keep + i];
                m_betweenQueue[i] = m_betweenQueue[m_queued - keep + i];
            }
            m_queued = keep;
        };
        const Vertex *between = m_between ? m_betweenQueue : nullptr;
        switch (type)
        {
        case 0: // point: a one-pixel square
            if (draw)
            {
                Vertex quad[6], betweenQuad[6];
                const float dx[6] = {0, 1, 0, 1, 1, 0}, dy[6] = {0, 0, 2, 0, 2, 2};
                for (int i = 0; i < 6; ++i)
                {
                    quad[i] = m_queue[0];
                    quad[i].x += dx[i];
                    quad[i].y += dy[i];
                    betweenQuad[i] = m_betweenQueue[0];
                    betweenQuad[i].x += dx[i];
                    betweenQuad[i].y += dy[i];
                }
                emit(quad, 6, Topology::Triangles, 0, between != nullptr ? betweenQuad : nullptr);
            }
            m_queued = 0;
            break;
        case 1: // line
            if (m_queued == 2)
            {
                if (draw)
                    emit(m_queue, 2, Topology::Lines, 0, between);
                m_queued = 0;
            }
            break;
        case 2: // line strip
            if (m_queued == 2)
            {
                if (draw)
                    emit(m_queue, 2, Topology::Lines, 0, between);
                shift(1);
            }
            break;
        case 3: // triangle
            if (m_queued == 3)
            {
                if (draw)
                    emit(m_queue, 3, Topology::Triangles, 0, between);
                m_queued = 0;
            }
            break;
        case 4: // triangle strip
            if (m_queued == 3)
            {
                if (draw)
                    emit(m_queue, 3, Topology::Triangles, 0, between);
                shift(2);
            }
            break;
        case 5: // triangle fan
            if (m_queued == 3)
            {
                if (draw)
                    emit(m_queue, 3, Topology::Triangles, 0, between);
                m_queue[1] = m_queue[2];
                m_betweenQueue[1] = m_betweenQueue[2];
                m_queued = 2;
            }
            break;
        case 6: // sprite: two corners, the second one's colour, depth and fog
            if (m_queued == 2)
            {
                if (draw)
                {
                    Vertex tris[6], betweenTris[6];
                    if (!spriteCorners(m_queue[0], m_queue[1], tris)) // no pixel
                    {
                        m_queued = 0;
                        break;
                    }
                    if (between != nullptr) // the in-between sprite's corners the same way (it may fill none: then it draws none)
                        spriteCorners(m_betweenQueue[0], m_betweenQueue[1], betweenTris);
                    emit(tris, 6, Topology::Triangles, spriteSnap(tris), between != nullptr ? betweenTris : nullptr);
                }
                m_queued = 0;
            }
            break;
        default:
            m_queued = 0;
            break;
        }
    }

    uint64_t Gs::textureKey()
    {
        const uint64_t attributes = (m_prmodecont & 1) ? m_prim : m_prmode;
        const int ctx = static_cast<int>((attributes >> 9) & 1);
        const Tex0 t = Tex0::fromRegister(m_tex0[ctx]);
        const uint32_t width = 1u << std::min(t.tw, 10u), height = 1u << std::min(t.th, 10u);
        uint32_t first = 0, count = 0;
        Vram::texturePages(t, width, height, first, count);
        // Two keys: one from the texture's place, format, palette and the version of the memory pages it lies in, which says
        // when to decode again; and the one returned, from its size and decoded pixels, so that a texture whose pages were
        // written (the game uploads glyphs and palettes into shared pages every frame) but whose texels did not change keeps
        // its GPU copy.
        uint64_t place = mix(0, t.tbp);
        place = mix(place, t.tbw);
        place = mix(place, t.psm);
        place = mix(place, t.tw);
        place = mix(place, t.th);
        if (t.indexed())
        {
            place = mix(place, t.psm == 0x14 ? t.csa : 0u);
            place = mix(place, m_clutHash);
        }
        const uint64_t where = mix(place, m_vram.version(first, count));
        auto known = m_contentOf.find(where);
        if (known != m_contentOf.end())
            return known->second;
        // Pages written again with the same bytes (the game's per-frame uploads): the content found before, as long as the GPU
        // side still has it; no decode and no hashing of the texels.
        const uint64_t bytes = mix(place, m_vram.contentHash(first, count));
        if (auto same = m_contentOfBytes.find(bytes); same != m_contentOfBytes.end() && m_decoded.count(same->second) != 0)
        {
            if (m_contentOf.size() > 50000)
                m_contentOf.clear();
            m_contentOf.emplace(where, same->second);
            return same->second;
        }
        TextureImage image;
        image.width = width;
        image.height = height;
        if (!m_vram.decode(t, width, height, m_clut, image.pixels))
        {
            warnOnce("texture format not read yet");
            image.pixels.assign(static_cast<size_t>(width) * height, 0xFFFF00FFu);
        }
        uint64_t key = mix(mix(0x51ED270B27u, width), height);
        for (uint32_t texel : image.pixels)
            key = (key ^ texel) * 0x100000001B3ull;
        key |= 1; // never 0
        if (m_contentOf.size() > 50000) // old places: forget them
            m_contentOf.clear();
        m_contentOf.emplace(where, key);
        if (m_contentOfBytes.size() > 50000)
            m_contentOfBytes.clear();
        m_contentOfBytes[bytes] = key;
        if (m_decoded.find(key) == m_decoded.end())
        {
            m_frame.newTextures.emplace(key, std::move(image));
            m_decoded.emplace(key, true);
            if (m_decoded.size() > 20000) // contents not seen for long: forget them (the GPU side drops unused textures too)
                m_decoded.clear();
        }
        return key;
    }

    // `written`: the blocks a palette load just wrote (Vram::loadClut). Only those, and any the cached copy replaced, can
    // differ from their copies; the fold is made again only when a block's hash changed.
    uint64_t Gs::hashClut(uint16_t written)
    {
        const uint16_t check = m_clutShadowValid ? static_cast<uint16_t>(written | m_clutUnchecked) : 0xFFFFu;
        m_clutUnchecked = 0;
        bool changed = !m_clutShadowValid;
        for (uint32_t b = 0; b < 16; ++b)
        {
            if (((check >> b) & 1u) == 0)
                continue;
            const uint32_t *entries = m_clut + b * 16u;
            uint32_t *shadow = m_clutShadow + b * 16u;
            if (!m_clutShadowValid || std::memcmp(entries, shadow, 16u * sizeof(uint32_t)) != 0)
            {
                uint64_t block = 0;
                for (uint32_t i = 0; i < 16; ++i)
                    block = mix(block, entries[i]);
                m_clutBlockHash[b] = block;
                std::memcpy(shadow, entries, 16u * sizeof(uint32_t));
                changed = true;
            }
        }
        m_clutShadowValid = true;
        if (changed)
        {
            uint64_t h = 0;
            for (uint32_t b = 0; b < 16; ++b)
                h = mix(h, m_clutBlockHash[b]);
            m_clutFold = h;
        }
        return m_clutFold;
    }

    DrawState Gs::currentState(Topology topology)
    {
        const uint64_t clock = m_vram.clock();
        if (m_lastStateValid && topology == m_lastTopology && m_clutHash == m_lastClutHash && clock == m_lastVramClock)
            return m_lastState;
        m_lastState = computeState(topology);
        m_lastTopology = topology;
        m_lastClutHash = m_clutHash;
        m_lastVramClock = clock;
        m_lastStateValid = true;
        return m_lastState;
    }

    DrawState Gs::computeState(Topology topology)
    {
        const uint64_t attributes = (m_prmodecont & 1) ? m_prim : m_prmode;
        const int ctx = static_cast<int>((attributes >> 9) & 1);
        DrawState s;
        s.topology = topology;
        if (((attributes >> 4) & 1) != 0) // TME
        {
            const Tex0 t = Tex0::fromRegister(m_tex0[ctx]);
            s.textured = 1;
            s.tfx = static_cast<uint8_t>(t.tfx);
            s.tcc = static_cast<uint8_t>(t.tcc);
            s.linear = static_cast<uint8_t>((m_tex1[ctx] >> 5) & 1);
            if (frameBufferTexture(t, ctx, m_feedbackOrigin))
            {
                // A picture the game drew earlier (the other field buffer): the previous native frame, at its own place.
                s.texture = kPreviousFrame;
                s.wms = s.wmt = 1;
                return finishState(s, attributes, ctx);
            }
            const uint64_t clamp = m_clamp[ctx];
            s.wms = static_cast<uint8_t>(clamp & 3);
            s.wmt = static_cast<uint8_t>((clamp >> 2) & 3);
            if (s.wms >= 2)
            {
                s.region[0] = static_cast<uint16_t>((clamp >> 4) & 0x3FF);
                s.region[1] = static_cast<uint16_t>((clamp >> 14) & 0x3FF);
            }
            if (s.wmt >= 2)
            {
                s.region[2] = static_cast<uint16_t>((clamp >> 24) & 0x3FF);
                s.region[3] = static_cast<uint16_t>((clamp >> 34) & 0x3FF);
            }
            s.texture = textureKey();
        }
        return finishState(s, attributes, ctx);
    }

    // A texture that starts in one of the frame buffers the game drew into in an earlier frame. `origin` gets the texture's
    // place in that buffer, in pixels and field lines.
    bool Gs::frameBufferTexture(const Tex0 &t, int ctx, float origin[2]) const
    {
        if (t.psm != 0x00 || (t.tbp % 32u) != 0u) // CT32 from a page start: the only case the game has
            return false;
        for (const DrawBuffer &buffer : m_drawBuffers)
        {
            if (buffer.width == 0)
                continue;
            const uint32_t first = buffer.page * 32u, end = (buffer.page + buffer.width * buffer.rows) * 32u;
            if (t.tbp < first || t.tbp >= end)
                continue;
            const uint32_t page = (t.tbp - first) / 32u;
            origin[0] = static_cast<float>((page % buffer.width) * 64u);
            origin[1] = static_cast<float>((page / buffer.width) * 32u);
            const uint32_t height = 1u << std::min(t.th, 10u);
            if (height > 32u && t.tbw != buffer.width)
                warnOnce("frame buffer read as a texture with another width, drawn as if it had the buffer's");
            if (buffer.page == static_cast<uint32_t>(m_frameReg[ctx] & 0x1FF))
                warnOnce("the frame buffer being drawn read as a texture, drawn from the previous frame");
            return true;
        }
        return false;
    }

    DrawState Gs::finishState(DrawState &s, uint64_t attributes, int ctx)
    {
        if (((attributes >> 6) & 1) != 0) // ABE
        {
            const uint64_t alpha = m_alpha[ctx];
            const uint32_t a = alpha & 3, b = (alpha >> 2) & 3, c = (alpha >> 4) & 3, d = (alpha >> 6) & 3;
            s.fixAlpha = static_cast<uint8_t>((alpha >> 32) & 0xFF);
            if (a == 0 && b == 1 && c == 0 && d == 1)
                s.blend = BlendMix;
            else if (a == 0 && b == 2 && c == 0 && d == 1)
                s.blend = BlendAdd;
            else if (a == 0 && b == 1 && c == 2 && d == 1)
                s.blend = BlendMixFix;
            else if (a == 0 && b == 2 && c == 2 && d == 1)
                s.blend = BlendAddFix;
            else if (a == 2 && b == 0 && c == 0 && d == 1)
                s.blend = BlendSubtract;
            else
            {
                warnOnce("blend equation not mapped yet, drawn as a mix");
                s.blend = BlendMix;
            }
        }
        const uint64_t test = m_test[ctx];
        const bool ate = (test & 1) != 0;
        const uint32_t atst = (test >> 1) & 7, afail = (test >> 12) & 3;
        s.alphaRef = static_cast<uint8_t>((test >> 4) & 0xFF);
        s.alphaTest = static_cast<uint8_t>(ate ? atst : 1u);
        s.alphaFail = static_cast<uint8_t>(afail);
        s.depthTest = static_cast<uint8_t>(((test >> 16) & 1) ? ((test >> 17) & 3) : 1u);
        s.depthWrite = ((m_zbuf[ctx] >> 32) & 1) ? 0 : 1;
        if (ate && atst == 0) // every pixel fails: AFAIL says what is still written
        {
            s.alphaTest = 1;
            if (afail == 1) // frame buffer only
                s.depthWrite = 0;
            else if (afail == 2) // Z only
                s.colorWrite = 0;
            else if (afail == 3) // RGB only
                s.depthWrite = 0;
            else
                s.colorWrite = 0, s.depthWrite = 0;
        }
        else if (ate && atst != 1 && afail != 0)
            warnOnce("alpha test with a fail mode other than keep, drawn as keep");
        if (((attributes >> 5) & 1) != 0) // FGE
        {
            s.fog = 1;
            s.fogColor = static_cast<uint32_t>(m_fogcol & 0xFFFFFF);
        }
        const uint64_t sc = m_scissor[ctx];
        s.scissor[0] = static_cast<uint16_t>(sc & 0x7FF);
        s.scissor[1] = static_cast<uint16_t>((sc >> 16) & 0x7FF);
        s.scissor[2] = static_cast<uint16_t>(((sc >> 32) & 0x7FF) * 2);
        s.scissor[3] = static_cast<uint16_t>(((sc >> 48) & 0x7FF) * 2 + 1);
        return s;
    }

    void Gs::emit(const Vertex *v, int count, Topology topology, uint8_t snap, const Vertex *between)
    {
        DrawState state;
        if (!drawStateFor(v, count, topology, snap, state))
            return;
        const uint32_t first = static_cast<uint32_t>(m_frame.vertices.size());
        putVertices(v, count, state, between);
        addToBatch(state, first, static_cast<uint32_t>(count));
    }

    // The state a primitive of these vertices draws with; false when it draws nothing (no colour or depth written).
    bool Gs::drawStateFor(const Vertex *v, int count, Topology topology, uint8_t snap, DrawState &state)
    {
        state = currentState(topology);
        if (state.textured && state.texture != kPreviousFrame)
            state.snap = snap;
        if (m_span != 0 && !(state.textured && state.texture == kPreviousFrame))
        {
            if (m_span == 2)
                state.hud = 2;
            else if (m_fromVu)
                state.hud = 1; // a model: the whole of it the same way
            else
            {
                float minX = v[0].x, maxX = v[0].x;
                for (int i = 1; i < count; ++i)
                    minX = std::min(minX, v[i].x), maxX = std::max(maxX, v[i].x);
                state.hud = minX <= 0.5f && maxX >= 639.5f ? 0 : 1; // across the whole width: a background, a fade, the Z clear
            }
        }
        if (m_between) // the world: as the camera has it between the frames (render_look.h)
        {
            if (m_sky)
                state.late = LateSky;
            else if (m_label)
                state.late = LateLabel;
            else if (m_fromVu && m_span == 0)
            {
                state.late = m_player ? LatePlayer : LateWorld;
                const int ctx = static_cast<int>((((m_prmodecont & 1) ? m_prim : m_prmode) >> 9) & 1);
                m_frame.look.offset[0] = offsetX(ctx);
                m_frame.look.offset[1] = offsetY(ctx);
            }
        }
        if (m_tintExtras) // MMPC_EXTRAS_DEBUG: flat magenta, shown whatever the depth and alpha tests would say
            state.depthTest = 1, state.alphaTest = 1, state.textured = 0, state.fog = 0, state.blend = 0;
        return !(state.colorWrite == 0 && state.depthWrite == 0);
    }

    // One primitive's vertices into the frame: a flat one shaded with its last vertex, a frame-buffer read's texture
    // coordinates made the frame's.
    void Gs::putVertices(const Vertex *v, int count, const DrawState &state, const Vertex *between)
    {
        const uint64_t attributes = (m_prmodecont & 1) ? m_prim : m_prmode;
        const bool flat = ((attributes >> 3) & 1) == 0;
        const bool previousFrame = state.texture == kPreviousFrame;
        float size[2] = {1.0f, 1.0f};
        if (previousFrame)
        {
            const uint64_t attributesNow = (m_prmodecont & 1) ? m_prim : m_prmode;
            const Tex0 t = Tex0::fromRegister(m_tex0[(attributesNow >> 9) & 1]);
            size[0] = static_cast<float>(1u << std::min(t.tw, 10u));
            size[1] = static_cast<float>(1u << std::min(t.th, 10u));
        }
        const auto put = [&](std::vector<Vertex> &into, const Vertex *from) {
            if (!flat && !previousFrame)
            {
                into.insert(into.end(), from, from + count);
                return;
            }
            for (int i = 0; i < count; ++i)
            {
                Vertex out = from[i];
                if (flat)
                    out.rgba = from[count - 1].rgba; // the GS shades a flat primitive with its last vertex
                if (previousFrame) // texture coordinates -> the frame's, 0..1 over 640 x 224 (s and t keep their q)
                {
                    out.s = (m_feedbackOrigin[0] * out.q + out.s * size[0]) / 640.0f;
                    out.t = (m_feedbackOrigin[1] * out.q + out.t * size[1]) / 224.0f;
                }
                into.push_back(out);
            }
        };
        put(m_frame.vertices, v);
        // MMPC_HIGH_REFRESH: the in-between vertices beside them, made the same way (each the vertex itself when there is none)
        if (m_between)
            put(m_frame.betweenVertices, between != nullptr ? between : v);
    }

    // `count` vertices from `first` drawn with `state`: onto the last batch when it has the same state.
    void Gs::addToBatch(const DrawState &state, uint32_t first, uint32_t count, bool strips)
    {
        if (!m_frame.batches.empty() && m_frame.batches.back().strips == strips && m_frame.batches.back().state == state)
            m_frame.batches.back().count += count;
        else
            m_frame.batches.push_back(Batch{state, first, count, strips});
    }

    // A plain triangle strip from a VU1 program (no register writes between its vertices, each with its colour and
    // texture coordinates, the queue empty after the packet's PRIM): what vertex by vertex through the queue and kick
    // would draw, in the same order with the same state, with the state looked up and its batch found once. Leaves the
    // queue and registers as that would. False (nothing done) for any other packet.
    bool Gs::vuStrip(const VuPacket &packet)
    {
        if ((m_prim & 7) != 4 || m_queued != 0 || m_tintExtras)
            return false;
        const size_t n = packet.vertices.size();
        if (n == 0)
            return false;
        for (const VuVertex &in : packet.vertices)
            if (in.beforeCount != 0 || in.stale || !in.hasSt || !in.hasRgba)
                return false;
        stripRun(packet.vertices.data(), n);
        return true;
    }

    // n vertices of a triangle strip, the queue empty before them, none with writes, stale or without ST or RGBAQ: the
    // triangles vertex by vertex through the queue would draw, then the queue and registers as they would leave them.
    void Gs::stripRun(const VuVertex *v, size_t n)
    {
        m_tail = Tail{}; // all it left is written over below
        m_strip.resize(n);
        if (m_between)
            m_betweenStrip.resize(n);
        bool drawn = false;
        for (size_t j = 0; j < n; ++j)
        {
            m_strip[j] = makeVertex(v[j]);
            if (m_between)
                m_betweenStrip[j] = betweenOf(v[j], m_strip[j]);
            drawn = drawn || (j >= 2 && !v[j].adc);
        }
        if (drawn)
        {
            DrawState state;
            if (drawStateFor(m_strip.data(), 3, Topology::Triangles, 0, state))
            {
                const uint32_t first = static_cast<uint32_t>(m_frame.vertices.size());
                uint32_t count = 0;
                const uint64_t attributes = (m_prmodecont & 1) ? m_prim : m_prmode;
                if (((attributes >> 3) & 1) != 0 && state.texture != kPreviousFrame) // as putVertices copies these, all at once
                {
                    const auto triangles = [&](std::vector<Vertex> &into, const std::vector<Vertex> &strip) {
                        if (m_triangles.size() < 3 * n)
                            m_triangles.resize(3 * n);
                        Vertex *out = m_triangles.data();
                        for (size_t j = 2; j < n; ++j)
                            if (!v[j].adc)
                            {
                                std::memcpy(out, &strip[j - 2], 3 * sizeof(Vertex));
                                out += 3;
                            }
                        into.insert(into.end(), m_triangles.data(), out);
                        count = static_cast<uint32_t>(out - m_triangles.data());
                    };
                    triangles(m_frame.vertices, m_strip);
                    if (m_between)
                        triangles(m_frame.betweenVertices, m_betweenStrip);
                }
                else
                    for (size_t j = 2; j < n; ++j)
                        if (!v[j].adc)
                        {
                            putVertices(&m_strip[j - 2], 3, state, m_between ? &m_betweenStrip[j - 2] : nullptr);
                            count += 3;
                        }
                addToBatch(state, first, count);
            }
        }
        // the queue and registers as the last vertices left them
        const VuVertex &last = v[n - 1];
        m_q = last.q;
        uint32_t rgba, qbits;
        std::memcpy(&rgba, last.rgba, 4);
        std::memcpy(&qbits, &m_q, 4);
        m_rgbaq = rgba | (static_cast<uint64_t>(qbits) << 32);
        if (n >= 3)
        {
            m_queue[0] = m_strip[n - 2];
            m_queue[1] = m_strip[n - 1];
            m_queue[2] = m_strip[n - 1];
            if (m_between)
            {
                m_betweenQueue[0] = m_betweenStrip[n - 2];
                m_betweenQueue[1] = m_betweenStrip[n - 1];
                m_betweenQueue[2] = m_betweenStrip[n - 1];
            }
            m_queued = 2;
        }
        else
        {
            for (size_t j = 0; j < n; ++j)
            {
                m_queue[j] = m_strip[j];
                if (m_between)
                    m_betweenQueue[j] = m_betweenStrip[j];
            }
            m_queued = static_cast<int>(n);
        }
    }

    // MMPC_FRAME_HASH=1: what a frame draws (its vertices, and each batch's range and state, field by field) as one number,
    // logged per frame, so two runs of the same script with the deterministic timer (PS2X_TIMER0=frame) can be compared
    // frame for frame. Not the textures' pixels: a batch's texture key is a hash of them. An untextured batch's S, T and Q
    // are left out: nothing reads them (a model program sends whatever its memory holds there), so they never reach a pixel.
    uint64_t Gs::frameHash(const Frame &frame)
    {
        uint64_t h = 0x84222325CBF29CE4ull;
        const auto word = [&h](uint64_t v) { h = (h ^ v) * 0x100000001B3ull; h ^= h >> 29; };
        const auto bytes = [&word](const void *data, size_t size) {
            const uint8_t *p = static_cast<const uint8_t *>(data);
            size_t i = 0;
            for (; i + 8 <= size; i += 8)
            {
                uint64_t v;
                std::memcpy(&v, p + i, 8);
                word(v);
            }
            for (; i < size; ++i)
                word(p[i]);
        };
        // MMPC_FRAME_HASH=2 leaves out DrawState::hud, and with it where that alone starts a new batch: the marks behind it are
        // only made with widescreen, a longer view or high refresh on, and it changes nothing in a 4:3 frame.
        static const bool s_noHud = [] {
            const char *value = std::getenv("MMPC_FRAME_HASH");
            return value != nullptr && value[0] == '2';
        }();
        size_t covered = 0; // vertices outside every batch (none expected) are hashed whole, after the batches' own
        for (const Batch &b : frame.batches)
        {
            if (b.first + b.count > frame.vertices.size())
                continue;
            const Vertex *v = frame.vertices.data() + b.first;
            if (b.state.textured)
                bytes(v, b.count * sizeof(Vertex));
            else
                for (uint32_t i = 0; i < b.count; ++i)
                {
                    bytes(&v[i], offsetof(Vertex, s));
                    word(std::bit_cast<uint32_t>(v[i].fog));
                }
            covered += b.count;
        }
        if (covered != frame.vertices.size())
            bytes(frame.vertices.data(), frame.vertices.size() * sizeof(Vertex));
        for (size_t at = 0; at < frame.batches.size(); ++at)
        {
            Batch b = frame.batches[at];
            b.state.late = 0; // not in the hash: nothing of the frame itself goes by it
            if (s_noHud)
            {
                b.state.hud = 0;
                for (; at + 1 < frame.batches.size() && frame.batches[at + 1].first == b.first + b.count; ++at)
                {
                    DrawState next = frame.batches[at + 1].state;
                    next.hud = next.late = 0;
                    if (!(next == b.state))
                        break;
                    b.count += frame.batches[at + 1].count;
                }
            }
            const DrawState &s = b.state;
            word(b.first);
            word(b.count);
            word(static_cast<uint64_t>(s.topology) | (uint64_t{s.textured} << 8) | (uint64_t{s.tfx} << 16) |
                 (uint64_t{s.tcc} << 24) | (uint64_t{s.linear} << 32) | (uint64_t{s.wms} << 40) | (uint64_t{s.wmt} << 48) |
                 (uint64_t{s.snap} << 56));
            for (uint16_t r : s.region)
                word(r);
            word(uint64_t{s.hud} | (uint64_t{s.blend} << 8) | (uint64_t{s.fixAlpha} << 16) | (uint64_t{s.alphaTest} << 24) |
                 (uint64_t{s.alphaRef} << 32) | (uint64_t{s.alphaFail} << 40) | (uint64_t{s.depthTest} << 48) |
                 (uint64_t{s.depthWrite} << 56));
            word(uint64_t{s.colorWrite} | (uint64_t{s.fog} << 8) | (uint64_t{s.fogColor} << 16));
            word(s.texture);
            for (uint16_t c : s.scissor)
                word(c);
        }
        word(frame.wide ? 1u : 0u);
        return h;
    }

    void flatten(const Frame &frame, const StripArrays &strips, Frame &out)
    {
        out.number = frame.number;
        out.wide = frame.wide;
        const bool between = !frame.betweenVertices.empty() || !strips.between.empty();
        for (const Batch &b : frame.batches)
        {
            const uint32_t first = static_cast<uint32_t>(out.vertices.size());
            if (!b.strips)
            {
                out.vertices.insert(out.vertices.end(), frame.vertices.begin() + b.first, frame.vertices.begin() + b.first + b.count);
                if (between)
                    out.betweenVertices.insert(out.betweenVertices.end(), frame.betweenVertices.begin() + b.first,
                                               frame.betweenVertices.begin() + b.first + b.count);
            }
            else
                for (size_t i = 3 * static_cast<size_t>(b.first); i < 3 * static_cast<size_t>(b.first + b.count); i += 3)
                    if (strips.indices[i] != strips.indices[i + 2])
                        for (int k = 0; k < 3; ++k)
                        {
                            out.vertices.push_back(strips.vertices[strips.indices[i + k]]);
                            if (between)
                                out.betweenVertices.push_back(strips.between[strips.indices[i + k]]);
                        }
            const uint32_t count = static_cast<uint32_t>(out.vertices.size()) - first;
            if (count == 0)
                continue;
            if (!out.batches.empty() && out.batches.back().state == b.state)
                out.batches.back().count += count;
            else
                out.batches.push_back(Batch{b.state, first, count});
        }
    }

    // The test runs' lines on a finished frame (MMPC_FRAME_HASH, MMPC_FRAME_HASH_AT).
    void Gs::logFrame(const Frame &built) const
    {
        static const bool wanted = std::getenv("MMPC_FRAME_HASH") != nullptr || std::getenv("MMPC_FRAME_HASH_AT") != nullptr;
        if (!wanted)
            return;
        Frame flat;
        if (built.stripTriangles != 0)
        {
            StripArrays arrays;
            if (m_workOut == nullptr || !m_workOut(m_workOutUser, built, arrays))
            {
                std::cerr << "[render] frame " << built.number << ": its strips could not be worked out for the hash" << std::endl;
                return;
            }
            flatten(built, arrays, flat);
        }
        const Frame &frame = built.stripTriangles == 0 ? built : flat;
        static const bool logHash = [] {
            const char *value = std::getenv("MMPC_FRAME_HASH");
            return value != nullptr && (value[0] == '1' || value[0] == '2');
        }();
        // each line written whole, so other threads' output cannot land inside it
        const auto logLine = [](const std::ostringstream &line) {
            const std::string text = line.str() + "\n";
            std::cerr.write(text.data(), static_cast<std::streamsize>(text.size()));
            std::cerr.flush();
        };
        if (logHash)
        {
            std::ostringstream line;
            line << "[render] frame " << frame.number << " hash " << std::hex << frameHash(frame) << std::dec << " vertices "
                 << frame.vertices.size() << " batches " << frame.batches.size();
            if (m_between) // the in-between picture's vertices, drawn by the same batches
            {
                Frame other;
                other.vertices = frame.betweenVertices;
                other.batches = frame.batches;
                line << " between " << std::hex << frameHash(other) << std::dec;
            }
            logLine(line);
        }
        // MMPC_FRAME_HASH_AT=N: frame N batch by batch (its range, main state and the hash of it alone), to find where two
        // runs part
        static const long hashAt = [] {
            const char *value = std::getenv("MMPC_FRAME_HASH_AT");
            return value != nullptr ? std::strtol(value, nullptr, 0) : -1L;
        }();
        if (hashAt >= 0 && frame.number == static_cast<uint64_t>(hashAt))
            for (size_t i = 0; i < frame.batches.size(); ++i)
            {
                const Batch &b = frame.batches[i];
                Frame one;
                one.vertices.assign(frame.vertices.begin() + b.first, frame.vertices.begin() + b.first + b.count);
                one.batches.push_back(Batch{b.state, 0, b.count});
                const DrawState &s = b.state;
                std::ostringstream line;
                line << "[render] frame " << frame.number << " batch " << i << " first " << b.first << " count " << b.count
                     << " topology " << static_cast<int>(s.topology) << " texture " << std::hex << s.texture << " hud "
                     << static_cast<int>(s.hud) << " blend " << static_cast<int>(s.blend) << " hash " << frameHash(one) << std::dec;
                logLine(line);
            }
    }

    Frame Gs::takeFrame(bool wide)
    {
        m_frame.wide = wide; // before the hash, which covers it
        // The buffer this frame was drawn into, for later frames that read it back.
        {
            const uint32_t page = static_cast<uint32_t>(m_frameReg[0] & 0x1FF);
            const uint32_t width = static_cast<uint32_t>((m_frameReg[0] >> 16) & 0x3F);
            const uint32_t lines = static_cast<uint32_t>((m_scissor[0] >> 48) & 0x7FF) + 1u;
            bool known = false;
            for (DrawBuffer &buffer : m_drawBuffers)
                if (buffer.page == page && buffer.width != 0)
                {
                    buffer.width = width, buffer.rows = (lines + 31u) / 32u;
                    known = true;
                }
            if (!known && width != 0)
            {
                m_drawBuffers[m_nextDrawBuffer] = DrawBuffer{page, width, (lines + 31u) / 32u};
                m_nextDrawBuffer = (m_nextDrawBuffer + 1) % 4;
            }
        }
        settle();
        logFrame(m_frame);
        Frame out = std::move(m_frame);
        m_frame = Frame{};
        m_frame.number = out.number + 1;
        m_span = 0;
        m_sky = m_label = false;
        m_tintExtras = false;
        m_lastStateValid = false; // the frame buffers drawn into changed
        return out;
    }

    void Gs::reuseBuffers(std::vector<Vertex> &&vertices, std::vector<Batch> &&batches, std::vector<Vertex> &&between)
    {
        if (m_frame.betweenVertices.empty() && between.capacity() > m_frame.betweenVertices.capacity())
        {
            between.clear();
            m_frame.betweenVertices = std::move(between);
        }
        if (m_frame.vertices.empty() && vertices.capacity() > m_frame.vertices.capacity())
        {
            vertices.clear();
            m_frame.vertices = std::move(vertices);
        }
        if (m_frame.batches.empty() && batches.capacity() > m_frame.batches.capacity())
        {
            batches.clear();
            m_frame.batches = std::move(batches);
        }
    }
}
