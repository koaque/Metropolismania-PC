// The model programs 0x1A3C80 and 0x1A4780 as native code (plan N4). 0x1A3C80 draws people, the player, menus and
// windows, the title logo, the HUD's clock and phone; 0x1A4780 the buildings and objects. What they do is in
// docs/RENDER_PIPELINE.md ("Model programs"); written from the microcode, checked against captured runs
// (render_vu1_test.cpp).
//
// VU1 data memory as they use it (qwords):
//   0x00-0x03 screen matrix, 0x04-0x07 clip matrix, 0x08-0x0B light direction matrix, 0x0C-0x0F light colours and
//   ambient, 0x10.w / 0x11.w fog a and b (fog = a + b / w), 0x12-0x29 the colour table, 0x2A the output offsets,
//   0x2B the instance colour (w: its colour-table base), 0x2C-0x2F the instance matrix (0x2F.w: the draw mode), 0x30 the
//   batch's colour, 0x31.w the colour-table base kept by the setup, and the draw mode qword kept at 0x32 (0x1A3C80) or
//   0xC0 (0x1A4780). The setup keeps those because the VIF may unpack the next instance into 0x2B-0x2F while a batch runs.
// A batch at TOP: qword 0 the strip's GIF tag, qword 1 x the vertex count, y the tag word without fog, z a colour-table
// index, w the tag word of a triangle fan (for clipped polygons); then four qwords a vertex: position and normal (fixed
// point, 12 fraction bits), colour (integers), and texture coordinates (floats).

#include "render_mesh.h"
#include "render_vif_late.h"
#include "render_vu1.h"
#include "render_vu1_math.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#if defined(_MSC_VER)
#define MM_VU_NOINLINE __declspec(noinline)
#else
#define MM_VU_NOINLINE __attribute__((noinline))
#endif

namespace mm::render
{
    namespace
    {
        // Vec4, transform (v.x * m[0] + v.y * m[1] + v.z * m[2] + v.w * m[3] in the VU's MULA / MADDA order) and transform3:
        // render_vu1_math.h, four lanes at once on x64.
        using vumath::Vec4;
        using vumath::transform;
        using vumath::transform3;

        Vec4 load(const VuMemory &m, uint32_t address)
        {
            return {m.real(address, 0), m.real(address, 1), m.real(address, 2), m.real(address, 3)};
        }

        // The VU's ITOF12 and ITOF0: integers to floats, with 12 fraction bits or none.
        Vec4 fixed12(const VuMemory &m, uint32_t address) { return vumath::fixed12(m.qword(address)); }

        Vec4 integers(const VuMemory &m, uint32_t address) { return vumath::integers(m.qword(address)); }

        // CLIPw.xyz: six bits (+x, -x, +y, -y, +z, -z), set when x, y or z lies outside -|w| .. +|w|.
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

        // A product the VU's MAC flags call positive: not zero, not negative, not below the smallest normal float (which
        // the VU flushes to zero).
        bool positive(float product)
        {
            return product >= std::numeric_limits<float>::min() && product <= std::numeric_limits<float>::max();
        }

        uint8_t toByte(float f)
        {
            return static_cast<uint8_t>(static_cast<uint32_t>(vuFtoi0(f)));
        }

        uint64_t tagWords(uint32_t x, uint32_t y) { return static_cast<uint64_t>(x) | (static_cast<uint64_t>(y) << 32); }

        // The strip loops' own tables, kept from run to run (each thread that runs them has its own).
        struct StripScratch
        {
            std::vector<Vec4> screenPos;
            std::vector<float> q;
            std::vector<uint8_t> facing;
        };

