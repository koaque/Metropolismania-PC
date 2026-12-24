#pragma once

// The game's VU1 programs as native code (plan N4). The renderer keeps its own copy of VU1 data memory, filled from the VIF1
// stream as the hardware fills it (render_vif.cpp); when the stream starts a program (MSCAL) or continues it (MSCNT), the
// native version of the loaded program reads that memory and hands its primitives to the renderer's GS with float
// precision, where the VU1 would have sent fixed-point GIF packets (XGKICK). Each program is written from what the
// microcode does (docs/RENDER_PIPELINE.md) and checked against captured runs of the real one (render_vu1_test.cpp).

#include <algorithm>
#include <cfenv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <utility>
#include <vector>
#if defined(_M_X64) || defined(__x86_64__)
#include <xmmintrin.h>
#endif

namespace mm::render
{
    constexpr uint32_t kVuQwords = 1024; // VU1 data memory, 16 KB

    struct VuMemory
    {
        alignas(16) uint32_t words[kVuQwords * 4] = {};

        uint32_t *qword(uint32_t address) { return words + (address & (kVuQwords - 1)) * 4; }
        const uint32_t *qword(uint32_t address) const { return words + (address & (kVuQwords - 1)) * 4; }
        uint32_t word(uint32_t address, int lane) const { return qword(address)[lane]; }
        int32_t integer(uint32_t address, int lane) const { return static_cast<int32_t>(qword(address)[lane]); }
        float real(uint32_t address, int lane) const
        {
            float f;
            std::memcpy(&f, qword(address) + lane, 4);
            return f;
        }
        void setReal(uint32_t address, int lane, float f) { std::memcpy(qword(address) + lane, &f, 4); }
    };

    // A register write a program puts in its packet before a vertex (the terrain passes' TEX0_1 and PRIM). `stale`: the
    // program leaves that slot of its output buffer as it was (a quad it skips), so it is not sent here. Packed to 16 bytes
    // (the value unaligned), and the vertex's flags kept together, so a vertex is 72 bytes rather than 88: programs build and
    // copy hundreds of thousands of them a frame at a long view distance.
#pragma pack(push, 4)
    struct VuRegister
    {
        uint32_t reg = 0;
        uint64_t value = 0;
        bool stale = false;
    };
#pragma pack(pop)

    // One vertex as a program sends it: what the GS would get, before the conversion to fixed point.
    struct VuVertex
    {
        VuRegister before[2]; // register writes ahead of this vertex, in packet order
        float x = 0, y = 0;   // screen position in GS units (pixels, with the GS's 2048 offset)
        float z = 0;          // depth in GS Z units
        float fog = 0;        // 0..255, the GS's F
        float s = 0, t = 0, q = 1;
        uint8_t rgba[4] = {};
        uint8_t beforeCount = 0;
        bool stale = false;   // a slot the program does not write but for its ADC bit (a skipped quad): not drawn
        bool hasSt = true;    // the packet gives this vertex an ST (the rain's lines do not)
        bool hasRgba = true;  // and an RGBAQ (the snow's sprites do not: their colour is the packet before's)
        bool adc = false;     // drawing kick off: the vertex only moves the strip on
        uint16_t source = 0;  // a model's vertex: its number in the batch (VuPacket::everyVertex)
    };
    static_assert(sizeof(VuRegister) == 16 && sizeof(VuVertex) == 72, "VuVertex's packing");

