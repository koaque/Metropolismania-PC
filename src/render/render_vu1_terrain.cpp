// The terrain passes as native code (plan N4): the base ground 0x1A5EB0, the water bottom 0x1AA340, the lit roads
// 0x1A91C0 (quads) and the cliff sides 0x1A76F0 (triangles). What they do is in docs/RENDER_PIPELINE.md ("Terrain: one
// quad buffer, many passes"); written from the microcode, checked against captured runs (render_vu1.cpp).
//
// VU1 data memory as they use it (qwords): 0x00-0x03 screen matrix, 0x04-0x07 clip matrix, 0x08-0x0B light direction
// matrix, 0x0C-0x0F light colours and ambient, 0x10.w / 0x11.w fog a and b; the pass's parameters: 0x1C colour scale,
// 0x1D TEX0, 0x1E.x output offset, 0x1F the GIF tag (NLOOP: the quads or triangles a batch holds), 0x20.x PRIM (the cliff
// sides: 0x20.y scales a corner's height into its texture t), 0x21-0x2C texture-coordinate sets, 0x2D.w the flag mask,
// 0x2E.x / .y the water bottom's height scale and offset. A batch at TOP: four qwords a quad (corners as floats, their w
// words: TEX0's low word, the texture-coordinate set's address, the flags, 1.0), or three a triangle.

#include "render_vu1.h"
#include "render_vu1_math.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>
#include <utility>

namespace mm::render
{
    namespace
    {
        // Vec4 and transform (in the VU's MULA / MADDA order): render_vu1_math.h, four lanes at once on x64.
        using vumath::Vec4;
        using vumath::transform;

        Vec4 load(const VuMemory &m, uint32_t address)
        {
            return {m.real(address, 0), m.real(address, 1), m.real(address, 2), m.real(address, 3)};
        }

        // a x b, as OPMULA / OPMSUB give it
        Vec4 cross(const Vec4 &a, const Vec4 &b)
        {
            return {a.y * b.z - b.y * a.z, a.z * b.x - b.z * a.x, a.x * b.y - b.x * a.y, 0.0f};
        }

        // ESADD, ERSQRT: the vector over its length
        Vec4 normalized(const Vec4 &v)
        {
            const float k = 1.0f / std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            return {v.x * k, v.y * k, v.z * k, v.w};
        }

        uint32_t clipBits(const Vec4 &v)
        {
            const float w = std::fabs(v.w);
            uint32_t bits = 0;
            bits |= v.x > w ? 1u : 0u;
            bits |= v.x < -w ? 2u : 0u;
            bits |= v.y > w ? 4u : 0u;
            bits |= v.y < -w ? 8u : 0u;
            bits |= v.z > w ? 16u : 0u;
            bits |= v.z < -w ? 32u : 0u;
            return bits;
        }

        uint8_t toByte(float f)
        {
            return static_cast<uint8_t>(static_cast<uint32_t>(vuFtoi0(f)));
        }

        int32_t vi16(const VuMemory &m, uint32_t address, int lane)
        {
            return static_cast<int16_t>(m.word(address, lane));
        }

        // What every terrain pass shares: the camera, the fog, the light.
        class TerrainProgram : public VuProgram
        {
        public:
            explicit TerrainProgram(bool between) : m_between(between) {}

        protected:
            void setupCamera(const VuMemory &m)
            {
                for (int i = 0; i < 4; ++i)
                {
                    m_screen[i] = load(m, 0 + i);
                    m_clip[i] = load(m, 4 + i);
                }
                m_fogA = m.real(16, 3);
                m_fogB = m.real(17, 3);
                m_ready = true;
            }

            void takeCamera(const float (&vf)[32][4])
            {
                for (int i = 0; i < 4; ++i)
                {
                    m_screen[i] = {vf[1 + i][0], vf[1 + i][1], vf[1 + i][2], vf[1 + i][3]};
                    m_clip[i] = {vf[5 + i][0], vf[5 + i][1], vf[5 + i][2], vf[5 + i][3]};
                }
                m_fogA = vf[9][3];
                m_fogB = vf[10][3];
                m_ready = true;
            }

            // A corner to the screen: position, 1 / w, fog (a + b / w, within 0..255).
            void project(const Vec4 &corner, Vec4 &screen, float &q, float &fog) const
            {
                const Vec4 t = transform(corner, m_screen);
                q = 1.0f / t.w;
                screen = {t.x * q, t.y * q, t.z * q, t.w * q};
                fog = std::max(std::min(m_fogA + m_fogB * q, 255.0f), 0.0f);
            }

            // A face's colour: its normal through the light direction matrix, each term at least 0, through the light
            // colours plus the ambient, times the pass's colour scale, at most 255.
            static void faceColour(const VuMemory &m, const Vec4 &normal, uint8_t rgba[4])
            {
                Vec4 terms;
                for (int i = 0; i < 4; ++i)
                    terms[i] = std::max((m.real(8, i) * normal.x + m.real(9, i) * normal.y) + m.real(10, i) * normal.z, 0.0f);
                for (int i = 0; i < 4; ++i)
                {
                    const float c = ((m.real(12, i) * terms.x + m.real(13, i) * terms.y) + m.real(14, i) * terms.z) + m.real(15, i);
                    rgba[i] = toByte(std::min(m.real(28, i) * c, 255.0f));
                }
            }

