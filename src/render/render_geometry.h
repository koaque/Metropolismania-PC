#pragma once

// The renderer's geometry on the GPU (plan GG, docs/RENDERER.md): the VU1 programs' arithmetic done by compute shaders, bit for
// bit as the CPU does it (shaders/exact_float.hlsli), in one of two ways: "compatible" (whole-number arithmetic only) or
// "fast" (the card's float unit, its rounding corrected).
//
// The model programs' strips go there: the program puts a strip off (render_vu1.h StripJob), the GS model gives it its place in
// the frame (render_gs.h FrameStrip) without knowing which of its triangles draw, and when the frame is drawn StripRunner
// works out all of them at once into the vertex and index buffers the draws read. The terrain programs' quads and triangles
// go the same way (render_vu1.h FaceRun, render_gs.h FrameFaces), by a second shader into the same buffers.

#include "render_gs.h"

#include <cstddef>
#include <cstdint>
#include <unordered_map>

struct SDL_GPUBuffer;
struct SDL_GPUCommandBuffer;
struct SDL_GPUComputePipeline;
struct SDL_GPUDevice;
struct SDL_GPUTransferBuffer;

namespace mm::render::geometry
{
    enum class Way
    {
        Compatible,
        Fast,
    };
    const char *name(Way way);

    // A frame's strips worked out by one compute dispatch. One thread at a time uses a runner.
    class StripRunner
    {
    public:
        bool init(SDL_GPUDevice *device, Way way);
        bool ready() const { return m_pipeline != nullptr && m_facePipeline != nullptr; }

        // Into `commands`, before the render pass that draws them: the frame's strips uploaded and worked out into the buffers
        // below; `between` also makes the in-between picture's vertices. False (nothing drawable) when a buffer fails.
        bool record(SDL_GPUCommandBuffer *commands, const Frame &frame, bool between);
        SDL_GPUBuffer *vertices() const { return m_vertices.buffer; }
        SDL_GPUBuffer *indices() const { return m_indices.buffer; }
        SDL_GPUBuffer *betweenVertices() const { return m_between.buffer; }

        // For checks: the frame's strips worked out by themselves and read back; waits for the GPU.
        bool run(const Frame &frame, bool between, StripArrays &out);

        void release();

    private:
        struct Buffer
        {
            SDL_GPUBuffer *buffer = nullptr;
            uint32_t size = 0;
        };
        bool grow(Buffer &b, uint32_t size, uint32_t usage);

        SDL_GPUDevice *m_device = nullptr;
        SDL_GPUComputePipeline *m_pipeline = nullptr, *m_facePipeline = nullptr;
        Buffer m_input, m_vertices, m_indices, m_between;
        // The vertices of the meshes met (render_mesh.h), one after the other as they came; when it is full it is started anew with
        // the ones of the frame.
        Buffer m_meshes;
        uint32_t m_meshesUsed = 0;
        std::unordered_map<uint64_t, uint32_t> m_meshAt; // Mesh::id -> where its vertices lie
        std::vector<const Mesh *> m_newMeshes;
        bool placeMeshes(const Frame &frame);
        SDL_GPUTransferBuffer *m_upload = nullptr;
        uint32_t m_uploadSize = 0;
        std::vector<uint32_t> m_blockAt, m_betweenBlockAt; // where each block lies in the input
    };

    // The same on the CPU, by the renderer's own C++ (render_vu1_model.cpp): what the GPU's answer has to be.
    void workOutOnCpu(const Frame &frame, bool between, StripArrays &out);

    // How many of the vertices and triangles of `got` are not those of `want`; logs the first few. Any NaN is as good as another.
    size_t compare(const Frame &frame, const StripArrays &want, const StripArrays &got, const char *what);

    // Made-up strips (a camera like the game's, everyday numbers, special values) and what the C++ makes of them. No game data is
    // needed, so it can be made before the first frame, on any thread.
    struct SelfCheck
    {
        Frame frame; // with the made-up meshes some of its strips are of
        StripArrays want;
    };
    SelfCheck makeSelfCheck(uint32_t strips, uint32_t seed);
    // Whether the runner gives the same, every vertex and triangle; waits for the GPU. Only on the thread that draws: SDL's Vulkan
    // side may move a buffer at any submit (its defragmentation), and does not know that another thread is about to use it.
    bool passes(StripRunner &runner, const SelfCheck &check);

    // MMPC_GEOMETRY_FUZZ=<cases>[:<seed>]: exact_float.hlsli's operations on the GPU, both ways, against SSE on the CPU, `cases`
    // operand pairs of each kind for each operation. Logs what differs; returns the exit status (0: every result the same).
    int floatFuzz(SDL_GPUDevice *device, size_t cases, uint32_t seed);
}