    // A model program's strip put off (plan GG, render_geometry.h): instead of its vertices, what they are made from, for the GPU
    // to work out, or for stripVertices when the CPU has to. It lies in a StripStore block that goes to the GPU as it is
    // (shaders/render_strips.hlsl), its batch right behind it: four qwords a vertex as VU1 memory had them, or as its UNPACKs
    // brought it (Packed).
    struct StripConstants
    {
        float screen[4][4], clip[4][4], light[3][4]; // the instance's matrices
        float lightColour[4][4];                     // the camera's three lights and ambient
        float batchColour[4];
        float fogA = 0, fogB = 0;
        uint32_t packedQ = 0; // a packed batch's Q, one for all its vertices (a float's bits)
        uint32_t unused = 0;
    };
    // A batch as its UNPACKs brought it: where the values of its first vertex lie, those of the others right behind.
    struct PackedBatch
    {
        const uint8_t *position = nullptr, *normal = nullptr; // four 16-bit integers each
        const uint8_t *colour = nullptr;                      // four bytes
        const uint8_t *st = nullptr;                          // two floats
        uint32_t q = 0;
        bool signedColour = false;
    };
    // A terrain program's quads or triangles put off in the same way (shaders/render_faces.hlsl): a StripJob with its constants (the
    // pass's colour scale as the batch colour), then this, the pass's texture-coordinate sets as VU1 memory has them, and the
    // faces the pass draws, four qwords a quad and three a triangle: their corners with the heights the pass gives them, and in the
    // W words the TEX0 low word and the place of the texture-coordinate set.
    struct FaceRun
    {
        enum : uint32_t
        {
            Triangles = 1, // three corners, T from the height (the cliff sides), and none that turns away
            Lit = 2,       // a colour for each half of a quad, or a triangle, from its normal
            // 4: the GS shades them flat (render_geometry.cpp)
            Textures = 8,        // the program sends a TEX0 ahead of each face, and
            TextureOfFace = 16,  // its low word is the face's (else tex0Low)
            EndsSkipped = 32,    // the batch's last face, or all of them, are not of the pass: their PRIM writes alone go out
            OwnBefore = 64,      // the in-between run's job has a FaceRun of its own, the same size: the water, which moves by itself
        };
        uint32_t count = 0; // faces
        uint32_t flags = 0;
        uint32_t constantColour = 0;     // when not Lit
        uint32_t qCorner = 0;            // for each vertex in strip order the corner whose 1 / w its texture coordinates take, two bits each
        float heightScale = 0;           // Triangles
        uint32_t setsFirst = 0, sets = 0; // VU1 address of the first set qword kept, and how many are
        uint32_t tex0Low = 0, tex0High = 0;
        uint32_t strips = 1;             // times each face is drawn (the water's two), under prims[n], its set setOffset[n] further on
        uint32_t prims[2] = {}, setOffset[2] = {}; // (a triangle's PRIM is the packet's)
        uint32_t unused[2] = {};

        uint32_t corners() const { return (flags & Triangles) != 0 ? 3u : 4u; }
        const uint32_t *set(uint32_t address) const { return reinterpret_cast<const uint32_t *>(this + 1) + 4u * (address - setsFirst); }
        uint32_t *set(uint32_t address) { return reinterpret_cast<uint32_t *>(this + 1) + 4u * (address - setsFirst); }
        const uint32_t *face(uint32_t n) const { return set(setsFirst + sets) + 4u * corners() * n; }
        uint32_t *face(uint32_t n) { return set(setsFirst + sets) + 4u * corners() * n; }
    };
    static_assert(sizeof(FaceRun) == 64, "qwords");

    struct Mesh; // render_mesh.h

    // What a strip is worked out from, wherever it lies.
    struct StripSource
    {
        const uint32_t *batch = nullptr;
        uint32_t count = 0, flags = 0; // StripJob's
        uint32_t packedQ = 0;
    };

    struct StripJob
    {
        enum : uint32_t
        {
            Fog = 1,   // the fog loop
            Unlit = 2, // 0x1A8330: the vertex's own colour
            // 4: the GS shades it flat (render_geometry.cpp)
            Packed = 8, // the batch as its UNPACKs brought it: every position, every normal, every colour, every S and T
            SignedColour = 16,
            Untextured = 32, // a packed batch without S and T (a mesh's that draws none): 0, 0 and 1
            FromMesh = 64,   // the batch lies in a mesh (render_mesh.h)
        };
        uint32_t count = 0; // vertices
        uint32_t flags = 0;
        uint32_t block = 0, at = 0; // the store's block it lies in and its place there, in bytes
        StripConstants constants;