        // The fog and no-fog loops (both programs). Every vertex to the screen, every triangle's facing (the cross
        // product of its edges on screen, times the sign in its last vertex's normal w). A vertex is written unless all
        // three triangles it belongs to face away (the last two always are); a written vertex's drawing kick is off
        // when the triangle it ends faces away or one of the last three written vertices failed the clip test.
        // `batch`: four qwords a vertex. Under the programs' rounding. The GPU's copy: shaders/strip_math.hlsli.
        // Never inlined: its arithmetic must not leave the scope the rounding is set for.
        MM_VU_NOINLINE void stripRun(const StripConstants &c, const uint32_t *batch, int32_t count, uint32_t flags, bool everyVertex, uint32_t &clipFlags,
                      VuPacket &packet, StripScratch &scratch)
        {
            const bool fog = (flags & StripJob::Fog) != 0, unlit = (flags & StripJob::Unlit) != 0;
            const auto qword = [&](int32_t j, int k) { return batch + 16 * static_cast<size_t>(j) + 4 * k; };
            const auto real = [&](int32_t j, int k, int lane) {
                float f;
                std::memcpy(&f, qword(j, k) + lane, 4);
                return f;
            };
            scratch.screenPos.resize(static_cast<size_t>(count));
            scratch.q.resize(static_cast<size_t>(count));
            Vec4 *screenPos = scratch.screenPos.data();
            float *q = scratch.q.data();
            using namespace vumath;
            Lanes screen[4], clip[4], lightMatrix[3], lightColour[4];
            for (int i = 0; i < 4; ++i)
                screen[i] = lanes(c.screen[i]), clip[i] = lanes(c.clip[i]), lightColour[i] = lanes(c.lightColour[i]);
            for (int i = 0; i < 3; ++i)
                lightMatrix[i] = lanes(c.light[i]);
            const Lanes batchColour = lanes(c.batchColour);
            for (int32_t j = 0; j < count; ++j)
            {
                const Lanes t = vumath::transform(fixed12Lanes(qword(j, 0)), screen);
                q[j] = 1.0f / whole(t).w;
                screenPos[j] = whole(t * all(q[j]));
            }
            scratch.facing.assign(static_cast<size_t>(count), 0);
            uint8_t *faces = scratch.facing.data();
            for (int32_t k = 0; k + 2 < count; ++k)
            {
                const Vec4 &v0 = screenPos[k], &v1 = screenPos[k + 1], &v2 = screenPos[k + 2];
                const float e0x = v0.x - v1.x, e0y = v0.y - v1.y, e1x = v2.x - v1.x, e1y = v2.y - v1.y;
                const float cross = e1x * e0y - e0x * e1y;
                const float sign = static_cast<float>(static_cast<int32_t>(qword(k + 2, 1)[3])) / 4096.0f;
                faces[k] = positive(cross * sign) ? 1 : 0;
            }
            const auto facing = [&](int32_t k) { return k >= 0 ? faces[k] : 0; };

            packet.vertices.reserve(static_cast<size_t>(count));
            packet.everyVertex = everyVertex;
            uint32_t clipHistory = clipFlags; // the clip bits of the last three written vertices, newest lowest
            for (int32_t j = 0; j < count; ++j)
            {
                const bool tail = j >= count - 2;
                if (!everyVertex && !tail && !(facing(j) || facing(j - 1) || facing(j - 2)))
                    continue;
                clipHistory = ((clipHistory << 6) | vumath::clipBits(vumath::transform(fixed12Lanes(qword(j, 0)), clip))) & 0xFFFFFF;
                VuVertex &o = packet.vertices.emplace_back();
                const Vec4 &s = screenPos[j];
                o.x = s.x, o.y = s.y, o.z = s.z;
                o.fog = fog ? std::max(std::min(c.fogA + c.fogB * q[j], 255.0f), 0.0f) : s.w;
                o.s = real(j, 3, 0) * q[j];
                o.t = real(j, 3, 1) * q[j];
                o.q = real(j, 3, 2) * q[j];
                // the light at the vertex, as ModelProgram::light has it
                const Lanes lit = vumath::lightSum(notNegative(vumath::transform3(fixed12Lanes(qword(j, 1)), lightMatrix)), lightColour);
                const Lanes colour = integerLanes(qword(j, 2));
                if (unlit)
                {
                    const Vec4 full = whole(j == count - 1 ? lit * colour : colour);
                    for (int i = 0; i < 4; ++i)
                        o.rgba[i] = toByte(std::min(i < 3 ? full[i] * c.batchColour[i] : full[i], 255.0f));
                }
                else
                    colourBytes(lit * colour * batchColour, o.rgba);
                o.adc = (clipHistory & 0x3FFFF) != 0 || (!everyVertex && !facing(j - 2));
                o.source = static_cast<uint16_t>(j);
            }
            clipFlags = clipHistory;
        }

