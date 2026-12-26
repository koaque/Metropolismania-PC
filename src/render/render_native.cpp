// The native renderer: the game's DMA transfers in, a progressive picture on the GPU out (plan N, docs/RENDERER.md). See
// render_native.h.
//
// Three threads. The game thread: the runtime calls onDmaStart for every VIF1 and GIF transfer the game starts, before the
// emulated hardware takes it up; the renderer copies the transfer out of RDRAM (walking a DMA chain, or plain quadwords) with
// the GS's drawing environment at that moment and queues it, marking where a frame ends. The render thread: takes the
// transfers in order through its own VIF (render_vif.h, VU1 data memory and the native VU1 programs) and GS (render_gs.h),
// and hands each finished frame to the window thread. The window thread: the host's present() calls back into present()
// below, which uploads new textures and vertices, draws the frame into a render target at a multiple of 640 x 448 chosen
// from the window, and fits that to the window at 4:3.

#include "render_native.h"

#include "crash_report.h"
#include "enhance.h"
#include "render_clock.h"
#include "render_display.h"
#include "render_geometry.h"
#include "render_gs.h"
#include "render_mesh.h"
#include "render_vif.h"
#include "render_shaders.h"
#include "smaa_area_tex.h"   // SMAA's precomputed tables (iryoku/smaa, MIT)
#include "smaa_search_tex.h"