            uint32_t clipOf(const Vec4 &corner) const { return clipBits(transform(corner, m_clip)); }

            // A batch put off (VuPacketList::store): its job, with `run` and room for `faces` faces behind it. The in-between
            // run's has the constants alone but for the water's (FaceRun::OwnBefore). Null when the program is to work the batch out itself.
            StripJob *putOff(const VuMemory &m, FaceRun run, uint32_t faces, VuPacketList &out) const
            {
                const bool whole = !m_between || (run.flags & FaceRun::OwnBefore) != 0;
                run.count = whole ? faces : 0u;
                if (faces == 0)
                    run.sets = 0;
                const uint32_t bytes = !whole ? 0u : static_cast<uint32_t>(sizeof(FaceRun)) + 16u * (run.sets + run.corners() * faces);
                StripJob *job = out.store()->add(bytes);
                StripConstants &c = job->constants;
                std::memcpy(c.screen, m_screen, sizeof(c.screen));
                std::memcpy(c.clip, m_clip, sizeof(c.clip));
                std::memcpy(c.light, m.qword(8), sizeof(c.light));
                std::memcpy(c.lightColour, m.qword(12), sizeof(c.lightColour));
                std::memcpy(c.batchColour, m.qword(28), sizeof(c.batchColour));
                c.fogA = m_fogA, c.fogB = m_fogB;
                if (whole)
                {
                    auto *kept = new (job->batch()) FaceRun(run);
                    std::memcpy(kept->set(run.setsFirst), m.qword(run.setsFirst), 16u * run.sets);
                }
                VuPacket &packet = out.add();
                packet.tagLo = tagWord(m, 31, 0);
                packet.tagHi = tagWord(m, 31, 2);
                packet.faces = job;
                return job;
            }
            // How many of a batch's quads have the pass's flags, and whether each of those finds its texture coordinates (four qwords
            // from its set's place plus `further`) among the ones `run` keeps.
            static bool facesOf(const VuMemory &m, uint32_t top, int32_t count, int32_t mask, FaceRun &run, uint32_t further, uint32_t &faces)
            {
                faces = 0;
                run.flags &= ~FaceRun::EndsSkipped;
                for (int32_t i = 0; i < count; ++i)
                {
                    const uint32_t q = top + 4u * static_cast<uint32_t>(i);
                    if ((vi16(m, q + 2, 3) & mask) == 0)
                    {
                        run.flags |= i + 1 == count ? static_cast<uint32_t>(FaceRun::EndsSkipped) : 0u;
                        continue;
                    }
                    ++faces;
                    const uint32_t set = static_cast<uint16_t>(m.word(q + 1, 3));
                    if (set < run.setsFirst || set + further + 4u > run.setsFirst + run.sets)
                        return false;
                }
                return true;
            }
            static FaceRun &runOf(StripJob *job) { return *reinterpret_cast<FaceRun *>(job->batch()); }

            static uint64_t tagWord(const VuMemory &m, uint32_t address, int lane)
            {
                return static_cast<uint64_t>(m.word(address, lane)) | (static_cast<uint64_t>(m.word(address, lane + 1)) << 32);
            }

            Vec4 m_screen[4], m_clip[4];
            float m_fogA = 0, m_fogB = 0;
            bool m_ready = false;
            bool m_between; // the in-between VIF1's
        };

        // The quad passes. Per quad: TEX0 and PRIM, then the corners in strip order 0, 1, 3, 2 with the quad's
        // texture-coordinate set in that order; lit passes give corners 0 and 1 the colour of the face (0, 1, 3) and
        // corners 3 and 2 that of (1, 3, 2), each from its normalized normal, the others one colour for all. The last two
        // corners' drawing kick is off when any corner fails the clip test; a quad whose flags miss the pass's mask is left
        // as it was in the output buffer but for those two ADC bits.
        struct QuadConfig
        {
            bool textureFromQuad; // TEX0's low word from the quad and the high word from 0x1D, else 0x1D whole
            enum class Colour
            {
                Lit,         // per face, times 0x1C
                Scale,       // 0x1C as integers, taken at setup
                ScaleAmbient // 0x1C times the ambient light (0x0F) in red, green and blue, at setup
            } colour;
            bool maskAtSetup;  // the flag mask from 0x2D.x at setup, else from 0x2D.w per batch
            enum class Height
            {
                Kept,
                ScaleOffset,  // height times 0x2E.x plus 0x2E.y, per batch (the water bottom)
                OffsetAtSetup // height plus 0x2E.y, taken at setup (the snowy ground)
            } height;
            // Whose 1 / w each strip slot's texture coordinates are multiplied by (a corner). Normally the slot's own
            // corner; the rain ground's software pipelining multiplies slot 1's by corner 2's (the DIV for corner 2 has
            // already landed when that MULq issues) and slot 3's by corner 3's.
            int qCorner[4] = {0, 1, 3, 2};
        };