        static constexpr uint32_t kVertexBytes = 64, kPackedVertexBytes = 8 + 8 + 4 + 8;
        void setPacked(const PackedBatch &from); // `count` vertices of it, into the room behind the job
        StripSource source() const { return {batch(), count, flags, constants.packedQ}; }
        const uint32_t *batch() const { return reinterpret_cast<const uint32_t *>(this + 1); }
        uint32_t *batch() { return reinterpret_cast<uint32_t *>(this + 1); }
    };
    static_assert(sizeof(StripConstants) == 272 && sizeof(StripJob) == 288, "the shader's layout");
    // A mesh's batch, its constants in `job` (render_vu1_model.cpp).
    StripSource meshStrip(const Mesh &mesh, uint32_t batch, const StripJob &job);

    // The faces the in-between run's job `between` of `run` draws: its own when it has them.
    inline const FaceRun &runBefore(const FaceRun &run, const StripJob &between)
    {
        return (run.flags & FaceRun::OwnBefore) != 0 ? *reinterpret_cast<const FaceRun *>(between.batch()) : run;
    }

    struct StripBlock
    {
        static constexpr uint32_t kBytes = 1u << 20;
        std::unique_ptr<uint8_t[]> memory{new uint8_t[kBytes + 16]};
        uint32_t used = 0;
        uint8_t *data() const { return memory.get() + (-reinterpret_cast<intptr_t>(memory.get()) & 15); }
    };

    // Where a VIF1's put-off strips lie: blocks filled one after the other over a frame, which then go with the frame and come
    // back once it is drawn (or dropped).
    class StripStore
    {
    public:
        // Room for a strip with a batch of `batchBytes` (0: the constants alone, for the in-between VIF1).
        StripJob *add(uint32_t batchBytes)
        {
            const uint32_t bytes = static_cast<uint32_t>(sizeof(StripJob)) + ((batchBytes + 15u) & ~15u);
            if (m_blocks.empty() || m_blocks.back()->used + bytes > StripBlock::kBytes)
                m_blocks.push_back(fresh());
            StripBlock &block = *m_blocks.back();
            auto *job = new (block.data() + block.used) StripJob;
            job->block = static_cast<uint32_t>(m_blocks.size() - 1);
            job->at = block.used;
            block.used += bytes;
            return job;
        }
        // The frame's end: its blocks.
        std::vector<std::unique_ptr<StripBlock>> finish() { return std::exchange(m_blocks, {}); }
        // Any thread: blocks no frame uses any more.
        void giveBack(std::vector<std::unique_ptr<StripBlock>> &&blocks)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (std::unique_ptr<StripBlock> &block : blocks)
                if (m_spare.size() < 256)
                    m_spare.push_back(std::move(block));
            blocks.clear();
        }

