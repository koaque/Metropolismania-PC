#pragma once

// The native renderer's GS (plan N3): the registers the game sets, primitive assembly from vertex kicks, and the frame's draw
// list. Fed by GIF packets in the order the game sends them; image transfers go to the renderer's VRAM copy.

#include "render_look.h"
#include "render_vram.h"
#include "render_vu1.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace mm::render
{
    // One vertex of the frame, in a progressive 640 x 448 frame (the field's half-line offset dropped).
    struct Vertex
    {
        float x, y;       // pixels
        float z;          // GS Z / 2^32 (the depth test compares as the GS does: larger is nearer)
        uint32_t rgba;    // as the GS has it: 0x80 is 1.0
        float s, t, q;    // texture coordinates, divided per pixel (s/q, t/q are 0..1 across the texture)
        float fog;        // 0..1, 1 = no fog
    };

    // A native VU1 program's vertex as the frame has it, from the float values the program had before the GS's fixed point;
    // `ofx`, `ofy`: the drawing environment's offset in pixels. The GPU's copy: shaders/strip_math.hlsli.
    inline Vertex frameVertex(const VuVertex &in, float ofx, float ofy)
    {
        Vertex v{};
        v.x = in.x - ofx;
        v.y = (in.y - ofy) * 2.0f;
        v.z = static_cast<float>(static_cast<double>(std::max(in.z, 0.0f)) / 4294967296.0);
        std::memcpy(&v.rgba, in.rgba, 4);
        v.s = in.s;
        v.t = in.t;
        v.q = in.q != 0.0f ? in.q : 1.0f;
        v.fog = std::floor(std::clamp(in.fog, 0.0f, 255.0f)) / 255.0f; // the GS takes F whole (bits 4-11 of the fixed-point value)
        return v;
    }

    // The in-between run's vertex `other` for the frame's `own`. The programs work every vertex out whether it draws or not, so where
    // it was is right even if the camera did not draw it from there; only the terrain and weather programs put 0 into the fog
    // of one that does not draw, which is then the frame's.
    inline VuVertex twinOf(const VuVertex &other, const VuVertex &own)
    {
        VuVertex v = other;
        if (other.adc && !own.adc)
            v.fog = own.fog;
        return v;
    }

    enum class Topology : uint8_t
    {
        Triangles,
        Lines,
    };

    // Everything a draw needs besides its vertices; draws with equal state go in one batch.
    struct DrawState
    {
        Topology topology = Topology::Triangles;
        uint8_t textured = 0;
        uint8_t tfx = 0, tcc = 0;
        uint8_t linear = 0;            // bilinear filtering
        uint8_t wms = 0, wmt = 0;      // CLAMP's wrap modes: 0 repeat, 1 clamp, 2 region clamp, 3 region repeat
        uint8_t snap = 0;              // 1 x, 2 y: a sprite drawn one texel to one frame pixel, sampled at the 1x pixel centre
        uint16_t region[4] = {};       // MINU, MAXU, MINV, MAXV
        uint8_t hud = 0;               // the city's HUD (Gs::beginSpan), not a frame-buffer read: on a widened frame it keeps
                                       // its 4:3 proportions. 1 the HUD (2D: not across the whole width), 2 a backdrop, whose
                                       // points at or past the 4:3 edges go out to the wide edges
        uint8_t late = 0;              // with pictures between frames: how it goes with the camera (LateKind, render_look.h)
        uint8_t blend = 0;             // 0 off, else a BlendMode
        uint8_t fixAlpha = 0;          // FIX of the blend, when it uses one
        uint8_t alphaTest = 1;         // ATST when the test is on, 1 (always) when off
        uint8_t alphaRef = 0;
        uint8_t alphaFail = 0;         // AFAIL
        uint8_t depthTest = 1;         // ZTST (1 always when off)
        uint8_t depthWrite = 1;
        uint8_t colorWrite = 1;
        uint8_t fog = 0;
        uint32_t fogColor = 0;
        uint64_t texture = 0;          // texture cache key, 0 for none
        uint16_t scissor[4] = {0, 639, 0, 447}; // x0, x1, y0, y1 in frame pixels

        bool operator==(const DrawState &o) const;
    };

    enum BlendMode : uint8_t
    {
        BlendNone = 0,
        BlendMix,          // (Cs - Cd) * As + Cd
        BlendAdd,          // Cs * As + Cd
        BlendMixFix,       // (Cs - Cd) * FIX + Cd
        BlendAddFix,       // Cs * FIX + Cd
        BlendSubtract,     // Cd - Cs * As
    };

    // The texture key of draws that read a frame buffer the game drew into earlier: the previous native frame.
    constexpr uint64_t kPreviousFrame = 2; // texture contents have odd keys

    struct Batch
    {
        DrawState state;
        uint32_t first = 0; // first vertex
        uint32_t count = 0;
        bool strips = false; // of put-off strips: `first` and `count` are numbers of the frame's strip triangles
    };

    // A strip put off (plan GG, render_vu1.h StripJob), placed in the frame, to be worked out when the frame is drawn
    // (render_geometry.h) with the drawing offset it met. It has a triangle for each of its vertices, the one that vertex ends
    // (the first two end none), from `firstTriangle` in the frame's strip triangles. Its vertices are the frame's strip vertices
    // from `first`: one each, or, when `flat` (the GS gives a flat triangle its last vertex's colour), three for each triangle.
    struct FrameStrip
    {
        const StripJob *job = nullptr;     // its constants, and its batch when that is not a mesh's
        const StripJob *between = nullptr; // the in-between run's constants for it, null when it has none
        const Mesh *mesh = nullptr;        // the mesh it is batch `batch` of (render_mesh.h)
        uint32_t batch = 0;
        uint32_t first = 0, firstTriangle = 0;
        float ofx = 0, ofy = 0;
        bool flat = false;

        StripSource source() const { return mesh != nullptr ? meshStrip(*mesh, batch, *job) : job->source(); }
    };

    // Faces of a terrain batch put off (render_vu1.h FaceRun), the ones in a row that draw with the same state: `count` from the
    // run's `face`, drawn for the `strip`th time. Two triangles a quad with its four vertices, one a triangle with three, in the same
    // vertices and triangles as the strips; where one is not drawn its corners are one vertex.
    struct FrameFaces
    {
        const StripJob *job = nullptr, *between = nullptr;
        uint32_t face = 0, count = 0, strip = 0;
        uint32_t first = 0, firstTriangle = 0;
        float ofx = 0, ofy = 0;
        bool flat = false;

        const FaceRun &run() const { return *reinterpret_cast<const FaceRun *>(job->batch()); }
    };

    // A texture the frame uses: decoded once per change of its pixels or palette.
    struct TextureImage
    {
        uint32_t width = 0, height = 0;
        std::vector<uint32_t> pixels;
    };

    struct Frame
    {
        Frame() = default;
        Frame(Frame &&) = default; // moved, never copied (the blocks are its own)
        Frame &operator=(Frame &&) = default;

        std::vector<Vertex> vertices;
        std::vector<Batch> batches;
        std::unordered_map<uint64_t, TextureImage> newTextures; // decoded this frame, to be uploaded
        uint64_t number = 0;
        std::string shot; // a file to write the frame to once drawn (requestShot)
        bool wide = false; // drawn with the city's widened view (MMPC_WIDESCREEN): shown that much wider
        // For the pictures between the frame before and this one (frame_rate above the game's): each of `vertices` where the frame
        // before's camera saw it and its part was then (render_vif.h, Vif1::setBetween); a picture blends from here to
        // `vertices` (render_draw.hlsl). Empty when the frame has none (nothing moved, or no such pictures are shown).
        std::vector<Vertex> betweenVertices;
        // and for the stats line: the program vertices that had an in-between one, and those that stood in for it
        uint32_t betweenPaired = 0, betweenAlone = 0;
        // Texture contents the GS forgot when this frame was handed over (the window thread asked to let them go). This frame
        // and those before it may still draw with them without their pixels; every frame after it sends them again.
        std::vector<uint64_t> forgotten;
        // The put-off strips and faces, how many vertices and triangles they have together, and the blocks they lie in (the in-between
        // run's apart).
        std::vector<FrameStrip> strips;
        std::vector<FrameFaces> faces;
        uint32_t stripVertices = 0, stripTriangles = 0; // (no triangles: nothing is put off)
        std::vector<std::unique_ptr<StripBlock>> blocks, betweenBlocks;
        std::vector<std::shared_ptr<const Mesh>> meshes; // those they are of, kept while the frame may be drawn
        uint32_t stripsOnCpu = 0; // and those the GS model had to work out itself, for the stats line
        bool between = false;     // it has betweenVertices, and the strips'
        // Its place in time: the vertical blank its list went out after, by number and by the clock (seconds, steady_clock's), and
        // when it was made (render_clock.h).
        uint64_t tick = 0;
        double blank = 0.0, made = 0.0;
        FrameLook look; // the city's camera, for the pictures' own (render_look.h)
    };

    // A frame's strips worked out: their vertices, their triangles (three vertex numbers each, the same three times over where
    // none is drawn), and the vertices in the in-between picture (empty when not asked for). The three vertices of a flat triangle
    // that is not drawn hold nothing.
    struct StripArrays
    {
        std::vector<Vertex> vertices, between;
        std::vector<uint32_t> indices;
    };
    // A frame with its strips worked out, as the CPU alone would have made it: each strip batch's drawn triangles as vertices in
    // its place, a batch that draws none left out, and neighbours of the same state one batch again. (Vertices and batches only.)
    void flatten(const Frame &frame, const StripArrays &strips, Frame &out);

    class Gs
    {
    public:
        explicit Gs(Vram &vram) : m_vram(vram) {}

        // GIF packets (path 2 or 3): tags and their data. Partial packets are kept until the rest arrives.
        void gif(const uint8_t *data, size_t bytes);
        // A register write as A+D.
        void write(uint32_t reg, uint64_t value);
        // What a native VU1 program sends: its A+D writes, its GIF tag and its vertices, with float positions. `between`: the
        // same program run's packet from the in-between VIF1 (MMPC_HIGH_REFRESH), slot for slot, or null.
        void vuPacket(const VuPacket &packet, const VuPacket *between = nullptr);
        // MMPC_HIGH_REFRESH: the frames carry betweenVertices (every vertex gets one: from the in-between packet's slot when
        // there is one, else the same vertex).
        void setBetween(bool on) { m_between = on; }
        // A context's drawing environment as the emulated GS has it (the game sets it outside its DMA transfers too).
        void setEnvironment(int ctx, uint64_t frame, uint64_t xyoffset, uint64_t scissor, uint64_t zbuf, uint64_t test)
        {
            m_frameReg[ctx & 1] = frame;
            m_xyoffset[ctx & 1] = xyoffset;
            m_scissor[ctx & 1] = scissor;
            m_zbuf[ctx & 1] = zbuf;
            m_test[ctx & 1] = test;
        }

        // The frame being built, handed over and started anew; `wide`: the city drew it with its widened view.
        Frame takeFrame(bool wide);
        // The vertex and batch arrays of a frame the window thread is done with: the frame being built takes them over (emptied),
        // so it does not grow its arrays from nothing (a long view distance sends hundreds of thousands of vertices a frame).
        void reuseBuffers(std::vector<Vertex> &&vertices, std::vector<Batch> &&batches, std::vector<Vertex> &&between = {});
        // The frame list reached a span the port marked (render_vif.h kSpanMark, port::enhance::Span): what follows, but for
        // frame-buffer reads, is marked DrawState::hud. Until the next span or the frame's end.
        void beginSpan(uint8_t span)
        {
            m_sky = span == static_cast<uint8_t>(port::enhance::Span::Sky);
            m_label = span == static_cast<uint8_t>(port::enhance::Span::Label);
            m_span = m_sky ? 0 : m_label ? static_cast<uint8_t>(port::enhance::Span::Hud) : span;
            m_tintExtras = false;
        }
        // Whether the program runs from here on draw the player (VuPacketList::player).
        void ofPlayer(bool player) { m_player = player; }
        // MMPC_EXTRAS_DEBUG: the extras pass's batches start here; until the next span they are drawn magenta and without fog.
        void tintExtras(bool on) { m_tintExtras = on; }
        // Texture contents the GPU side let go: they are decoded and sent again if a draw uses them.
        void forget(const std::vector<uint64_t> &keys)
        {
            for (uint64_t key : keys)
                m_decoded.erase(key);
            m_contentOf.clear();
            m_contentOfBytes.clear();
            m_lastStateValid = false; // a texture the last state uses may be among them: looked up (and sent) again
        }
        Frame &frame() { return m_frame; }
        // Before the blocks of put-off strips go: what they left in the registers and the vertex queue is worked out.
        void settle()
        {
            if (m_tail.strip.job != nullptr)
                resolveTail();
        }
        // How the test runs get a frame's strips worked out (MMPC_FRAME_HASH): on the GPU, as the frame will be drawn.
        using StripsWorkedOut = bool (*)(void *user, const Frame &frame, StripArrays &out);
        void setStripsWorkedOut(StripsWorkedOut how, void *user) { m_workOut = how, m_workOutUser = user; }

    private:
        void kick(bool draw);
        void emit(const Vertex *v, int count, Topology topology, uint8_t snap = 0, const Vertex *between = nullptr);
        bool drawStateFor(const Vertex *v, int count, Topology topology, uint8_t snap, DrawState &state);
        void putVertices(const Vertex *v, int count, const DrawState &state, const Vertex *between = nullptr);
        Vertex betweenOf(const VuVertex &in, const Vertex &made);
        void addToBatch(const DrawState &state, uint32_t first, uint32_t count, bool strips = false);
        void vuPutOff(uint64_t tagLo, uint64_t tagHi, const FrameStrip &strip);
        bool placeStrip(uint64_t tagLo, FrameStrip strip);
        void vuMesh(const VuPacket &packet, const VuPacket *between);
        void vuFaces(const VuPacket &packet, const VuPacket *between);
        void vuFacesHere(const FaceRun &run, const StripJob &job, const StripJob *between, uint32_t first);
        void resolveTail();
        void logFrame(const Frame &frame) const;
        bool vuStrip(const VuPacket &packet);
        void stripRun(const VuVertex *v, size_t n);
        void spriteRun(const VuVertex *v, size_t n);
        uint8_t spriteSnap(const Vertex (&tris)[6]) const;
        void vuVertices(const VuPacket &packet);
        void vuDirect(const VuPacket &packet);
        void writeBefore(const VuVertex &in);
        void vuVertex(const VuVertex &in);
        void verifyStrip(const VuPacket &packet);
        static uint64_t frameHash(const Frame &frame);
        std::vector<Vertex> m_strip;
        std::vector<Vertex> m_triangles; // stripRun's triangles on their way into the frame // vuStrip's vertices, kept for reuse
        DrawState currentState(Topology topology);
        DrawState computeState(Topology topology);
        DrawState finishState(DrawState &s, uint64_t attributes, int ctx);
        bool frameBufferTexture(const Tex0 &t, int ctx, float origin[2]) const;
        // A context's drawing offset in pixels (the half-line offset of a field dropped).
        float offsetX(int ctx) const { return static_cast<float>(m_xyoffset[ctx] & 0xFFFF) / 16.0f; }
        float offsetY(int ctx) const { return static_cast<float>(static_cast<uint32_t>((m_xyoffset[ctx] >> 32) & 0xFFFF) & ~0xFu) / 16.0f; }
        Vertex makeVertex(uint64_t xyz, bool withFog);
        Vertex makeVertex(const VuVertex &v);
        Vertex makeFilledVertex(const VuVertex &in);
        uint64_t textureKey();

        Vram &m_vram;
        Frame m_frame;

        // registers (context 1 and 2 where the GS has two)
        uint64_t m_prim = 0, m_rgbaq = 0, m_st = 0, m_uv = 0, m_fog = 0;
        uint64_t m_prmodecont = 1, m_prmode = 0;
        uint64_t m_tex0[2] = {}, m_tex1[2] = {}, m_clamp[2] = {}, m_alpha[2] = {}, m_test[2] = {}, m_zbuf[2] = {};
        uint64_t m_xyoffset[2] = {}, m_scissor[2] = {0x000001BF0000027Full, 0x000001BF0000027Full}, m_fba[2] = {};
        uint64_t m_fogcol = 0, m_texa = 0, m_texclut = 0;
        uint64_t m_frameReg[2] = {};

        // currentState's last answer, and what it was worked out from. A primitive drawn with the same registers, palette and
        // texture memory gets it again without its texture being looked up (a terrain program writes TEX0 and PRIM before every
        // quad, mostly with the values already there). Any write of another value to a register that is not vertex data, a VRAM
        // write (its clock), a palette load, a new frame or forgotten textures make it be worked out again.
        DrawState m_lastState{};
        Topology m_lastTopology = Topology::Triangles;
        uint64_t m_lastClutHash = 0, m_lastVramClock = 0;
        bool m_lastStateValid = false;
        uint64_t m_written[0x80] = {}; // the last value written to each register below 0x80
        bool m_writtenOnce[0x80] = {};
        // the last TEX0 write (either context) and the VRAM clock then: a repeat of it does nothing
        uint32_t m_lastTex0Reg = 0;
        uint64_t m_lastTex0Value = 0, m_lastTex0Clock = 0;

        // the frame buffers drawn into in earlier frames (pages, width in pages, height in page rows)
        struct DrawBuffer
        {
            uint32_t page = 0, width = 0, rows = 0;
        };
        DrawBuffer m_drawBuffers[4] = {};
        int m_nextDrawBuffer = 0;
        float m_feedbackOrigin[2] = {};
        uint8_t m_span = 0;    // the span drawn now (beginSpan): 0 the world, 1 the HUD, 2 a backdrop
        bool m_sky = false;    // the city's sky (Span::Sky)
        bool m_label = false;  // the cursor's name and arrow (Span::Label)
        bool m_player = false; // ofPlayer
        bool m_tintExtras = false;
        bool m_fromVu = false; // primitives now come from a native VU1 program
        float m_q = 1.0f;
        uint32_t m_clut[256] = {};
        uint32_t m_cbp0 = ~0u, m_cbp1 = ~0u;
        uint64_t m_clutHash = 0;
        // the palette's hash, by blocks of 16 entries (a 4-bit palette load writes one): each block's hash is made again
        // only when its entries differ from the copy taken when it was last hashed
        uint64_t hashClut(uint16_t written);
        uint32_t m_clutShadow[256] = {};
        uint64_t m_clutBlockHash[16] = {};
        uint64_t m_clutFold = 0;        // the fold of m_clutBlockHash
        uint16_t m_clutUnchecked = 0;   // blocks that may differ from their copies besides the ones a load reports
        bool m_clutShadowValid = false;

        // vertex queue
        Vertex m_queue[3] = {};
        int m_queued = 0;
        // MMPC_HIGH_REFRESH (setBetween): the in-between vertex of each one queued and of vuStrip's strip, and the in-between
        // packet of the packet being drawn with the first vertex of that packet (a slot is found by its place)
        bool m_between = false;
        Vertex m_betweenQueue[3] = {};
        std::vector<Vertex> m_betweenStrip;
        const VuPacket *m_betweenPacket = nullptr;
        const VuVertex *m_packetBase = nullptr;
        int m_stripIndex = 0;

        // What the last put-off strip left behind, as the CPU would have it after its vertices: its last two vertices in the
        // queue, the last one's Q and colour. Nearly always written over before anything reads it, so only worked out when
        // something does; each flag says that part is still the strip's.
        struct Tail
        {
            FrameStrip strip; // no job: nothing left behind
            bool queue = false, colour = false, q = false;
            bool face = false; // a terrain face it was: number `batch` of the FaceRun behind strip.job, drawn for the `faceStrip`th time
            uint32_t faceStrip = 0;
        } m_tail;
        void passTail(bool Tail::*part)
        {
            if (m_tail.strip.job == nullptr)
                return;
            m_tail.*part = false;
            if (!m_tail.queue && !m_tail.colour && !m_tail.q)
                m_tail.strip.job = nullptr;
        }
        VuPacket m_late, m_lateBetween, m_tailPacket; // put-off strips worked out here after all
        StripsWorkedOut m_workOut = nullptr;
        void *m_workOutUser = nullptr;

        // GIF packet in progress
        uint64_t m_tagLo = 0, m_tagHi = 0;
        uint32_t m_loops = 0, m_regIndex = 0, m_nreg = 0;
        uint32_t m_mode = 0; // 0 packed, 1 reglist, 2 image
        bool m_inPacket = false;
        std::vector<uint8_t> m_pending; // a quadword split across gif() calls

        std::unordered_map<uint64_t, bool> m_decoded;       // texture contents decoded since start
        std::unordered_map<uint64_t, uint64_t> m_contentOf; // a texture's place and page versions -> its content key
        std::unordered_map<uint64_t, uint64_t> m_contentOfBytes; // a texture's place and its pages' bytes -> its content key
        // 8-bit palettes as loaded from a place with given bytes: the 256 entries and their hash (the game loads its palettes
        // again every frame)
        struct LoadedClut
        {
            uint32_t entries[256];
            uint64_t hash;
        };
        std::unordered_map<uint64_t, LoadedClut> m_cluts;
    };
}