        class QuadPass final : public TerrainProgram
        {
        public:
            QuadPass(const QuadConfig &config, bool between) : TerrainProgram(between), m_config(config) {}

            void run(VuMemory &m, int32_t entry, uint32_t top, uint32_t /*itop*/, VuPacketList &out) override
            {
                if (entry == 0)
                    setup(m);
                else if (entry < 0)
                {
                    if (!m_ready)
                        setup(m);
                    batch(m, top, out);
                }
            }

            bool takeRegisters(const float (&vf)[32][4], const int32_t (&vi)[16]) override
            {
                takeCamera(vf);
                for (int i = 0; i < 4; ++i) // vf27: the constant colour as integers
                {
                    uint32_t bits;
                    std::memcpy(&bits, &vf[27][i], 4);
                    m_constant[i] = static_cast<uint8_t>(bits);
                }
                m_setupMask = vi[9];
                m_setupOffset = vf[19][1];
                return true;
            }

        private:
            void setup(const VuMemory &m)
            {
                setupCamera(m);
                for (int i = 0; i < 4; ++i)
                {
                    float c = m.real(28, i);
                    if (m_config.colour == QuadConfig::Colour::ScaleAmbient && i < 3)
                        c *= m.real(15, i);
                    m_constant[i] = toByte(c);
                }
                m_setupMask = vi16(m, 45, 0);
                m_setupOffset = m.real(46, 1);
            }

            void batch(VuMemory &m, uint32_t top, VuPacketList &out)
            {
                const int32_t count = vi16(m, 31, 0) & 0x7FFF;
                const int32_t mask = m_config.maskAtSetup ? m_setupMask : vi16(m, 45, 3);
                const uint32_t prim = static_cast<uint16_t>(m.word(32, 0));
                if (out.store() != nullptr && putOffBatch(m, top, count, mask, prim, out))
                    return;
                VuPacket &packet = out.add();
                packet.tagLo = tagWord(m, 31, 0);
                packet.tagHi = tagWord(m, 31, 2);
                packet.vertices.reserve(static_cast<size_t>(count) * 4);
                for (int32_t i = 0; i < count; ++i)
                {
                    const uint32_t q = top + 4u * static_cast<uint32_t>(i);
                    const std::span<VuVertex, 4> corner(appendVertices(packet.vertices, 4), 4); // in strip order, built in place
                    corner[0].beforeCount = 2;
                    corner[0].before[1] = {0x00, prim, false}; // PRIM, written for every quad
                    if ((vi16(m, q + 2, 3) & mask) == 0)
                    {
                        corner[0].before[0].stale = true;
                        for (VuVertex &v : corner)
                            v.stale = true;
                        corner[2].adc = corner[3].adc = true;
                        continue;
                    }
                    Vec4 c[4];
                    for (int k = 0; k < 4; ++k)
                    {
                        c[k] = load(m, q + k);
                        c[k].w = 1.0f;
                        if (m_config.height == QuadConfig::Height::ScaleOffset)
                            c[k].y = c[k].y * m.real(46, 0) + m.real(46, 1);
                        else if (m_config.height == QuadConfig::Height::OffsetAtSetup)
                            c[k].y = c[k].y + m_setupOffset;
                    }
                    const uint64_t low = m_config.textureFromQuad ? m.word(q, 3) : m.word(29, 0);
                    corner[0].before[0] = {0x06, low | (static_cast<uint64_t>(m.word(29, 1)) << 32), false}; // TEX0_1
                    const uint32_t set = static_cast<uint16_t>(m.word(q + 1, 3));
                    static const int kOrder[4] = {0, 1, 3, 2}; // strip slot -> corner
                    uint32_t clip = 0;
                    float cornerQ[4];
                    Vec4 screen[4];
                    float fog[4];
                    for (int k = 0; k < 4; ++k)
                    {
                        project(c[k], screen[k], cornerQ[k], fog[k]);
                        clip |= clipOf(c[k]);
                    }
                    for (int slot = 0; slot < 4; ++slot)
                    {
                        const int k = kOrder[slot];
                        const float w = cornerQ[m_config.qCorner[slot]];
                        VuVertex &v = corner[slot];
                        v.x = screen[k].x, v.y = screen[k].y, v.z = screen[k].z, v.fog = fog[k];
                        v.s = m.real(set + slot, 0) * w;
                        v.t = m.real(set + slot, 1) * w;
                        v.q = m.real(set + slot, 2) * w;
                    }
                    if (m_config.colour == QuadConfig::Colour::Lit)
                    {
                        faceColour(m, normalized(cross(c[0] - c[1], c[3] - c[0])), corner[0].rgba);
                        faceColour(m, normalized(cross(c[3] - c[1], c[2] - c[1])), corner[2].rgba);
                        std::copy(corner[0].rgba, corner[0].rgba + 4, corner[1].rgba);
                        std::copy(corner[2].rgba, corner[2].rgba + 4, corner[3].rgba);
                    }
                    else
                        for (VuVertex &v : corner)
                            std::copy(m_constant, m_constant + 4, v.rgba);
                    if (clip != 0) // ISW.w of 0x8000 over the whole word: F goes to 0 with it
                    {
                        corner[2].adc = corner[3].adc = true;
                        corner[2].fog = corner[3].fog = 0.0f;
                    }
                }
            }