        // One corner of a polygon being clipped: as the microcode keeps it, four qwords.
        struct Corner
        {
            Vec4 position; // model space
            Vec4 colour;   // lit, clamped, before the conversion to integers
            Vec4 texture;  // as in the batch
            Vec4 clip;     // position through the clip matrix
        };

        class ModelProgram final : public VuProgram
        {
        public:
            // `modeAddress`: where the setup keeps the draw mode qword; `clipping`: the program has 0x1A4780's three loops
            // (mode 1 clips, mode 0 no fog, others fog) rather than 0x1A3C80's two (mode 0 no fog, others fog).
            // `unlit`: 0x1A8330, 0x1A3C80's no-fog loop with the light replaced by the vertex's own colour (times the batch's
            // red, green and blue only), but for the strip's last vertex, which keeps the lit colour; the draw mode not read.
            // `between`: the in-between VIF1's (MMPC_HIGH_REFRESH): the strip loop sends every vertex (VuPacket::everyVertex).
            ModelProgram(uint32_t modeAddress, bool clipping, bool unlit, bool between)
                : m_modeAddress(modeAddress), m_clipping(clipping), m_unlit(unlit), m_everyVertex(between)
            {
            }

            void run(VuMemory &memory, int32_t entry, uint32_t top, uint32_t /*itop*/, VuPacketList &out) override
            {
                if (entry == 0)
                    setup(memory);
                else if (entry < 0)
                    batch(memory, top, out);
            }

            // Setup touches nothing above the draw mode's place; batch() looks after itself.
            bool leavesLate(uint32_t low) const override { return low > std::max(m_modeAddress, 191u); }

            // The batches differ by their vertices, their tags and a colour-table entry only, so what batch() reads for each is
            // read once, and the constants made once for each run of batches with the same colour.
            bool mesh(VuMemory &m, const Mesh &mesh, VuPacketList &out) override
            {
                if (!m_ready || out.store() == nullptr)
                    return false;
                const auto vi = [&](uint32_t address, int lane) { return static_cast<int32_t>(static_cast<int16_t>(m.word(address, lane))); };
                const int32_t mode = m_unlit ? 0 : vi(m_modeAddress, 3);
                const int32_t base = 18 + vi(49, 3);
                if ((m_clipping && mode == 1) || base + mesh.lowestColour < 18 || base + mesh.highestColour > 41) // the colour table
                    return false;
                for (int i = 0; i < 4; ++i)
                    m_lightColour[i] = load(m, 12 + i);
                VuPacket &packet = out.add();
                packet.mesh = &mesh;
                packet.everyVertex = m_everyVertex;
                const StripJob *last = nullptr;
                int32_t lastColour = 0;
                for (uint32_t b = 0; b < mesh.batches.size(); ++b)
                {
                    const int32_t colour = mesh.batches[b].colour();
                    if (last != nullptr && colour == lastColour)
                        continue;
                    m_batchColour = load(m, static_cast<uint32_t>(base + colour));
                    StripJob *job = out.store()->add(0);
                    job->flags = (mode != 0 ? StripJob::Fog : 0u) | (m_unlit ? StripJob::Unlit : 0u);
                    constantsInto(job->constants, m);
                    packet.meshJobs.push_back({b, job});
                    last = job, lastColour = colour;
                }
                std::copy(m.qword(static_cast<uint32_t>(base + lastColour)), m.qword(static_cast<uint32_t>(base + lastColour)) + 4, m.qword(48));
                return true;
            }

            void decideBy(const float *camera, const float *instance) override
            {
                m_decided = m_clipping && camera != nullptr;
                if (!m_decided)
                    return;
                std::memcpy(m_cameraNow, camera, sizeof(m_cameraNow));
                m_instanceKnown = instance != nullptr;
                if (m_instanceKnown)
                    std::memcpy(m_instanceNow, instance, sizeof(m_instanceNow));
            }