#include "ps2_runtime.h"
#include "ps2_syscalls.h"
#include "runtime/ee_scheduler.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/ps2_frame_skip.h"
#include "runtime/ps2_host.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <string>
#include <thread>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace mm::render
{
    namespace
    {
        constexpr uint32_t kDmaLists = 0x001BD9C0u; // globals::dmaLists: the game's two frame list addresses
        constexpr uint32_t kRamMask = 0x01FFFFFFu;

        enum class Mode
        {
            Off,
            Native,
            Side,  // F2 switches between the emulated and the native picture
            Split, // both at once: emulated on the left, native on the right
        };

        struct DrawParams // the shader's DrawParams
        {
            uint32_t flags;
            uint32_t alphaTest;
            float alphaRef;
            float scale;
            float fogColor[4];
            uint32_t region[4];
            float snapX[4]; // render pixels per frame pixel across, and where frame x 0 and y 0 lie
            uint32_t texRect[4]; // the texture's corner in the bound texture (an atlas page) and its size
            uint32_t mip[4];     // anisotropic filtering: the most samples (1: off) and the texture's mip levels
        };

        struct VertexParams // the shader's VertexParams
        {
            float xScale, xOffset, extend, moment;
            float late, shiftS, shiftY, yOffset; // the camera turned late: 1 by the matrix, 2 by the shift; and y in the frame -> on the target
            float turn[16];
        };

        // One thing for the render thread to do, in the order the game started its transfers: a VIF1 or GIF transfer's
        // data (copied out of RDRAM by the game thread, with the GS's drawing environment at that moment), or the end of a
        // frame.
        struct Work
        {
            Work() = default;
            Work(Work &&) = default; // moved, never copied (the blocks are its own)
            Work &operator=(Work &&) = default;

            enum class Kind : uint8_t
            {
                Vif,
                Gif,
                EndFrame,          // a frame list started: the frame is complete
                EndFrameIfDrawn,   // a vertical blank passed while no frame list runs (the movie player)
                Shot,              // requestShot: the frame completed last (the one the emulated GS has just drawn)
            } kind = Kind::Vif;
            std::string shot; // Shot: the file
            uint64_t environment[2][5] = {}; // per context: FRAME, XYOFFSET, SCISSOR, ZBUF, TEST
            std::vector<uint8_t> data;
            std::vector<uint8_t> extras; // the extras pass's list, which `data` has a mark of
            size_t hidden = 0;           // bytes VIF1 goes through besides `data` (ListCopy)
            // EndFrame: the stats of the frame on the game thread
            std::map<uint32_t, uint32_t> programCalls;
            uint32_t gifTransfers = 0, otherVifTransfers = 0;
            double gameSeconds = 0.0;
            bool wide = false; // the city drew this frame with its widened view
            // EndFrame and EndFrameIfDrawn, filled on the render thread: VIF1's program runs without a native version since
            // the last frame end (for the stats line, which the GS side writes), and with the GS thread the render thread's
            // time on the frame.
            std::map<uint32_t, uint32_t> missingRuns;
            double vuSeconds = 0.0;
            bool betweenMoved = false; // MMPC_HIGH_REFRESH: a world camera or a person's part of the frame moved since the one before
            Vif1::PartCounts betweenParts;
            // the strips put off in the frame, the in-between run's apart (GG, render_geometry.h)
            std::vector<std::unique_ptr<StripBlock>> blocks, betweenBlocks;
            std::vector<std::shared_ptr<const Mesh>> meshes; // EndFrame: those the frame's transfers have marks of
            bool betweenNext = true; // and whether the frames after this one get in-between vertices (betweenFrameEnd)
            // EndFrame and EndFrameIfDrawn: the vertical blank the frame's list went out after (Frame::tick, blank)
            uint64_t tick = 0;
            double blank = 0.0;
            FrameLook look; // and the city's camera (render_look.h): the game's side of it, then the in-between VIF1's
        };

        // The GS thread (MMPC_GS_THREAD, LOCAL-AI/docs/plan-render-split-2026-11-20.md). The render thread runs VIF1 and the
        // native programs and hands the GS model's input on as a stream of events, in the order it meets them: the drawing
        // environment of each transfer, GIF payloads, each program run's packets, span marks, frame ends and shots. The GS
        // thread applies them to the GS model and publishes the frames. Events cross in chunks (one lock a chunk); a chunk
        // owns the transfer buffers its GIF events point into and the packet lists, which go back to be used again.
        struct StreamEvent
        {
            enum class Kind : uint8_t
            {
                Environment, // environments[index]
                Gif,         // data, bytes
                VuPackets,   // lists[index]
                Span,        // span
                Tint,        // span != 0: on
                EndFrame,    // ends[index], an EndFrame or EndFrameIfDrawn item
                Shot,        // shots[index]
            } kind = Kind::Gif;
            uint8_t span = 0;
            uint32_t index = 0;
            uint32_t between = ~0u; // VuPackets: the in-between run's list (lists[between]), ~0 for none (MMPC_HIGH_REFRESH)
            const uint8_t *data = nullptr;
            size_t bytes = 0;
        };

        struct StreamChunk
        {
            std::vector<StreamEvent> events;
            std::vector<std::vector<uint8_t>> buffers; // the transfers' data the Gif events point into (which stays put as these move)
            std::vector<VuPacketList> lists;
            std::vector<std::array<uint64_t, 10>> environments; // context 1's FRAME, XYOFFSET, SCISSOR, ZBUF, TEST, then context 2's
            std::vector<Work> ends;
            std::vector<std::string> shots;
            size_t payload = 0; // bytes handed on (GIF data and vertices), for when to hand the chunk over
        };

        // A game texture on the GPU: a cell of an atlas page, or a texture of its own when larger than the largest cell.
        struct GpuTexture
        {
            SDL_GPUTexture *texture = nullptr;
            uint32_t x = 0, y = 0, width = 0, height = 0;
            int cellClass = -1; // the atlas class (kAtlasCells), or -1 for a texture of its own
            uint32_t page = 0, cell = 0;
            uint64_t lastUsed = 0;
            bool proposed = false; // unused for long and offered to the GS to forget; let go once the GS has
            uint32_t levels = 1;   // mip levels made for it (anisotropic filtering)
            bool holes = false;    // some texels have alpha 0
        };

        // The atlas: creating a GPU texture costs about half a millisecond on D3D12 whatever its size, and the city brings in
        // dozens of small textures at a time as the view moves (40 in one frame made a 25 ms hitch). Textures up to 256 x 256
        // go into square cells of 16 to 256 texels on pages made once and kept; a cell freed by eviction is used again.
        constexpr uint32_t kAtlasCells[] = {16u, 32u, 64u, 128u, 256u};
        constexpr int kAtlasClasses = 5;
        struct AtlasPage
        {
            SDL_GPUTexture *texture = nullptr;
            uint32_t side = 0;              // texels
            std::vector<uint32_t> freeCells; // cell indices, row by row
        };

        struct Renderer
        {
            Mode mode = Mode::Off;
            PS2Runtime *runtime = nullptr;
            Vram vram;
            Gs gs{vram};
            Vif1 vif{gs};
            // MMPC_HIGH_REFRESH (enhance.h highRefresh): the in-between VIF1 with its own programs, which runs each transfer
            // beside VIF1, and its runs, which the GS model takes with VIF1's (render_vif.h BetweenRuns). A long transfer (the
            // frame list is most of a frame) it runs on a thread of its own, handed over by betweenGiven; a short one the render
            // thread runs through both, one after the other.
            bool between = false;
            Vif1 betweenVif{gs, 1};
            BetweenRuns betweenRuns;
            const std::vector<uint8_t> *betweenData = nullptr;
            bool betweenOwnThread = true; // MMPC_BETWEEN_THREAD=0: every transfer as a short one (to compare with, MMPC_FRAME_HASH)
            alignas(64) std::atomic<uint32_t> betweenGiven{0};
            // Whether pictures between two frames are shown (the window thread: more pictures than the game's frames, wantedRate), and
            // whether the in-between VIF1 runs (the render thread, changed only at a frame end to follow it): on a slower
            // display it rests, and the GS model makes no in-between vertices, so high refresh costs nothing there.
            std::atomic<bool> betweenShown{true};
            bool betweenActive = true;

            // GG: the model strips worked out on the GPU (render_geometry.h; MMPC_RENDER_GEOMETRY: cpu, compatible, fast, or auto).
            // The programs put their strips off into these stores once the window thread has a runner that passed its self-check
            // (putOff); the blocks go with the frame and come back when it is drawn. `checkRunner`: the GS side's own, for the
            // frame hashes of test runs.
            enum class Geometry
            {
                Cpu,
                Compatible,
                Fast,
                Auto,
            };
            std::atomic<Geometry> geometry{Geometry::Auto};
            StripStore strips, betweenStrips;
            MeshCache meshes; // the game thread's
            std::atomic<bool> putOff{false};
            enum class GeometryStep // auto's (stepGeometry)
            {
                Done,
                Compiling, // on a thread of its own
                Compiled,  // for the window thread to check
            };
            std::atomic<GeometryStep> geometryStep{GeometryStep::Done};
            std::unique_ptr<geometry::SelfCheck> geometryCheck;
            int geometryMilliseconds = 0;
            geometry::Way stripWay = geometry::Way::Fast;
            geometry::StripRunner stripRunner, checkRunner;
            bool stripsReady = false; // window thread: the frame being drawn has its strips worked out in stripRunner's buffers

            // game thread: what it hands the render thread, and its own bookkeeping
            std::map<uint32_t, uint32_t> programCalls; // MMPC_RENDER_STATS: microcode upload packet -> CALLs this frame
            uint32_t gifTransfers = 0, otherVifTransfers = 0;
            double gameSeconds = 0.0; // the game thread's time in the renderer this frame (snapshots and chain copies)
            uint64_t lastVsync = 0, frameListVsync = 0; // the vertical blank of the last transfer and of the last frame list
            uint64_t wideMark = 0;                      // port::enhance::wideFrames() at the last frame's end
            // the extras pass's batches for the frame list about to start (takeExtras), spliced in where its HUD starts
            std::vector<uint8_t> pendingExtras;
            size_t pendingHidden = 0;

            // game thread -> render thread: the transfers in order
            std::mutex workMutex;
            std::condition_variable workReady, workDone;
            std::deque<Work> work;
            std::vector<std::vector<uint8_t>> spareBuffers;
            uint32_t framesQueued = 0;

            // MMPC_GS_THREAD: 0 ("0" or "off") one render thread feeding the GS model directly; 1 ("inline") the same through
            // the stream, applied on the render thread itself (a check that the stream carries everything); 2 (the default) the
            // GS model on a thread of its own. MMPC_GS_THREAD_STRESS=1: a chunk for every event and random short waits on both sides.
            int gsThread = 0;
            bool gsStress = false;
            GsInput *stream = nullptr;                  // VIF1's output with the GS thread
            StreamChunk chunk;                          // render thread: the chunk being filled
            double vuSecondsFrame = 0.0;                // render thread: its time on the frame so far
            std::mutex chunkMutex;
            std::condition_variable chunkReady, chunkTaken;
            std::deque<StreamChunk> chunks;             // render thread -> GS thread
            std::mutex poolMutex;
            std::vector<VuPacketList> freeLists;        // GS thread -> render thread: packet lists to fill again
            std::vector<StreamChunk> freeChunks;        // and chunks, emptied, with their arrays
            std::map<uint32_t, uint32_t> missingPending; // GS side: program runs without a native version, for the next stats line
            double windowVu = 0.0;

            // render thread (the GS thread with MMPC_GS_THREAD): the time it spends per frame, for the stats line
            double renderSeconds = 0.0, windowGame = 0.0, windowRender = 0.0, worstRender = 0.0;
            uint32_t windowFrames = 0;
            uint32_t windowNewTextures = 0; // texture contents first seen since the last stats line
            std::atomic<uint32_t> drawnFrames{0}; // native frames drawn (window thread), since the last stats line
            bool f2Down = false;
            std::atomic<bool> showNative{true};

            // handoff, render thread -> window thread: every finished frame, drawn in order (the targets keep the frames before,
            // which the game reads back and counts on), and the newest presented
            std::mutex mutex;
            std::deque<Frame> ready;
            std::string shotNow; // a shot of the frame the window thread has already drawn (still in the render target)
            std::unordered_map<uint64_t, TextureImage> pendingTextures;
            size_t pendingTexels = 0; // in pendingTextures
            // window thread -> render thread: texture contents unused for long, for the GS to forget before they are let go
            std::vector<uint64_t> proposed;
            // window thread -> render thread: the vertex and batch arrays of frames already drawn, for later frames to be built in
            struct SpareArrays
            {
                std::vector<Vertex> vertices;
                std::vector<Batch> batches;
                std::vector<Vertex> between; // MMPC_HIGH_REFRESH's in-between vertices
            };
            std::vector<SpareArrays> spareArrays;

            // window thread
            uint32_t scale = 3;
            bool autoScale = true;   // the scale follows the window (MMPC_RENDER_SCALE fixes it)
            uint32_t msaa = 1;       // samples a pixel (MMPC_RENDER_MSAA)
            // MMPC_RENDER_FILTER_2D: how 2D drawn one texel to one frame pixel (text, the HUD, movies) is enlarged: 0 sharp
            // (each frame pixel's texel whole), 1 smooth (bilinear between the texels), 2 ps2 (the GS's own 1x picture)
            uint32_t filter2d = 0;
            // MMPC_RENDER_ANISO: anisotropic filtering, the most samples along a pixel's footprint (1 is off: the GS's one
            // bilinear sample); the textures get mip levels made from their own texels
            uint32_t anisotropy = 16;
            uint32_t clearFrames = 2; // frames left that start their target from black (after the targets are made)
            float wideFactor = 1.0f;  // MMPC_WIDESCREEN: how much wider than 4:3 a widened frame is
            bool targetsWide = false; // the targets are for widened frames
            uint32_t targetWidth = 0, targetHeight = 0;
            SDL_GPUTexture *msaaColors[2] = {}; // with MSAA: the multisampled targets drawn into, resolved into `colors`
            SDL_GPUDevice *device = nullptr;
            SDL_GPUShader *vertexShader = nullptr, *pixelShader = nullptr;
            std::unordered_map<uint32_t, SDL_GPUGraphicsPipeline *> pipelines;
            SDL_GPUSampler *sampler = nullptr; // bound with each texture; the shader reads texels itself
            // SMAA 1x (MMPC_RENDER_SMAA=1, settings `smaa`): three passes on the finished picture (shaders render_smaa_*.hlsl)
            // into smaaOut, which is shown instead; the render targets, which the next frame reads back, stay as drawn.
            bool smaa = false, smaaReady = false, smaaTablesUploaded = false, smaaShown = false;
            SDL_GPUShader *smaaShaders[6] = {};
            SDL_GPUGraphicsPipeline *smaaPipes[3] = {};
            SDL_GPUSampler *linearSampler = nullptr;
            SDL_GPUTexture *smaaEdges = nullptr, *smaaBlend = nullptr, *smaaOut = nullptr, *smaaArea = nullptr, *smaaSearch = nullptr;
            uint32_t smaaWidth = 0, smaaHeight = 0;
            SDL_GPUTexture *colors[2] = {}, *depth = nullptr, *white = nullptr;
            int target = 0; // the colour target drawn last; the other holds the frame before it
            SDL_GPUBuffer *vertexBuffer = nullptr;
            uint32_t vertexCapacity = 0;
            SDL_GPUTransferBuffer *vertexUpload = nullptr;
            std::unordered_map<uint64_t, GpuTexture> textures;
            std::vector<AtlasPage> atlas[kAtlasClasses];
            // textures of their own given back, by size, to be used again: a movie brings a new 1024 x 512 picture a field
            std::map<std::pair<uint32_t, uint32_t>, std::vector<SDL_GPUTexture *>> spareTextures;
            SDL_GPUTransferBuffer *textureUpload = nullptr; // kept and cycled; made larger when a frame needs more
            uint32_t textureUploadCapacity = 0;
            Frame current;
            uint64_t framesDrawn = 0;
            bool gpuFailed = false;
            // Pictures between two of the game's frames (frame_rate; docs/RENDERER.md "Any frame rate"), on the window thread. The
            // host presents on a clock of its own then, and each present draws the frame at the moment that is due: `current`'s
            // batches, each vertex between where the frame before had it and where this one does, into targets of its own. The
            // frame itself goes into its own target once, when something needs it there (mainOwed): the present that shows it, a
            // shot, or the next frame when it reads this one. A frame that reads the one before is likely followed by another that
            // does, so its own is drawn right after the present it first shows up in (drawOwed).
            SDL_GPUTexture *betweenColor = nullptr, *betweenMsaa = nullptr, *betweenDepth = nullptr;
            SDL_GPUBuffer *betweenVertexBuffer = nullptr;
            SDL_GPUTransferBuffer *betweenVertexUpload = nullptr;
            uint32_t betweenVertexCapacity = 0;
            double rate = 0.0;           // pictures a second, 0: one a game frame, at its vertical blank
            PictureClock clock;
            double moment = 0.0;         // on the game's timeline: what the present being made shows
            double from = 0.0, to = 0.0; // and where the frame before `current` and `current` itself lie
            double due = 0.0;            // when that present was due
            bool betweenReady = false;   // `current`'s vertices of the frame before are on the GPU
            bool mainOwed = false;       // `current` is not in its own target yet
            uint64_t targetFrame[2] = {}; // the frame each target of colors holds, by framesDrawn
            LateLook late;               // how the picture drawn last was turned by the mouse's newest movement
            bool showingBetween = false; // this present shows a picture between the two (betweenColor)
            bool betweenFailed = false;  // its targets could not be made
            uint32_t picturesDrawn = 0, picturesHeld = 0; // MMPC_FRAME_PACING: in between, and those that had to wait for the next frame
            double drawSeconds = 0.0, drawWorst = 0.0;    // and the window thread's time on a present
            // a shot recorded into a transfer buffer, written out at the next present (when the GPU is done with it)
            SDL_GPUTransferBuffer *shotBuffer = nullptr;
            SDL_GPUTransferBuffer *betweenShotBuffer = nullptr; // and the picture halfway to it from the frame before
            uint32_t shotWidth = 0, shotHeight = 0;
            std::string shotPath;
        };

        // Made once and never destroyed: the render thread is detached and may still run while the program exits.
        Renderer &renderer()
        {
            static Renderer *r = new Renderer;
            return *r;
        }

        uint32_t load32(const uint8_t *rdram, uint32_t address)
        {
            uint32_t v;
            std::memcpy(&v, rdram + (address & kRamMask & ~3u), 4);
            return v;
        }

        // ---- the game thread: DMA transfers to GIF packets ----

        // Appends the data of a DMA chain from `tadr`, as the channel would send it: with tag transfer (VIF1), each tag's
        // upper half goes first as two VIF codes, after two NOPs that keep the transfer's quadword alignment.
        constexpr uint32_t kMicrocodeStart = 0x001A3C80u, kMicrocodeEnd = 0x001AB1C0u; // the 13 VU1 program upload packets

        // MMPC_EXTRAS_STATS: the extras pass's batches taken and spliced into frames, for its stat line (takeExtras)
        std::atomic<uint64_t> s_extrasTaken{0}, s_extrasTakenBytes{0}, s_extrasSpliced{0};

        // How a list is copied: `meshes`, a mesh it calls that the cache has gets a mark in place of its data; `splice`, the extras to go
        // before its HUD, by a mark as well.
        struct ListCopy
        {
            std::map<uint32_t, uint32_t> *programCalls = nullptr;
            MeshCache *meshes = nullptr;
            const std::vector<uint8_t> *splice = nullptr;
            bool spliced = false;
            size_t hidden = 0; // bytes VIF1 goes through that stand elsewhere than in the copy
        };

        // Sixteen bytes for VIF1 in place of data (render_vif.h).
        void addMark(std::vector<uint8_t> &out, uint32_t num, uint32_t second, uint64_t third)
        {
            uint8_t mark[16];
            const uint32_t code = num << 16;
            std::memcpy(mark, &code, 4);
            std::memcpy(mark + 4, &second, 4);
            std::memcpy(mark + 8, &third, 8);
            out.insert(out.end(), mark, mark + sizeof(mark));
        }

        // Whether the chain of a microcode upload packet holds nothing but the microcode (MPG, flushes). Looked at once each: they are
        // constants of the program.
        bool onlyMicrocode(const uint8_t *rdram, uint32_t address)
        {
            static std::map<uint32_t, bool> s_known;
            const auto [known, fresh] = s_known.try_emplace(address, false);
            if (!fresh)
                return known->second;
            size_t skip = 0; // bytes of an MPG still to come
            for (int tags = 0; tags < 256; ++tags)
            {
                uint32_t tag[4];
                if ((address & kRamMask) + 16u > 0x02000000u)
                    return false;
                std::memcpy(tag, rdram + (address & kRamMask), 16);
                const uint32_t qwc = tag[0] & 0xFFFF, id = (tag[0] >> 28) & 7;
                if (id != 1 && id != 3 && id != 4 && id != 6)
                    return false;
                const uint32_t data = id == 3 || id == 4 ? tag[1] & kRamMask : (address & kRamMask) + 16u;
                if (data + qwc * 16u > 0x02000000u)
                    return false;
                std::vector<uint32_t> words(2 + qwc * 4u);
                words[0] = tag[2], words[1] = tag[3];
                std::memcpy(words.data() + 2, rdram + data, qwc * 16u);
                for (size_t at = 0; at < words.size(); ++at)
                {
                    if (skip != 0)
                    {
                        const size_t take = std::min(skip, words.size() - at);
                        skip -= take;
                        at += take - 1;
                        continue;
                    }
                    const uint32_t cmd = (words[at] >> 24) & 0x7F, num = (words[at] >> 16) & 0xFF;
                    if (cmd == 0x4A)
                        skip = static_cast<size_t>(num != 0 ? num : 256) * 2u;
                    else if (words[at] != 0 && cmd != 0x10 && cmd != 0x11 && cmd != 0x13)
                        return false;
                }
                if (id == 6)
                    return known->second = skip == 0;
                address = id == 1 ? address + 16u + qwc * 16u : address + 16u;
            }
            return false;
        }

        void walkChain(const uint8_t *rdram, uint32_t tadr, bool tagTransfer, std::vector<uint8_t> &out, ListCopy &copy)
        {
            uint32_t address = tadr & 0x7FFFFFF0u;
            const bool marked = tagTransfer && port::enhance::frameListMarked();
            const bool moving = tagTransfer && port::enhance::highRefresh();
            struct Called
            {
                uint32_t after, address;
                size_t at; // where its copy starts
            } stack[2] = {};
            int depth = 0;
            // The chains called so far whose copy is whole: a terrain pass calls the same quads as the one before it.
            static std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> s_copied; // address -> where, bytes
            s_copied.clear();
            for (int tags = 0; tags < (1 << 20); ++tags)
            {
                if ((address & kRamMask) + 16u > 0x02000000u)
                    return;
                uint64_t lo, hi;
                std::memcpy(&lo, rdram + (address & kRamMask), 8);
                std::memcpy(&hi, rdram + (address & kRamMask) + 8, 8);
                const uint32_t qwc = static_cast<uint32_t>(lo & 0xFFFF);
                const uint32_t id = static_cast<uint32_t>((lo >> 28) & 7);
                const uint32_t tagAddress = static_cast<uint32_t>((lo >> 32) & 0x7FFFFFF0u);
                if (tagTransfer)
                {
                    // The two NOPs before the tag's upper half; a CALL of a microcode upload packet gets the packet's
                    // address in them (render_vif.h), so the VIF knows which program its MPG loads.
                    uint32_t nops[2] = {0, 0};
                    if (id == 5 && tagAddress >= kMicrocodeStart && tagAddress < kMicrocodeEnd)
                    {
                        nops[0] = (kProgramMarkLow << 16) | (tagAddress & 0xFFFF);
                        nops[1] = (kProgramMarkHigh << 16) | (tagAddress >> 16);
                    }
                    else if (marked && depth == 0)
                    {
                        if (const uint8_t span = port::enhance::takeFrameListMark(address); span != 0)
                        {
                            nops[0] = (kSpanMark << 16) | span;
                            // the extras pass's batches: after the game's world, before its HUD
                            if (span == static_cast<uint8_t>(port::enhance::Span::Hud) && copy.splice != nullptr && !copy.splice->empty() &&
                                !copy.spliced)
                            {
                                // MMPC_EXTRAS_DEBUG=1: a mark before them, so the GS draws them tinted and without fog
                                static const bool s_debug = [] {
                                    const char *v = std::getenv("MMPC_EXTRAS_DEBUG");
                                    return v != nullptr && v[0] == '1';
                                }();
                                if (s_debug)
                                {
                                    const uint32_t mark[4] = {(kSpanMark << 16) | static_cast<uint32_t>(port::enhance::Span::Extras), 0, 0, 0};
                                    const auto *markBytes = reinterpret_cast<const uint8_t *>(mark);
                                    out.insert(out.end(), markBytes, markBytes + sizeof(mark));
                                }
                                addMark(out, kSpliceMark, static_cast<uint32_t>(copy.splice->size()), reinterpret_cast<uintptr_t>(copy.splice->data()));
                                s_extrasSpliced.fetch_add(1, std::memory_order_relaxed);
                                copy.spliced = true;
                            }
                        }
                    }
                    else if (moving && depth == 1)
                    {
                        if (const uint32_t part = port::enhance::instancePart(address); part != 0)
                        {
                            nops[0] = (kPartMarkLow << 16) | (part & 0xFFFF);
                            nops[1] = (kPartMarkHigh << 16) | (part >> 16);
                        }
                    }
                    const auto *bytes = reinterpret_cast<const uint8_t *>(nops);
                    out.insert(out.end(), bytes, bytes + 8);
                    const uint8_t *upper = rdram + (address & kRamMask) + 8;
                    out.insert(out.end(), upper, upper + 8);
                }
                const bool dataElsewhere = id == 0 || id == 3 || id == 4; // REFE, REF, REFS
                const uint32_t data = dataElsewhere ? tagAddress : address + 16u;
                if ((data & kRamMask) + qwc * 16u <= 0x02000000u)
                {
                    const uint8_t *from = rdram + (data & kRamMask);
                    out.insert(out.end(), from, from + qwc * 16u);
                }
                const uint32_t after = dataElsewhere ? address + 16u : address + 16u + qwc * 16u;
                switch (id)
                {
                case 0: // REFE
                case 7: // END
                    return;
                case 1: // CNT
                case 3: // REF
                case 4: // REFS
                    address = after;
                    break;
                case 2: // NEXT
                    address = tagAddress;
                    break;
                case 5: // CALL
                {
                    const bool microcode = tagAddress >= kMicrocodeStart && tagAddress < kMicrocodeEnd;
                    if (copy.programCalls != nullptr && microcode)
                        ++(*copy.programCalls)[tagAddress];
                    if (depth >= 2)
                        return;
                    if (tagTransfer)
                    {
                        if (microcode && onlyMicrocode(rdram, tagAddress))
                        {
                            addMark(out, kLoadedMark, 0, 0);
                            address = after;
                            break;
                        }
                        if (const Mesh *mesh = copy.meshes != nullptr ? copy.meshes->find(tagAddress) : nullptr; mesh != nullptr)
                        {
                            addMark(out, kMeshMark, 0, reinterpret_cast<uintptr_t>(mesh));
                            copy.hidden += mesh->stream.size();
                            address = after;
                            break;
                        }
                        if (const auto again = s_copied.find(tagAddress); again != s_copied.end())
                        {
                            addMark(out, kAgainMark, again->second.second, again->second.first);
                            copy.hidden += again->second.second;
                            address = after;
                            break;
                        }
                    }
                    stack[depth++] = {after, tagAddress, out.size()};
                    address = tagAddress;
                    break;
                }
                case 6: // RET
                    if (depth == 0)
                        return;
                {
                    const Called &called = stack[--depth];
                    if (const size_t bytes = out.size() - called.at; bytes > 64u)
                        s_copied.try_emplace(called.address, static_cast<uint32_t>(called.at), static_cast<uint32_t>(bytes));
                    address = called.after;
                }
                    break;
                default:
                    return;
                }
            }
        }

        double secondsAt(std::chrono::steady_clock::time_point at) { return std::chrono::duration<double>(at.time_since_epoch()).count(); }

        // A frame's strip blocks back to the stores (drawn, or dropped).
        void giveBlocksBack(Renderer &r, Frame &frame)
        {
            if (!frame.blocks.empty())
                r.strips.giveBack(std::move(frame.blocks));
            if (!frame.betweenBlocks.empty())
                r.betweenStrips.giveBack(std::move(frame.betweenBlocks));
            frame.strips.clear();
            frame.faces.clear();
            frame.stripVertices = frame.stripTriangles = 0;
            frame.meshes.clear();
        }

        // The textures waiting for the window thread that only frames gone undrawn used: let go once there is much of them, and
        // forgotten by the GS model, so a later frame that uses one sends it again. A minimized window takes nothing, and a
        // movie brings a picture of 2 MB a field: they filled the memory (10 GB in 45 seconds). On the GS side, r.mutex held.
        void dropPendingTextures(Renderer &r)
        {
            constexpr size_t kKept = (64u << 20) / sizeof(uint32_t);
            if (r.pendingTexels <= kKept)
                return;
            std::unordered_set<uint64_t> used;
            for (const Frame &frame : r.ready)
                for (const Batch &batch : frame.batches)
                    used.insert(batch.state.texture);
            std::vector<uint64_t> gone;
            for (auto it = r.pendingTextures.begin(); it != r.pendingTextures.end();)
            {
                if (used.count(it->first) != 0)
                {
                    ++it;
                    continue;
                }
                r.pendingTexels -= it->second.pixels.size();
                gone.push_back(it->first);
                it = r.pendingTextures.erase(it);
            }
            if (!gone.empty())
                r.gs.forget(gone);
        }

        // The render thread: the frame built so far goes to the window thread.
        void publishFrame(Renderer &r, Work &end)
        {
            r.gs.frame().blocks = std::move(end.blocks);
            r.gs.frame().betweenBlocks = std::move(end.betweenBlocks);
            r.gs.frame().meshes = std::move(end.meshes);
            Frame frame = r.gs.takeFrame(end.wide);
            // pictures between the frame before and this one only when something moved (else they would be this frame again)
            frame.between = end.betweenMoved && frame.betweenVertices.size() == frame.vertices.size();
            const float offset[2] = {frame.look.offset[0], frame.look.offset[1]};
            frame.look = end.look;
            std::copy_n(offset, 2, frame.look.offset);
            frame.tick = end.tick, frame.blank = end.blank, frame.made = secondsAt(std::chrono::steady_clock::now());
            if (!frame.between)
                frame.betweenVertices.clear();
            // MMPC_RENDER_STATS=1: every 120 frames, what the last one held (batches, vertices, their extent).
            static const bool s_stats = [] {
                const char *v = std::getenv("MMPC_RENDER_STATS");
                return v != nullptr && v[0] == '1';
            }();
            r.windowGame += end.gameSeconds;
            r.windowVu += end.vuSeconds;
            r.windowRender += r.renderSeconds;
            r.worstRender = std::max(r.worstRender, r.renderSeconds);
            ++r.windowFrames;
            r.windowNewTextures += static_cast<uint32_t>(frame.newTextures.size());
            r.renderSeconds = 0.0;
            if (s_stats && frame.number % 120u == 0u)
            {
                float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
                for (const Vertex &v : frame.vertices)
                {
                    minX = std::min(minX, v.x), maxX = std::max(maxX, v.x);
                    minY = std::min(minY, v.y), maxY = std::max(maxY, v.y);
                }
                uint32_t textured = 0, previous = 0;
                for (const Batch &b : frame.batches)
                {
                    textured += b.state.textured;
                    previous += b.state.textured && b.state.texture == kPreviousFrame ? 1u : 0u;
                }
                std::cerr << "[render] frame " << frame.number << ": " << frame.batches.size() << " batches (" << textured
                          << " textured, " << previous << " from the previous frame), " << frame.vertices.size() << " vertices";
                if (r.geometry != Renderer::Geometry::Cpu)
                    std::cerr << " and " << frame.strips.size() << " strips and " << frame.faces.size() << " runs of faces, " << frame.stripVertices << " vertices, for the GPU (" << frame.stripsOnCpu
                              << " worked out here)";
                std::cerr << ", x " << minX << ".." << maxX << ", y " << minY
                          << ".." << maxY << ", " << frame.newTextures.size() << " new textures; " << end.gifTransfers
                          << " GIF transfers, " << end.otherVifTransfers << " other VIF1 transfers; programs";
                for (const auto &entry : end.programCalls)
                    std::cerr << " " << std::hex << entry.first << std::dec << " x" << entry.second;
                const double n = r.windowFrames != 0 ? static_cast<double>(r.windowFrames) : 1.0;
                std::cerr << "; a frame: " << r.windowGame * 1000.0 / n << " ms on the game thread, ";
                if (r.gsThread != 0)
                    std::cerr << r.windowVu * 1000.0 / n << " ms on the render thread (VIF1 and the programs), " << r.windowRender * 1000.0 / n
                              << " ms on the GS " << (r.gsThread == 2 ? "thread" : "side") << " (";
                else
                    std::cerr << r.windowRender * 1000.0 / n << " ms on the render thread (";
                std::cerr << r.worstRender * 1000.0 << " worst); " << r.drawnFrames.exchange(0) << " drawn and " << r.windowNewTextures
                          << " new textures since the last line";
                if (r.between)
                    std::cerr << "; in-between: " << end.betweenParts.moving << " parts moving, " << end.betweenParts.jumped << " jumped, "
                              << end.betweenParts.fresh << " new, " << frame.betweenPaired << " vertices paired, " << frame.betweenAlone << " not";
                r.windowGame = r.windowRender = r.worstRender = r.windowVu = 0.0;
                r.windowFrames = 0;
                r.windowNewTextures = 0;
                std::cerr << "; runs without a native program";
                for (const auto &entry : r.missingPending)
                    std::cerr << " " << std::hex << entry.first << std::dec << " x" << entry.second;
                std::cerr << std::endl;
            }
            r.missingPending.clear();
            // MMPC_SHOT_FEEDBACK=<folder>: the first 16 frames that read the frame before (the game's blends of its other
            // field buffer), written there as fb_<frame>.ppm, to look at those draws.
            static const char *s_feedbackShots = std::getenv("MMPC_SHOT_FEEDBACK");
            static uint32_t s_feedbackTaken = 0;
            if (s_feedbackShots != nullptr && s_feedbackTaken < 16 && frame.shot.empty() &&
                std::any_of(frame.batches.begin(), frame.batches.end(),
                            [](const Batch &b) { return b.state.textured && b.state.texture == kPreviousFrame; }))
            {
                frame.shot = std::string(s_feedbackShots) + "/fb_" + std::to_string(frame.number) + ".ppm";
                ++s_feedbackTaken;
            }
            std::lock_guard<std::mutex> lock(r.mutex);
            for (auto &entry : frame.newTextures)
            {
                TextureImage &pending = r.pendingTextures[entry.first];
                r.pendingTexels += entry.second.pixels.size() - pending.pixels.size();
                pending = std::move(entry.second);
            }
            frame.newTextures.clear();
            // Textures the window thread offered: forgotten from here on, so every later frame that uses one sends its pixels
            // again; the window thread lets them go once it has drawn this frame (the last that may use them without).
            if (!r.proposed.empty())
            {
                r.gs.forget(r.proposed);
                frame.forgotten = std::move(r.proposed);
                r.proposed.clear();
            }
            r.ready.push_back(std::move(frame));
            // the next frame is built in the arrays of one already drawn
            if (!r.spareArrays.empty())
            {
                r.gs.reuseBuffers(std::move(r.spareArrays.back().vertices), std::move(r.spareArrays.back().batches),
                                  std::move(r.spareArrays.back().between));
                r.spareArrays.pop_back();
            }
            // While the window thread falls behind (a minimized window, or a GPU busy with other work), the oldest frames go
            // undrawn rather than holding up the game; what they carry goes with the next. A frame a shot was asked for is
            // kept and the oldest one without a shot goes instead: moving the shot on would picture a later frame, and which
            // one would depend on the window thread's pace (bench shots differed run to run while the GPU was shared).
            constexpr size_t kMaxReady = 4;
            while (r.ready.size() > kMaxReady)
            {
                size_t drop = 0;
                for (size_t i = 0; i + 1 < r.ready.size(); ++i)
                    if (r.ready[i].shot.empty())
                    {
                        drop = i;
                        break;
                    }
                Frame &dropped = r.ready[drop], &next = r.ready[drop + 1];
                if (next.shot.empty())
                    next.shot = std::move(dropped.shot);
                next.forgotten.insert(next.forgotten.end(), dropped.forgotten.begin(), dropped.forgotten.end());
                giveBlocksBack(r, dropped);
                r.ready.erase(r.ready.begin() + static_cast<std::ptrdiff_t>(drop));
            }
            dropPendingTextures(r);
        }

        double secondsSince(std::chrono::steady_clock::time_point start)
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        }

        // A transfer's data buffer back to the game thread's spares, to be filled again.
        void recycleBuffer(Renderer &r, std::vector<uint8_t> &&data)
        {
            std::lock_guard<std::mutex> lock(r.workMutex);
            if (data.capacity() != 0 && r.spareBuffers.size() < 64)
            {
                data.clear();
                r.spareBuffers.push_back(std::move(data));
            }
        }

        // A shot of the frame published last: still waiting for the window thread, or already drawn (then still in the render
        // target, since the next frame cannot be published before this item).
        void takeShot(Renderer &r, std::string &&path)
        {
            std::lock_guard<std::mutex> lock(r.mutex);
            if (!r.ready.empty())
                r.ready.back().shot = std::move(path);
            else
                r.shotNow = std::move(path);
        }

        // The end of a frame on the GS side: an EndFrameIfDrawn without batches publishes nothing (its program counts wait for
        // the next frame's line). Either way the frame's credit goes back to the game thread (queueWork waits on it), only
        // now that the GS model is done with the frame.
        void endFrame(Renderer &r, Work &end)
        {
            mmpc_crash::testPoint("render");
            for (const auto &entry : end.missingRuns)
                r.missingPending[entry.first] += entry.second;
            if (end.kind == Work::Kind::EndFrame || !r.gs.frame().batches.empty())
                publishFrame(r, end);
            else if (!end.blocks.empty()) // strips that drew nothing
            {
                r.gs.settle();
                r.strips.giveBack(std::move(end.blocks));
                r.betweenStrips.giveBack(std::move(end.betweenBlocks));
            }
            if (r.between) // the VIF1s' choice for the frames after this one (betweenFrameEnd)
                r.gs.setBetween(end.betweenNext);
            std::lock_guard<std::mutex> lock(r.workMutex);
            --r.framesQueued;
            r.workDone.notify_all();
        }

        void stressPause();

        // MMPC_HIGH_REFRESH: the in-between VIF1's thread: each transfer handed over, while the render thread runs the same one
        // through VIF1 and waits for this one before it lets the data go (runVif).
        void betweenThread(Renderer *r)
        {
            mmpc_crash::nameThread("in-between");
            for (uint32_t taken = 0;; ++taken)
            {
                r->betweenGiven.wait(taken, std::memory_order_acquire);
                if (r->gsStress)
                    stressPause();
                r->betweenVif.run(r->betweenData->data(), r->betweenData->size());
                r->betweenRuns.finish();
            }
        }

        // The render thread: a transfer through VIF1, and through the in-between one when there is one.
        void runVif(Renderer &r, const Work &item)
        {
            const std::vector<uint8_t> &data = item.data;
            const bool putOff = r.putOff.load(std::memory_order_acquire);
            r.vif.setStore(putOff ? &r.strips : nullptr);
            r.betweenVif.setStore(putOff ? &r.betweenStrips : nullptr);
            if (!r.between || !r.betweenActive)
            {
                r.vif.run(data.data(), data.size());
                return;
            }
            if (data.size() + item.hidden <= BetweenRuns::kShortTransfer || !r.betweenOwnThread)
            {
                r.betweenVif.run(data.data(), data.size());
                r.vif.run(data.data(), data.size());
                return;
            }
            r.betweenRuns.begin();
            r.betweenData = &data;
            r.betweenGiven.fetch_add(1, std::memory_order_release);
            r.betweenGiven.notify_one();
            r.vif.run(data.data(), data.size());
            r.betweenRuns.waitFinished();
        }

        // MMPC_HIGH_REFRESH, the render thread at a frame end: the in-between VIF1's frame closed, and whether it runs the next
        // ones. It follows betweenShown, but only here, between frames: on a display under 90 Hz it rests (no second run of
        // the programs, no in-between vertices); back on, it takes VIF1's memory and registers (it missed the transfers in
        // between) and starts its bookkeeping anew. The GS model follows at this frame's end on its side (endFrame).
        void betweenFrameEnd(Renderer &r, Work &item)
        {
            item.blocks = r.strips.finish(); // the strips put off since the last frame end go with the frame
            item.betweenBlocks = r.betweenStrips.finish();
            if (!r.between)
                return;
            if (r.betweenActive)
            {
                r.betweenVif.frameEnd();
                item.look.view = r.betweenVif.viewLastFrame();
                // while the mouse looks around, the pictures move even where the frames do not
                item.betweenMoved = r.betweenVif.movedLastFrame() || (item.look.view.known && item.look.now.on);
                item.betweenParts = r.betweenVif.partsLastFrame();
            }
            const bool shown = r.betweenShown.load(std::memory_order_relaxed);
            if (shown != r.betweenActive)
            {
                r.betweenActive = shown;
                if (shown)
                    r.betweenVif.followFrom(r.vif);
                std::cerr << "[render] high refresh: the in-between VIF1 " << (shown ? "runs again" : "rests (the display is under 90 Hz)")
                          << std::endl;
            }
            item.betweenNext = r.betweenActive;
        }

        // MMPC_GS_THREAD=0: one item through VIF1 (and from there the programs) and the GS model, as one thread.
        void runDirect(Renderer &r, Work &item)
        {
            if (item.kind == Work::Kind::Shot)
            {
                takeShot(r, std::move(item.shot));
                return;
            }
            const auto start = std::chrono::steady_clock::now();
            for (int ctx = 0; ctx < 2; ++ctx)
            {
                const uint64_t *e = item.environment[ctx];
                r.gs.setEnvironment(ctx, e[0], e[1], e[2], e[3], e[4]);
            }
            switch (item.kind)
            {
            case Work::Kind::Vif:
                runVif(r, item);
                break;
            case Work::Kind::Gif:
                r.gs.gif(item.data.data(), item.data.size());
                break;
            case Work::Kind::EndFrame:
            case Work::Kind::EndFrameIfDrawn:
                item.missingRuns.swap(r.vif.missingRuns());
                r.vif.missingRuns().clear();
                betweenFrameEnd(r, item);
                r.renderSeconds += secondsSince(start);
                endFrame(r, item);
                recycleBuffer(r, std::move(item.data));
                return;
            case Work::Kind::Shot:
                break;
            }
            r.renderSeconds += secondsSince(start);
            recycleBuffer(r, std::move(item.data));
            recycleBuffer(r, std::move(item.extras));
        }

        // MMPC_GS_THREAD_STRESS=1: now and then a short wait, so the two threads meet in other orders than usual. Mostly up to
        // 1023 yields (a sleep is at least about 1 ms on Windows whatever it asks for, and thousands of them a frame kept the
        // stress runs from reaching the city in two minutes), and a real 1 ms sleep once in 1024 calls.
        void stressPause()
        {
            thread_local uint32_t state = 0x9E3779B9u ^ static_cast<uint32_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            if ((state & 0x3FFu) == 0u)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            else if ((state & 7u) == 0u)
                for (uint32_t i = state >> 22; i != 0; --i)
                    std::this_thread::yield();
        }

        // The GS side of the stream: one chunk's events applied to the GS model, in order. `start`: when the GS side's
        // current stretch of work began (its time goes into renderSeconds, which publishFrame takes per frame).
        void applyChunk(Renderer &r, StreamChunk &chunk, std::chrono::steady_clock::time_point &start)
        {
            for (const StreamEvent &event : chunk.events)
            {
                switch (event.kind)
                {
                case StreamEvent::Kind::Environment:
                {
                    const std::array<uint64_t, 10> &e = chunk.environments[event.index];
                    r.gs.setEnvironment(0, e[0], e[1], e[2], e[3], e[4]);
                    r.gs.setEnvironment(1, e[5], e[6], e[7], e[8], e[9]);
                    break;
                }
                case StreamEvent::Kind::Gif:
                    r.gs.gif(event.data, event.bytes);
                    break;
                case StreamEvent::Kind::VuPackets:
                {
                    r.gs.ofPlayer(chunk.lists[event.index].player());
                    pairRun(chunk.lists[event.index], event.between != ~0u ? &chunk.lists[event.between] : nullptr,
                            [&r](const VuPacket &packet, const VuPacket *twin) { r.gs.vuPacket(packet, twin); });
                    break;
                }
                case StreamEvent::Kind::Span:
                    r.gs.beginSpan(event.span);
                    break;
                case StreamEvent::Kind::Tint:
                    r.gs.tintExtras(event.span != 0);
                    break;
                case StreamEvent::Kind::EndFrame:
                    r.renderSeconds += secondsSince(start);
                    endFrame(r, chunk.ends[event.index]);
                    start = std::chrono::steady_clock::now();
                    break;
                case StreamEvent::Kind::Shot:
                    takeShot(r, std::move(chunk.shots[event.index]));
                    break;
                }
            }
        }

        // A chunk the GS side is done with: its buffers back to the game thread, its packet lists back to the render thread.
        void recycleChunk(Renderer &r, StreamChunk &chunk)
        {
            for (std::vector<uint8_t> &buffer : chunk.buffers)
                recycleBuffer(r, std::move(buffer));
            std::lock_guard<std::mutex> lock(r.poolMutex);
            for (VuPacketList &list : chunk.lists)
                if (r.freeLists.size() < 16384) // a frame at view distance 3 runs a few thousand programs, twice with high refresh
                {
                    list.clear();
                    r.freeLists.push_back(std::move(list));
                }
            chunk.events.clear();
            chunk.buffers.clear();
            chunk.lists.clear();
            chunk.environments.clear();
            chunk.ends.clear();
            chunk.shots.clear();
            chunk.payload = 0;
            if (r.freeChunks.size() < 64)
                r.freeChunks.push_back(std::move(chunk));
        }

        // The chunk filled so far goes to the GS side: applied at once on this thread (MMPC_GS_THREAD=inline), or queued for
        // the GS thread, waiting while 64 chunks are already queued (the frames' credits bound the rest).
        void flushChunk(Renderer &r)
        {
            if (r.chunk.events.empty())
                return;
            StreamChunk chunk = std::move(r.chunk);
            r.chunk = StreamChunk{};
            {
                std::lock_guard<std::mutex> lock(r.poolMutex);
                if (!r.freeChunks.empty())
                {
                    r.chunk = std::move(r.freeChunks.back());
                    r.freeChunks.pop_back();
                }
            }
            if (r.gsThread == 1)
            {
                auto start = std::chrono::steady_clock::now();
                applyChunk(r, chunk, start);
                r.renderSeconds += secondsSince(start);
                recycleChunk(r, chunk);
                return;
            }
            if (r.gsStress)
                stressPause();
            std::unique_lock<std::mutex> lock(r.chunkMutex);
            r.chunkTaken.wait(lock, [&] { return r.chunks.size() < 64; });
            r.chunks.push_back(std::move(chunk));
            r.chunkReady.notify_one();
        }

        // VIF1's output with the GS thread: events into the render thread's chunk.
        class StreamGsInput final : public GsInput
        {
        public:
            explicit StreamGsInput(Renderer &r) : m_r(r) {}

            void gif(const uint8_t *data, size_t bytes) override
            {
                StreamEvent event;
                event.kind = StreamEvent::Kind::Gif;
                event.data = data;
                event.bytes = bytes;
                m_referenced = true;
                add(event, bytes);
            }
            VuPacketList &packetsForRun() override { return m_current; }
            void vuPackets(VuPacketList &packets) override
            {
                // MMPC_HIGH_REFRESH: the in-between VIF1's packets of the same run go with these (the GS side pairs them, pairRun)
                VuPacketList *between = m_between != nullptr ? m_between->front() : nullptr;
                if (packets.size() == 0)
                {
                    if (m_between != nullptr)
                        m_between->pop();
                    return;
                }
                size_t vertices = 0;
                for (const VuPacket &packet : packets) // a strip put off counts for its share of the GS side's time
                    vertices += packet.vertices.size() + (packet.strip != nullptr || packet.faces != nullptr ? 8u : 0u) + (packet.mesh != nullptr ? 4u * packet.mesh->batches.size() : 0u);
                StreamEvent event;
                event.kind = StreamEvent::Kind::VuPackets;
                event.index = static_cast<uint32_t>(m_r.chunk.lists.size());
                m_r.chunk.lists.push_back(std::move(packets));
                packets = takeList(); // the list VIF1 filled went into the chunk: the next run fills a free one
                if (between != nullptr && between->size() != 0)
                {
                    event.between = static_cast<uint32_t>(m_r.chunk.lists.size());
                    m_r.chunk.lists.push_back(std::move(*between));
                    *between = takeList(); // for a later in-between run to fill
                    vertices *= 2;
                }
                if (m_between != nullptr)
                    m_between->pop();
                add(event, vertices * sizeof(VuVertex));
            }
            void pairWith(BetweenRuns *between) { m_between = between; }
            void beginSpan(uint8_t span) override
            {
                StreamEvent event;
                event.kind = StreamEvent::Kind::Span;
                event.span = span;
                add(event, 0);
            }
            void tintExtras(bool on) override
            {
                StreamEvent event;
                event.kind = StreamEvent::Kind::Tint;
                event.span = on ? 1 : 0;
                add(event, 0);
            }
            // Whether a GIF event pointed into the transfer run since the last call (its buffer then goes with the chunk).
            bool takeReferenced()
            {
                const bool referenced = m_referenced;
                m_referenced = false;
                return referenced;
            }

        private:
            // The lists the GS side is done with, on top of those left: the ones used last, still in the processor's caches, are
            // filled again first. One lock for many runs (each chunk that goes over, and when there is none left).
            void takeBack()
            {
                std::lock_guard<std::mutex> lock(m_r.poolMutex);
                for (VuPacketList &list : m_r.freeLists)
                    m_free.push_back(std::move(list));
                m_r.freeLists.clear();
            }
            VuPacketList takeList()
            {
                if (m_free.empty())
                    takeBack();
                if (m_free.empty())
                    return VuPacketList{};
                VuPacketList list = std::move(m_free.back());
                m_free.pop_back();
                return list;
            }
            void add(const StreamEvent &event, size_t payload)
            {
                m_r.chunk.events.push_back(event);
                m_r.chunk.payload += payload;
                // A chunk goes over at 256 KB of payload. Not in the middle of a transfer otherwise: its GIF events point
                // into its buffer, which goes with the chunk the transfer ends in (later than or the same as this one, and the
                // GS side takes chunks in order, so the buffer outlives every event that points into it).
                if (m_r.gsStress || m_r.chunk.payload >= (256u << 10))
                {
                    flushChunk(m_r);
                    takeBack();
                }
            }

            Renderer &m_r;
            VuPacketList m_current;
            std::vector<VuPacketList> m_free; // lists to fill again, taken from the renderer's pool
            bool m_referenced = false;
            BetweenRuns *m_between = nullptr;
        };

        // MMPC_GS_THREAD=inline or 1: one item through VIF1 and the programs, its output into the stream.
        void runToStream(Renderer &r, Work &item)
        {
            const auto add = [&](StreamEvent::Kind kind, uint32_t index) {
                StreamEvent event;
                event.kind = kind;
                event.index = index;
                r.chunk.events.push_back(event);
            };
            if (item.kind == Work::Kind::Shot)
            {
                add(StreamEvent::Kind::Shot, static_cast<uint32_t>(r.chunk.shots.size()));
                r.chunk.shots.push_back(std::move(item.shot));
                flushChunk(r);
                return;
            }
            const auto start = std::chrono::steady_clock::now();
            std::array<uint64_t, 10> environment;
            for (int ctx = 0; ctx < 2; ++ctx)
                for (int k = 0; k < 5; ++k)
                    environment[ctx * 5 + k] = item.environment[ctx][k];
            // Every item, as runDirect sets it: the transfers' own register writes (A+D, program packets) change the GS model's
            // copy in between, so an environment equal to the one sent last may still differ from what the model holds.
            add(StreamEvent::Kind::Environment, static_cast<uint32_t>(r.chunk.environments.size()));
            r.chunk.environments.push_back(environment);
            auto *stream = static_cast<StreamGsInput *>(r.stream);
            switch (item.kind)
            {
            case Work::Kind::Vif:
                stream->takeReferenced();
                runVif(r, item);
                // the chunk may be a newer one now (one went over during the run): the buffer goes with the current one
                if (stream->takeReferenced())
                {
                    r.chunk.buffers.push_back(std::move(item.data));
                    r.chunk.buffers.push_back(std::move(item.extras));
                }
                else
                {
                    recycleBuffer(r, std::move(item.data));
                    recycleBuffer(r, std::move(item.extras));
                }
                break;
            case Work::Kind::Gif:
                if (!item.data.empty())
                {
                    StreamEvent event;
                    event.kind = StreamEvent::Kind::Gif;
                    event.data = item.data.data();
                    event.bytes = item.data.size();
                    r.chunk.events.push_back(event);
                    r.chunk.payload += item.data.size();
                    r.chunk.buffers.push_back(std::move(item.data));
                }
                else
                    recycleBuffer(r, std::move(item.data));
                break;
            case Work::Kind::EndFrame:
            case Work::Kind::EndFrameIfDrawn:
                item.missingRuns.swap(r.vif.missingRuns());
                r.vif.missingRuns().clear();
                betweenFrameEnd(r, item);
                item.vuSeconds = r.vuSecondsFrame + secondsSince(start);
                r.vuSecondsFrame = 0.0;
                add(StreamEvent::Kind::EndFrame, static_cast<uint32_t>(r.chunk.ends.size()));
                r.chunk.ends.push_back(std::move(item));
                flushChunk(r);
                return;
            case Work::Kind::Shot:
                break;
            }
            r.vuSecondsFrame += secondsSince(start);
            if (r.gsStress || r.chunk.payload >= (256u << 10))
                flushChunk(r);
        }

        // The GS thread (MMPC_GS_THREAD=1): the chunks in order, through the GS model.
        void gsThreadLoop(Renderer *r)
        {
            mmpc_crash::nameThread("render, GS side");
            for (;;)
            {
                StreamChunk chunk;
                {
                    std::unique_lock<std::mutex> lock(r->chunkMutex);
                    r->chunkReady.wait(lock, [&] { return !r->chunks.empty(); });
                    chunk = std::move(r->chunks.front());
                    r->chunks.pop_front();
                }
                r->chunkTaken.notify_one();
                if (r->gsStress)
                    stressPause();
                auto start = std::chrono::steady_clock::now();
                applyChunk(*r, chunk, start);
                r->renderSeconds += secondsSince(start);
                recycleChunk(*r, chunk);
            }
        }

        // The render thread: the transfers in the order the game started them, through the VIF, the native programs and
        // the GS (with the GS thread: through VIF1 and the programs, into the stream).
        void renderThread(Renderer *r)
        {
            mmpc_crash::nameThread("render");
            for (;;)
            {
                Work item;
                {
                    std::unique_lock<std::mutex> lock(r->workMutex);
                    if (r->work.empty() && r->gsThread == 2 && !r->chunk.events.empty())
                    {
                        // nothing to do for now: the GS thread gets what there is rather than wait for a full chunk
                        lock.unlock();
                        flushChunk(*r);
                        lock.lock();
                    }
                    r->workReady.wait(lock, [&] { return !r->work.empty(); });
                    item = std::move(r->work.front());
                    r->work.pop_front();
                }
                if (r->gsThread == 0)
                    runDirect(*r, item);
                else
                    runToStream(*r, item);
            }
        }

        // The game thread: a work item with the GS's drawing environment as it is now (the game's double-buffer setup
        // writes it outside its transfers).
        Work newWork(Renderer &r, Work::Kind kind)
        {
            Work item;
            item.kind = kind;
            for (int ctx = 0; ctx < 2; ++ctx)
            {
                const GSContext &c = r.runtime->gs().getContext(ctx);
                uint64_t *e = item.environment[ctx];
                e[0] = static_cast<uint64_t>(c.frame.fbp) | (static_cast<uint64_t>(c.frame.fbw) << 16) |
                       (static_cast<uint64_t>(c.frame.psm) << 24) | (static_cast<uint64_t>(c.frame.fbmsk) << 32);
                e[1] = static_cast<uint64_t>(c.xyoffset.ofx) | (static_cast<uint64_t>(c.xyoffset.ofy) << 32);
                e[2] = static_cast<uint64_t>(c.scissor.x0) | (static_cast<uint64_t>(c.scissor.x1) << 16) |
                       (static_cast<uint64_t>(c.scissor.y0) << 32) | (static_cast<uint64_t>(c.scissor.y1) << 48);
                e[3] = static_cast<uint64_t>(c.zbuf.zbp) | (static_cast<uint64_t>(c.zbuf.psm) << 24) |
                       (static_cast<uint64_t>(c.zbuf.zmask ? 1u : 0u) << 32);
                e[4] = c.test;
            }
            if (kind == Work::Kind::Vif || kind == Work::Kind::Gif)
            {
                std::lock_guard<std::mutex> lock(r.workMutex);
                if (!r.spareBuffers.empty())
                {
                    item.data = std::move(r.spareBuffers.back());
                    r.spareBuffers.pop_back();
                }
            }
            return item;
        }

        // Queues an item; at the end of a frame, waits while two frames are still ahead of the render thread.
        void queueWork(Renderer &r, Work &&item)
        {
            const bool end = item.kind == Work::Kind::EndFrame || item.kind == Work::Kind::EndFrameIfDrawn;
            std::unique_lock<std::mutex> lock(r.workMutex);
            if (end)
            {
                // MMPC_FRAME_PACING=1: a wait of the game thread for the render thread long enough to delay the game's frame
                static const bool pacing = [] {
                    const char *v = std::getenv("MMPC_FRAME_PACING");
                    return v != nullptr && v[0] == '1';
                }();
                const auto start = std::chrono::steady_clock::now();
                r.workDone.wait(lock, [&] { return r.framesQueued < 2; });
                const double waited = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                if (pacing && waited > 3.0)
                    std::cerr << "[pacing] the game thread waited " << waited << " ms for the render thread (two frames queued)"
                              << std::endl;
                ++r.framesQueued;
            }
            r.work.push_back(std::move(item));
            r.workReady.notify_one();
        }

        void handleDmaStart(Renderer &r, uint32_t channel, uint32_t chcr, uint32_t madr, uint32_t qwc, uint32_t tadr);

        void onDmaStart(void *user, uint32_t channel, uint32_t chcr, uint32_t madr, uint32_t qwc, uint32_t tadr)
        {
            Renderer &r = *static_cast<Renderer *>(user);
            const auto start = std::chrono::steady_clock::now();
            handleDmaStart(r, channel, chcr, madr, qwc, tadr);
            r.gameSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        }

        // The mesh cache for the transfer about to be copied, while the strips go to the GPU (only then does a mesh drawn whole
        // save anything), and unless MMPC_MESH_CACHE=0 (to compare with).
        MeshCache *meshesFor(Renderer &r)
        {
            static const bool s_on = [] {
                const char *v = std::getenv("MMPC_MESH_CACHE");
                return v == nullptr || v[0] != '0';
            }();
            return s_on && r.putOff.load(std::memory_order_acquire) && r.meshes.begin(r.runtime->memory().getRDRAM()) ? &r.meshes : nullptr;
        }

        void handleDmaStart(Renderer &r, uint32_t channel, uint32_t chcr, uint32_t madr, uint32_t qwc, uint32_t tadr)
        {
            const uint8_t *rdram = r.runtime->memory().getRDRAM();
            const bool chainMode = ((chcr >> 2) & 3) == 1;
            if (const char *test = std::getenv("MMPC_RENDER_VU1TEST")) // the game is loaded by its first transfer
            {
                std::exit(std::min(runVu1RecordTest(test, rdram), 125));
            }
            // A picture drawn outside the frame lists (the movie player draws each field from its vertical blank handler) is closed
            // at the first transfer after a vertical blank; while frame lists run, they close their own frames.
            const uint64_t vsync = ps2_syscalls::GetCurrentVSyncTick(r.runtime);
            if (vsync != r.lastVsync)
            {
                if (vsync > r.frameListVsync + 2u)
                {
                    Work end = newWork(r, Work::Kind::EndFrameIfDrawn);
                    end.tick = vsync, end.blank = secondsAt(r.runtime->eeScheduler().lastVSyncHostTime());
                    end.meshes = r.meshes.takeUsed();
                    queueWork(r, std::move(end));
                }
                r.lastVsync = vsync;
            }
            const bool vif1 = channel == 0x10009000u;
            const uint32_t chainStart = tadr & 0x7FFFFFF0u;
            const bool frameChain = vif1 && chainMode && (chainStart == (load32(rdram, kDmaLists) & 0x7FFFFFF0u) ||
                                                          chainStart == (load32(rdram, kDmaLists + 4u) & 0x7FFFFFF0u));
            Work item = newWork(r, vif1 ? Work::Kind::Vif : Work::Kind::Gif);
            if (chainMode)
            {
                ListCopy copy;
                copy.programCalls = vif1 ? &r.programCalls : nullptr;
                copy.meshes = vif1 ? meshesFor(r) : nullptr;
                copy.splice = frameChain ? &r.pendingExtras : nullptr;
                walkChain(rdram, tadr, vif1 && ((chcr >> 6) & 1) != 0, item.data, copy);
                item.hidden = copy.hidden;
                if (copy.spliced) // the buffer goes with the list (the mark has its address, which a move leaves)
                {
                    item.hidden += r.pendingExtras.size() + r.pendingHidden;
                    item.extras = std::move(r.pendingExtras);
                    r.pendingExtras = {};
                    std::lock_guard<std::mutex> lock(r.workMutex);
                    if (!r.spareBuffers.empty())
                    {
                        r.pendingExtras = std::move(r.spareBuffers.back());
                        r.spareBuffers.pop_back();
                    }
                }
            }
            else if ((madr & kRamMask) + qwc * 16u <= 0x02000000u)
                item.data.assign(rdram + (madr & kRamMask), rdram + (madr & kRamMask) + qwc * 16u);
            if (frameChain)
                r.pendingExtras.clear(), r.pendingHidden = 0; // a list without a HUD mark: its extras are not drawn later in another
            queueWork(r, std::move(item));
            if (!vif1)
            {
                ++r.gifTransfers;
                return;
            }
            if (!frameChain)
            {
                ++r.otherVifTransfers;
                return;
            }
            Work end = newWork(r, Work::Kind::EndFrame);
            end.tick = vsync, end.blank = secondsAt(r.runtime->eeScheduler().lastVSyncHostTime());
            const uint64_t mark = port::enhance::wideFrames().load(std::memory_order_relaxed);
            end.wide = mark != r.wideMark;
            port::enhance::takeLook(end.look.before, end.look.now);
            static port::enhance::Label s_label; // the frame before's (game thread)
            end.look.labelBefore = s_label;
            end.look.label = s_label = port::enhance::takeLabel();
            r.wideMark = mark;
            end.programCalls.swap(r.programCalls);
            end.gifTransfers = r.gifTransfers;
            end.otherVifTransfers = r.otherVifTransfers;
            end.gameSeconds = r.gameSeconds;
            r.gifTransfers = r.otherVifTransfers = 0;
            r.gameSeconds = 0.0;
            end.meshes = r.meshes.takeUsed();
            queueWork(r, std::move(end));
            r.frameListVsync = vsync;
            if (r.mode == Mode::Side) // F2 switches the picture shown
            {
                const bool down = ps2x::host::keyDown(SDL_SCANCODE_F2);
                if (down && !r.f2Down)
                {
                    r.showNative = !r.showNative;
                    std::cerr << "[render] showing the " << (r.showNative ? "native" : "emulated") << " picture" << std::endl;
                }
                r.f2Down = down;
            }
        }

        // ---- the window thread: drawing ----

        SDL_GPUShader *makeShader(SDL_GPUDevice *device, SDL_GPUShaderStage stage)
        {
            const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
            SDL_GPUShaderCreateInfo info{};
            const bool vertex = stage == SDL_GPU_SHADERSTAGE_VERTEX;
            if (formats & SDL_GPU_SHADERFORMAT_DXIL)
            {
                info.format = SDL_GPU_SHADERFORMAT_DXIL;
                info.code = vertex ? kDrawVsDxil : kDrawPsDxil;
                info.code_size = vertex ? sizeof(kDrawVsDxil) : sizeof(kDrawPsDxil);
            }
            else if (formats & SDL_GPU_SHADERFORMAT_SPIRV)
            {
                info.format = SDL_GPU_SHADERFORMAT_SPIRV;
                info.code = vertex ? kDrawVsSpirv : kDrawPsSpirv;
                info.code_size = vertex ? sizeof(kDrawVsSpirv) : sizeof(kDrawPsSpirv);
            }
            else
                return nullptr;
            info.entrypoint = vertex ? "VSMain" : "PSMain";
            info.stage = stage;
            info.num_samplers = vertex ? 0 : 1;
            info.num_uniform_buffers = 1;
            return SDL_CreateGPUShader(device, &info);
        }

        // A shader from compiled bytecode (render_shaders.h), DXIL or SPIR-V as the device takes.
        SDL_GPUShader *makeShaderFrom(SDL_GPUDevice *device, SDL_GPUShaderStage stage, const unsigned char *dxil, size_t dxilSize,
                                      const unsigned char *spirv, size_t spirvSize, uint32_t samplers, uint32_t uniforms)
        {
            const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
            SDL_GPUShaderCreateInfo info{};
            if (formats & SDL_GPU_SHADERFORMAT_DXIL)
            {
                info.format = SDL_GPU_SHADERFORMAT_DXIL;
                info.code = dxil;
                info.code_size = dxilSize;
            }
            else if (formats & SDL_GPU_SHADERFORMAT_SPIRV)
            {
                info.format = SDL_GPU_SHADERFORMAT_SPIRV;
                info.code = spirv;
                info.code_size = spirvSize;
            }
            else
                return nullptr;
            info.entrypoint = stage == SDL_GPU_SHADERSTAGE_VERTEX ? "VSMain" : "PSMain";
            info.stage = stage;
            info.num_samplers = samplers;
            info.num_uniform_buffers = uniforms;
            return SDL_CreateGPUShader(device, &info);
        }

        SDL_GPUSampleCount sampleCount(uint32_t samples)
        {
            return samples >= 8 ? SDL_GPU_SAMPLECOUNT_8 : samples >= 4 ? SDL_GPU_SAMPLECOUNT_4 : samples >= 2 ? SDL_GPU_SAMPLECOUNT_2 : SDL_GPU_SAMPLECOUNT_1;
        }

        SDL_GPUTexture *makeTexture(SDL_GPUDevice *device, SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage, uint32_t w,
                                    uint32_t h, uint32_t levels = 1)
        {
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = format;
            info.usage = usage;
            info.width = w;
            info.height = h;
            info.layer_count_or_depth = 1;
            info.num_levels = levels;
            return SDL_CreateGPUTexture(device, &info);
        }

        // Mip levels for a texture of w x h (powers of two): down to 1 texel on its longer side.
        uint32_t mipLevels(uint32_t w, uint32_t h)
        {
            uint32_t levels = 1;
            for (uint32_t side = std::max(w, h); side > 1u; side >>= 1)
                ++levels;
            return levels;
        }

        // The levels after the first, one after the other in `out`: each texel the mean of the (up to) four below it, its
        // colour weighted by their alpha, so that transparent texels (often black) do not darken the edges at a distance.
        void buildMips(const TextureImage &image, uint32_t levels, std::vector<uint32_t> &out)
        {
            out.clear();
            uint32_t w = image.width, h = image.height;
            const uint32_t *from = image.pixels.data();
            size_t fromAt = 0;
            std::vector<uint32_t> &level = out;
            for (uint32_t l = 1; l < levels; ++l)
            {
                const uint32_t nw = std::max(1u, w >> 1), nh = std::max(1u, h >> 1);
                const size_t at = level.size();
                level.resize(at + static_cast<size_t>(nw) * nh);
                const uint32_t *src = l == 1 ? from : level.data() + fromAt;
                for (uint32_t y = 0; y < nh; ++y)
                    for (uint32_t x = 0; x < nw; ++x)
                    {
                        const uint32_t x0 = std::min(2u * x, w - 1u), x1 = std::min(2u * x + 1u, w - 1u);
                        const uint32_t y0 = std::min(2u * y, h - 1u), y1 = std::min(2u * y + 1u, h - 1u);
                        const uint32_t t[4] = {src[y0 * w + x0], src[y0 * w + x1], src[y1 * w + x0], src[y1 * w + x1]};
                        uint32_t alpha = 0, sum[3] = {0, 0, 0}, plain[3] = {0, 0, 0};
                        for (uint32_t texel : t)
                        {
                            const uint32_t a = texel >> 24;
                            alpha += a;
                            for (int c = 0; c < 3; ++c)
                            {
                                const uint32_t v = (texel >> (8 * c)) & 0xFFu;
                                sum[c] += v * a;
                                plain[c] += v;
                            }
                        }
                        uint32_t texel = ((alpha + 2u) / 4u) << 24;
                        for (int c = 0; c < 3; ++c)
                            texel |= (alpha != 0 ? (sum[c] + alpha / 2u) / alpha : (plain[c] + 2u) / 4u) << (8 * c);
                        level[at + static_cast<size_t>(y) * nw + x] = texel;
                    }
                // `src` may point into `level`, which grew: the next level reads this one by its offset
                fromAt = at;
                w = nw;
                h = nh;
            }
        }

        // GG: a compute pipeline for the model strips, checked against the C++ on made-up strips; from then on the programs put
        // their strips off for it. auto: the fast way, the compatible one when that does not match here, else the CPU as before.
        // The first time a driver compiles the shader for a second or more (then it has it stored), so auto has that done on a
        // thread of its own, the strips on the CPU meanwhile, and the window thread checks the result (stepGeometry). A way asked
        // for by name (test runs) is there from the first frame, and used even when it does not match, with a warning.
        void compileGeometry(Renderer &r, geometry::Way way)
        {
            const auto start = std::chrono::steady_clock::now();
            r.stripWay = way;
            if (!r.stripRunner.init(r.device, way))
                std::cerr << "[render] geometry: the " << geometry::name(way) << " way could not be set up: " << SDL_GetError() << std::endl;
            if (r.geometryCheck == nullptr)
                r.geometryCheck = std::make_unique<geometry::SelfCheck>(geometry::makeSelfCheck(2000, 1));
            r.geometryMilliseconds = static_cast<int>(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }

        // Whether the strips are the GPU's from now on.
        bool checkGeometry(Renderer &r, bool anyway)
        {
            const bool same = r.stripRunner.ready() && geometry::passes(r.stripRunner, *r.geometryCheck);
            if (same || (anyway && r.stripRunner.ready()))
            {
                std::cerr << "[render] geometry: models and terrain on the GPU, the " << geometry::name(r.stripWay) << " way ("
                          << (same ? "self-check passed" : "SELF-CHECK FAILED, used because it was asked for") << ", made in "
                          << r.geometryMilliseconds << " ms)" << std::endl;
                r.geometryCheck.reset();
                r.putOff.store(true, std::memory_order_release);
                return true;
            }
            if (r.stripRunner.ready())
                std::cerr << "[render] geometry: the " << geometry::name(r.stripWay) << " way gave other results than the CPU here" << std::endl;
            r.stripRunner.release();
            return false;
        }

        void compileGeometryAside(Renderer &r, geometry::Way way)
        {
            r.geometryStep.store(Renderer::GeometryStep::Compiling, std::memory_order_relaxed);
            std::thread([&r, way] {
                mmpc_crash::nameThread("shader compile");
                compileGeometry(r, way);
                r.geometryStep.store(Renderer::GeometryStep::Compiled, std::memory_order_release);
                r.geometryStep.notify_all();
            }).detach();
        }

        void geometryOnCpu(Renderer &r)
        {
            r.geometry = Renderer::Geometry::Cpu;
            r.geometryCheck.reset();
            std::cerr << "[render] geometry: on the CPU" << std::endl;
        }

        void initGeometry(Renderer &r)
        {
            using Geometry = Renderer::Geometry;
            if (r.geometry == Geometry::Auto)
            {
                ps2x::host::setBeforeShutdown( // the compiler still uses the device
                    [](void *user) { static_cast<Renderer *>(user)->geometryStep.wait(Renderer::GeometryStep::Compiling, std::memory_order_acquire); }, &r);
                compileGeometryAside(r, geometry::Way::Fast);
            }
            else if (r.geometry != Geometry::Cpu)
            {
                compileGeometry(r, r.geometry == Geometry::Fast ? geometry::Way::Fast : geometry::Way::Compatible);
                if (!checkGeometry(r, true))
                    geometryOnCpu(r);
            }
        }

        // The window thread, each present, before it records anything: auto's next step.
        void stepGeometry(Renderer &r)
        {
            if (r.geometryStep.load(std::memory_order_acquire) != Renderer::GeometryStep::Compiled)
                return;
            r.geometryStep.store(Renderer::GeometryStep::Done, std::memory_order_relaxed);
            if (checkGeometry(r, false))
                return;
            if (r.stripWay == geometry::Way::Fast)
                compileGeometryAside(r, geometry::Way::Compatible);
            else
                geometryOnCpu(r);
        }

        // The GS side in test runs (MMPC_FRAME_HASH): a frame's strips worked out on the GPU by a runner of its own, as the frame
        // will be drawn. MMPC_GEOMETRY_VERIFY=1: and compared with the C++, vertex for vertex.
        bool workOutForHash(void *user, const Frame &frame, StripArrays &out)
        {
            Renderer &r = *static_cast<Renderer *>(user);
            if (!r.checkRunner.ready() && !r.checkRunner.init(r.device, r.stripWay))
                return false;
            if (!r.checkRunner.run(frame, r.between, out))
                return false;
            // This is a second thread on the device, which SDL's Vulkan side allows for only in part (render_geometry.h, passes): it
            // may have moved a buffer between the dispatch and the reading. The same twice in a row is what the GPU made.
            static const bool s_vulkan = std::strcmp(SDL_GetGPUDeviceDriver(r.device), "vulkan") == 0;
            static uint64_t s_again = 0;
            for (int i = 0; s_vulkan && i < 5; ++i)
            {
                StripArrays second;
                if (!r.checkRunner.run(frame, r.between, second))
                    return false;
                const auto same = [](const auto &a, const auto &b) { return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0; };
                const bool settled = same(out.vertices, second.vertices) && same(out.indices, second.indices) && same(out.between, second.between);
                out = std::move(second);
                if (settled)
                    break;
                std::cerr << "[render] geometry: frame " << frame.number << " read back twice, differently (" << ++s_again << " so far)" << std::endl;
            }
            static const bool s_verify = [] {
                const char *v = std::getenv("MMPC_GEOMETRY_VERIFY");
                return v != nullptr && v[0] == '1';
            }();
            if (s_verify)
            {
                static uint64_t s_frames = 0, s_strips = 0, s_vertices = 0, s_differ = 0;
                StripArrays want;
                geometry::workOutOnCpu(frame, r.between, want);
                s_differ += geometry::compare(frame, want, out, "geometry verify");
                ++s_frames, s_strips += frame.strips.size(), s_vertices += frame.stripVertices;
                if (s_frames % 500u == 0u)
                    std::cerr << "[render] geometry verify: " << s_frames << " frames, " << s_strips << " strips, " << s_vertices << " vertices, "
                              << s_differ << " differ" << std::endl;
            }
            return true;
        }

        bool initGpu(Renderer &r)
        {
            if (r.device != nullptr || r.gpuFailed)
                return !r.gpuFailed;
            r.device = ps2x::host::device();
            if (r.device == nullptr)
                return !(r.gpuFailed = true);
            {
                // the card, for a crash report
                const SDL_PropertiesID about = SDL_GetGPUDeviceProperties(r.device);
                const std::string card = std::string(SDL_GetStringProperty(about, SDL_PROP_GPU_DEVICE_NAME_STRING, "?")) + ", driver " +
                                         SDL_GetStringProperty(about, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, "?") + ", " +
                                         SDL_GetGPUDeviceDriver(r.device);
                mmpc_crash::note("GPU:", card.c_str());
                mmpc_crash::nameThread("window");
                std::cerr << "[render] " << card << std::endl;
            }
            if (const char *fuzz = std::getenv("MMPC_GEOMETRY_FUZZ"))
            {
                // MMPC_GEOMETRY_FUZZ=<cases>[:<seed>]: the exact float check on this device, then the run ends (render_geometry.h)
                char *end = nullptr;
                const size_t cases = std::strtoull(fuzz, &end, 10);
                const uint32_t seed = end != nullptr && *end == ':' ? static_cast<uint32_t>(std::strtoul(end + 1, nullptr, 10)) : 12345u;
                const int status = geometry::floatFuzz(r.device, cases, seed);
                std::cerr.flush();
                std::_Exit(status);
            }
            r.vertexShader = makeShader(r.device, SDL_GPU_SHADERSTAGE_VERTEX);
            r.pixelShader = makeShader(r.device, SDL_GPU_SHADERSTAGE_FRAGMENT);
            if (r.vertexShader == nullptr || r.pixelShader == nullptr)
            {
                std::cerr << "[render] shaders failed: " << SDL_GetError() << std::endl;
                return !(r.gpuFailed = true);
            }
            {
                SDL_GPUSamplerCreateInfo info{};
                info.min_filter = info.mag_filter = SDL_GPU_FILTER_NEAREST;
                info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
                info.address_mode_u = info.address_mode_v = info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
                r.sampler = SDL_CreateGPUSampler(r.device, &info);
            }
            r.white = makeTexture(r.device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER, 1, 1);
            if (r.white == nullptr)
                return !(r.gpuFailed = true);
            initGeometry(r);
            if (r.msaa > 1)
            {
                const SDL_GPUSampleCount count = sampleCount(r.msaa);
                if (!SDL_GPUTextureSupportsSampleCount(r.device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, count) ||
                    !SDL_GPUTextureSupportsSampleCount(r.device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, count))
                {
                    std::cerr << "[render] " << r.msaa << "x MSAA not supported here, drawn without" << std::endl;
                    r.msaa = 1;
                }
            }
            return true;
        }

        SDL_GPUTexture *makeTarget(SDL_GPUDevice *device, SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage, uint32_t w,
                                   uint32_t h, uint32_t samples)
        {
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = format;
            info.usage = usage;
            info.width = w;
            info.height = h;
            info.layer_count_or_depth = 1;
            info.num_levels = 1;
            info.sample_count = sampleCount(samples);
            return SDL_CreateGPUTexture(device, &info);
        }

        // The two colour targets (and, with MSAA, the multisampled ones drawn into) and the Z buffer, at the current scale.
        bool makeTargets(Renderer &r)
        {
            for (SDL_GPUTexture *&t : r.colors)
                if (t != nullptr)
                    SDL_ReleaseGPUTexture(r.device, t), t = nullptr;
            for (SDL_GPUTexture *&t : r.msaaColors)
                if (t != nullptr)
                    SDL_ReleaseGPUTexture(r.device, t), t = nullptr;
            if (r.depth != nullptr)
                SDL_ReleaseGPUTexture(r.device, r.depth), r.depth = nullptr;
            for (SDL_GPUTexture **t : {&r.betweenColor, &r.betweenMsaa, &r.betweenDepth})
                if (*t != nullptr)
                    SDL_ReleaseGPUTexture(r.device, *t), *t = nullptr;
            const uint32_t h = 448u * r.scale;
            const uint32_t w = r.targetsWide ? static_cast<uint32_t>(640.0f * static_cast<float>(r.scale) * r.wideFactor + 0.5f) : 640u * r.scale;
            r.targetWidth = w;
            r.targetHeight = h;
            bool ok = true;
            for (int i = 0; i < 2; ++i)
            {
                r.colors[i] = makeTarget(r.device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                         SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, w, h, 1);
                ok = ok && r.colors[i] != nullptr;
                if (r.msaa > 1)
                {
                    r.msaaColors[i] = makeTarget(r.device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, w, h, r.msaa);
                    ok = ok && r.msaaColors[i] != nullptr;
                }
            }
            r.depth = makeTarget(r.device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, w, h, r.msaa);
            ok = ok && r.depth != nullptr;
            if (r.between) // the pictures between two frames: their own colour and Z
            {
                r.betweenColor = makeTarget(r.device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                            SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, w, h, 1);
                if (r.msaa > 1)
                    r.betweenMsaa = makeTarget(r.device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, w, h, r.msaa);
                r.betweenDepth = makeTarget(r.device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, w, h, r.msaa);
                if (r.betweenColor == nullptr || r.betweenDepth == nullptr || (r.msaa > 1 && r.betweenMsaa == nullptr))
                {
                    std::cerr << "[render] the targets for pictures between two frames failed, each frame is shown once: " << SDL_GetError() << std::endl;
                    r.betweenFailed = true;
                }
            }
            if (!ok)
            {
                std::cerr << "[render] render targets failed: " << SDL_GetError() << std::endl;
                r.gpuFailed = true;
                return false;
            }
            r.clearFrames = 2;
            std::cerr << "[render] native renderer at " << w << " x " << h << (r.msaa > 1 ? ", MSAA " : "")
                      << (r.msaa > 1 ? std::to_string(r.msaa) + "x" : std::string()) << std::endl;
            return true;
        }

        // ---- SMAA 1x on the finished picture (smaa = on): edges (luma), blending weights, neighbourhood blending.

        // A fullscreen pass's pipeline: no vertex buffer (the triangle comes from the vertex ids), no blending, no depth.
        SDL_GPUGraphicsPipeline *smaaPipeline(Renderer &r, SDL_GPUShader *vs, SDL_GPUShader *ps, SDL_GPUTextureFormat format)
        {
            SDL_GPUColorTargetDescription target{};
            target.format = format;
            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = vs;
            info.fragment_shader = ps;
            info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
            info.target_info.color_target_descriptions = &target;
            info.target_info.num_color_targets = 1;
            return SDL_CreateGPUGraphicsPipeline(r.device, &info);
        }

        // The shaders, pipelines, the linear sampler and the two precomputed tables' textures, once; SMAA stays off when any
        // of it fails.
        void smaaInit(Renderer &r)
        {
            const SDL_GPUShaderStage vs = SDL_GPU_SHADERSTAGE_VERTEX, ps = SDL_GPU_SHADERSTAGE_FRAGMENT;
            r.smaaShaders[0] = makeShaderFrom(r.device, vs, kSmaaEdgeVsDxil, sizeof(kSmaaEdgeVsDxil), kSmaaEdgeVsSpirv, sizeof(kSmaaEdgeVsSpirv), 0, 1);
            r.smaaShaders[1] = makeShaderFrom(r.device, ps, kSmaaEdgePsDxil, sizeof(kSmaaEdgePsDxil), kSmaaEdgePsSpirv, sizeof(kSmaaEdgePsSpirv), 1, 1);
            r.smaaShaders[2] = makeShaderFrom(r.device, vs, kSmaaWeightVsDxil, sizeof(kSmaaWeightVsDxil), kSmaaWeightVsSpirv, sizeof(kSmaaWeightVsSpirv), 0, 1);
            r.smaaShaders[3] = makeShaderFrom(r.device, ps, kSmaaWeightPsDxil, sizeof(kSmaaWeightPsDxil), kSmaaWeightPsSpirv, sizeof(kSmaaWeightPsSpirv), 3, 1);
            r.smaaShaders[4] = makeShaderFrom(r.device, vs, kSmaaBlendVsDxil, sizeof(kSmaaBlendVsDxil), kSmaaBlendVsSpirv, sizeof(kSmaaBlendVsSpirv), 0, 1);
            r.smaaShaders[5] = makeShaderFrom(r.device, ps, kSmaaBlendPsDxil, sizeof(kSmaaBlendPsDxil), kSmaaBlendPsSpirv, sizeof(kSmaaBlendPsSpirv), 2, 1);
            for (SDL_GPUShader *shader : r.smaaShaders)
                if (shader == nullptr)
                {
                    std::cerr << "[render] SMAA shaders failed: " << SDL_GetError() << "; drawn without" << std::endl;
                    r.smaa = false;
                    return;
                }
            const SDL_GPUTextureFormat rgba = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            for (int pass = 0; pass < 3; ++pass)
                r.smaaPipes[pass] = smaaPipeline(r, r.smaaShaders[2 * pass], r.smaaShaders[2 * pass + 1], rgba);
            SDL_GPUSamplerCreateInfo linear{};
            linear.min_filter = linear.mag_filter = SDL_GPU_FILTER_LINEAR;
            linear.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
            linear.address_mode_u = linear.address_mode_v = linear.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            r.linearSampler = SDL_CreateGPUSampler(r.device, &linear);
            r.smaaArea = makeTexture(r.device, SDL_GPU_TEXTUREFORMAT_R8G8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER, AREATEX_WIDTH, AREATEX_HEIGHT);
            r.smaaSearch = makeTexture(r.device, SDL_GPU_TEXTUREFORMAT_R8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT);
            if (r.smaaPipes[0] == nullptr || r.smaaPipes[1] == nullptr || r.smaaPipes[2] == nullptr || r.linearSampler == nullptr ||
                r.smaaArea == nullptr || r.smaaSearch == nullptr)
            {
                std::cerr << "[render] SMAA setup failed: " << SDL_GetError() << "; drawn without" << std::endl;
                r.smaa = false;
                return;
            }
            std::cerr << "[render] SMAA 1x on the finished picture (high preset)" << std::endl;
        }

        // The edges, weights and output textures at the render target's size (made again when it changes).
        bool smaaTargets(Renderer &r)
        {
            if (r.smaaWidth == r.targetWidth && r.smaaHeight == r.targetHeight && r.smaaOut != nullptr)
                return true;
            for (SDL_GPUTexture **t : {&r.smaaEdges, &r.smaaBlend, &r.smaaOut})
                if (*t != nullptr)
                    SDL_ReleaseGPUTexture(r.device, *t), *t = nullptr;
            const SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            r.smaaEdges = makeTexture(r.device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, usage, r.targetWidth, r.targetHeight);
            r.smaaBlend = makeTexture(r.device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, usage, r.targetWidth, r.targetHeight);
            r.smaaOut = makeTexture(r.device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, usage, r.targetWidth, r.targetHeight);
            r.smaaWidth = r.targetWidth;
            r.smaaHeight = r.targetHeight;
            return r.smaaEdges != nullptr && r.smaaBlend != nullptr && r.smaaOut != nullptr;
        }

        // The precomputed area (160 x 560, two channels) and search (64 x 16, one) tables, uploaded once.
        void smaaUploadTables(Renderer &r, SDL_GPUCommandBuffer *commands)
        {
            if (r.smaaTablesUploaded)
                return;
            SDL_GPUTransferBufferCreateInfo up{};
            up.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            up.size = static_cast<Uint32>(sizeof(areaTexBytes) + sizeof(searchTexBytes));
            SDL_GPUTransferBuffer *buffer = SDL_CreateGPUTransferBuffer(r.device, &up);
            uint8_t *mapped = buffer != nullptr ? static_cast<uint8_t *>(SDL_MapGPUTransferBuffer(r.device, buffer, false)) : nullptr;
            if (mapped == nullptr)
                return;
            std::memcpy(mapped, areaTexBytes, sizeof(areaTexBytes));
            std::memcpy(mapped + sizeof(areaTexBytes), searchTexBytes, sizeof(searchTexBytes));
            SDL_UnmapGPUTransferBuffer(r.device, buffer);
            SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
            SDL_GPUTextureTransferInfo source{};
            source.transfer_buffer = buffer;
            SDL_GPUTextureRegion region{};
            region.texture = r.smaaArea;
            region.w = AREATEX_WIDTH;
            region.h = AREATEX_HEIGHT;
            region.d = 1;
            SDL_UploadToGPUTexture(copy, &source, &region, false);
            source.offset = static_cast<Uint32>(sizeof(areaTexBytes));
            region.texture = r.smaaSearch;
            region.w = SEARCHTEX_WIDTH;
            region.h = SEARCHTEX_HEIGHT;
            SDL_UploadToGPUTexture(copy, &source, &region, false);
            SDL_EndGPUCopyPass(copy);
            SDL_ReleaseGPUTransferBuffer(r.device, buffer);
            r.smaaTablesUploaded = true;
        }

        // The three passes over the picture just drawn (colors[target]) into smaaOut; smaaShown says whether show() takes it.
        void smaaApply(Renderer &r, SDL_GPUCommandBuffer *commands, SDL_GPUTexture *picture)
        {
            r.smaaShown = false;
            if (!r.smaa || picture == nullptr)
                return;
            if (!r.smaaReady)
            {
                r.smaaReady = true;
                smaaInit(r);
                if (!r.smaa)
                    return;
            }
            if (!smaaTargets(r))
                return;
            smaaUploadTables(r, commands);
            if (!r.smaaTablesUploaded)
                return;
            const float metrics[4] = {1.0f / static_cast<float>(r.targetWidth), 1.0f / static_cast<float>(r.targetHeight),
                                      static_cast<float>(r.targetWidth), static_cast<float>(r.targetHeight)};
            const auto pass = [&](int index, SDL_GPUTexture *target, bool clear, std::initializer_list<SDL_GPUTextureSamplerBinding> inputs) {
                SDL_GPUColorTargetInfo color{};
                color.texture = target;
                color.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_DONT_CARE;
                color.store_op = SDL_GPU_STOREOP_STORE;
                color.clear_color = SDL_FColor{0, 0, 0, 0};
                SDL_GPURenderPass *render = SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
                SDL_BindGPUGraphicsPipeline(render, r.smaaPipes[index]);
                SDL_BindGPUFragmentSamplers(render, 0, inputs.begin(), static_cast<Uint32>(inputs.size()));
                SDL_PushGPUVertexUniformData(commands, 0, metrics, sizeof(metrics));
                SDL_PushGPUFragmentUniformData(commands, 0, metrics, sizeof(metrics));
                SDL_DrawGPUPrimitives(render, 3, 1, 0, 0);
                SDL_EndGPURenderPass(render);
            };
            pass(0, r.smaaEdges, true, {{picture, r.sampler}});
            pass(1, r.smaaBlend, true, {{r.smaaEdges, r.linearSampler}, {r.smaaArea, r.linearSampler}, {r.smaaSearch, r.linearSampler}});
            pass(2, r.smaaOut, false, {{picture, r.linearSampler}, {r.smaaBlend, r.linearSampler}});
            r.smaaShown = true;
        }

        // The scale for a picture `height` pixels high on the window: enough that the target is at least that tall.
        uint32_t scaleFor(uint32_t height)
        {
            return std::clamp((height + 447u) / 448u, 2u, 8u);
        }

        SDL_GPUGraphicsPipeline *pipelineFor(Renderer &r, const DrawState &s)
        {
            const uint32_t key = static_cast<uint32_t>(s.topology) | (s.blend << 1) | (s.colorWrite << 4) | (s.depthTest << 5) |
                                 (s.depthWrite << 7);
            auto found = r.pipelines.find(key);
            if (found != r.pipelines.end())
                return found->second;

            // the frame's vertices, and the same ones as the frame before saw them (the frame's own again but for a picture between two)
            SDL_GPUVertexBufferDescription buffers[2]{};
            SDL_GPUVertexAttribute attributes[10]{};
            for (Uint32 k = 0; k < 2; ++k)
            {
                buffers[k].slot = k;
                buffers[k].pitch = sizeof(Vertex);
                buffers[k].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
                SDL_GPUVertexAttribute *a = attributes + 5 * k;
                const Uint32 at = 5 * k;
                a[0] = {at + 0, k, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, static_cast<Uint32>(offsetof(Vertex, x))};
                a[1] = {at + 1, k, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT, static_cast<Uint32>(offsetof(Vertex, z))};
                a[2] = {at + 2, k, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, static_cast<Uint32>(offsetof(Vertex, rgba))};
                a[3] = {at + 3, k, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, static_cast<Uint32>(offsetof(Vertex, s))};
                a[4] = {at + 4, k, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT, static_cast<Uint32>(offsetof(Vertex, fog))};
            }

            SDL_GPUColorTargetDescription target{};
            target.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            SDL_GPUColorTargetBlendState &blend = target.blend_state;
            // The shader's alpha is the blend factor (the GS's 0x80 is 1.0); the target keeps the GS's alpha byte, as the GS
            // writes the source alpha unblended: alpha x the blend constant's alpha (128 / 255, set with every draw).
            blend.enable_blend = true;
            blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
            blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
            blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;
            blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
            blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
            switch (s.blend)
            {
            case BlendMix:
                blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                break;
            case BlendAdd:
                blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                break;
            case BlendMixFix:
                blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;
                blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR;
                break;
            case BlendAddFix:
                blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;
                blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                break;
            case BlendSubtract:
                blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                blend.color_blend_op = SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
                break;
            default:
                break;
            }
            blend.enable_color_write_mask = true;
            blend.color_write_mask = s.colorWrite ? (SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G | SDL_GPU_COLORCOMPONENT_B |
                                                     SDL_GPU_COLORCOMPONENT_A)
                                                  : 0;

            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = r.vertexShader;
            info.fragment_shader = r.pixelShader;
            info.vertex_input_state.vertex_buffer_descriptions = buffers;
            info.vertex_input_state.num_vertex_buffers = 2;
            info.vertex_input_state.vertex_attributes = attributes;
            info.vertex_input_state.num_vertex_attributes = 10;
            info.primitive_type = s.topology == Topology::Lines ? SDL_GPU_PRIMITIVETYPE_LINELIST : SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            info.depth_stencil_state.enable_depth_test = true;
            info.depth_stencil_state.enable_depth_write = s.depthWrite != 0;
            static const SDL_GPUCompareOp kDepth[4] = {SDL_GPU_COMPAREOP_NEVER, SDL_GPU_COMPAREOP_ALWAYS,
                                                       SDL_GPU_COMPAREOP_GREATER_OR_EQUAL, SDL_GPU_COMPAREOP_GREATER};
            info.depth_stencil_state.compare_op = kDepth[s.depthTest & 3];
            info.multisample_state.sample_count = sampleCount(r.msaa);
            info.target_info.color_target_descriptions = &target;
            info.target_info.num_color_targets = 1;
            info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
            info.target_info.has_depth_stencil_target = true;
            SDL_GPUGraphicsPipeline *pipeline = SDL_CreateGPUGraphicsPipeline(r.device, &info);
            if (pipeline == nullptr)
                std::cerr << "[render] pipeline failed: " << SDL_GetError() << std::endl;
            r.pipelines.emplace(key, pipeline);
            return pipeline;
        }

        // A place for a w x h texture: a free atlas cell of the smallest class that holds it (a new page when its class has
        // none), else a texture of its own.
        GpuTexture place(Renderer &r, uint32_t w, uint32_t h)
        {
            GpuTexture t;
            t.width = w;
            t.height = h;
            const uint32_t side = std::max(w, h);
            int cls = 0;
            while (cls < kAtlasClasses && kAtlasCells[cls] < side)
                ++cls;
            if (cls == kAtlasClasses)
            {
                std::vector<SDL_GPUTexture *> &spare = r.spareTextures[{w, h}];
                if (!spare.empty())
                {
                    t.texture = spare.back();
                    spare.pop_back();
                }
                else
                    t.texture = makeTexture(r.device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER, w, h,
                                            r.anisotropy > 1 ? mipLevels(w, h) : 1u);
                t.levels = r.anisotropy > 1 ? mipLevels(w, h) : 1u;
                return t;
            }
            const uint32_t cellSide = kAtlasCells[cls];
            std::vector<AtlasPage> &pages = r.atlas[cls];
            size_t page = 0;
            while (page < pages.size() && pages[page].freeCells.empty())
                ++page;
            if (page == pages.size())
            {
                page = 0; // the place of a page given back (release), else a new one
                while (page < pages.size() && pages[page].texture != nullptr)
                    ++page;
                AtlasPage fresh;
                fresh.side = std::min(2048u, cellSide * 32u); // 1024 cells a page, 64 for the largest class
                // with anisotropic filtering, levels down to a texel a cell: a cell's texels at level l lie at its place >> l,
                // made from its own texture only, so no level mixes neighbours
                fresh.texture = makeTexture(r.device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER, fresh.side,
                                            fresh.side, r.anisotropy > 1 ? mipLevels(cellSide, cellSide) : 1u);
                if (fresh.texture == nullptr)
                    return t;
                const uint32_t cells = (fresh.side / cellSide) * (fresh.side / cellSide);
                for (uint32_t c = cells; c-- > 0;) // handed out from the first
                    fresh.freeCells.push_back(c);
                if (page == pages.size())
                    pages.push_back(std::move(fresh));
                else
                    pages[page] = std::move(fresh);
            }
            AtlasPage &p = pages[page];
            const uint32_t cell = p.freeCells.back();
            p.freeCells.pop_back();
            const uint32_t perRow = p.side / cellSide;
            t.texture = p.texture;
            t.x = (cell % perRow) * cellSide;
            t.y = (cell / perRow) * cellSide;
            t.cellClass = cls;
            t.page = static_cast<uint32_t>(page);
            t.cell = cell;
            t.levels = r.anisotropy > 1 ? mipLevels(w, h) : 1u;
            return t;
        }

        // Gives a texture's place back: its atlas cell to its page, or its own texture to the spares of its size (a few kept,
        // the rest to the device). A page nothing lies on any more goes too while the class has room elsewhere: the title's fade
        // brings thousands of small textures in a few seconds, a palette for each step, and its pages took 350 MB for good.
        void release(Renderer &r, const GpuTexture &t)
        {
            if (t.cellClass >= 0)
            {
                std::vector<AtlasPage> &pages = r.atlas[t.cellClass];
                AtlasPage &page = pages[t.page];
                page.freeCells.push_back(t.cell);
                const size_t perRow = page.side / kAtlasCells[t.cellClass], cells = perRow * perRow;
                if (page.freeCells.size() == cells && std::any_of(pages.begin(), pages.end(), [&](const AtlasPage &other) {
                        return &other != &page && other.freeCells.size() >= cells / 4u;
                    }))
                {
                    SDL_ReleaseGPUTexture(r.device, page.texture); // once the GPU is done with it
                    page = AtlasPage{};
                }
                return;
            }
            std::vector<SDL_GPUTexture *> &spare = r.spareTextures[{t.width, t.height}];
            if (spare.size() < 8)
                spare.push_back(t.texture);
            else
                SDL_ReleaseGPUTexture(r.device, t.texture);
        }

        // How a w x h picture lies in the texture upload buffer: its rows 256 bytes apart (64 texels), or a multiple of that, and
        // each picture from a multiple of 512, as D3D12 copies them. Closer together, SDL makes a buffer of its own for
        // every copy where D3D12 cannot take it (before Windows 11), and a texture is a copy for each mip level.
        uint32_t uploadRow(uint32_t w) { return (w + 63u) & ~63u; }
        uint32_t uploadBytes(uint32_t w, uint32_t h) { return (uploadRow(w) * h * 4u + 511u) & ~511u; }

        // Uploads the textures that came with the frame and the frame's vertices (one copy pass).
        void upload(Renderer &r, SDL_GPUCommandBuffer *commands, std::unordered_map<uint64_t, TextureImage> &newTextures)
        {
            size_t textureBytes = 0;
            for (auto &entry : newTextures)
            {
                auto found = r.textures.find(entry.first);
                if (found == r.textures.end())
                {
                    const uint32_t w = entry.second.width, h = entry.second.height;
                    const uint32_t levels = r.anisotropy > 1 ? mipLevels(w, h) : 1u;
                    for (uint32_t l = 0; l < levels; ++l)
                        textureBytes += uploadBytes(std::max(1u, w >> l), std::max(1u, h >> l));
                }
                else // the GS forgot it and a frame uses it again: kept
                    found->second.proposed = false;
            }
            const uint32_t vertexBytes = static_cast<uint32_t>(r.current.vertices.size() * sizeof(Vertex));
            if (vertexBytes > r.vertexCapacity)
            {
                if (r.vertexBuffer != nullptr)
                    SDL_ReleaseGPUBuffer(r.device, r.vertexBuffer);
                if (r.vertexUpload != nullptr)
                    SDL_ReleaseGPUTransferBuffer(r.device, r.vertexUpload);
                r.vertexCapacity = std::max(vertexBytes * 2u, 1u << 20);
                SDL_GPUBufferCreateInfo info{};
                info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
                info.size = r.vertexCapacity;
                r.vertexBuffer = SDL_CreateGPUBuffer(r.device, &info);
                SDL_GPUTransferBufferCreateInfo up{};
                up.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
                up.size = r.vertexCapacity;
                r.vertexUpload = SDL_CreateGPUTransferBuffer(r.device, &up);
            }
            SDL_GPUTransferBuffer *textureUpload = nullptr;
            if (textureBytes > 0)
            {
                if (textureBytes > r.textureUploadCapacity || r.textureUpload == nullptr)
                {
                    if (r.textureUpload != nullptr)
                        SDL_ReleaseGPUTransferBuffer(r.device, r.textureUpload); // released once the GPU is done with it
                    r.textureUploadCapacity = std::max(static_cast<uint32_t>(textureBytes) * 2u, 4u << 20);
                    SDL_GPUTransferBufferCreateInfo up{};
                    up.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
                    up.size = r.textureUploadCapacity;
                    r.textureUpload = SDL_CreateGPUTransferBuffer(r.device, &up);
                }
                textureUpload = r.textureUpload;
            }
            // for the pictures between two frames: the vertices as the frame before saw them, into their own buffer
            const uint32_t betweenBytes = r.betweenReady ? static_cast<uint32_t>(r.current.betweenVertices.size() * sizeof(Vertex)) : 0u;
            if (betweenBytes > r.betweenVertexCapacity)
            {
                if (r.betweenVertexBuffer != nullptr)
                    SDL_ReleaseGPUBuffer(r.device, r.betweenVertexBuffer);
                if (r.betweenVertexUpload != nullptr)
                    SDL_ReleaseGPUTransferBuffer(r.device, r.betweenVertexUpload);
                r.betweenVertexCapacity = std::max(betweenBytes * 2u, 1u << 20);
                SDL_GPUBufferCreateInfo info{};
                info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
                info.size = r.betweenVertexCapacity;
                r.betweenVertexBuffer = SDL_CreateGPUBuffer(r.device, &info);
                SDL_GPUTransferBufferCreateInfo up{};
                up.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
                up.size = r.betweenVertexCapacity;
                r.betweenVertexUpload = SDL_CreateGPUTransferBuffer(r.device, &up);
            }
            SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
            if (betweenBytes > 0 && r.betweenVertexUpload != nullptr && r.betweenVertexBuffer != nullptr)
            {
                if (void *mapped = SDL_MapGPUTransferBuffer(r.device, r.betweenVertexUpload, true); mapped != nullptr)
                {
                    std::memcpy(mapped, r.current.betweenVertices.data(), betweenBytes);
                    SDL_UnmapGPUTransferBuffer(r.device, r.betweenVertexUpload);
                    SDL_GPUTransferBufferLocation from{r.betweenVertexUpload, 0};
                    SDL_GPUBufferRegion to{r.betweenVertexBuffer, 0, betweenBytes};
                    SDL_UploadToGPUBuffer(copy, &from, &to, true);
                }
                else
                    r.betweenReady = false;
            }
            else if (betweenBytes > 0 || r.current.stripTriangles == 0)
                r.betweenReady = false;
            if (vertexBytes > 0 && r.vertexUpload != nullptr)
            {
                if (void *mapped = SDL_MapGPUTransferBuffer(r.device, r.vertexUpload, true); mapped != nullptr)
                {
                    std::memcpy(mapped, r.current.vertices.data(), vertexBytes);
                    SDL_UnmapGPUTransferBuffer(r.device, r.vertexUpload);
                    SDL_GPUTransferBufferLocation from{r.vertexUpload, 0};
                    SDL_GPUBufferRegion to{r.vertexBuffer, 0, vertexBytes};
                    SDL_UploadToGPUBuffer(copy, &from, &to, true);
                }
            }
            if (textureUpload != nullptr)
            {
                // cycled: the GPU may still be reading what the last frame put there. Every image is written first and the
                // copies recorded once the buffer is unmapped, as SDL asks (SDL_MapGPUTransferBuffer).
                struct Copy
                {
                    uint32_t offset;
                    SDL_GPUTextureRegion region;
                };
                static std::vector<Copy> copies;
                copies.clear();
                auto *mapped = static_cast<uint8_t *>(SDL_MapGPUTransferBuffer(r.device, textureUpload, true));
                uint32_t offset = 0;
                for (auto &entry : newTextures)
                {
                    if (mapped == nullptr) // not uploaded: the GS forgets them, so a frame that uses one sends it again
                    {
                        std::lock_guard<std::mutex> lock(r.mutex);
                        if (r.textures.find(entry.first) == r.textures.end())
                            r.proposed.push_back(entry.first);
                        continue;
                    }
                    if (r.textures.find(entry.first) != r.textures.end())
                        continue;
                    const TextureImage &image = entry.second;
                    GpuTexture placed = place(r, image.width, image.height);
                    SDL_GPUTexture *texture = placed.texture;
                    if (texture == nullptr)
                        continue;
                    placed.holes = std::any_of(image.pixels.begin(), image.pixels.end(), [](uint32_t texel) { return (texel >> 24) == 0u; });
                    static std::vector<uint32_t> mips;
                    if (placed.levels > 1)
                        buildMips(image, placed.levels, mips);
                    size_t mipAt = 0;
                    for (uint32_t l = 0; l < placed.levels; ++l)
                    {
                        const uint32_t w = std::max(1u, image.width >> l), h = std::max(1u, image.height >> l);
                        const uint32_t *pixels = l == 0 ? image.pixels.data() : mips.data() + mipAt;
                        if (l > 0)
                            mipAt += static_cast<size_t>(w) * h;
                        const uint32_t row = uploadRow(w);
                        if (row == w)
                            std::memcpy(mapped + offset, pixels, static_cast<size_t>(w) * h * 4u);
                        else
                            for (uint32_t y = 0; y < h; ++y)
                                std::memcpy(mapped + offset + static_cast<size_t>(y) * row * 4u, pixels + static_cast<size_t>(y) * w, w * 4u);
                        SDL_GPUTextureRegion region{};
                        region.texture = texture;
                        region.mip_level = l;
                        region.x = placed.x >> l;
                        region.y = placed.y >> l;
                        region.w = w;
                        region.h = h;
                        region.d = 1;
                        copies.push_back({offset, region});
                        offset += uploadBytes(w, h);
                    }
                    placed.lastUsed = r.framesDrawn;
                    r.textures[entry.first] = placed;
                }
                if (mapped != nullptr)
                {
                    SDL_UnmapGPUTransferBuffer(r.device, textureUpload);
                    // recorded now, they read the transfer buffer when the command buffer runs
                    for (const Copy &c : copies)
                    {
                        SDL_GPUTextureTransferInfo source{};
                        source.transfer_buffer = textureUpload;
                        source.offset = c.offset;
                        source.pixels_per_row = uploadRow(c.region.w);
                        source.rows_per_layer = c.region.h;
                        SDL_UploadToGPUTexture(copy, &source, &c.region, false);
                    }
                }
            }
            static const uint32_t kWhite = 0xFFFFFFFFu;
            static bool s_whiteDone = false;
            SDL_GPUTransferBuffer *whiteUpload = nullptr;
            if (!s_whiteDone)
            {
                SDL_GPUTransferBufferCreateInfo up{};
                up.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
                up.size = 4;
                whiteUpload = SDL_CreateGPUTransferBuffer(r.device, &up);
                void *mapped = whiteUpload != nullptr ? SDL_MapGPUTransferBuffer(r.device, whiteUpload, false) : nullptr;
                if (mapped != nullptr)
                {
                    std::memcpy(mapped, &kWhite, 4);
                    SDL_UnmapGPUTransferBuffer(r.device, whiteUpload);
                    SDL_GPUTextureTransferInfo source{};
                    source.transfer_buffer = whiteUpload;
                    SDL_GPUTextureRegion region{};
                    region.texture = r.white;
                    region.w = region.h = region.d = 1;
                    SDL_UploadToGPUTexture(copy, &source, &region, false);
                    s_whiteDone = true;
                }
            }
            SDL_EndGPUCopyPass(copy);
            if (whiteUpload != nullptr)
                SDL_ReleaseGPUTransferBuffer(r.device, whiteUpload);
            newTextures.clear();
        }

        // Where a frame's batches go: the picture (with MSAA resolved into it), Z, the picture the previous-frame draws read,
        // the vertices, and whether the targets start from what they hold or from black.
        struct DrawInto
        {
            SDL_GPUTexture *color = nullptr, *msaaColor = nullptr, *depth = nullptr, *previous = nullptr;
            SDL_GPUBuffer *vertices = nullptr;
            SDL_GPUBuffer *stripVertices = nullptr; // and the put-off strips', with stripRunner's indices (null: none)
            // a picture between two frames: where in between (1: the frame itself), and the vertices as the frame before saw them
            float moment = 1.0f;
            SDL_GPUBuffer *before = nullptr, *stripsBefore = nullptr;
            const LateLook *late = nullptr; // and the newest look around (null: none)
            bool keep = true;
        };

        void drawBatches(Renderer &r, SDL_GPUCommandBuffer *commands, const DrawInto &into);

        void drawFrame(Renderer &r, SDL_GPUCommandBuffer *commands)
        {
            // Draw into the other target: the one shown until now becomes the previous frame (read by kPreviousFrame draws).
            r.target ^= 1;
            r.targetFrame[r.target] = r.framesDrawn;
            // The GS keeps a frame buffer's contents from one use to the next, and the game counts on it (while a talk
            // overlay is up it blends the other buffer over a frame it does not draw again), so the targets keep theirs:
            // the one drawn now holds the frame before last, as the PS2's other field buffer does. The Z buffer is one
            // for both, as on the GS. Only their first use starts from black.
            const bool fresh = r.clearFrames > 0;
            if (fresh)
                --r.clearFrames;
            DrawInto into;
            into.color = r.colors[r.target];
            into.msaaColor = r.msaa > 1 ? r.msaaColors[r.target] : nullptr;
            into.depth = r.depth;
            into.previous = r.colors[r.target ^ 1];
            into.vertices = r.vertexBuffer;
            into.stripVertices = r.stripsReady ? r.stripRunner.vertices() : nullptr;
            into.keep = !fresh;
            drawBatches(r, commands, into);
        }

        // A picture between the frame before and `current`, `moment` of the way: the same batches, each vertex between its two
        // places, into targets of its own, from black (a frame whose camera moved draws its whole picture), reading as previous
        // frame the one before, as the frame itself does.
        void drawBetween(Renderer &r, SDL_GPUCommandBuffer *commands, float moment)
        {
            DrawInto into;
            into.color = r.betweenColor;
            into.msaaColor = r.msaa > 1 ? r.betweenMsaa : nullptr;
            into.depth = r.betweenDepth;
            into.previous = r.colors[r.mainOwed ? r.target : r.target ^ 1];
            into.vertices = r.vertexBuffer;
            into.stripVertices = r.stripsReady ? r.stripRunner.vertices() : nullptr;
            into.before = r.betweenVertexBuffer;
            into.stripsBefore = r.stripsReady ? r.stripRunner.betweenVertices() : nullptr;
            into.moment = moment;
            double yaw = 0.0, pitch = 0.0;
            port::enhance::lookTravel(yaw, pitch);
            r.late = lateLook(r.current.look, moment, yaw, pitch, r.current.wide ? r.wideFactor : 1.0);
            into.late = &r.late;
            into.keep = false;
            drawBatches(r, commands, into);
        }

        void drawBatches(Renderer &r, SDL_GPUCommandBuffer *commands, const DrawInto &into)
        {
            const bool fresh = !into.keep;
            SDL_GPUTexture *previous = into.previous;
            SDL_GPUColorTargetInfo colorTarget{};
            colorTarget.texture = into.msaaColor != nullptr ? into.msaaColor : into.color;
            colorTarget.load_op = fresh ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            colorTarget.clear_color = SDL_FColor{0, 0, 0, 1};
            colorTarget.store_op = SDL_GPU_STOREOP_STORE;
            if (into.msaaColor != nullptr) // kept multisampled for the next use, resolved into the target shown and read back
            {
                colorTarget.store_op = SDL_GPU_STOREOP_RESOLVE_AND_STORE;
                colorTarget.resolve_texture = into.color;
            }
            SDL_GPUDepthStencilTargetInfo depthTarget{};
            depthTarget.texture = into.depth;
            depthTarget.load_op = fresh ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            depthTarget.clear_depth = 0.0f;
            depthTarget.store_op = SDL_GPU_STOREOP_STORE;
            depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
            depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
            SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(commands, &colorTarget, 1, &depthTarget);
            const float s = static_cast<float>(r.scale);
            const float across = static_cast<float>(r.targetWidth) / 640.0f; // render pixels per frame pixel across
            SDL_GPUViewport viewport{0, 0, static_cast<float>(r.targetWidth), static_cast<float>(r.targetHeight), 0.0f, 1.0f};
            SDL_SetGPUViewport(pass, &viewport);
            SDL_GPUBuffer *boundVertices = nullptr;
            if (into.stripVertices != nullptr)
            {
                const SDL_GPUBufferBinding binding{r.stripRunner.indices(), 0};
                SDL_BindGPUIndexBuffer(pass, &binding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            }
            SDL_GPUGraphicsPipeline *bound = nullptr;
            for (const Batch &batch : r.current.batches)
            {
                const DrawState &st = batch.state;
                SDL_GPUBuffer *vertices = batch.strips ? into.stripVertices : into.vertices;
                if (vertices == nullptr)
                    continue;
                if (vertices != boundVertices)
                {
                    SDL_GPUBuffer *before = into.moment < 1.0f ? (batch.strips ? into.stripsBefore : into.before) : vertices;
                    const SDL_GPUBufferBinding bindings[2] = {{vertices, 0}, {before != nullptr ? before : vertices, 0}};
                    SDL_BindGPUVertexBuffers(pass, 0, bindings, 2);
                    boundVertices = vertices;
                }
                SDL_GPUGraphicsPipeline *pipeline = pipelineFor(r, st);
                if (pipeline == nullptr)
                    continue;
                if (pipeline != bound)
                {
                    SDL_BindGPUGraphicsPipeline(pass, pipeline);
                    bound = pipeline;
                }
                // Across a widened frame the HUD keeps its own proportions: drawn 1 / k as wide, in the middle (its frame x 0
                // put on a whole render pixel, so its 1x pixel grid stays whole and text stays sharp). Everything else fills
                // the width.
                float xScale = 1.0f, xOffset = 0.0f, yOffset = 0.0f;
                if (r.targetsWide && st.hud)
                {
                    xScale = 1.0f / r.wideFactor;
                    xOffset = std::round(320.0f * (1.0f - xScale) * across) / across;
                }
                if (into.late != nullptr && st.late == LateLabel) // by whole render pixels, so that its text stays as sharp
                {
                    xOffset += std::round(into.late->labelX * xScale * across) / across;
                    yOffset = std::round(into.late->labelY * s) / s;
                }
                VertexParams vertexParams{xScale, xOffset, r.targetsWide && st.hud == 2 ? 1.0f : 0.0f, into.moment};
                vertexParams.yOffset = yOffset;
                if (into.late != nullptr && st.late == LateSky)
                {
                    vertexParams.late = 2.0f;
                    vertexParams.shiftS = st.textured ? into.late->skyTurn : 0.0f;
                    vertexParams.shiftY = st.textured ? into.late->skyPictures : into.late->skyBands;
                }
                else if (into.late != nullptr && into.late->moves && (st.late == LateWorld || st.late == LatePlayer))
                {
                    vertexParams.late = 1.0f;
                    std::memcpy(vertexParams.turn, st.late == LatePlayer ? into.late->player : into.late->world, sizeof(vertexParams.turn));
                }
                SDL_PushGPUVertexUniformData(commands, 0, &vertexParams, sizeof(vertexParams));
                // The GS's scissor in 1x pixels, inclusive.
                const int scale = static_cast<int>(r.scale);
                // (a scissor across the whole frame stays across the whole target)
                const bool fullWidth = st.scissor[0] == 0 && st.scissor[1] >= 639;
                const int x0 = fullWidth ? 0 : static_cast<int>(std::round((st.scissor[0] * xScale + xOffset) * across)), y0 = st.scissor[2] * scale;
                const int x1 = fullWidth ? static_cast<int>(r.targetWidth)
                                         : std::min(static_cast<int>(std::round(((st.scissor[1] + 1) * xScale + xOffset) * across)),
                                                    static_cast<int>(r.targetWidth));
                const int y1 = std::min((st.scissor[3] + 1) * scale, static_cast<int>(r.targetHeight));
                SDL_Rect scissor{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
                SDL_SetGPUScissor(pass, &scissor);
                // the FIX modes' colour factor, and the alpha byte kept (pipelineFor)
                const float f = st.blend == BlendMixFix || st.blend == BlendAddFix ? std::min(1.0f, st.fixAlpha / 128.0f) : 0.0f;
                SDL_SetGPUBlendConstants(pass, SDL_FColor{f, f, f, 128.0f / 255.0f});
                SDL_GPUTexture *texture = r.white;
                uint32_t texRect[4] = {0, 0, 1, 1};
                bool holes = false;
                uint32_t levels = 0; // 0: no mip levels, filtered as the GS does
                if (st.textured && st.texture == kPreviousFrame)
                {
                    texture = previous;
                    texRect[2] = r.targetWidth;
                    texRect[3] = r.targetHeight;
                }
                else if (st.textured)
                {
                    auto found = r.textures.find(st.texture);
                    if (found != r.textures.end())
                    {
                        texture = found->second.texture;
                        found->second.lastUsed = r.framesDrawn;
                        texRect[0] = found->second.x;
                        texRect[1] = found->second.y;
                        texRect[2] = found->second.width;
                        texRect[3] = found->second.height;
                        levels = found->second.levels;
                        holes = found->second.holes;
                    }
                }
                SDL_GPUTextureSamplerBinding sampler{texture, r.sampler};
                SDL_BindGPUFragmentSamplers(pass, 0, &sampler, 1);
                DrawParams params{};
                params.flags = (st.textured ? 1u : 0u) | (st.tcc ? 2u : 0u) | (st.fog ? 4u : 0u) | (st.linear ? 8u : 0u) |
                               (static_cast<uint32_t>(st.snap & 3) << 4) | (static_cast<uint32_t>(st.tfx) << 8) |
                               (static_cast<uint32_t>(st.wms & 3) << 12) | (static_cast<uint32_t>(st.wmt & 3) << 14) |
                               (r.filter2d << 16) | (holes && st.blend == BlendNone && st.alphaTest != 1 ? 1u << 18 : 0u) | (std::min(r.msaa, 8u) << 19);
                params.alphaTest = st.alphaTest;
                params.alphaRef = static_cast<float>(st.alphaRef);
                params.scale = s;
                params.snapX[0] = across * xScale;
                params.snapX[1] = across * xOffset;
                params.snapX[2] = s * yOffset;
                for (int i = 0; i < 4; ++i)
                {
                    params.region[i] = st.region[i];
                    params.texRect[i] = texRect[i];
                }
                params.mip[0] = levels > 0 ? r.anisotropy : 1u;
                params.mip[1] = std::max(levels, 1u);
                params.fogColor[0] = static_cast<float>(st.fogColor & 0xFF) / 255.0f;
                params.fogColor[1] = static_cast<float>((st.fogColor >> 8) & 0xFF) / 255.0f;
                params.fogColor[2] = static_cast<float>((st.fogColor >> 16) & 0xFF) / 255.0f;
                params.fogColor[3] = 1.0f;
                SDL_PushGPUFragmentUniformData(commands, 0, &params, sizeof(params));
                if (batch.strips) // the triangles of put-off strips (render_gs.h, FrameStrip)
                    SDL_DrawGPUIndexedPrimitives(pass, batch.count * 3u, 1, batch.first * 3u, 0, 0);
                else
                    SDL_DrawGPUPrimitives(pass, batch.count, 1, batch.first, 0);
            }
            SDL_EndGPURenderPass(pass);
        }

        // A colour target downloaded into a new transfer buffer (recorded in this command buffer's order); null when none could
        // be made.
        SDL_GPUTransferBuffer *download(Renderer &r, SDL_GPUCommandBuffer *commands, SDL_GPUTexture *texture, uint32_t w, uint32_t h)
        {
            SDL_GPUTransferBufferCreateInfo info{};
            info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
            info.size = w * h * 4u;
            SDL_GPUTransferBuffer *buffer = SDL_CreateGPUTransferBuffer(r.device, &info);
            if (buffer == nullptr)
                return nullptr;
            SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
            SDL_GPUTextureRegion region{};
            region.texture = texture;
            region.w = w;
            region.h = h;
            region.d = 1;
            SDL_GPUTextureTransferInfo destination{};
            destination.transfer_buffer = buffer;
            destination.pixels_per_row = w;
            destination.rows_per_layer = h;
            SDL_DownloadFromGPUTexture(copy, &region, &destination);
            SDL_EndGPUCopyPass(copy);
            return buffer;
        }

        // requestShot: the frame just drawn, downloaded into a transfer buffer (recorded in this command buffer, after the draw),
        // and with it, as <name>-between.ppm, the picture halfway to it from the frame before when there is one
        // (MMPC_SHOT_MOMENT: another moment between the two, 0 to 1).
        void recordShot(Renderer &r, SDL_GPUCommandBuffer *commands, std::string &path)
        {
            if (r.shotBuffer != nullptr) // one at a time; this one goes with the next frame
                return;
            static const float s_moment = [] {
                const char *v = std::getenv("MMPC_SHOT_MOMENT");
                return v != nullptr ? std::clamp(static_cast<float>(std::atof(v)), 0.0f, 1.0f) : 0.5f;
            }();
            const uint32_t w = r.targetWidth, h = r.targetHeight;
            r.shotBuffer = download(r, commands, r.colors[r.target], w, h);
            if (r.shotBuffer == nullptr)
                return;
            if (r.betweenReady)
            {
                drawBetween(r, commands, s_moment);
                r.betweenShotBuffer = download(r, commands, r.betweenColor, w, h);
            }
            r.shotWidth = w;
            r.shotHeight = h;
            r.shotPath = std::move(path);
            path.clear();
        }

        // A downloaded picture as a binary PPM; the buffer is released.
        void writePicture(Renderer &r, SDL_GPUTransferBuffer *&buffer, const std::string &path)
        {
            const auto *pixels = static_cast<const uint8_t *>(SDL_MapGPUTransferBuffer(r.device, buffer, false));
            if (pixels != nullptr)
            {
                std::ofstream file(path, std::ios::binary);
                file << "P6\n" << r.shotWidth << " " << r.shotHeight << "\n255\n";
                std::vector<uint8_t> row(static_cast<size_t>(r.shotWidth) * 3u);
                for (uint32_t y = 0; y < r.shotHeight; ++y)
                {
                    const uint8_t *in = pixels + static_cast<size_t>(y) * r.shotWidth * 4u;
                    for (uint32_t x = 0; x < r.shotWidth; ++x)
                        std::memcpy(&row[x * 3u], in + x * 4u, 3);
                    file.write(reinterpret_cast<const char *>(row.data()), static_cast<std::streamsize>(row.size()));
                }
                SDL_UnmapGPUTransferBuffer(r.device, buffer);
                std::cerr << "[render] shot " << path << (file.good() ? "" : " could not be written") << std::endl;
            }
            SDL_ReleaseGPUTransferBuffer(r.device, buffer);
            buffer = nullptr;
        }

        // The shot recorded at the last present, once the GPU is done.
        void writeShot(Renderer &r)
        {
            if (r.shotBuffer == nullptr)
                return;
            SDL_WaitForGPUIdle(r.device);
            writePicture(r, r.shotBuffer, r.shotPath);
            if (r.betweenShotBuffer != nullptr)
            {
                std::string path = r.shotPath;
                const size_t dot = path.rfind('.');
                path.insert(dot == std::string::npos ? path.size() : dot, "-between");
                writePicture(r, r.betweenShotBuffer, path);
            }
        }

        // Fits a picture of the given aspect (4:3 unless widened) into the swapchain image.
        void fit(uint32_t width, uint32_t height, Uint32 &x, Uint32 &y, Uint32 &w, Uint32 &h, float aspect = 4.0f / 3.0f)
        {
            float dw = static_cast<float>(width), dh = dw / aspect;
            if (dh > static_cast<float>(height))
            {
                dh = static_cast<float>(height);
                dw = dh * aspect;
            }
            w = static_cast<Uint32>(dw);
            h = static_cast<Uint32>(dh);
            x = (width - w) / 2u;
            y = (height - h) / 2u;
        }

        // The frames to draw now, oldest first, with the textures that came since the last call and a shot asked for while no frame
        // was waiting (`shot`). Once a game frame (rate 0) that is every frame finished; on a clock of its own, a frame once the
        // moment to be shown is past the one before it (r.from and r.to follow).
        // One lock for all: a shot asked for after the frames are taken here waits for the next call, which records it before
        // drawing anything newer, so it gets the last of these frames. Taking it under a lock of its own let a shot asked for
        // in between be recorded before these frames were drawn, from the frame before them (b01_near differed run to run).
        void takeFrames(Renderer &r, std::vector<Frame> &frames, std::unordered_map<uint64_t, TextureImage> &newTextures,
                        std::string &shot)
        {
            std::lock_guard<std::mutex> lock(r.mutex);
            while (!r.ready.empty() && (r.rate == 0.0 || r.moment > r.to))
            {
                frames.push_back(std::move(r.ready.front()));
                r.ready.pop_front();
                if (r.rate == 0.0)
                    continue;
                const Frame &frame = frames.back();
                const double period = 1.0 / EeScheduler::vsyncRate(), place = r.clock.place(frame.tick, frame.blank, frame.made);
                r.from = place > r.to && place - r.to < 3.5 * period ? r.to : place - period;
                r.to = place;
            }
            if (!frames.empty())
            {
                newTextures.swap(r.pendingTextures);
                r.pendingTexels = 0;
            }
            shot.swap(r.shotNow);
        }

        // How long a texture stays on the GPU unused: 600 frames for an atlas cell, 60 for a texture of its own (large, mostly
        // a movie's pictures, each used for one field; far more frames than the GPU has in flight).
        bool unusedForLong(const Renderer &r, const GpuTexture &t)
        {
            return r.framesDrawn - t.lastUsed > (t.cellClass < 0 ? 60u : 600u);
        }

        // The textures the GS had forgotten by the frame in r.current, which no later frame draws with without sending them again:
        // let go, unless a frame used them in between. When the next frame takes its place, since until then its pictures use them.
        void letGoForgotten(Renderer &r)
        {
            for (uint64_t key : r.current.forgotten)
            {
                auto it = r.textures.find(key);
                if (it == r.textures.end() || !it->second.proposed)
                    continue;
                if (unusedForLong(r, it->second))
                {
                    release(r, it->second);
                    r.textures.erase(it);
                }
                else
                    it->second.proposed = false;
            }
            r.current.forgotten.clear();
        }

        // Takes the frame in r.current to the GPU (the textures of all the frames taken go with the first) and draws it into its
        // own target, or with `owed` leaves that for after the present (drawOwed). Textures unused for long are offered to the GS
        // to forget (letGoForgotten).
        void updateNative(Renderer &r, SDL_GPUCommandBuffer *commands, std::unordered_map<uint64_t, TextureImage> &newTextures, bool owed)
        {
            ++r.framesDrawn;
            r.drawnFrames.fetch_add(1, std::memory_order_relaxed);
            r.betweenReady = r.rate != 0.0 && !r.betweenFailed && r.current.between;
            r.stripsReady = r.current.stripTriangles != 0 && r.stripRunner.record(commands, r.current, r.betweenReady);
            if (!r.stripsReady && r.current.stripTriangles != 0)
            {
                // no buffer for them (the GPU's memory is full): this frame's worked out here, and from now on by the programs
                std::cerr << "[render] geometry: the strips could not be worked out on the GPU (" << SDL_GetError() << "), back to the CPU" << std::endl;
                r.putOff.store(false, std::memory_order_release);
                StripArrays arrays;
                geometry::workOutOnCpu(r.current, r.between, arrays);
                Frame plain;
                flatten(r.current, arrays, plain);
                r.current.vertices = std::move(plain.vertices);
                r.current.betweenVertices = std::move(plain.betweenVertices);
                r.current.batches = std::move(plain.batches);
            }
            upload(r, commands, newTextures);
            newTextures.clear();
            r.mainOwed = owed && r.betweenReady && r.current.shot.empty();
            if (!r.mainOwed)
                drawFrame(r, commands);
            if (!r.current.shot.empty())
            {
                recordShot(r, commands, r.current.shot);
            }
            if (r.framesDrawn % 30u == 0u)
            {
                std::vector<uint64_t> offer;
                for (auto &entry : r.textures)
                    if (!entry.second.proposed && unusedForLong(r, entry.second))
                    {
                        entry.second.proposed = true;
                        offer.push_back(entry.first);
                    }
                if (!offer.empty())
                {
                    std::lock_guard<std::mutex> lock(r.mutex);
                    r.proposed.insert(r.proposed.end(), offer.begin(), offer.end());
                }
            }
        }

        // Whether a frame draws with the picture of the frame before it.
        bool readsPrevious(const Frame &frame)
        {
            return std::any_of(frame.batches.begin(), frame.batches.end(),
                               [](const Batch &b) { return b.state.textured && b.state.texture == kPreviousFrame; });
        }

        // Before `next` takes the place of the frame in r.current: the two targets as it needs them. Most frames that have pictures of
        // their own draw everything anew. The others (a talk overlay, a menu, a movie) may read the frame before or leave parts
        // of their buffer as the frame before that left it, so then that frame is drawn if it was not, and drawn in the other
        // target as well when that one was not: it stands in for the one before it, whose vertices are gone.
        void settleTargets(Renderer &r, SDL_GPUCommandBuffer *commands, const Frame &next)
        {
            if (r.framesDrawn == 0 || (next.between && !readsPrevious(next)))
                return;
            if (r.mainOwed)
            {
                r.mainOwed = false;
                drawFrame(r, commands);
            }
            if (r.targetFrame[r.target] == r.framesDrawn && r.targetFrame[r.target ^ 1] + 1 < r.framesDrawn)
                drawFrame(r, commands);
        }

        // After a present (ps2x::host::setAfterPresent): the frame whose first picture that was goes into its own target, if the next
        // is likely to read it. Not before: the present would wait for the GPU to draw both.
        void drawOwed(void *user)
        {
            Renderer &r = *static_cast<Renderer *>(user);
            if (!r.mainOwed || !readsPrevious(r.current))
                return;
            const auto start = std::chrono::steady_clock::now();
            SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(r.device);
            if (commands == nullptr)
                return; // drawn when it is needed
            r.mainOwed = false;
            drawFrame(r, commands);
            SDL_SubmitGPUCommandBuffer(commands);
            r.drawSeconds += secondsSince(start);
        }

        // One picture into the area (x, y, w, h) of the swapchain image, at 4:3: the native render target or the emulated frame.
        void show(Renderer &r, SDL_GPUCommandBuffer *commands, SDL_GPUTexture *swapchain, uint32_t x, uint32_t y, uint32_t w,
                  uint32_t h, bool native, const ps2x::host::EmulatedFrame &emulated, bool clear)
        {
            SDL_GPUBlitInfo blit{};
            const float aspect = native && r.targetsWide ? 4.0f / 3.0f * r.wideFactor : 4.0f / 3.0f;
            fit(w, h, blit.destination.x, blit.destination.y, blit.destination.w, blit.destination.h, aspect);
            blit.destination.x += x;
            blit.destination.y += y;
            blit.destination.texture = swapchain;
            blit.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            blit.clear_color = SDL_FColor{0, 0, 0, 1};
            if (native)
            {
                blit.source.texture = r.smaaShown ? r.smaaOut : r.showingBetween ? r.betweenColor : r.colors[r.target];
                blit.source.w = r.targetWidth;
                blit.source.h = r.targetHeight;
                blit.filter = SDL_GPU_FILTER_LINEAR;
            }
            else
            {
                if (emulated.texture == nullptr) // none yet: black
                {
                    if (clear)
                    {
                        SDL_GPUColorTargetInfo target{};
                        target.texture = swapchain;
                        target.load_op = SDL_GPU_LOADOP_CLEAR;
                        target.clear_color = SDL_FColor{0, 0, 0, 1};
                        target.store_op = SDL_GPU_STOREOP_STORE;
                        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(commands, &target, 1, nullptr));
                    }
                    return;
                }
                blit.source.texture = emulated.texture;
                blit.source.w = static_cast<Uint32>(emulated.sourceWidth);
                blit.source.h = static_cast<Uint32>(emulated.sourceHeight);
                blit.filter = SDL_GPU_FILTER_NEAREST;
            }
            SDL_BlitGPUTexture(commands, &blit);
        }

        // MMPC_FRAME_PACING=1: every 2 s, how evenly the window thread presents (the gaps between its presents, and those more than
        // a quarter off what they should be), what a present costs it, and with a clock of its own how evenly the pictures go along
        // the game's timeline and how far behind it. To judge pacing on a variable refresh display, which shows each picture when
        // it is presented.
        void notePacing(Renderer &r)
        {
            static const bool on = [] {
                const char *v = std::getenv("MMPC_FRAME_PACING");
                return v != nullptr && v[0] == '1';
            }();
            if (!on)
                return;
            static double last = 0.0, windowStart = 0.0, lastMoment = 0.0, squaresOfSteps = 0.0;
            static std::vector<double> gaps;
            static uint64_t lastTick = 0, windowStartTick = 0;
            const double now = secondsAt(std::chrono::steady_clock::now()), wanted = r.rate != 0.0 ? 1.0 / r.rate : 1.0 / EeScheduler::vsyncRate();
            const uint64_t tick = r.runtime != nullptr ? ps2_syscalls::GetCurrentVSyncTick(r.runtime) : 0u;
            const double shown = r.rate != 0.0 ? std::clamp(r.moment, r.from, r.to) : 0.0;
            if (last != 0.0)
            {
                const double gap = now - last;
                gaps.push_back(gap);
                squaresOfSteps += (shown - lastMoment - gap) * (shown - lastMoment - gap);
                // a late one: whether the game's vertical blank came late (one blank in the gap) or a present was missed
                if (r.rate == 0.0 && gap > wanted + 0.006)
                    std::cerr << "[pacing] " << gap * 1000.0 << " ms gap, " << (tick - lastTick) << " vertical blank(s) in it, at blank " << tick << std::endl;
            }
            else
                windowStart = now, windowStartTick = tick;
            last = now;
            lastTick = tick;
            lastMoment = shown;
            if (now - windowStart < 2.0 || gaps.empty())
                return;
            double sum = 0.0, squares = 0.0, low = 1e9, high = 0.0;
            uint32_t early = 0, late = 0;
            for (const double g : gaps)
            {
                sum += g;
                squares += g * g;
                low = std::min(low, g);
                high = std::max(high, g);
                early += g < 0.75 * wanted ? 1u : 0u;
                late += g > 1.25 * wanted ? 1u : 0u;
            }
            const double n = static_cast<double>(gaps.size()), mean = sum / n;
            std::cerr << "[pacing] " << gaps.size() << " presents (" << n / sum << " a second), gap " << mean * 1000.0 << " ms on average (deviation "
                      << std::sqrt(std::max(0.0, squares / n - mean * mean)) * 1000.0 << ", " << low * 1000.0 << " to " << high * 1000.0 << "), " << early
                      << " early, " << late << " late; " << r.drawSeconds * 1000.0 / n << " ms each on the window thread (" << r.drawWorst * 1000.0
                      << " worst); " << static_cast<double>(tick - windowStartTick) / (now - windowStart) << " vertical blanks a second";
            if (r.rate != 0.0)
                std::cerr << "; " << r.picturesDrawn << " between two frames, " << r.picturesHeld << " waited for the next, steps along the game off by "
                          << std::sqrt(squaresOfSteps / n) * 1000.0 << " ms, " << r.clock.delay() * 1000.0 << " ms behind it";
            std::cerr << std::endl;
            r.picturesDrawn = r.picturesHeld = 0;
            r.drawSeconds = r.drawWorst = 0.0;
            squaresOfSteps = 0.0;
            gaps.clear();
            windowStart = now;
            windowStartTick = tick;
        }

        // MMPC_FRAME_PACING=1, while the mouse looks around: every 2 s, how evenly the camera turned from picture to picture for a mouse
        // that goes at an even speed (MMPC_MOUSE_SPIN): how far off a straight line over time the pictures were, with the mouse's
        // newest movement in them and without, and how much of that movement a picture had on average.
        void noteTurn(const LateLook &late)
        {
            static const bool on = [] {
                const char *v = std::getenv("MMPC_FRAME_PACING");
                return v != nullptr && v[0] == '1';
            }();
            if (!on)
                return;
            struct Turn
            {
                double at, with, without;
            };
            static std::vector<Turn> turns;
            static double ahead = 0.0;
            Turn turn{secondsAt(std::chrono::steady_clock::now()), late.way, late.wayBefore};
            if (!turns.empty()) // a whole turn does not start over
            {
                turn.with = turns.back().with + look::wrapped(turn.with - turns.back().with);
                turn.without = turns.back().without + look::wrapped(turn.without - turns.back().without);
            }
            turns.push_back(turn);
            ahead += std::fabs(late.yaw);
            if (turn.at - turns.front().at < 2.0)
                return;
            constexpr double kDegrees = 57.29577951308232;
            const double n = static_cast<double>(turns.size());
            const auto off = [&](double Turn::*angle, double &speed) {
                double t = 0.0, a = 0.0, tt = 0.0, ta = 0.0, squares = 0.0;
                for (const Turn &one : turns)
                    t += one.at / n, a += one.*angle / n;
                for (const Turn &one : turns)
                    tt += (one.at - t) * (one.at - t), ta += (one.at - t) * (one.*angle - a);
                speed = ta / tt;
                for (const Turn &one : turns)
                {
                    const double by = one.*angle - a - speed * (one.at - t);
                    squares += by * by;
                }
                return std::sqrt(squares / n) * kDegrees;
            };
            double speed = 0.0, speedWithout = 0.0;
            const double with = off(&Turn::with, speed), without = off(&Turn::without, speedWithout);
            std::cerr << "[pacing] looking around: " << turns.size() << " pictures, " << speed * kDegrees << " degrees a second, off an even turn by " << with
                      << " degrees (" << without << " without the newest movement), which was " << ahead / n * kDegrees << " degrees" << std::endl;
            turns.clear();
            ahead = 0.0;
        }

        // How many pictures a second to show (frame_rate, port::enhance::pictureRate), 0 for one a game frame: a number as asked;
        // auto by the display. Said when it changes.
        double wantedRate(Renderer &r)
        {
            if (!r.between || r.betweenFailed)
                return 0.0;
            // MMPC_DISPLAY_HZ=<rate>[:<presents>]: the display's rate taken as that (tests of a 60 Hz display on a faster one),
            // for the first <presents> presents only when given (then the display's own: a window moved to a faster one)
            static float s_forced = -1.0f;
            static uint64_t s_forcedFor = ~0ull, s_presents = 0;
            static const bool s_read = [] {
                if (const char *v = std::getenv("MMPC_DISPLAY_HZ"))
                {
                    s_forced = static_cast<float>(std::atof(v));
                    if (const char *colon = std::strchr(v, ':'))
                        s_forcedFor = std::strtoull(colon + 1, nullptr, 10);
                }
                return true;
            }();
            (void)s_read;
            const double hz = s_forced >= 0.0f && s_presents++ < s_forcedFor ? s_forced : ps2x::host::monitorRefreshRate();
            static DisplaySync s_sync;
            if (port::enhance::rateByDisplay() && r.rate != 0.0 && hz > 0.0)
                s_sync.step(hz, r.rate, secondsAt(std::chrono::steady_clock::now()));
            const double rate = port::enhance::pictureRate(hz, s_sync.keepsOwnRhythm());
            static double s_said = -1.0, s_saidHz = -1.0;
            if (rate != s_said || hz != s_saidHz)
            {
                s_said = rate, s_saidHz = hz;
                std::cerr << "[render] frame rate: the display runs at " << hz << " Hz, ";
                if (rate == 0.0)
                    std::cerr << "one picture a game frame" << std::endl;
                else
                    std::cerr << rate << " pictures a second" << std::endl;
            }
            return rate;
        }

        void present(void *user, SDL_GPUCommandBuffer *commands, SDL_GPUTexture *swapchain, uint32_t width, uint32_t height,
                     const ps2x::host::EmulatedFrame &emulated)
        {
            Renderer &r = *static_cast<Renderer *>(user);
            mmpc_crash::testPoint("window");
            const auto start = std::chrono::steady_clock::now();
            bool gpu = initGpu(r);
            if (gpu)
            {
                stepGeometry(r);
                writeShot(r);
            }
            std::unordered_map<uint64_t, TextureImage> newTextures;
            // The pictures are drawn in a command buffer of their own, sent off before anything else goes into the host's. A busy frame
            // takes thousands of texture bindings, and SDL's Direct3D 12 backend moves to new descriptor heaps (2048 samplers each)
            // only once the old one is full, not when what is bound next no longer fits: SMAA, which binds two and three at once,
            // then wrote past its end and the driver crashed.
            SDL_GPUCommandBuffer *const own = gpu ? SDL_AcquireGPUCommandBuffer(r.device) : nullptr;
            SDL_GPUCommandBuffer *const scene = own != nullptr ? own : commands;
            std::vector<Frame> frames;
            std::string now; // a shot of the frame drawn before: downloaded before a new frame is drawn over it
            if (gpu)
            {
                const double rate = wantedRate(r);
                if (rate != r.rate)
                {
                    if (r.rate == 0.0)
                        r.clock = PictureClock{}, r.from = r.to = 0.0;
                    r.rate = rate;
                    r.betweenReady = false; // until the next frame
                    ps2x::host::setPresentInterval(std::chrono::nanoseconds(rate != 0.0 ? static_cast<int64_t>(1.0e9 / rate) : 0));
                    r.betweenShown.store(rate != 0.0, std::memory_order_relaxed); // the render thread follows at its next frame end (betweenFrameEnd)
                }
                if (r.rate != 0.0)
                {
                    r.clock.setPeriod(1.0 / EeScheduler::vsyncRate());
                    r.due = secondsAt(ps2x::host::presentDue());
                    r.moment = r.clock.moment(r.due);
                }
                takeFrames(r, frames, newTextures, now);
                if (r.mainOwed && !now.empty())
                {
                    r.mainOwed = false;
                    drawFrame(r, scene);
                }
                r.picturesHeld += r.rate != 0.0 && frames.empty() && r.moment > r.to ? 1u : 0u;
            }
            notePacing(r);
            // the targets: made at first use, and again when the window asks for another scale or a frame for another width
            // (widened city frames, MMPC_WIDESCREEN)
            const auto targetsFor = [&](const Frame &frame) {
                const bool wide = frame.wide && r.wideFactor != 1.0f;
                Uint32 x, y, w, h;
                fit(r.mode == Mode::Split ? width - width / 2u : width, height, x, y, w, h,
                    wide ? 4.0f / 3.0f * r.wideFactor : 4.0f / 3.0f);
                const uint32_t wanted = r.autoScale ? scaleFor(h) : r.scale;
                if (r.colors[0] == nullptr || wanted != r.scale || wide != r.targetsWide)
                {
                    r.scale = wanted;
                    r.targetsWide = wide;
                    return makeTargets(r);
                }
                return true;
            };
            if (gpu)
            {
                if (!now.empty())
                    recordShot(r, scene, now);
                if (frames.empty())
                    gpu = targetsFor(r.current);
                // every frame taken, in order; the last is shown
                for (size_t index = 0; index < frames.size(); ++index)
                {
                    Frame &frame = frames[index];
                    settleTargets(r, scene, frame);
                    // the frame drawn before is done with (its vertices went to the GPU): its arrays back to the render thread
                    if (r.current.vertices.capacity() != 0)
                    {
                        std::lock_guard<std::mutex> lock(r.mutex);
                        if (r.spareArrays.size() < 2)
                            r.spareArrays.push_back(
                                {std::move(r.current.vertices), std::move(r.current.batches), std::move(r.current.betweenVertices)});
                    }
                    giveBlocksBack(r, r.current); // its strips went to the GPU as well
                    letGoForgotten(r);
                    r.current = std::move(frame);
                    gpu = targetsFor(r.current);
                    if (!gpu)
                        break;
                    updateNative(r, scene, newTextures, index + 1 < frames.size() || r.moment < r.to || r.current.look.now.on);
                }
            }
            // the picture this present shows: one on the way to the frame, or the frame itself once its moment has come
            // (while the mouse looks around, always one of its own: it is turned)
            r.showingBetween = gpu && r.rate != 0.0 && r.betweenReady && (r.moment < r.to || r.current.look.now.on);
            if (r.showingBetween)
            {
                ps2x::host::pollMouse(); // as late as can be
                drawBetween(r, scene, static_cast<float>(std::clamp((r.moment - r.from) / (r.to - r.from), 0.0, 1.0)));
                ++r.picturesDrawn;
                if (r.current.look.now.on)
                    noteTurn(r.late);
            }
            else if (gpu && r.mainOwed)
            {
                r.mainOwed = false;
                drawFrame(r, scene);
            }
            if (own != nullptr)
                SDL_SubmitGPUCommandBuffer(own);
            if (gpu && r.smaa)
                smaaApply(r, commands, r.showingBetween ? r.betweenColor : r.colors[r.target]);
            if (r.mode == Mode::Split && gpu)
            {
                // emulated on the left, native on the right, each fitted at 4:3 into its half
                show(r, commands, swapchain, 0, 0, width / 2u, height, false, emulated, true);
                show(r, commands, swapchain, width / 2u, 0, width - width / 2u, height, true, emulated, false);
                return;
            }
            // The GPU side failed: the emulated GS draws from here on, and its picture is shown
            if (r.gpuFailed && r.mode == Mode::Native && !ps2x::host::frameWanted())
            {
                std::cerr << "[render] the native renderer cannot draw here: the emulated picture is shown instead" << std::endl;
                ps2xFrameSkipSetAlways(false);
                ps2x::host::setFrameWanted(true);
            }
            const bool native = gpu && (r.mode == Mode::Native || r.showNative);
            show(r, commands, swapchain, 0, 0, width, height, native, emulated, true);
            const double seconds = secondsSince(start);
            r.drawSeconds += seconds;
            r.drawWorst = std::max(r.drawWorst, seconds);
        }
    }

    bool extrasWanted() { return renderer().mode != Mode::Off; }

    void takeExtras(uint32_t tagAddress)
    {
        Renderer &r = renderer();
        if (r.mode == Mode::Off)
            return;
        const size_t before = r.pendingExtras.size();
        ListCopy copy;
        copy.meshes = meshesFor(r);
        walkChain(r.runtime->memory().getRDRAM(), tagAddress, true, r.pendingExtras, copy);
        r.pendingHidden += copy.hidden;
        s_extrasTakenBytes.fetch_add(r.pendingExtras.size() - before, std::memory_order_relaxed);
        static const bool s_stats = [] {
            const char *v = std::getenv("MMPC_EXTRAS_STATS");
            return v != nullptr && v[0] == '1';
        }();
        if (s_stats && s_extrasTaken.fetch_add(1, std::memory_order_relaxed) % 1000u == 999u)
            std::cerr << "[render] extras: " << s_extrasTaken.load() << " batches taken (" << s_extrasTakenBytes.load() / s_extrasTaken.load()
                      << " bytes each), " << s_extrasSpliced.load() << " frames spliced" << std::endl;
    }

    void requestShot(const std::string &path)
    {
        Renderer &r = renderer();
        if (r.mode == Mode::Off)
            return;
        // in order with the transfers (game thread): the shot is of the frame completed last, the one the emulated GS has
        // drawn by now (MMPC_SHOT_VRAM at the same shot), whichever frame the render thread is on
        Work item = newWork(r, Work::Kind::Shot);
        item.shot = path;
        queueWork(r, std::move(item));
    }

    void install(PS2Runtime &runtime)
    {
        const char *value = std::getenv("MMPC_RENDERER");
        if (value == nullptr)
            return;
        Renderer &r = renderer();
        if (std::strcmp(value, "native") == 0)
            r.mode = Mode::Native;
        else if (std::strcmp(value, "side") == 0)
            r.mode = Mode::Side;
        else if (std::strcmp(value, "split") == 0)
            r.mode = Mode::Split;
        else
            return;
        r.runtime = &runtime;
        r.wideFactor = port::enhance::widescreen();
        if (const char *scale = std::getenv("MMPC_RENDER_SCALE"); scale != nullptr && std::strcmp(scale, "auto") != 0)
        {
            r.scale = static_cast<uint32_t>(std::clamp(std::atoi(scale), 1, 8));
            r.autoScale = false;
        }
        if (const char *msaa = std::getenv("MMPC_RENDER_MSAA"))
            r.msaa = static_cast<uint32_t>(std::clamp(std::atoi(msaa), 1, 8));
        if (const char *aniso = std::getenv("MMPC_RENDER_ANISO"))
        {
            const int n = std::atoi(aniso);
            r.anisotropy = n >= 16 ? 16u : n >= 8 ? 8u : n >= 4 ? 4u : n >= 2 ? 2u : 1u;
        }
        // MMPC_RENDER_SMAA=1 (settings `smaa = on`): SMAA 1x on the picture shown (not on the render targets, nor the shots).
        if (const char *smaa = std::getenv("MMPC_RENDER_SMAA"))
            r.smaa = smaa[0] == '1';
        if (const char *filter = std::getenv("MMPC_RENDER_FILTER_2D"))
            r.filter2d = std::strcmp(filter, "smooth") == 0 ? 1u : std::strcmp(filter, "ps2") == 0 ? 2u : 0u;
        // MMPC_RENDER_GEOMETRY: where the model strips are worked out (initGeometry); cpu, and not chosen, as before.
        r.geometry = Renderer::Geometry::Cpu;
        if (const char *where = std::getenv("MMPC_RENDER_GEOMETRY"))
        {
            const std::string way = where;
            r.geometry = way == "auto" ? Renderer::Geometry::Auto
                         : way == "fast" ? Renderer::Geometry::Fast
                         : way == "compatible" ? Renderer::Geometry::Compatible
                                               : Renderer::Geometry::Cpu;
        }
        r.gs.setStripsWorkedOut(workOutForHash, &r);
        // MMPC_GS_THREAD=1: the GS model on a thread of its own; =inline: through the same stream on the render thread.
        // On a thread of its own by default (its frames matched the single thread's hash for hash, and it holds about 60 a
        // second at view distance 3, 2026-12-03); MMPC_GS_THREAD=0 or off keeps one render thread, inline the stream check.
        r.gsThread = 2;
        if (const char *split = std::getenv("MMPC_GS_THREAD"))
            r.gsThread = std::strcmp(split, "inline") == 0 ? 1 : (std::strcmp(split, "0") == 0 || std::strcmp(split, "off") == 0) ? 0 : 2;
        if (const char *stress = std::getenv("MMPC_GS_THREAD_STRESS"))
            r.gsStress = stress[0] == '1';
        // pictures between the game's frames (frame_rate): the in-between VIF1, paired with VIF1's output, and the GS model's vertices
        r.between = port::enhance::highRefresh();
        if (r.between)
        {
            if (const char *own = std::getenv("MMPC_BETWEEN_THREAD"); own != nullptr && own[0] == '0')
            {
                r.betweenOwnThread = false;
                r.betweenRuns.setRoom(1u << 17);
            }
            r.betweenVif.setOutput(&r.betweenRuns);
            r.betweenVif.setBetween(true);
            r.vif.pairWith(&r.betweenRuns);
            r.gs.setBetween(true);
        }
        if (r.gsThread != 0)
        {
            static StreamGsInput s_stream(r);
            if (r.between)
                s_stream.pairWith(&r.betweenRuns);
            r.stream = &s_stream;
            r.vif.setOutput(&s_stream);
            if (r.gsThread == 2)
                std::thread(gsThreadLoop, &r).detach();
            std::cerr << "[render] GS model " << (r.gsThread == 2 ? "on a thread of its own" : "fed through the stream on the render thread")
                      << (r.gsStress ? " (stress: a chunk an event, random waits)" : "") << " (MMPC_GS_THREAD)" << std::endl;
        }
        if (r.between && r.betweenOwnThread)
            std::thread(betweenThread, &r).detach();
        std::thread(renderThread, &r).detach();
        runtime.memory().setDmaStartObserver(onDmaStart, &r);
        ps2x::host::setReplacement(present, &r);
        ps2x::host::setAfterPresent(drawOwed, &r);
        // Native only: the emulated VU1 and GS draw nothing (frame skip on every frame: uploads, CLUT loads and register
        // writes still happen, so the GS state the renderer reads stays right). MMPC_RENDER_EMULATED=1 keeps them drawing.
        const char *emulated = std::getenv("MMPC_RENDER_EMULATED");
        // Its picture is never shown then, so the window loop need not take it from the GS and upload it.
        if (r.mode == Mode::Native && (emulated == nullptr || emulated[0] != '1'))
        {
            ps2xFrameSkipSetAlways(true);
            ps2x::host::setFrameWanted(false);
        }
        std::cerr << "[render] native renderer installed (" << value << ", scale " << (r.autoScale ? std::string("from the window") : std::to_string(r.scale))
                  << ")" << std::endl;
    }
}