            // The quads the pass draws, for the GPU. False when one's texture-coordinate set is not among the pass's.
            bool putOffBatch(const VuMemory &m, uint32_t top, int32_t count, int32_t mask, uint32_t prim, VuPacketList &out) const
            {
                FaceRun run;
                run.flags = m_config.colour == QuadConfig::Colour::Lit ? static_cast<uint32_t>(FaceRun::Lit) : 0u;
                std::memcpy(&run.constantColour, m_constant, 4);
                for (int slot = 0; slot < 4; ++slot)
                    run.qCorner |= static_cast<uint32_t>(m_config.qCorner[slot]) << (2 * slot);
                run.setsFirst = 0x21, run.sets = 12;
                run.tex0High = m.word(29, 1), run.tex0Low = m.word(29, 0);
                run.flags |= FaceRun::Textures | (m_config.textureFromQuad ? static_cast<uint32_t>(FaceRun::TextureOfFace) : 0u);
                run.prims[0] = prim;
                uint32_t faces = 0;
                if (!facesOf(m, top, count, mask, run, 0, faces))
                    return false;
                StripJob *job = putOff(m, run, faces, out);
                if (m_between)
                    return true;
                uint32_t *to = runOf(job).face(0);
                for (int32_t i = 0; i < count; ++i)
                {
                    const uint32_t q = top + 4u * static_cast<uint32_t>(i);
                    if ((vi16(m, q + 2, 3) & mask) == 0)
                        continue;
                    for (uint32_t k = 0; k < 4; ++k, to += 4)
                    {
                        std::memcpy(to, m.qword(q + k), 16);
                        float y = m.real(q + k, 1);
                        if (m_config.height == QuadConfig::Height::ScaleOffset)
                            y = y * m.real(46, 0) + m.real(46, 1);
                        else if (m_config.height == QuadConfig::Height::OffsetAtSetup)
                            y = y + m_setupOffset;
                        std::memcpy(to + 1, &y, 4);
                    }
                }
                return true;
            }

            QuadConfig m_config;
            uint8_t m_constant[4] = {};
            int32_t m_setupMask = 0;
            float m_setupOffset = 0;
        };

        // The cliff sides 0x1A76F0. Per triangle: TEX0 (low word from the triangle, high from 0x1D), its corners with the
        // set's s and q and a t from the corner's height (times 0x20.y), one colour from the face's normalized normal; the
        // third corner's drawing kick is off when a corner fails the clip test or the triangle turns away on screen. A
        // triangle without its flags is left as it was in the output buffer but for that ADC bit.
        class SidePass final : public TerrainProgram
        {
        public:
            using TerrainProgram::TerrainProgram;

            void run(VuMemory &m, int32_t entry, uint32_t top, uint32_t /*itop*/, VuPacketList &out) override
            {
                if (entry == 0)
                {
                    setupCamera(m);
                    m_heightScale = m.real(32, 1);
                }
                else if (entry < 0)
                {
                    if (!m_ready)
                        setup(m);
                    batch(m, top, out);
                }
            }

            bool takeRegisters(const float (&vf)[32][4], const int32_t (&)[16]) override
            {
                takeCamera(vf);
                m_heightScale = vf[29][1];
                return true;
            }

        private:
            void setup(const VuMemory &m)
            {
                setupCamera(m);
                m_heightScale = m.real(32, 1);
            }

            void batch(VuMemory &m, uint32_t top, VuPacketList &out)
            {
                const int32_t count = vi16(m, 31, 0) & 0x7FFF;
                if (out.store() != nullptr && putOffBatch(m, top, count, out))
                    return;
                VuPacket &packet = out.add();
                packet.tagLo = tagWord(m, 31, 0);
                packet.tagHi = tagWord(m, 31, 2);
                packet.vertices.reserve(static_cast<size_t>(count) * 3);
                for (int32_t i = 0; i < count; ++i)
                {
                    const uint32_t t = top + 3u * static_cast<uint32_t>(i);
                    const std::span<VuVertex, 3> corner(appendVertices(packet.vertices, 3), 3); // built in place
                    corner[0].beforeCount = 1;
                    if (vi16(m, t + 2, 3) == 0)
                    {
                        corner[0].before[0].stale = true;
                        for (VuVertex &v : corner)
                            v.stale = true;
                        corner[2].adc = true;
                        continue;
                    }
                    Vec4 c[3], s[3];
                    for (int k = 0; k < 3; ++k)
                    {
                        c[k] = load(m, t + k);
                        c[k].w = 1.0f;
                    }
                    corner[0].before[0] = {0x06, m.word(t, 3) | (static_cast<uint64_t>(m.word(29, 1)) << 32), false}; // TEX0_1
                    const uint32_t set = static_cast<uint16_t>(m.word(t + 1, 3));
                    uint8_t rgba[4];
                    faceColour(m, normalized(cross(c[0] - c[1], c[2] - c[0])), rgba);
                    uint32_t clip = 0;
                    for (int k = 0; k < 3; ++k)
                    {
                        float w, fog;
                        project(c[k], s[k], w, fog);
                        VuVertex &v = corner[k];
                        v.x = s[k].x, v.y = s[k].y, v.z = s[k].z, v.fog = fog;
                        v.s = m.real(set + k, 0) * w;
                        v.t = (c[k].y * m_heightScale) * w;
                        v.q = m.real(set + k, 2) * w;
                        std::copy(rgba, rgba + 4, v.rgba);
                        clip |= clipOf(c[k]);
                    }
                    // turned away: the cross product of (0 - 1) and (0 - 2) on screen below zero
                    const float e0x = s[0].x - s[1].x, e0y = s[0].y - s[1].y, e1x = s[0].x - s[2].x, e1y = s[0].y - s[2].y;
                    const bool away = e0x * e1y - e1x * e0y < 0.0f;
                    if (clip != 0 || away) // ISW.w of 0x8000 over the whole word: F goes to 0 with it
                    {
                        corner[2].adc = true;
                        corner[2].fog = 0.0f;
                    }
                }
            }