            bool takeRegisters(const float (&vf)[32][4], const int32_t (&)[16]) override
            {
                for (int i = 0; i < 4; ++i)
                {
                    m_screen[i] = {vf[1 + i][0], vf[1 + i][1], vf[1 + i][2], vf[1 + i][3]};
                    m_clip[i] = {vf[5 + i][0], vf[5 + i][1], vf[5 + i][2], vf[5 + i][3]};
                }
                for (int i = 0; i < 3; ++i)
                    m_light[i] = {vf[9 + i][0], vf[9 + i][1], vf[9 + i][2], vf[9 + i][3]};
                m_ready = true;
                return true;
            }

        private:
            // MSCAL 0: the instance matrix into the three camera matrices, so the batches work in model space; the
            // instance colour into twelve colour-table entries; the colour-table base and the draw mode kept.
            void setup(VuMemory &m)
            {
                Vec4 instance[4] = {load(m, 44), load(m, 45), load(m, 46), load(m, 47)};
                instance[3].w = 1.0f;
                Vec4 screen[4], clip[4], light[4];
                for (int i = 0; i < 4; ++i)
                {
                    screen[i] = load(m, 0 + i);
                    clip[i] = load(m, 4 + i);
                    light[i] = load(m, 8 + i);
                }
                for (int i = 0; i < 4; ++i)
                {
                    m_screen[i] = transform(instance[i], screen);
                    m_clip[i] = transform(instance[i], clip);
                }
                if (m_decided) // the in-between run: what is clipped goes by the frame's matrices, where it lands by the ones above
                {
                    if (m_instanceKnown)
                        std::memcpy(instance, m_instanceNow, sizeof(instance));
                    instance[3].w = 1.0f;
                    for (int i = 0; i < 4; ++i)
                    {
                        m_screenNow[i] = transform(instance[i], m_cameraNow);
                        m_clip[i] = transform(instance[i], m_cameraNow + 4);
                    }
                }
                for (int i = 0; i < 3; ++i)
                    m_light[i] = transform(instance[i], light);
                Vec4 colour = load(m, 43);
                colour.w = 1.0f;
                for (uint32_t entry : {18u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u})
                    for (int lane = 0; lane < 4; ++lane)
                        m.setReal(entry, lane, colour[lane]);
                m.qword(49)[3] = m.qword(43)[3];
                std::copy(m.qword(47), m.qword(47) + 4, m.qword(m_modeAddress));
                if (m_clipping)
                    m.qword(191)[0] = 0; // which of the two clipped-polygon buffers is next
                m_ready = true;
            }

            void batch(VuMemory &m, uint32_t top, VuPacketList &out)
            {
                if (!m_ready)
                    setup(m);
                // ILW reads the low 16 bits of a word (VI registers are 16 bits wide)
                const auto vi = [&](uint32_t address, int lane) { return static_cast<int32_t>(static_cast<int16_t>(m.word(address, lane))); };
                LateUnpacks *const late = out.late();
                if (late != nullptr && late->touches(top, top + 1))
                    late->settle(m);
                // the batch's colour: the table entry at the instance's base plus the batch's index (kept at 0x30)
                const uint32_t colourEntry = (18u + static_cast<uint32_t>(vi(49, 3) + vi(top + 1, 2))) & (kVuQwords - 1);
                if (late != nullptr && late->touches(colourEntry, colourEntry))
                    late->settle(m);
                m_batchColour = load(m, colourEntry);
                std::copy(m.qword(colourEntry), m.qword(colourEntry) + 4, m.qword(48));
                for (int i = 0; i < 4; ++i)
                    m_lightColour[i] = load(m, 12 + i);
                const int32_t mode = m_unlit ? 0 : vi(m_modeAddress, 3);
                if (m_clipping && mode == 1)
                {
                    if (late != nullptr)
                        late->settle(m);
                    clippingBatch(m, top, out);
                }
                else
                    stripBatch(m, top, mode != 0, out);
            }