    private:
        std::unique_ptr<StripBlock> fresh()
        {
            std::unique_ptr<StripBlock> block;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (!m_spare.empty())
                {
                    block = std::move(m_spare.back());
                    m_spare.pop_back();
                }
            }
            if (block == nullptr)
                block = std::make_unique<StripBlock>();
            block->used = 0;
            return block;
        }
        std::vector<std::unique_ptr<StripBlock>> m_blocks;
        std::mutex m_mutex;
        std::vector<std::unique_ptr<StripBlock>> m_spare;
    };

    // What one program run sends: GIF packets of a tag, its A+D writes, and vertices. `tag` is the GIF tag as the program
    // writes it (NLOOP filled in); the packet's registers per vertex are the tag's (ST, RGBAQ, XYZF2 in every program here).
    struct VuPacket
    {
        uint64_t tagLo = 0, tagHi = 0;
        std::vector<std::pair<uint32_t, uint64_t>> registers; // A+D writes (register, value), in order, before the vertices
        std::vector<VuVertex> vertices;
        // A model's batch from the in-between VIF1 (MMPC_HIGH_REFRESH): all its vertices, in order, those facing away too, so a
        // vertex the main run sends finds its own by VuVertex::source whichever sides each of the two saw.
        bool everyVertex = false;
        // A strip put off: its vertices are not here (render_geometry.h). The in-between run's has constants alone; its batch is
        // the main run's.
        const StripJob *strip = nullptr;
        // A whole mesh put off (VuProgram::mesh): its batches' strips, each with the constants of the last entry of `meshJobs` at
        // or before it (first batch, constants), and between them the mesh's own GS register writes. The in-between run's packet
        // has the same with its own constants.
        const Mesh *mesh = nullptr;
        std::vector<std::pair<uint32_t, const StripJob *>> meshJobs;
        // A terrain batch put off: the job its FaceRun follows (the in-between run's has the constants alone).
        const StripJob *faces = nullptr;
    };

    // The vertices of a strip put off, as the program would have sent them, with `constants` (its own, or the in-between run's of
    // the same strip).
    void stripVertices(const StripSource &source, const StripConstants &constants, bool everyVertex, VuPacket &packet);

    // One of a FaceRun's faces, drawn for the `strip`th time, with `constants` (the job's, or the in-between run's): its three or four
    // vertices in strip order. Returns whether it is drawn: no corner fails the clip test, and a triangle does not turn away.
    bool faceVertices(const FaceRun &run, uint32_t face, uint32_t strip, const StripConstants &constants, VuVertex *out);

    // `count` new vertices (as VuVertex{} makes them) at the end of `vertices`, for a program to fill in place rather than build
    // them aside and copy them in: the first of them. Valid until the next vertex is added.
    inline VuVertex *appendVertices(std::vector<VuVertex> &vertices, size_t count)
    {
        static const VuVertex kDefault{}; // copied in: cheaper than constructing each member by member
        const size_t at = vertices.size();
        vertices.resize(at + count, kDefault);
        return vertices.data() + at;
    }

    // `times` copies of the `length` vertices at `pattern` at the end of `vertices` (a skipped quad's slots, one pair a flake).
    inline void appendRepeated(std::vector<VuVertex> &vertices, const VuVertex *pattern, size_t length, size_t times)
    {
        const size_t at = vertices.size();
        vertices.resize(at + length * times, pattern[0]);
        VuVertex *out = vertices.data() + at;
        for (size_t i = 0; i < times; ++i)
            for (size_t k = 1; k < length; ++k)
                out[i * length + k] = pattern[k];
    }

    // The packets of one program run. The packets and their buffers are kept from run to run (clear() only forgets them), so
    // once the list has grown to the busiest run's size a run allocates nothing: with a long view distance thousands of runs a
    // frame allocated and freed their packets, and the heap calls took a quarter of the render thread. A packet stays where it
    // is while later ones are added (each has its own place), so a program may keep a reference to one it is still filling.
    // Lists are moved between the threads by the thousand: moving one only hands over a pointer (a std::deque, with MSVC, has
    // a heap block for every element).
    class LateUnpacks; // render_vif_late.h

    class VuPacketList
    {
    public:
        VuPacketList() = default;
        VuPacketList(VuPacketList &&o) noexcept : m_packets(std::move(o.m_packets)), m_used(std::exchange(o.m_used, 0)), m_player(o.m_player) {}
        VuPacketList &operator=(VuPacketList &&o) noexcept
        {
            m_packets = std::move(o.m_packets);
            m_used = std::exchange(o.m_used, 0);
            m_player = o.m_player;
            return *this;
        }

        void clear() { m_used = 0; }
        // A new, empty packet at the end.
        VuPacket &add()
        {
            if (m_used == m_packets.size())
                m_packets.push_back(std::make_unique<VuPacket>());
            VuPacket &packet = *m_packets[m_used++];
            packet.tagLo = packet.tagHi = 0;
            packet.registers.clear();
            packet.vertices.clear();
            packet.everyVertex = false;
            packet.strip = nullptr;
            packet.mesh = nullptr;
            packet.faces = nullptr;
            packet.meshJobs.clear();
            return packet;
        }
        // The store for the strips the next run may put off, or null: none are.
        void setStore(StripStore *store) { m_store = store; }
        StripStore *store() const { return m_store; }
        // The UNPACKs put off that the next run may find (VuProgram::leavesLate), or null.
        void setLate(LateUnpacks *late) { m_late = late; }
        LateUnpacks *late() const { return m_late; }
        // The run drew a part of the player (render_look.h).
        void setPlayer(bool player) { m_player = player; }
        bool player() const { return m_player; }
        size_t size() const { return m_used; }
        const VuPacket &operator[](size_t i) const { return *m_packets[i]; }
        struct Iterator
        {
            const std::unique_ptr<VuPacket> *at;
            const VuPacket &operator*() const { return **at; }
            Iterator &operator++()
            {
                ++at;
                return *this;
            }
            bool operator!=(const Iterator &o) const { return at != o.at; }
        };
        Iterator begin() const { return {m_packets.data()}; }
        Iterator end() const { return {m_packets.data() + m_used}; }

    private:
        std::vector<std::unique_ptr<VuPacket>> m_packets;
        size_t m_used = 0;
        bool m_player = false;
        StripStore *m_store = nullptr; // of the run being made, not of the list: not moved with it
        LateUnpacks *m_late = nullptr; // the same
    };

    class VuProgram
    {
    public:
        virtual ~VuProgram() = default;
        // MSCAL `entry` (a byte address in micro memory) and MSCNT (`entry` = -1): one run, from TOP and ITOP as the VIF set
        // them. Primitives go to `out`; the program may also write VU1 data memory, as the microcode does.
        virtual void run(VuMemory &memory, int32_t entry, uint32_t top, uint32_t itop, VuPacketList &out) = 0;
        // Whether run() can do with UNPACKs still put off (VuPacketList::late), the lowest qword they write being `low`: it then
        // settles them itself before it reads memory they write. If not they are done before it runs.
        virtual bool leavesLate(uint32_t /*low*/) const { return false; }
        // A mesh drawn whole: what one MSCNT for each of its batches would do, as one packet (VuPacket::mesh), its strips put off
        // (VuPacketList::store). False, and nothing done, when it cannot: the mesh then goes through VIF1 as any data.
        virtual bool mesh(VuMemory & /*memory*/, const Mesh & /*mesh*/, VuPacketList & /*out*/) { return false; }
        // The in-between VIF1's programs find the frame before's matrices in VU1 memory. A program whose output differs in number
        // with what the camera sees decides that by the frame's own, given here before each run, so both runs make the same
        // vertices: rows 0 to 7 of the camera, and the instance matrix (null: as in memory).
        virtual void decideBy(const float * /*camera*/, const float * /*instance*/) {}
        // The in-between VIF1's programs whose data moves by itself (water, rain, snow): the number of the frame, given before each
        // run, from which they keep the frame before's data. Returns whether the runs since the last call drew any of it moved.
        virtual bool inFrame(uint32_t /*frame*/) { return false; }
        // For the record test: what the program's setup left in the VU's registers, taken from a captured run's state (the
        // setup's input in data memory may already be the next instance's or the next pass's). False when not needed.
        virtual bool takeRegisters(const float (&vf)[32][4], const int32_t (&vi)[16]) { return false; }
    };

    // Layer data that moves on every frame, as the frame before had it, for the in-between VIF1: the setup of a program that has some
    // calls take() with the frame's own. A layer is set up more than once a frame when the view is longer (extras.cpp), each time
    // with the same data.
    template <size_t kWords>
    struct LayerBefore
    {
        // `now` as VU1 memory has it. True when `before` holds what it was a frame ago.
        bool take(uint32_t frame, const uint32_t *now)
        {
            if (!m_any || frame != m_frame)
            {
                m_continued = m_any && m_frame + 1 == frame;
                std::copy(m_now, m_now + kWords, m_before);
                std::copy(now, now + kWords, m_now);
                m_frame = frame, m_any = true;
            }
            return m_continued;
        }
        const uint32_t *words() const { return m_before; }
        float before(size_t word) const
        {
            float f;
            std::memcpy(&f, &m_before[word], 4);
            return f;
        }

    private:
        uint32_t m_now[kWords] = {}, m_before[kWords] = {};
        uint32_t m_frame = 0;
        bool m_any = false, m_continued = false;
    };

    // How far a value that starts over every `period` was behind `now` a frame ago (`before` - `now`, over the seam); 0 when that is
    // more than `most`: it did not move there, it was set anew.
    inline float stepBack(float before, float now, float period, float most)
    {
        float d = before - now;
        d = d > 0.5f * period ? d - period : d < -0.5f * period ? d + period : d;
        return std::fabs(d) <= most ? d : 0.0f;
    }

    // The native version of the program a microcode upload packet (its address in the ELF) loads, or null. The programs keep
    // state from one run to the next (a model's matrices from its setup run), so a second VIF1 that runs the same transfers
    // (the in-between frames of MMPC_HIGH_REFRESH) takes set 1, instances of its own.
    VuProgram *nativeProgram(uint32_t uploadPacket, int set = 0);

    // The VU's arithmetic while it lives: rounding toward zero (as the runtime's VU1 does). On x64 float arithmetic is all SSE, so
    // the SSE rounding bits are enough (fesetround also sets the x87 control word, which made it about 2% of the render thread at
    // a long view distance).
    struct RoundTowardZero
    {
#if defined(_M_X64) || defined(__x86_64__)
        const unsigned int before = _mm_getcsr();
        RoundTowardZero() { _mm_setcsr((before & ~_MM_ROUND_MASK) | _MM_ROUND_TOWARD_ZERO); }
        ~RoundTowardZero() { _mm_setcsr(before); }
#else
        const int before = std::fegetround();
        RoundTowardZero() { std::fesetround(FE_TOWARDZERO); }
        ~RoundTowardZero() { std::fesetround(before); }
#endif
        RoundTowardZero(const RoundTowardZero &) = delete;
        RoundTowardZero &operator=(const RoundTowardZero &) = delete;
    };

    // Runs a program under the VU's arithmetic.
    void runVuProgram(VuProgram &program, VuMemory &memory, int32_t entry, uint32_t top, uint32_t itop,
                      VuPacketList &out);

    // MMPC_RENDER_VU1TEST=<folder of .vu1r records>: every record's run through the native program, its packets compared
    // with the ones the real program sent. Needs the ELF in RDRAM (the programs are told apart by its upload packets).
    // Returns the records that were different or could not be read (1 when the folder has none): the exit status.
    int runVu1RecordTest(const char *folder, const uint8_t *rdram);

    // The fixed-point values a vertex becomes in a packed GIF packet (for comparisons with the real programs).
    uint32_t vuFtoi4(float f);

    // The VU's FTOI0: truncation toward zero, saturating at the int32 range. Inline, since the programs take every colour
    // byte through it. On x64 one truncating conversion: exact inside the range, 0x80000000 below it and for NaN (what the
    // portable version's cast gives there too), so only 2^31 and above need their own case.
    inline uint32_t vuFtoi0(float f)
    {
#if defined(_M_X64) || defined(__x86_64__)
        if (f >= 2147483648.0f)
            return 0x7FFFFFFFu;
        return static_cast<uint32_t>(_mm_cvtt_ss2si(_mm_set_ss(f)));
#else
        const double v = std::trunc(static_cast<double>(f));
        return static_cast<uint32_t>(static_cast<int32_t>(std::clamp(v, -2147483648.0, 2147483647.0)));
#endif
    }
}