            bool putOffBatch(const VuMemory &m, uint32_t top, int32_t count, VuPacketList &out) const
            {
                FaceRun run;
                run.flags = FaceRun::Triangles | FaceRun::Lit | FaceRun::Textures | FaceRun::TextureOfFace;
                run.qCorner = 0u | 1u << 2 | 2u << 4;
                run.heightScale = m_heightScale;
                run.setsFirst = 0x21, run.sets = 12;
                run.tex0High = m.word(29, 1);
                uint32_t faces = 0;
                for (int32_t i = 0; i < count; ++i)
                {
                    const uint32_t t = top + 3u * static_cast<uint32_t>(i);
                    if (vi16(m, t + 2, 3) == 0)
                        continue;
                    ++faces;
                    const uint32_t set = static_cast<uint16_t>(m.word(t + 1, 3));
                    if (set < run.setsFirst || set + 3u > run.setsFirst + run.sets)
                        return false;
                }
                StripJob *job = putOff(m, run, faces, out);
                if (m_between)
                    return true;
                uint32_t *to = runOf(job).face(0);
                for (int32_t i = 0; i < count; ++i)
                {
                    const uint32_t t = top + 3u * static_cast<uint32_t>(i);
                    if (vi16(m, t + 2, 3) == 0)
                        continue;
                    for (uint32_t k = 0; k < 3; ++k, to += 4)
                        std::memcpy(to, m.qword(t + k), 16);
                }
                return true;
            }

            float m_heightScale = 0;
        };

        // The placement highlight 0x1A7B30 (layer C). Per quad (flags masked by 0x22.w), its corners lifted 0.2 (and kept
        // at most 0.2: heights grow downwards) go out twice, untextured and without fog: as a filled strip (corners 0, 1,
        // 3, 2) under the PRIM at 0x20 in 0x1C's colour, and as a closed outline (0, 1, 2, 3, 0) under the PRIM at 0x21 in
        // 0x1D's. Every vertex that would draw has its kick off when a corner fails the clip test, or when the quad misses
        // the mask (then the rest of its slots are left as they were).
        class PlacementPass final : public TerrainProgram
        {
        public:
            using TerrainProgram::TerrainProgram;

            void run(VuMemory &m, int32_t entry, uint32_t top, uint32_t /*itop*/, VuPacketList &out) override
            {
                if (entry == 0)
                    setupCamera(m);
                else if (entry < 0)
                {
                    if (!m_ready)
                        setupCamera(m);
                    batch(m, top, out);
                }
            }

            bool takeRegisters(const float (&vf)[32][4], const int32_t (&)[16]) override
            {
                takeCamera(vf);
                return true;
            }