            // The light at a vertex: its normal into light space, each light's term at least 0, through the light colours
            // plus the ambient.
            Vec4 light(const VuMemory &m, uint32_t normalAddress) const
            {
                // ((colour 0 x term x + colour 1 x term y) + colour 2 x term z) + ambient, a lane at a time
                return vumath::lightSum(vumath::atLeastZero(transform3(fixed12(m, normalAddress), m_light)), m_lightColour);
            }

            // What a strip loop works with, as it stands (batch() or mesh() has read the light and batch colours).
            void constantsInto(StripConstants &c, const VuMemory &m) const
            {
                std::memcpy(c.screen, m_screen, sizeof(c.screen));
                std::memcpy(c.clip, m_clip, sizeof(c.clip));
                std::memcpy(c.light, m_light, sizeof(c.light));
                std::memcpy(c.lightColour, m_lightColour, sizeof(c.lightColour));
                std::memcpy(c.batchColour, &m_batchColour, sizeof(c.batchColour));
                c.fogA = m.real(16, 3), c.fogB = m.real(17, 3);
            }

            // A strip loop's batch: its vertices into a packet, or put off for the GPU (VuPacketList::store).
            void stripBatch(VuMemory &m, uint32_t top, bool fog, VuPacketList &out)
            {
                const int32_t count = static_cast<int16_t>(m.word(top + 1, 0));
                if (count < 3)
                    return;
                const uint32_t base = (top + 2) & (kVuQwords - 1), qwords = 4u * static_cast<uint32_t>(count);
                VuPacket &packet = out.add();
                packet.tagLo = tagWords(m.word(top, 0), fog ? m.word(top, 1) : m.word(top + 1, 1)); // no fog: qword 1's tag word
                packet.tagHi = tagWords(m.word(top, 2), m.word(top, 3));
                const uint32_t flags = (fog ? StripJob::Fog : 0u) | (m_unlit ? StripJob::Unlit : 0u);
                if (StripStore *store = out.store(); store != nullptr && qwords <= kVuQwords)
                {
                    // The clip flags this run would leave (m_clipFlags) stay as they were: a later run's first two vertices never
                    // draw, whatever they are, and its third has only its own.
                    // The in-between run's strip needs no vertices, so UNPACKs put off stay put off.
                    LateUnpacks *const late = m_everyVertex ? nullptr : out.late();
                    PackedBatch arrived;
                    const bool packed = late != nullptr && late->batch(base, static_cast<uint32_t>(count), arrived);
                    if (late != nullptr && !packed)
                        late->settle(m);
                    StripJob *job = store->add(m_everyVertex ? 0u : static_cast<uint32_t>(count) * (packed ? StripJob::kPackedVertexBytes : StripJob::kVertexBytes));
                    job->count = static_cast<uint32_t>(count);
                    job->flags = flags;
                    constantsInto(job->constants, m);
                    if (packed)
                        job->setPacked(arrived);
                    else if (!m_everyVertex)
                    {
                        const uint32_t first = std::min(qwords, kVuQwords - base); // to the end of VU1 memory, then from its start
                        std::memcpy(job->batch(), m.qword(base), first * 16u);
                        std::memcpy(job->batch() + first * 4u, m.qword(0), (qwords - first) * 16u);
                    }
                    packet.everyVertex = m_everyVertex;
                    packet.strip = job;
                    return;
                }
                if (out.late() != nullptr)
                    out.late()->settle(m);
                constantsInto(m_constants, m);
                const uint32_t *batch = m.qword(base);
                if (base + qwords > kVuQwords) // past the end of VU1 memory: it goes on at the start
                {
                    m_wrapped.resize(qwords * 4u);
                    for (uint32_t i = 0; i < qwords; ++i)
                        std::memcpy(&m_wrapped[i * 4u], m.qword(base + i), 16);
                    batch = m_wrapped.data();
                }
                stripRun(m_constants, batch, count, flags, m_everyVertex, m_clipFlags, packet, m_scratch);
                packet.tagLo = (packet.tagLo & ~0xFFFFFFFFull) | 0x8000u | static_cast<uint32_t>(packet.vertices.size()); // NLOOP, EOP
            }