        private:
            void batch(VuMemory &m, uint32_t top, VuPacketList &out)
            {
                const int32_t count = vi16(m, 31, 0) & 0x7FFF;
                const int32_t mask = vi16(m, 34, 3);
                const uint32_t prims[2] = {static_cast<uint16_t>(m.word(32, 0)), static_cast<uint16_t>(m.word(33, 0))};
                uint8_t fill[4], outline[4];
                for (int i = 0; i < 4; ++i)
                {
                    fill[i] = toByte(m.real(28, i));
                    outline[i] = toByte(m.real(29, i));
                }
                VuPacket &packet = out.add();
                packet.tagLo = tagWord(m, 31, 0);
                packet.tagHi = tagWord(m, 31, 2);
                for (int32_t i = 0; i < count; ++i)
                {
                    const uint32_t q = top + 4u * static_cast<uint32_t>(i);
                    // the nine vertices in packet order: the strip's 0, 1, 3, 2, then the outline's 0, 1, 2, 3, 0
                    static const int kCorner[9] = {0, 1, 3, 2, 0, 1, 2, 3, 0};
                    static const bool kDraws[9] = {false, false, true, true, false, true, true, true, true};
                    const std::span<VuVertex, 9> v(appendVertices(packet.vertices, 9), 9); // built in place
                    for (VuVertex &x : v)
                        x.hasSt = false, x.hasRgba = false;
                    v[0].beforeCount = 1, v[0].before[0] = {0x00, prims[0], false}; // PRIM
                    v[4].beforeCount = 1, v[4].before[0] = {0x00, prims[1], false};
                    v[0].hasRgba = v[3].hasRgba = v[4].hasRgba = true; // RGBAQ ahead of these
                    std::copy(fill, fill + 4, v[0].rgba);
                    std::copy(fill, fill + 4, v[3].rgba);
                    std::copy(outline, outline + 4, v[4].rgba);
                    bool off = (vi16(m, q + 2, 3) & mask) == 0;
                    if (off)
                        for (VuVertex &x : v)
                            x.stale = true;
                    else
                    {
                        Vec4 c[4], screen[4];
                        uint32_t clip = 0;
                        for (int k = 0; k < 4; ++k)
                        {
                            c[k] = load(m, q + k);
                            c[k].w = 1.0f;
                            c[k].y = std::min(c[k].y - 0.2f, 0.2f);
                            const Vec4 t = transform(c[k], m_screen);
                            const float w = 1.0f / t.w;
                            screen[k] = {t.x * w, t.y * w, t.z * w, t.w * w};
                            clip |= clipOf(c[k]);
                        }
                        for (int n = 0; n < 9; ++n)
                        {
                            const Vec4 &p = screen[kCorner[n]];
                            v[n].x = p.x, v[n].y = p.y, v[n].z = p.z, v[n].fog = p.w;
                        }
                        off = clip != 0;
                    }
                    if (off) // ISW.w of 0x8000 over the whole word
                        for (int n = 0; n < 9; ++n)
                            if (kDraws[n])
                                v[n].adc = true, v[n].fog = 0.0f;
                }
            }
        };

        // The VU's ESIN: a polynomial in x (as the runtime's VU1 has it).
        float vuSin(float x)
        {
            static const float kTerms[5] = {1.0f, -0.166666567325592f, 0.008333025500178f, -0.000198074136279f, 0.000002601886990f};
            const float x2 = x * x;
            float p = kTerms[4];
            for (int i = 3; i >= 0; --i)
                p = kTerms[i] + x2 * p;
            return x * p;
        }

        // The water 0x1A6440 (layer G). Per quad (flags masked by 0x3A.w): every corner's height becomes a wave along z,
        // sin(((|z| p.x) mod p.w) + p.y) times a.x plus a.y (p at 0x3B, a at 0x3C; corners 0 and 1 take the wave at corner
        // 0's z, 2 and 3 at corner 2's); then the quad goes out twice as the ground pass would draw it, lit and times 0x1C:
        // under the PRIM at 0x20 with texture-coordinate sets 1-4 of the quad's, and under the PRIM at 0x21 with 13-16.
        class WaterPass final : public TerrainProgram
        {
        public:
            using TerrainProgram::TerrainProgram;

            void run(VuMemory &m, int32_t entry, uint32_t top, uint32_t /*itop*/, VuPacketList &out) override
            {
                if (entry == 0)
                {
                    setupCamera(m);
                    if (m_between)
                        wavesBefore(m);
                }
                else if (entry < 0)
                {
                    if (!m_ready)
                        setupCamera(m);
                    batch(m, top, out);
                }
            }

            bool takeRegisters(const float (&vf)[32][4], const int32_t (&)[16]) override
            {
                takeCamera(vf);
                return true;
            }

            bool inFrame(uint32_t frame) override
            {
                m_frame = frame;
                return std::exchange(m_moved, false);
            }

        private:
            // The in-between run: the texture coordinates (0x22 to 0x39) and the waves (0x3B, 0x3C) as the frame before had them, in
            // the place of the frame's. The coordinates scroll and start over at 1: they were on this side of that seam.
            void wavesBefore(VuMemory &m)
            {
                constexpr uint32_t kFirst = 0x22, kSets = 24, kWaves = 0x3B - kFirst;
                float now[(kWaves + 2) * 4];
                std::memcpy(now, m.qword(kFirst), sizeof(now));
                if (!m_before.take(m_frame, m.qword(kFirst)))
                    return;
                m_moved = m_moved || std::memcmp(now, m_before.words(), sizeof(now)) != 0;
                for (uint32_t i = 0; i < kSets; ++i)
                    for (uint32_t lane = 0; lane < 2; ++lane)
                        m.setReal(kFirst + i, static_cast<int>(lane), now[4 * i + lane] + stepBack(m_before.before(4 * i + lane), now[4 * i + lane], 1.0f, 0.1f));
                std::memcpy(m.qword(kFirst + kWaves), m_before.words() + 4 * kWaves, 32);
            }

            LayerBefore<(0x3D - 0x22) * 4> m_before;
            uint32_t m_frame = 0;
            bool m_moved = false;