            // 0x1A4780's mode 1: every vertex is written (no shortening); its drawing kick is off when the triangle it ends
            // faces away or one of its three vertices failed the clip test. A triangle that faces the camera, fails the
            // test and is not wholly outside one plane of the clip volume is clipped against -z, -x, +x, -y and +y, and
            // the polygon left goes out at once as a triangle fan of its own; the strip goes out at the end, with all its
            // vertices and qword 1's tag word.
            void clippingBatch(VuMemory &m, uint32_t top, VuPacketList &out)
            {
                const int32_t count = static_cast<int16_t>(m.word(top + 1, 0));
                if (count < 1)
                    return;
                const uint32_t base = top + 2;
                VuPacket &strip = m_strip; // sent after the fans this batch adds: swapped into the list at the end
                strip.registers.clear();
                strip.vertices.clear();
                strip.tagLo = tagWords(m.word(top, 0), m.word(top + 1, 1));
                strip.tagHi = tagWords(m.word(top, 2), m.word(top, 3));
                strip.vertices.reserve(static_cast<size_t>(count));
                Vec4 screen[3] = {}; // the last three vertices on screen, newest first (zero before the first)
                Corner corners[3];   // and as the clipper takes them
                uint32_t clipHistory = m_clipFlags;
                for (int32_t k = 0; k < count; ++k)
                {
                    const uint32_t v = base + 4u * k;
                    const Vec4 position = fixed12(m, v);
                    const Vec4 t = transform(position, m_screen);
                    const float q = 1.0f / t.w;
                    screen[2] = screen[1], screen[1] = screen[0];
                    screen[0] = {t.x * q, t.y * q, t.z * q, t.w * q};
                    const Vec4 made = screen[0];
                    if (m_decided)
                    {
                        const Vec4 now = transform(position, m_screenNow);
                        const float w = 1.0f / now.w;
                        screen[0] = {now.x * w, now.y * w, now.z * w, now.w * w};
                    }
                    const Vec4 lit = light(m, v + 1), vertexColour = integers(m, v + 2);
                    Vec4 colour;
                    for (int i = 0; i < 4; ++i)
                        colour[i] = lit[i] * vertexColour[i] * (i < 3 ? m_batchColour[i] : 1.0f); // alpha: not the batch's
                    for (int i = 0; i < 4; ++i)
                        colour[i] = std::min(colour[i], 255.0f);
                    const Vec4 texture = load(m, v + 3);
                    const Vec4 clip = transform(position, m_clip);
                    clipHistory = ((clipHistory << 6) | clipBits(clip)) & 0xFFFFFF;
                    corners[2] = corners[1], corners[1] = corners[0];
                    corners[0] = {position, colour, texture, clip};

                    VuVertex o;
                    o.x = made.x, o.y = made.y, o.z = made.z, o.fog = made.w;
                    o.s = texture.x * q, o.t = texture.y * q, o.q = texture.z * q;
                    for (int i = 0; i < 4; ++i)
                        o.rgba[i] = toByte(colour[i]);
                    // facing: the cross product of (oldest - middle) and (oldest - newest) on screen, times the three
                    // depths (so a triangle with corners behind the camera turns over) and the newest normal's sign
                    const Vec4 &a = screen[2], &b = screen[1], &c = screen[0];
                    const float e0x = a.x - b.x, e0y = a.y - b.y, e1x = a.x - c.x, e1y = a.y - c.y;
                    const float cross = e0x * e1y - e1x * e0y;
                    const float depths = (c.z * b.z) * a.z;
                    const float sign = static_cast<float>(m.integer(v + 1, 3)) / 4096.0f;
                    const bool away = !positive((depths * cross) * sign);
                    const bool clipped = (clipHistory & 0x3FFFF) != 0;
                    o.adc = away || clipped;
                    strip.vertices.push_back(o);
                    if (away || !clipped)
                        continue;
                    // wholly outside one plane: all three corners' bits for -z, -y, +y, -x or +x
                    bool outside = false;
                    for (uint32_t plane : {0x020820u, 0x008208u, 0x004104u, 0x002082u, 0x001041u})
                        outside = outside || (clipHistory & plane) == plane;
                    if (!outside)
                        clipTriangle(m, top, corners, out);
                }
                m_clipFlags = clipHistory;
                std::swap(out.add(), m_strip);
            }