            void batch(VuMemory &m, uint32_t top, VuPacketList &out)
            {
                const int32_t count = vi16(m, 30, 1);
                const int32_t mask = vi16(m, 58, 3);
                const uint32_t prims[2] = {static_cast<uint16_t>(m.word(32, 0)), static_cast<uint16_t>(m.word(33, 0))};
                const Vec4 p = load(m, 59), a = load(m, 60);
                const auto wave = [&](float z) {
                    const float t = std::fabs(z * p.x);
                    const float r = t - std::trunc(t * p.z) * p.w;
                    return vuSin(r + p.y) * a.x + a.y;
                };
                if (out.store() != nullptr)
                {
                    FaceRun run;
                    run.flags = FaceRun::Lit | FaceRun::OwnBefore;
                    run.qCorner = 0u | 1u << 2 | 3u << 4 | 2u << 6;
                    run.setsFirst = 0x21, run.sets = 0x20;
                    run.strips = 2;
                    run.prims[0] = prims[0], run.prims[1] = prims[1];
                    run.setOffset[0] = 1, run.setOffset[1] = 13;
                    uint32_t faces = 0;
                    if (facesOf(m, top, count, mask, run, 13, faces))
                    {
                        StripJob *job = putOff(m, run, faces, out);
                        uint32_t *to = runOf(job).face(0);
                        for (int32_t i = 0; i < count; ++i)
                        {
                            const uint32_t q = top + 4u * static_cast<uint32_t>(i);
                            if ((vi16(m, q + 2, 3) & mask) == 0)
                                continue;
                            const float near = wave(m.real(q, 2)), far = wave(m.real(q + 2, 2));
                            for (uint32_t k = 0; k < 4; ++k, to += 4)
                            {
                                std::memcpy(to, m.qword(q + k), 16);
                                std::memcpy(to + 1, k < 2 ? &near : &far, 4);
                            }
                        }
                        return;
                    }
                }
                VuPacket &packet = out.add();
                packet.tagLo = tagWord(m, 31, 0);
                packet.tagHi = tagWord(m, 31, 2);
                for (int32_t i = 0; i < std::max(count, 0); ++i)
                {
                    const uint32_t q = top + 4u * static_cast<uint32_t>(i);
                    // the two strips, built in place one after the other (the order they go out in)
                    VuVertex(&corner)[2][4] = *reinterpret_cast<VuVertex(*)[2][4]>(appendVertices(packet.vertices, 8));
                    for (int strip = 0; strip < 2; ++strip)
                    {
                        corner[strip][0].beforeCount = 1;
                        corner[strip][0].before[0] = {0x00, prims[strip], false}; // PRIM
                    }
                    if ((vi16(m, q + 2, 3) & mask) == 0)
                    {
                        for (auto &strip : corner)
                        {
                            for (VuVertex &v : strip)
                                v.stale = true;
                            strip[2].adc = strip[3].adc = true;
                        }
                        continue;
                    }
                    Vec4 c[4];
                    for (int k = 0; k < 4; ++k)
                    {
                        c[k] = load(m, q + k);
                        c[k].w = 1.0f;
                    }
                    c[0].y = c[1].y = wave(c[0].z);
                    c[2].y = c[3].y = wave(c[2].z);
                    const uint32_t set = static_cast<uint16_t>(m.word(q + 1, 3));
                    uint8_t near[4], far[4];
                    faceColour(m, normalized(cross(c[0] - c[1], c[3] - c[0])), near);
                    faceColour(m, normalized(cross(c[3] - c[1], c[2] - c[1])), far);
                    static const int kOrder[4] = {0, 1, 3, 2}; // strip slot -> corner
                    uint32_t clip = 0;
                    for (int slot = 0; slot < 4; ++slot)
                    {
                        Vec4 screen;
                        float w, fog;
                        project(c[kOrder[slot]], screen, w, fog);
                        clip |= clipOf(c[kOrder[slot]]);
                        for (int strip = 0; strip < 2; ++strip)
                        {
                            VuVertex &v = corner[strip][slot];
                            const uint32_t entry = set + (strip == 0 ? 1u : 13u) + static_cast<uint32_t>(slot);
                            v.x = screen.x, v.y = screen.y, v.z = screen.z, v.fog = fog;
                            v.s = m.real(entry, 0) * w;
                            v.t = m.real(entry, 1) * w;
                            v.q = m.real(entry, 2) * w;
                            std::copy(slot < 2 ? near : far, (slot < 2 ? near : far) + 4, v.rgba);
                        }
                    }
                    for (auto &strip : corner)
                    {
                        if (clip != 0) // ISW.w of 0x8000 over the whole word
                        {
                            strip[2].adc = strip[3].adc = true;
                            strip[2].fog = strip[3].fog = 0.0f;
                        }
                    }
                }
            }
        };
    }