            // Sutherland-Hodgman against one plane of the clip volume: `lane` 0 x, 1 y, 2 z; `sign` -1 for the lower plane
            // (lane < -w), +1 for the upper (lane > w). As the microcode: a corner inside goes out, then the crossing
            // point when the next corner is outside; the crossing point alone when this one is outside and the next inside.
            static void clipPass(const std::vector<Corner> &in, std::vector<Corner> &out, int lane, float sign)
            {
                out.clear();
                const auto outside = [&](const Corner &c) {
                    const float w = std::fabs(c.clip.w);
                    return sign < 0 ? c.clip[lane] < -w : c.clip[lane] > w;
                };
                const auto crossing = [&](const Corner &a, const Corner &b) {
                    const float da = a.clip[lane] - a.clip.w * sign, db = b.clip[lane] - b.clip.w * sign;
                    const float t = std::fabs(da / (db - da));
                    Corner c;
                    for (int i = 0; i < 4; ++i)
                    {
                        c.position[i] = (b.position[i] - a.position[i]) * t + a.position[i];
                        c.colour[i] = (b.colour[i] - a.colour[i]) * t + a.colour[i];
                        c.texture[i] = (b.texture[i] - a.texture[i]) * t + a.texture[i];
                        c.clip[i] = (b.clip[i] - a.clip[i]) * t + a.clip[i];
                    }
                    return c;
                };
                const size_t n = in.size();
                for (size_t i = 0; i < n; ++i)
                {
                    const Corner &a = in[i], &b = in[(i + 1) % n];
                    const bool aOut = outside(a), bOut = outside(b);
                    if (!aOut)
                    {
                        out.push_back(a);
                        if (bOut)
                            out.push_back(crossing(a, b));
                    }
                    else if (!bOut)
                        out.push_back(crossing(a, b));
                }
            }

            void clipTriangle(const VuMemory &m, uint32_t top, const Corner (&corners)[3], VuPacketList &out)
            {
                m_polygon.assign({corners[2], corners[1], corners[0]}); // oldest first
                static const struct
                {
                    int lane;
                    float sign;
                } kPlanes[5] = {{2, -1.0f}, {0, -1.0f}, {0, 1.0f}, {1, -1.0f}, {1, 1.0f}};
                for (const auto &plane : kPlanes)
                {
                    clipPass(m_polygon, m_spare, plane.lane, plane.sign);
                    m_polygon.swap(m_spare);
                    if (m_polygon.size() < 3)
                        return;
                }
                VuPacket &fan = out.add();
                fan.tagLo = tagWords(0x8000u | static_cast<uint32_t>(m_polygon.size()), m.word(top + 1, 3));
                fan.tagHi = tagWords(m.word(top, 2), m.word(top, 3));
                for (const Corner &c : m_polygon)
                {
                    const Vec4 t = transform(c.position, m_screen);
                    const float q = 1.0f / t.w;
                    VuVertex o;
                    o.x = t.x * q, o.y = t.y * q, o.z = t.z * q, o.fog = t.w * q;
                    o.s = c.texture.x * q, o.t = c.texture.y * q, o.q = c.texture.z * q;
                    for (int i = 0; i < 4; ++i)
                        o.rgba[i] = toByte(c.colour[i]);
                    fan.vertices.push_back(o);
                }
            }

            uint32_t m_modeAddress;
            bool m_clipping, m_unlit, m_everyVertex;
            Vec4 m_screen[4], m_clip[4], m_light[3];
            Vec4 m_lightColour[4], m_batchColour;
            bool m_ready = false;
            // decideBy: the frame's matrices, in the in-between run
            bool m_decided = false, m_instanceKnown = false;
            Vec4 m_cameraNow[8], m_instanceNow[4], m_screenNow[4];
            uint32_t m_clipFlags = 0; // the VU's clip flag register carries over from run to run
            VuPacket m_strip;         // clippingBatch's strip while the fans it clips go out first
            StripConstants m_constants;
            StripScratch m_scratch;
            std::vector<uint32_t> m_wrapped;
            std::vector<Corner> m_polygon, m_spare;
        };
    }

    void StripJob::setPacked(const PackedBatch &from)
    {
        flags = (flags & ~SignedColour) | Packed | (from.signedColour ? SignedColour : 0u);
        constants.packedQ = from.q;
        auto *to = reinterpret_cast<uint8_t *>(batch());
        const auto take = [&to, this](const uint8_t *values, size_t each) {
            std::memcpy(to, values, each * count);
            to += each * count;
        };
        take(from.position, 8);
        take(from.normal, 8);
        take(from.colour, 4);
        take(from.st, 8);
    }

    StripSource meshStrip(const Mesh &mesh, uint32_t batch, const StripJob &job)
    {
        const MeshBatch &b = mesh.batches[batch];
        return {reinterpret_cast<const uint32_t *>(mesh.vertices.data() + b.at), b.count,
                job.flags | StripJob::Packed | StripJob::FromMesh | (b.signedColour ? StripJob::SignedColour : 0u) | (b.textured ? 0u : StripJob::Untextured),
                b.textured ? b.q : 0x3F800000u};
    }

    // The batch as VU1 memory would have it (but for the texture coordinates' W, which nothing reads, and all of them of an
    // untextured one); `room` is where a packed one is laid out.
    static const uint32_t *unpacked(const StripSource &source, std::vector<uint32_t> &room)
    {
        const uint32_t count = source.count;
        if ((source.flags & StripJob::Packed) == 0)
            return source.batch;
        room.resize(16u * static_cast<size_t>(count));
        const auto *bytes = reinterpret_cast<const uint8_t *>(source.batch);
        const uint8_t *normal = bytes + 8u * count, *colour = normal + 8u * count, *st = colour + 4u * count;
        const auto shorts = [](const uint8_t *from, uint32_t *to) {
            int16_t four[4];
            std::memcpy(four, from, sizeof(four));
            for (int i = 0; i < 4; ++i)
                to[i] = static_cast<uint32_t>(static_cast<int32_t>(four[i]));
        };
        for (uint32_t j = 0; j < count; ++j)
        {
            uint32_t *q = room.data() + 16u * j;
            shorts(bytes + 8u * j, q);
            shorts(normal + 8u * j, q + 4);
            for (uint32_t i = 0; i < 4; ++i)
                q[8 + i] = (source.flags & StripJob::SignedColour) != 0 ? static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(colour[4u * j + i]))) : colour[4u * j + i];
            if ((source.flags & StripJob::Untextured) != 0)
                q[12] = q[13] = 0;
            else
                std::memcpy(q + 12, st + 8u * j, 8);
            q[14] = source.packedQ;
            q[15] = 0;
        }
        return room.data();
    }

    void stripVertices(const StripSource &source, const StripConstants &constants, bool everyVertex, VuPacket &packet)
    {
        static thread_local StripScratch s_scratch;
        static thread_local std::vector<uint32_t> s_batch;
        packet.vertices.clear();
        uint32_t clipFlags = 0;
        const RoundTowardZero rounding;
        stripRun(constants, unpacked(source, s_batch), static_cast<int32_t>(source.count), source.flags, everyVertex, clipFlags, packet, s_scratch);
    }

    VuProgram *nativeModelProgram0(int set)
    {
        static ModelProgram s_program(0x32, false, false, false), s_between(0x32, false, false, true);
        return set != 0 ? &s_between : &s_program;
    }

    VuProgram *nativeModelProgram1(int set)
    {
        static ModelProgram s_program(0xC0, true, false, false), s_between(0xC0, true, false, true);
        return set != 0 ? &s_between : &s_program;
    }

    VuProgram *nativeUnlitModelProgram(int set)
    {
        static ModelProgram s_program(0x32, false, true, false), s_between(0x32, false, true, true);
        return set != 0 ? &s_between : &s_program;
    }
}