    bool faceVertices(const FaceRun &run, uint32_t face, uint32_t strip, const StripConstants &constants, VuVertex *out)
    {
        using namespace vumath;
        const RoundTowardZero rounding;
        const bool triangle = (run.flags & FaceRun::Triangles) != 0;
        const uint32_t corners = run.corners();
        const uint32_t *words = run.face(face);
        const auto rows = [](const float (&from)[4][4], Vec4 (&to)[4]) { std::memcpy(to, from, sizeof(to)); };
        Vec4 screen[4], clip[4], c[4], s[4];
        rows(constants.screen, screen), rows(constants.clip, clip);
        float q[4], fog[4];
        uint32_t bits = 0;
        for (uint32_t k = 0; k < corners; ++k)
        {
            std::memcpy(&c[k], words + 4 * k, 16);
            c[k].w = 1.0f;
            const Vec4 t = vumath::transform(c[k], screen);
            q[k] = 1.0f / t.w;
            s[k] = {t.x * q[k], t.y * q[k], t.z * q[k], t.w * q[k]};
            fog[k] = std::max(std::min(constants.fogA + constants.fogB * q[k], 255.0f), 0.0f);
            bits |= clipBits(vumath::transform(c[k], clip));
        }
        const uint32_t set = (words[4 + 3] & 0xFFFFu) + run.setOffset[strip];
        const auto colour = [&](const Vec4 &a, const Vec4 &b, uint8_t *rgba) { // of the face whose sides these are
            const Vec4 n = normalized(cross(a, b));
            Vec4 terms;
            for (int i = 0; i < 4; ++i)
                terms[i] = std::max((constants.light[0][i] * n.x + constants.light[1][i] * n.y) + constants.light[2][i] * n.z, 0.0f);
            for (int i = 0; i < 4; ++i)
            {
                const float (&l)[4][4] = constants.lightColour;
                const float sum = ((l[0][i] * terms.x + l[1][i] * terms.y) + l[2][i] * terms.z) + l[3][i];
                rgba[i] = toByte(std::min(constants.batchColour[i] * sum, 255.0f));
            }
        };
        uint8_t near[4], far[4];
        std::memcpy(near, &run.constantColour, 4);
        std::memcpy(far, &run.constantColour, 4);
        if ((run.flags & FaceRun::Lit) != 0)
        {
            colour(c[0] - c[1], (triangle ? c[2] : c[3]) - c[0], near);
            if (!triangle)
                colour(c[3] - c[1], c[2] - c[1], far);
        }
        for (uint32_t slot = 0; slot < corners; ++slot)
        {
            const uint32_t k = triangle || slot < 2 ? slot : 5u - slot; // a quad's go out 0, 1, 3, 2
            const float w = q[(run.qCorner >> (2 * slot)) & 3u];
            float st[3];
            std::memcpy(st, run.set(set + slot), sizeof(st));
            VuVertex &v = out[slot];
            v = VuVertex{};
            v.x = s[k].x, v.y = s[k].y, v.z = s[k].z, v.fog = fog[k];
            v.s = st[0] * w;
            v.t = triangle ? (c[k].y * run.heightScale) * w : st[1] * w;
            v.q = st[2] * w;
            std::memcpy(v.rgba, triangle || slot < 2 ? near : far, 4);
        }
        bool drawn = bits == 0;
        if (triangle)
        {
            const float e0x = s[0].x - s[1].x, e0y = s[0].y - s[1].y, e1x = s[0].x - s[2].x, e1y = s[0].y - s[2].y;
            drawn = drawn && !(e0x * e1y - e1x * e0y < 0.0f);
        }
        if (!drawn)
            for (uint32_t slot = 2; slot < corners; ++slot)
                out[slot].adc = true, out[slot].fog = 0.0f;
        return drawn;
    }

    VuProgram *nativeTerrainProgram(uint32_t uploadPacket, int set)
    {
        using Colour = QuadConfig::Colour;
        using Height = QuadConfig::Height;
        // one of each per set (render_vu1.h nativeProgram)
        struct Programs
        {
            explicit Programs(bool between)
                : ground(QuadConfig{true, Colour::Lit, false, Height::Kept}, between),
                  bottom(QuadConfig{false, Colour::Lit, false, Height::ScaleOffset}, between),
                  roads(QuadConfig{false, Colour::Scale, false, Height::Kept}, between),
                  rainGround(QuadConfig{false, Colour::ScaleAmbient, false, Height::Kept, {0, 2, 3, 3}}, between),
                  snowGround(QuadConfig{false, Colour::Scale, true, Height::OffsetAtSetup}, between), sides(between), water(between), placement(between)
            {
            }
            QuadPass ground, bottom, roads, rainGround, snowGround;
            SidePass sides;
            WaterPass water;
            PlacementPass placement;
        };
        static Programs s_sets[2] = {Programs(false), Programs(true)};
        Programs &s = s_sets[set != 0 ? 1 : 0];
        switch (uploadPacket)
        {
        case 0x001A7B30u:
            return &s.placement;
        case 0x001A6440u:
            return &s.water;
        case 0x001A5EB0u:
            return &s.ground;
        case 0x001AA340u:
            return &s.bottom;
        case 0x001A91C0u:
            return &s.roads;
        case 0x001A76F0u:
            return &s.sides;
        case 0x001A8E20u:
            return &s.rainGround;
        case 0x001A9F10u:
            return &s.snowGround;
        default:
            return nullptr;
        }
    }
}
