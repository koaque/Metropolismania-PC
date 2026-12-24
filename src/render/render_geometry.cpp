// The renderer's geometry on the GPU. See render_geometry.h.

#include "render_geometry.h"

#include "render_mesh.h"
#include "render_shaders.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
#include <unordered_set>
#include <vector>

#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#include <xmmintrin.h>
#define MM_GEOMETRY_SSE 1
#else
#define MM_GEOMETRY_SSE 0
#endif

namespace mm::render::geometry
{
    namespace
    {
        // A compute pipeline from compiled bytecode (render_shaders.h), DXIL or SPIR-V as the device takes.
        SDL_GPUComputePipeline *makeCompute(SDL_GPUDevice *device, const unsigned char *dxil, size_t dxilSize, const unsigned char *spirv,
                                            size_t spirvSize, uint32_t readonlyBuffers, uint32_t readwriteBuffers, uint32_t uniforms,
                                            uint32_t threads)
        {
            const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
            SDL_GPUComputePipelineCreateInfo info{};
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
            info.entrypoint = "CSMain";
            info.num_readonly_storage_buffers = readonlyBuffers;
            info.num_readwrite_storage_buffers = readwriteBuffers;
            info.num_uniform_buffers = uniforms;
            info.threadcount_x = threads;
            info.threadcount_y = info.threadcount_z = 1;
            return SDL_CreateGPUComputePipeline(device, &info);
        }

        // ---- the float check (MMPC_GEOMETRY_FUZZ) ----

        // The operations of shaders/render_float_check.hlsl, by its numbers.
        enum FloatOp : uint32_t
        {
            MulZ, MulN, AddZ, AddN, SubZ, SubN, DivZ, DivN, SqrtZ, ItofZ, ItofN, Ftoi, Lt, Eq, Le, Min, Max, kFloatOps
        };
        const char *const kOpNames[kFloatOps] = {"mul rz", "mul rn", "add rz", "add rn", "sub rz", "sub rn", "div rz", "div rn", "sqrt rz",
                                                 "itof rz", "itof rn", "ftoi", "lt", "eq", "le", "min", "max"};

        bool towardZero(uint32_t op) { return op == MulZ || op == AddZ || op == SubZ || op == DivZ || op == SqrtZ || op == ItofZ; }

#if MM_GEOMETRY_SSE
        __m128 load(uint32_t u) { return _mm_castsi128_ps(_mm_cvtsi32_si128(static_cast<int>(u))); }
        uint32_t store(__m128 v) { return static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_castps_si128(v))); }
        float real(uint32_t u)
        {
            float f;
            std::memcpy(&f, &u, 4);
            return f;
        }

        // The CPU's answers: SSE scalar instructions, the first operand first as the renderer's code has them, rounding as the op
        // says (the programs' toward zero, the GS stage's to nearest).
        void reference(uint32_t op, const uint32_t *a, const uint32_t *b, uint32_t *out, size_t n)
        {
            const unsigned int csr = _mm_getcsr();
            _mm_setcsr((csr & ~_MM_ROUND_MASK) | (towardZero(op) ? _MM_ROUND_TOWARD_ZERO : _MM_ROUND_NEAREST));
            for (size_t i = 0; i < n; ++i)
            {
                const __m128 x = load(a[i]), y = load(b[i]);
                const float fx = real(a[i]), fy = real(b[i]);
                switch (op)
                {
                case MulZ: case MulN: out[i] = store(_mm_mul_ss(x, y)); break;
                case AddZ: case AddN: out[i] = store(_mm_add_ss(x, y)); break;
                case SubZ: case SubN: out[i] = store(_mm_sub_ss(x, y)); break;
                case DivZ: case DivN: out[i] = store(_mm_div_ss(x, y)); break;
                case SqrtZ: out[i] = store(_mm_sqrt_ss(x)); break;
                case ItofZ: case ItofN: out[i] = store(_mm_cvtsi32_ss(_mm_setzero_ps(), static_cast<int>(a[i]))); break;
                case Ftoi: out[i] = static_cast<uint32_t>(_mm_cvttss_si32(x)); break;
                case Lt: out[i] = fx < fy ? 1u : 0u; break;
                case Eq: out[i] = fx == fy ? 1u : 0u; break;
                case Le: out[i] = fx <= fy ? 1u : 0u; break;
                case Min: out[i] = fy < fx ? b[i] : a[i]; break; // std::min(a, b)
                case Max: out[i] = fx < fy ? b[i] : a[i]; break; // std::max(a, b)
                default: out[i] = 0; break;
                }
            }
            _mm_setcsr(csr);
        }
#endif

        // Operand pairs of one kind: 0 any bits, 1 everyday numbers (2^-40 .. 2^40), 2 pairs close together (cancellation),
        // 3 tiny and huge ones, 4 every pair of a list of special values.
        void makeCases(int kind, size_t n, std::mt19937 &rng, std::vector<uint32_t> &a, std::vector<uint32_t> &b)
        {
            a.clear();
            b.clear();
            if (kind == 4)
            {
                static const uint32_t kSpecial[] = {
                    0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x00800000u, 0x80800000u, 0x007FFFFFu, 0x807FFFFFu,
                    0x00000001u, 0x80000001u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00000u,
                    0x7F800001u, 0xFF800001u, 0x7FC12345u, 0x7FA00000u, 0x4F000000u, 0xCF000000u, 0x4EFFFFFFu, 0xCEFFFFFFu,
                    0x4B800000u, 0x4B7FFFFFu, 0x3F000000u, 0x3FFFFFFFu, 0x40000000u, 0x00400000u, 0x7F000000u, 0x01000000u,
                    0x437F0000u, 0x437F8000u, 0x80000002u, 0x7FFFFFFFu, 0xFFFFFFFFu, 0x00000002u, 0x34000000u, 0x33800000u,
                    0x0C000000u, 0x72000000u};
                for (uint32_t x : kSpecial)
                    for (uint32_t y : kSpecial)
                        a.push_back(x), b.push_back(y);
                return;
            }
            for (size_t i = 0; i < n; ++i)
            {
                uint32_t x = rng(), y = rng();
                if (kind == 1)
                {
                    x = (x & 0x807FFFFFu) | ((87u + rng() % 81u) << 23);
                    y = (y & 0x807FFFFFu) | ((87u + rng() % 81u) << 23);
                }
                else if (kind == 2)
                {
                    x = (x & 0x807FFFFFu) | ((60u + rng() % 135u) << 23);
                    const uint32_t step = rng() % 4 == 0 ? (rng() % 64u) << (rng() % 24u) : rng() % 8u;
                    y = ((rng() & 1) != 0 ? x + step : x - step) ^ ((rng() & 1) != 0 ? 0x80000000u : 0u);
                    if (rng() % 3 == 0)
                        y += (rng() % 5u) << 23;
                }
                else if (kind == 3)
                {
                    const uint32_t ex = rng() % 4 == 0 ? 0u : ((rng() & 1) != 0 ? rng() % 30u : 225u + rng() % 31u);
                    const uint32_t ey = rng() % 4 == 0 ? 0u : ((rng() & 1) != 0 ? rng() % 30u : 225u + rng() % 31u);
                    x = (x & 0x807FFFFFu) | (ex << 23);
                    y = (y & 0x807FFFFFu) | (((rng() & 1) != 0 ? ey : 87u + rng() % 81u) << 23);
                    if ((rng() & 1) != 0)
                        std::swap(x, y);
                }
                a.push_back(x), b.push_back(y);
            }
        }

        // One check pipeline with its buffers: cases in (uint4: op, a, b, 0), one result word out.
        struct CheckRunner
        {
            SDL_GPUDevice *device = nullptr;
            SDL_GPUComputePipeline *pipeline = nullptr;
            SDL_GPUBuffer *cases = nullptr, *results = nullptr;
            SDL_GPUTransferBuffer *up = nullptr, *down = nullptr;
            uint32_t capacity = 0;

            bool reserve(uint32_t n)
            {
                if (n <= capacity)
                    return true;
                release();
                capacity = n;
                SDL_GPUBufferCreateInfo info{};
                info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
                info.size = n * 16u;
                cases = SDL_CreateGPUBuffer(device, &info);
                info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
                info.size = n * 4u;
                results = SDL_CreateGPUBuffer(device, &info);
                SDL_GPUTransferBufferCreateInfo t{};
                t.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
                t.size = n * 16u;
                up = SDL_CreateGPUTransferBuffer(device, &t);
                t.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
                t.size = n * 4u;
                down = SDL_CreateGPUTransferBuffer(device, &t);
                return cases != nullptr && results != nullptr && up != nullptr && down != nullptr;
            }
            void release()
            {
                if (cases != nullptr)
                    SDL_ReleaseGPUBuffer(device, cases);
                if (results != nullptr)
                    SDL_ReleaseGPUBuffer(device, results);
                if (up != nullptr)
                    SDL_ReleaseGPUTransferBuffer(device, up);
                if (down != nullptr)
                    SDL_ReleaseGPUTransferBuffer(device, down);
                cases = results = nullptr;
                up = down = nullptr;
                capacity = 0;
            }

            // `n` cases of `op` on a and b through the shader, the results into `out`; waits for the GPU.
            bool run(uint32_t op, const uint32_t *a, const uint32_t *b, uint32_t *out, uint32_t n)
            {
                if (!reserve(n))
                    return false;
                auto *mapped = static_cast<uint32_t *>(SDL_MapGPUTransferBuffer(device, up, false));
                if (mapped == nullptr)
                    return false;
                for (uint32_t i = 0; i < n; ++i)
                {
                    mapped[i * 4 + 0] = op;
                    mapped[i * 4 + 1] = a[i];
                    mapped[i * 4 + 2] = b[i];
                    mapped[i * 4 + 3] = 0;
                }
                SDL_UnmapGPUTransferBuffer(device, up);
                SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(device);
                if (commands == nullptr)
                    return false;
                SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
                const SDL_GPUTransferBufferLocation from{up, 0};
                const SDL_GPUBufferRegion to{cases, 0, n * 16u};
                SDL_UploadToGPUBuffer(copy, &from, &to, false);
                SDL_EndGPUCopyPass(copy);
                SDL_GPUStorageBufferReadWriteBinding write{};
                write.buffer = results;
                SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(commands, nullptr, 0, &write, 1);
                SDL_BindGPUComputePipeline(pass, pipeline);
                SDL_BindGPUComputeStorageBuffers(pass, 0, &cases, 1);
                SDL_PushGPUComputeUniformData(commands, 0, &n, sizeof(n));
                SDL_DispatchGPUCompute(pass, (n + 63u) / 64u, 1, 1);
                SDL_EndGPUComputePass(pass);
                copy = SDL_BeginGPUCopyPass(commands);
                const SDL_GPUBufferRegion source{results, 0, n * 4u};
                const SDL_GPUTransferBufferLocation into{down, 0};
                SDL_DownloadFromGPUBuffer(copy, &source, &into);
                SDL_EndGPUCopyPass(copy);
                SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
                if (fence == nullptr)
                    return false;
                SDL_WaitForGPUFences(device, true, &fence, 1);
                SDL_ReleaseGPUFence(device, fence);
                const auto *back = static_cast<const uint32_t *>(SDL_MapGPUTransferBuffer(device, down, false));
                if (back == nullptr)
                    return false;
                std::memcpy(out, back, n * 4u);
                SDL_UnmapGPUTransferBuffer(device, down);
                return true;
            }
        };
    }

    const char *name(Way way) { return way == Way::Fast ? "fast" : "compatible"; }

    // ---- the strips (shaders/render_strips.hlsl) ----

    namespace
    {
        // A strip's row in the input buffer, after the blocks: byte places in it, and where its vertices go.
        struct StripRow
        {
            uint32_t constants, batch, between, countFlags; // the flags from bit 16
            uint32_t first, firstTriangle;
            float ofx, ofy;
            uint32_t packedQ, unused[3];
        };
        constexpr uint32_t kFlat = 4; // beside StripJob's flags, and FaceRun's

        // The same for faces in a row that draw alike (render_gs.h FrameFaces), and one of them.
        struct FaceRow
        {
            uint32_t constants, between;
            uint32_t sets;  // where VU1 address 0 would lie, so that a set's address finds it
            uint32_t flags; // FaceRun's and kFlat; its qCorner from bit 8
            float ofx, ofy;
            uint32_t constantColour;
            float heightScale;
        };
        struct FaceEntry
        {
            uint32_t row, corners, first, firstTriangle;
        };
        static_assert(sizeof(FaceRow) == 32 && sizeof(FaceEntry) == 16, "the shader's layout");
        static_assert(sizeof(StripRow) == 48, "the shader's layout");
        constexpr uint32_t kNone = ~0u;
        constexpr uint32_t kGroup = 64;  // vertices a group of the shader takes
        constexpr uint32_t kOverlap = 2; // and how many of a strip's next group are the last of the one before

        uint32_t groupsFor(uint32_t count) { return count <= kGroup ? 1u : (count - kOverlap + kGroup - kOverlap - 1u) / (kGroup - kOverlap); }
    }

    bool StripRunner::init(SDL_GPUDevice *device, Way way)
    {
        m_device = device;
        m_pipeline = way == Way::Fast
                         ? makeCompute(device, kStripsFastCsDxil, sizeof(kStripsFastCsDxil), kStripsFastCsSpirv, sizeof(kStripsFastCsSpirv), 2, 3, 1, kGroup)
                         : makeCompute(device, kStripsCompatibleCsDxil, sizeof(kStripsCompatibleCsDxil), kStripsCompatibleCsSpirv,
                                       sizeof(kStripsCompatibleCsSpirv), 2, 3, 1, kGroup);
        m_facePipeline = makeCompute(device, kFacesCsDxil, sizeof(kFacesCsDxil), kFacesCsSpirv, sizeof(kFacesCsSpirv), 1, 3, 1, 64);
        return ready();
    }

    void StripRunner::release()
    {
        for (Buffer *b : {&m_input, &m_vertices, &m_indices, &m_between, &m_meshes})
        {
            if (b->buffer != nullptr)
                SDL_ReleaseGPUBuffer(m_device, b->buffer);
            *b = Buffer{};
        }
        if (m_upload != nullptr)
            SDL_ReleaseGPUTransferBuffer(m_device, m_upload);
        if (m_pipeline != nullptr)
            SDL_ReleaseGPUComputePipeline(m_device, m_pipeline);
        if (m_facePipeline != nullptr)
            SDL_ReleaseGPUComputePipeline(m_device, m_facePipeline);
        m_upload = nullptr;
        m_uploadSize = 0;
        m_pipeline = m_facePipeline = nullptr;
        m_meshesUsed = 0;
        m_meshAt.clear();
    }

    // Released buffers live on until the GPU is done with them (SDL_ReleaseGPUBuffer).
    bool StripRunner::grow(Buffer &b, uint32_t size, uint32_t usage)
    {
        if (size <= b.size && b.buffer != nullptr)
            return true;
        if (b.buffer != nullptr)
            SDL_ReleaseGPUBuffer(m_device, b.buffer);
        SDL_GPUBufferCreateInfo info{};
        info.usage = usage;
        info.size = std::max(size + size / 2u, 1u << 20);
        b.buffer = SDL_CreateGPUBuffer(m_device, &info);
        b.size = b.buffer != nullptr ? info.size : 0u;
        return b.buffer != nullptr;
    }

    // A place in the mesh buffer for every mesh the frame draws; m_newMeshes: those whose vertices have yet to go there.
    bool StripRunner::placeMeshes(const Frame &frame)
    {
        for (int tries = 0; tries < 2; ++tries)
        {
            m_newMeshes.clear();
            const Mesh *last = nullptr;
            for (const FrameStrip &strip : frame.strips)
            {
                if (strip.mesh == nullptr || strip.mesh == last)
                    continue;
                last = strip.mesh;
                if (const auto [at, fresh] = m_meshAt.try_emplace(last->id, m_meshesUsed); fresh)
                {
                    m_meshesUsed += static_cast<uint32_t>(last->vertices.size());
                    m_newMeshes.push_back(last);
                }
            }
            if (m_meshes.buffer != nullptr && m_meshesUsed <= m_meshes.size)
                return true;
            // full: started anew with this frame's, in a buffer with as much room again for others
            uint32_t all = 0;
            std::unordered_set<uint64_t> counted;
            for (const FrameStrip &strip : frame.strips)
                if (strip.mesh != nullptr && counted.insert(strip.mesh->id).second)
                    all += static_cast<uint32_t>(strip.mesh->vertices.size());
            m_meshAt.clear();
            m_meshesUsed = 0;
            SDL_GPUBufferCreateInfo info{};
            info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
            info.size = std::max({all * 2u, m_meshes.size, 32u << 20});
            const Buffer bigger{SDL_CreateGPUBuffer(m_device, &info), info.size};
            if (bigger.buffer == nullptr)
                return false;
            if (m_meshes.buffer != nullptr) // it lives on until the GPU is done with it
                SDL_ReleaseGPUBuffer(m_device, m_meshes.buffer);
            m_meshes = bigger;
        }
        return false;
    }

    bool StripRunner::record(SDL_GPUCommandBuffer *commands, const Frame &frame, bool between)
    {
        if (!ready() || frame.stripTriangles == 0)
            return false;
        if (!placeMeshes(frame))
            return false;
        // the input: the blocks as they are, the rows, the groups, and vertices on their way to the mesh buffer
        uint32_t size = 0;
        const auto placeBlocks = [&size](const std::vector<std::unique_ptr<StripBlock>> &blocks, std::vector<uint32_t> &at) {
            at.clear();
            for (const auto &block : blocks)
            {
                at.push_back(size);
                size += block->used;
            }
        };
        placeBlocks(frame.blocks, m_blockAt);
        placeBlocks(frame.betweenBlocks, m_betweenBlockAt);
        const uint32_t rowsAt = size;
        size += static_cast<uint32_t>(frame.strips.size() * sizeof(StripRow));
        const uint32_t groupsAt = size;
        uint32_t groups = 0;
        for (const FrameStrip &strip : frame.strips)
            groups += groupsFor(strip.source().count);
        size += groups * 8u;
        size = (size + 15u) & ~15u;
        const uint32_t faceRowsAt = size;
        size += static_cast<uint32_t>(frame.faces.size() * sizeof(FaceRow));
        const uint32_t facesAt = size;
        uint32_t faces = 0;
        for (const FrameFaces &f : frame.faces)
            faces += f.count;
        size += faces * static_cast<uint32_t>(sizeof(FaceEntry));
        const uint32_t inputSize = size, meshesAt = size = (size + 15u) & ~15u;
        for (const Mesh *mesh : m_newMeshes)
            size += static_cast<uint32_t>(mesh->vertices.size());
        if (size > m_uploadSize || m_upload == nullptr)
        {
            if (m_upload != nullptr)
                SDL_ReleaseGPUTransferBuffer(m_device, m_upload);
            SDL_GPUTransferBufferCreateInfo info{};
            info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            info.size = m_uploadSize = std::max(size + size / 2u, 1u << 20);
            m_upload = SDL_CreateGPUTransferBuffer(m_device, &info);
        }
        constexpr uint32_t kWritten = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        const uint32_t vertexBytes = frame.stripVertices * static_cast<uint32_t>(sizeof(Vertex));
        if (m_upload == nullptr || !grow(m_input, inputSize, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ) ||
            !grow(m_vertices, vertexBytes, SDL_GPU_BUFFERUSAGE_VERTEX | kWritten) ||
            !grow(m_indices, frame.stripTriangles * 12u, SDL_GPU_BUFFERUSAGE_INDEX | kWritten) ||
            !grow(m_between, between ? vertexBytes : 32u, SDL_GPU_BUFFERUSAGE_VERTEX | kWritten)) // bound whether used or not
            return false;
        auto *mapped = static_cast<uint8_t *>(SDL_MapGPUTransferBuffer(m_device, m_upload, true));
        if (mapped == nullptr)
            return false;
        for (size_t i = 0; i < frame.blocks.size(); ++i)
            std::memcpy(mapped + m_blockAt[i], frame.blocks[i]->data(), frame.blocks[i]->used);
        for (size_t i = 0; i < frame.betweenBlocks.size(); ++i)
            std::memcpy(mapped + m_betweenBlockAt[i], frame.betweenBlocks[i]->data(), frame.betweenBlocks[i]->used);
        auto *rows = reinterpret_cast<StripRow *>(mapped + rowsAt);
        auto *group = reinterpret_cast<uint32_t *>(mapped + groupsAt);
        const Mesh *lastMesh = nullptr;
        uint32_t lastMeshAt = 0;
        for (size_t i = 0; i < frame.strips.size(); ++i)
        {
            const FrameStrip &strip = frame.strips[i];
            const StripJob &job = *strip.job;
            const StripSource source = strip.source();
            const uint32_t at = m_blockAt[job.block] + job.at;
            constexpr uint32_t kConstants = static_cast<uint32_t>(offsetof(StripJob, constants));
            StripRow row;
            row.constants = at + kConstants;
            row.batch = at + static_cast<uint32_t>(sizeof(StripJob));
            if (strip.mesh != nullptr)
            {
                if (strip.mesh != lastMesh)
                    lastMesh = strip.mesh, lastMeshAt = m_meshAt.find(lastMesh->id)->second;
                row.batch = lastMeshAt + lastMesh->batches[strip.batch].at;
            }
            row.packedQ = source.packedQ;
            row.unused[0] = row.unused[1] = row.unused[2] = 0;
            row.between = strip.between != nullptr ? m_betweenBlockAt[strip.between->block] + strip.between->at + kConstants : kNone;
            row.countFlags = source.count | (source.flags | (strip.flat ? kFlat : 0u)) << 16;
            row.first = strip.first, row.firstTriangle = strip.firstTriangle;
            row.ofx = strip.ofx, row.ofy = strip.ofy;
            rows[i] = row;
            for (uint32_t g = 0, n = groupsFor(source.count); g < n; ++g)
            {
                *group++ = static_cast<uint32_t>(i);
                *group++ = g * (kGroup - kOverlap);
            }
        }
        auto *faceRow = reinterpret_cast<FaceRow *>(mapped + faceRowsAt);
        auto *entry = reinterpret_cast<FaceEntry *>(mapped + facesAt);
        for (size_t i = 0; i < frame.faces.size(); ++i)
        {
            const FrameFaces &f = frame.faces[i];
            const FaceRun &run = f.run();
            const uint32_t at = m_blockAt[f.job->block] + f.job->at, runAt = at + static_cast<uint32_t>(sizeof(StripJob));
            constexpr uint32_t kConstants = static_cast<uint32_t>(offsetof(StripJob, constants));
            const auto placeOf = [&](const uint32_t *words) {
                return runAt + static_cast<uint32_t>(reinterpret_cast<const uint8_t *>(words) - reinterpret_cast<const uint8_t *>(&run));
            };
            FaceRow row;
            row.constants = at + kConstants;
            row.between = f.between != nullptr ? m_betweenBlockAt[f.between->block] + f.between->at + kConstants : kNone;
            row.sets = placeOf(run.set(run.setsFirst)) - 16u * run.setsFirst + 16u * run.setOffset[f.strip];
            row.flags = (run.flags & (FaceRun::Triangles | FaceRun::Lit | FaceRun::OwnBefore)) | (f.flat ? kFlat : 0u) | run.qCorner << 8;
            row.ofx = f.ofx, row.ofy = f.ofy;
            row.constantColour = run.constantColour;
            row.heightScale = run.heightScale;
            faceRow[i] = row;
            const uint32_t corners = run.corners(), triangles = corners - 2u;
            for (uint32_t n = 0; n < f.count; ++n)
                *entry++ = {faceRowsAt + static_cast<uint32_t>(i * sizeof(FaceRow)), placeOf(run.face(f.face + n)), f.first + corners * n,
                            f.firstTriangle + triangles * n};
        }
        uint32_t copied = meshesAt;
        for (const Mesh *mesh : m_newMeshes)
        {
            std::memcpy(mapped + copied, mesh->vertices.data(), mesh->vertices.size());
            copied += static_cast<uint32_t>(mesh->vertices.size());
        }
        SDL_UnmapGPUTransferBuffer(m_device, m_upload);

        SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
        const SDL_GPUTransferBufferLocation from{m_upload, 0};
        const SDL_GPUBufferRegion to{m_input.buffer, 0, inputSize};
        SDL_UploadToGPUBuffer(copy, &from, &to, true);
        if (!m_newMeshes.empty()) // they got their places one after the other
        {
            const uint32_t first = m_meshAt.find(m_newMeshes.front()->id)->second;
            const SDL_GPUTransferBufferLocation vertices{m_upload, meshesAt};
            const SDL_GPUBufferRegion place{m_meshes.buffer, first, copied - meshesAt};
            SDL_UploadToGPUBuffer(copy, &vertices, &place, false);
        }
        SDL_EndGPUCopyPass(copy);

        SDL_GPUStorageBufferReadWriteBinding written[3]{};
        written[0].buffer = m_vertices.buffer;
        written[1].buffer = m_indices.buffer;
        written[2].buffer = m_between.buffer;
        for (SDL_GPUStorageBufferReadWriteBinding &w : written)
            w.cycle = true; // the frame before may still be drawing from it
        SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(commands, nullptr, 0, written, 3);
        SDL_BindGPUComputePipeline(pass, m_pipeline);
        SDL_GPUBuffer *const inputs[2] = {m_input.buffer, m_meshes.buffer};
        SDL_BindGPUComputeStorageBuffers(pass, 0, inputs, 2);
        constexpr uint32_t kMost = 65535; // groups a dispatch may have
        for (uint32_t first = 0; first < groups; first += kMost)
        {
            const uint32_t params[4] = {rowsAt, groupsAt, first, between ? 1u : 0u};
            SDL_PushGPUComputeUniformData(commands, 0, params, sizeof(params));
            SDL_DispatchGPUCompute(pass, std::min(groups - first, kMost), 1, 1);
        }
        if (faces != 0)
        {
            SDL_BindGPUComputePipeline(pass, m_facePipeline);
            SDL_BindGPUComputeStorageBuffers(pass, 0, inputs, 1);
            for (uint32_t first = 0; first < faces; first += kMost * 64u)
            {
                const uint32_t params[4] = {facesAt, first, faces, between ? 1u : 0u};
                SDL_PushGPUComputeUniformData(commands, 0, params, sizeof(params));
                SDL_DispatchGPUCompute(pass, std::min((faces - first + 63u) / 64u, kMost), 1, 1);
            }
        }
        SDL_EndGPUComputePass(pass);
        return true;
    }

    bool StripRunner::run(const Frame &frame, bool between, StripArrays &out)
    {
        const uint32_t vertexBytes = frame.stripVertices * static_cast<uint32_t>(sizeof(Vertex)), indexBytes = frame.stripTriangles * 12u;
        SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(m_device);
        if (commands == nullptr)
            return false;
        if (!record(commands, frame, between))
        {
            SDL_CancelGPUCommandBuffer(commands);
            return false;
        }
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        info.size = vertexBytes * 2u + indexBytes;
        SDL_GPUTransferBuffer *down = SDL_CreateGPUTransferBuffer(m_device, &info);
        if (down == nullptr)
        {
            SDL_CancelGPUCommandBuffer(commands);
            return false;
        }
        SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
        const auto download = [&](SDL_GPUBuffer *buffer, uint32_t at, uint32_t bytes) {
            const SDL_GPUBufferRegion source{buffer, 0, bytes};
            const SDL_GPUTransferBufferLocation into{down, at};
            SDL_DownloadFromGPUBuffer(copy, &source, &into);
        };
        download(m_vertices.buffer, 0, vertexBytes);
        download(m_indices.buffer, vertexBytes, indexBytes);
        if (between)
            download(m_between.buffer, vertexBytes + indexBytes, vertexBytes);
        SDL_EndGPUCopyPass(copy);
        SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
        bool ok = false;
        if (fence != nullptr)
        {
            SDL_WaitForGPUFences(m_device, true, &fence, 1);
            SDL_ReleaseGPUFence(m_device, fence);
            if (const auto *back = static_cast<const uint8_t *>(SDL_MapGPUTransferBuffer(m_device, down, false)); back != nullptr)
            {
                out.vertices.resize(frame.stripVertices);
                std::memcpy(out.vertices.data(), back, vertexBytes);
                out.indices.resize(frame.stripTriangles * size_t{3});
                std::memcpy(out.indices.data(), back + vertexBytes, indexBytes);
                out.between.resize(between ? frame.stripVertices : 0u);
                if (between)
                    std::memcpy(out.between.data(), back + vertexBytes + indexBytes, vertexBytes);
                SDL_UnmapGPUTransferBuffer(m_device, down);
                ok = true;
            }
        }
        SDL_ReleaseGPUTransferBuffer(m_device, down);
        return ok;
    }

    static void facesOnCpu(const Frame &frame, bool between, StripArrays &out);

    void workOutOnCpu(const Frame &frame, bool between, StripArrays &out)
    {
        out.vertices.assign(frame.stripVertices, Vertex{});
        out.between.assign(between ? frame.stripVertices : 0u, Vertex{});
        out.indices.resize(frame.stripTriangles * size_t{3});
        VuPacket all, sent, other;
        std::vector<uint8_t> drawn;
        std::vector<Vertex> made, madeBetween; // a flat strip's, before its triangles take theirs
        facesOnCpu(frame, between, out);
        for (const FrameStrip &strip : frame.strips)
        {
            const StripSource source = strip.source();
            stripVertices(source, strip.job->constants, true, all);   // every vertex
            stripVertices(source, strip.job->constants, false, sent); // those the program sends, with their drawing kicks
            drawn.assign(source.count, 0);
            for (const VuVertex &v : sent.vertices)
                drawn[v.source] = v.adc ? 0 : 1;
            if (between && strip.between != nullptr)
                stripVertices(source, strip.between->constants, true, other);
            made.resize(source.count);
            madeBetween.resize(between ? source.count : 0u);
            for (uint32_t j = 0; j < source.count; ++j)
            {
                made[j] = frameVertex(all.vertices[j], strip.ofx, strip.ofy);
                if (!between)
                    continue;
                madeBetween[j] = strip.between == nullptr ? made[j] : frameVertex(other.vertices[j], strip.ofx, strip.ofy);
            }
            for (uint32_t j = 0; j < source.count; ++j)
            {
                const uint32_t at = strip.first + (strip.flat ? 3u * j : j); // its last corner, or a flat triangle's first
                for (uint32_t k = 0; k < 3; ++k)
                    out.indices[(strip.firstTriangle + j) * size_t{3} + k] = drawn[j] == 0 ? at : strip.flat ? at + k : at - 2u + k;
                if (!strip.flat)
                {
                    out.vertices[at] = made[j];
                    if (between)
                        out.between[at] = madeBetween[j];
                }
                else if (drawn[j] != 0)
                    for (uint32_t k = 0; k < 3; ++k) // as Gs::putVertices
                    {
                        out.vertices[at + k] = made[j - 2u + k];
                        out.vertices[at + k].rgba = made[j].rgba;
                        if (!between)
                            continue;
                        out.between[at + k] = madeBetween[j - 2u + k];
                        out.between[at + k].rgba = madeBetween[j].rgba;
                    }
            }
        }
    }

    // The same for the faces, their vertices and triangles behind the strips' in the arrays workOutOnCpu made.
    static void facesOnCpu(const Frame &frame, bool between, StripArrays &out)
    {
        for (const FrameFaces &f : frame.faces)
        {
            const FaceRun &run = f.run();
            const uint32_t corners = run.corners(), triangles = corners - 2u;
            for (uint32_t n = 0; n < f.count; ++n)
            {
                const uint32_t at = f.first + corners * n, triangle = f.firstTriangle + triangles * n;
                VuVertex v[4], other[4];
                const bool drawn = faceVertices(run, f.face + n, f.strip, f.job->constants, v);
                if (f.between != nullptr && between)
                    faceVertices(runBefore(run, *f.between), f.face + n, f.strip, f.between->constants, other);
                for (uint32_t t = 0; t < triangles; ++t)
                    for (uint32_t k = 0; k < 3; ++k)
                        out.indices[(triangle + t) * size_t{3} + k] = drawn ? at + t + k : at;
                if (!drawn)
                    continue;
                for (uint32_t slot = 0; slot < corners; ++slot)
                {
                    out.vertices[at + slot] = frameVertex(v[slot], f.ofx, f.ofy);
                    if (between) // as Gs::betweenOf
                        out.between[at + slot] = f.between == nullptr ? out.vertices[at + slot] : frameVertex(twinOf(other[slot], v[slot]), f.ofx, f.ofy);
                }
                if (f.flat) // both triangles of a quad end in the same colour
                    for (uint32_t slot = 0; slot < corners; ++slot)
                    {
                        out.vertices[at + slot].rgba = out.vertices[at + corners - 1u].rgba;
                        if (between)
                            out.between[at + slot].rgba = out.between[at + corners - 1u].rgba;
                    }
            }
        }
    }

    size_t compare(const Frame &frame, const StripArrays &want, const StripArrays &got, const char *what)
    {
        const auto same = [](const Vertex &a, const Vertex &b) {
            uint32_t x[8], y[8];
            std::memcpy(x, &a, sizeof(x));
            std::memcpy(y, &b, sizeof(y));
            const auto nan = [](uint32_t u) { return (u & 0x7FFFFFFFu) > 0x7F800000u; };
            for (int i = 0; i < 8; ++i)
                if (x[i] != y[i] && !(i != 3 && nan(x[i]) && nan(y[i])))
                    return false;
            return true;
        };
        size_t differ = 0;
        for (const FrameStrip &strip : frame.strips)
            for (uint32_t j = 0, n = strip.source().count; j < n; ++j)
            {
                size_t at = strip.first + size_t{j} * (strip.flat ? 3u : 1u);
                const uint32_t *corners = &want.indices[(strip.firstTriangle + size_t{j}) * 3];
                const bool triangle = std::memcmp(corners, &got.indices[(strip.firstTriangle + size_t{j}) * 3], 12) == 0;
                bool vertex = true, between = true;
                for (size_t end = at + (!strip.flat ? 1 : corners[0] != corners[2] ? 3 : 0); at < end && vertex && between; ++at)
                {
                    vertex = same(want.vertices[at], got.vertices[at]);
                    between = want.between.empty() || same(want.between[at], got.between[at]);
                }
                at -= at != strip.first ? 1u : 0u; // the one looked at last
                if (vertex && triangle && between)
                    continue;
                if (differ++ < 3)
                {
                    uint32_t w[8], g[8];
                    std::memcpy(w, vertex && !between ? &want.between[at] : &want.vertices[at], sizeof(w));
                    std::memcpy(g, vertex && !between ? &got.between[at] : &got.vertices[at], sizeof(g));
                    std::cerr << "[render] " << what << ": vertex " << j << " of " << n << ", flags " << strip.source().flags
                              << (vertex ? "" : ", vertex") << (triangle ? "" : ", triangle") << (between ? "" : ", in-between") << std::hex;
                    for (int i = 0; i < 8; ++i)
                        std::cerr << " " << w[i] << (w[i] == g[i] ? "=" : "!") << g[i];
                    std::cerr << std::dec << std::endl;
                }
            }
        for (const FrameFaces &f : frame.faces)
        {
            const uint32_t corners = f.run().corners(), triangles = corners - 2u;
            for (uint32_t n = 0; n < f.count; ++n)
            {
                const size_t at = f.first + size_t{corners} * n, triangle = (f.firstTriangle + size_t{triangles} * n) * 3;
                bool right = std::memcmp(&want.indices[triangle], &got.indices[triangle], 12u * triangles) == 0;
                const bool drawn = want.indices[triangle] != want.indices[triangle + 2];
                for (uint32_t slot = 0; slot < corners && drawn; ++slot)
                    right = right && same(want.vertices[at + slot], got.vertices[at + slot]) && (want.between.empty() || same(want.between[at + slot], got.between[at + slot]));
                if (right || differ++ >= 3)
                    continue;
                std::cerr << "[render] " << what << ": face " << n << " of " << f.count << ", flags " << f.run().flags << (f.flat ? ", flat" : "")
                          << (drawn ? "" : ", not drawn") << std::hex;
                for (uint32_t slot = 0; slot < corners; ++slot)
                    for (const std::vector<Vertex> *v : {&want.vertices, &got.vertices, &want.between, &got.between})
                    {
                        std::cerr << (v == &want.vertices ? "\n   " : " |");
                        uint32_t words[8] = {};
                        if (!v->empty())
                            std::memcpy(words, &(*v)[at + slot], sizeof(words));
                        for (uint32_t w : words)
                            std::cerr << " " << w;
                    }
                std::cerr << std::dec << std::endl;
            }
        }
        return differ;
    }

    SelfCheck makeSelfCheck(uint32_t strips, uint32_t seed)
    {
        SelfCheck made;
        Frame &frame = made.frame;
        std::mt19937 rng(seed);
        const auto between = [&rng](float a, float b) { return a + (b - a) * static_cast<float>(rng() / 4294967296.0); };
        const auto bits = [](uint32_t u) {
            float f;
            std::memcpy(&f, &u, 4);
            return f;
        };
        static const uint32_t kSpecial[] = {0u,          0x80000000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 1u,
                                            0x007FFFFFu, 0x00800000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x3F800000u};
        // A camera and an instance as the game has them: a turn, a tilt, a size, a place before the camera, the projection.
        const auto camera = [&](StripConstants &c, float nudge) {
            const float turn = between(0.0f, 6.2832f) * nudge, tilt = between(-1.2f, 1.2f), s = between(0.5f, 2.0f);
            const float ct = std::cos(turn), st = std::sin(turn), cl = std::cos(tilt), sl = std::sin(tilt);
            const float world[4][4] = {{ct * s, st * sl * s, st * cl * s, 0.0f},
                                       {0.0f, cl * s, -sl * s, 0.0f},
                                       {-st * s, ct * sl * s, ct * cl * s, 0.0f},
                                       {between(-3.0f, 3.0f), between(-3.0f, 3.0f), between(1.0f, 40.0f), 1.0f}};
            for (int r = 0; r < 4; ++r)
            {
                const float *w = world[r];
                const float screen[4] = {w[0] * 600.0f + w[2] * 2048.0f, w[1] * 300.0f + w[2] * 2048.0f, w[2] * 100.0f + w[3] * 8000000.0f, w[2]};
                const float clip[4] = {w[0] * 1.8f, w[1] * 2.4f, w[2] * 1.02f - w[3] * 1.01f, w[2]};
                std::memcpy(c.screen[r], screen, sizeof(screen));
                std::memcpy(c.clip[r], clip, sizeof(clip));
            }
        };
        StripStore store, betweenStore;
        std::vector<std::shared_ptr<Mesh>> meshes;
        for (uint32_t n = 0; n < strips; ++n)
        {
            const uint32_t count = 3u + rng() % (rng() % 8u == 0u ? 120u : 24u), kind = rng() % 8u;
            const uint32_t form = rng() % 4u; // 0 as VU1 memory has it, 1 as its UNPACKs bring it, 2 and 3 a mesh's
            const bool packed = form == 1;
            StripJob *job = store.add(form >= 2 ? 0u : count * (packed ? StripJob::kPackedVertexBytes : StripJob::kVertexBytes));
            job->count = count;
            job->flags = rng() % 4u;
            StripConstants &c = job->constants;
            camera(c, 1.0f);
            for (int i = 0; i < 4; ++i)
                for (int k = 0; k < 4; ++k)
                {
                    if (i < 3)
                        c.light[i][k] = k < 3 ? between(-1.0f, 1.0f) : 0.0f;
                    c.lightColour[i][k] = between(0.0f, 0.8f);
                    c.batchColour[k] = between(0.2f, 1.5f);
                }
            c.fogA = between(0.0f, 300.0f), c.fogB = between(-200.0f, 800.0f);
            std::vector<uint32_t> whole(16u * static_cast<size_t>(count)); // the batch, four qwords a vertex
            uint32_t *q = whole.data();
            int32_t at[3];
            for (int32_t &a : at)
                a = static_cast<int32_t>(rng() % 8192u) - 4096;
            for (uint32_t j = 0; j < count; ++j, q += 16)
            {
                for (int i = 0; i < 3; ++i)
                {
                    at[i] += static_cast<int32_t>(rng() % 4096u) - 2048;
                    q[i] = static_cast<uint32_t>(at[i]);
                    q[4 + i] = static_cast<uint32_t>(static_cast<int32_t>(rng() % 8193u) - 4096);
                }
                q[3] = 4096u;
                q[7] = (rng() & 1u) != 0u ? 4096u : static_cast<uint32_t>(-4096);
                for (int i = 0; i < 4; ++i)
                    q[8 + i] = rng() % 256u;
                const float st[3] = {between(-2.0f, 2.0f), between(-2.0f, 2.0f), 1.0f};
                std::memcpy(q + 12, st, sizeof(st));
                q[15] = 0u;
            }
            auto *words = reinterpret_cast<float *>(&c);
            if (kind == 6u) // everyday numbers in place of a camera
                for (int i = 0; i < 66; ++i)
                    words[i] = bits((rng() & 0x807FFFFFu) | ((97u + rng() % 61u) << 23));
            else if (kind == 7u) // and a few that no camera has
                for (int i = 0; i < 4; ++i)
                {
                    const uint32_t special = kSpecial[rng() % (sizeof(kSpecial) / sizeof(kSpecial[0]))];
                    if ((rng() & 1u) != 0u)
                        words[rng() % 66u] = bits(special);
                    else
                        whole[rng() % (16u * count)] = special;
                }
            FrameStrip strip;
            if (packed || form >= 2)
            {
                std::vector<int16_t> positions(4u * count), normals(4u * count);
                std::vector<uint8_t> colours(4u * count);
                std::vector<uint32_t> st(2u * count);
                for (uint32_t j = 0; j < count; ++j)
                    for (uint32_t i = 0; i < 4; ++i)
                    {
                        positions[4 * j + i] = static_cast<int16_t>(whole[16 * j + i]);
                        normals[4 * j + i] = static_cast<int16_t>(whole[16 * j + 4 + i]);
                        colours[4 * j + i] = static_cast<uint8_t>(whole[16 * j + 8 + i]);
                        if (i < 2)
                            st[2 * j + i] = whole[16 * j + 12 + i];
                    }
                const auto bytesOf = [](const auto &v) { return reinterpret_cast<const uint8_t *>(v.data()); };
                const bool signedColour = rng() % 4u == 0u, textured = rng() % 4u != 0u;
                if (packed)
                    job->setPacked({bytesOf(positions), bytesOf(normals), bytesOf(colours), bytesOf(st), whole[14], signedColour});
                else
                {
                    if (meshes.empty() || rng() % 8u == 0u)
                        meshes.push_back(std::make_shared<Mesh>());
                    Mesh &mesh = *meshes.back();
                    MeshBatch batch;
                    batch.at = static_cast<uint32_t>(mesh.vertices.size());
                    batch.count = count, batch.textured = textured, batch.signedColour = signedColour, batch.q = whole[14];
                    const auto add = [&mesh](const auto &v) {
                        const auto *bytes = reinterpret_cast<const uint8_t *>(v.data());
                        mesh.vertices.insert(mesh.vertices.end(), bytes, bytes + v.size() * sizeof(v[0]));
                    };
                    add(positions), add(normals), add(colours);
                    if (textured)
                        add(st);
                    strip.mesh = &mesh;
                    strip.batch = static_cast<uint32_t>(mesh.batches.size());
                    mesh.batches.push_back(batch);
                }
            }
            else
                std::memcpy(job->batch(), whole.data(), whole.size() * 4u);
            strip.job = job;
            strip.first = frame.stripVertices;
            strip.firstTriangle = frame.stripTriangles;
            strip.flat = rng() % 2u != 0u;
            strip.ofx = 1728.0f, strip.ofy = 1936.0f;
            if (rng() % 4u != 0u)
            {
                StripJob *halfway = betweenStore.add(0);
                halfway->count = count;
                halfway->flags = job->flags;
                halfway->constants = c;
                if (rng() % 2u != 0u)
                    camera(halfway->constants, between(0.98f, 1.02f));
                strip.between = halfway;
            }
            frame.strips.push_back(strip);
            frame.stripVertices += count * (strip.flat ? 3u : 1u);
            frame.stripTriangles += count;
        }
        // terrain: quads and triangles near the camera, by batches of up to 26 as the game sends them
        for (uint32_t n = 0; n < strips / 4u; ++n)
        {
            FaceRun run;
            const bool triangles = rng() % 3u == 0u;
            run.count = 1u + rng() % 26u;
            run.flags = (triangles ? static_cast<uint32_t>(FaceRun::Triangles) : 0u) | (rng() % 3u != 0u ? static_cast<uint32_t>(FaceRun::Lit) : 0u);
            run.constantColour = rng();
            run.qCorner = triangles ? 0u | 1u << 2 | 2u << 4 : rng() % 4u == 0u ? 0u | 2u << 2 | 3u << 4 | 3u << 6 : 0u | 1u << 2 | 3u << 4 | 2u << 6;
            run.heightScale = between(-1.0f, 1.0f);
            run.setsFirst = 0x21, run.sets = 0x20;
            run.setOffset[0] = rng() % 14u;
            StripJob *job = store.add(static_cast<uint32_t>(sizeof(FaceRun)) + 16u * (run.sets + run.corners() * run.count));
            StripConstants &c = job->constants;
            camera(c, 1.0f);
            for (int i = 0; i < 4; ++i)
                for (int k = 0; k < 4; ++k)
                {
                    if (i < 3)
                        c.light[i][k] = between(-1.0f, 1.0f);
                    c.lightColour[i][k] = between(0.0f, 0.8f);
                    c.batchColour[k] = between(60.0f, 200.0f);
                }
            c.fogA = between(0.0f, 300.0f), c.fogB = between(-200.0f, 800.0f);
            auto *kept = new (job->batch()) FaceRun(run);
            for (uint32_t i = 0; i < 4u * run.sets; ++i)
            {
                const float f = between(0.0f, 1.0f);
                std::memcpy(kept->set(run.setsFirst) + i, &f, 4);
            }
            for (uint32_t face = 0; face < run.count; ++face)
            {
                const float x = between(-6.0f, 6.0f), z = between(-6.0f, 6.0f);
                for (uint32_t corner = 0; corner < run.corners(); ++corner)
                {
                    const float at[3] = {x + (corner == 1 || corner == 2 ? 1.0f : 0.0f), rng() % 3u == 0u ? between(-1.0f, 1.0f) : 0.0f, z + (corner >= 2 ? 1.0f : 0.0f)};
                    uint32_t *to = kept->face(face) + 4u * corner;
                    std::memcpy(to, at, sizeof(at));
                    to[3] = corner == 1 ? 0x21u + rng() % 14u : rng();
                    if (n % 16u == 0u && rng() % 8u == 0u)
                        to[rng() % 3u] = kSpecial[rng() % (sizeof(kSpecial) / sizeof(kSpecial[0]))];
                }
            }
            FrameFaces f;
            f.job = job;
            f.first = frame.stripVertices, f.firstTriangle = frame.stripTriangles;
            f.count = run.count;
            f.flat = rng() % 4u == 0u;
            f.ofx = 1728.0f, f.ofy = 1936.0f;
            if (rng() % 4u != 0u)
            {
                const bool own = rng() % 4u == 0u; // as the water: its faces and sets a little elsewhere
                const uint32_t bytes = own ? static_cast<uint32_t>(sizeof(FaceRun)) + 16u * (run.sets + run.corners() * run.count) : 0u;
                StripJob *halfway = betweenStore.add(bytes);
                halfway->constants = c;
                if (rng() % 2u != 0u)
                    camera(halfway->constants, between(0.98f, 1.02f));
                if (own)
                {
                    kept->flags |= FaceRun::OwnBefore;
                    std::memcpy(halfway->batch(), job->batch(), bytes);
                    auto &moved = *reinterpret_cast<FaceRun *>(halfway->batch());
                    const auto nudge = [&](uint32_t *word) {
                        float value;
                        std::memcpy(&value, word, 4);
                        value += between(-0.1f, 0.1f);
                        std::memcpy(word, &value, 4);
                    };
                    for (uint32_t i = 0; i < run.sets; ++i)
                        nudge(moved.set(run.setsFirst + i)), nudge(moved.set(run.setsFirst + i) + 1);
                    for (uint32_t i = 0; i < run.corners() * run.count; ++i)
                        nudge(moved.face(0) + 4u * i + 1);
                }
                f.between = halfway;
            }
            frame.faces.push_back(f);
            frame.stripVertices += run.corners() * run.count;
            frame.stripTriangles += (run.corners() - 2u) * run.count;
        }
        frame.blocks = store.finish();
        frame.betweenBlocks = betweenStore.finish();
        frame.meshes.assign(meshes.begin(), meshes.end());
        workOutOnCpu(frame, true, made.want);
        return made;
    }

    bool passes(StripRunner &runner, const SelfCheck &check)
    {
        StripArrays got;
        return runner.run(check.frame, true, got) && compare(check.frame, check.want, got, "geometry self-check") == 0;
    }

    int floatFuzz(SDL_GPUDevice *device, size_t cases, uint32_t seed)
    {
#if !MM_GEOMETRY_SSE
        (void)device, (void)cases, (void)seed;
        std::cerr << "[render] geometry fuzz: needs x86-64 (SSE for the CPU's answers)" << std::endl;
        return 1;
#else
        const char *driver = SDL_GetGPUDeviceDriver(device);
        std::cerr << "[render] geometry fuzz on " << (driver != nullptr ? driver : "?") << ": " << cases << " cases a kind, seed "
                  << seed << std::endl;
        struct Way
        {
            const char *name;
            CheckRunner runner;
        } ways[2] = {{"compatible", {}}, {"fast", {}}};
        ways[0].runner.pipeline = makeCompute(device, kFloatCheckCompatibleCsDxil, sizeof(kFloatCheckCompatibleCsDxil),
                                              kFloatCheckCompatibleCsSpirv, sizeof(kFloatCheckCompatibleCsSpirv), 1, 1, 1, 64);
        ways[1].runner.pipeline = makeCompute(device, kFloatCheckFastCsDxil, sizeof(kFloatCheckFastCsDxil), kFloatCheckFastCsSpirv,
                                              sizeof(kFloatCheckFastCsSpirv), 1, 1, 1, 64);
        for (Way &way : ways)
        {
            way.runner.device = device;
            if (way.runner.pipeline == nullptr)
            {
                std::cerr << "[render] geometry fuzz: the " << way.name << " pipeline failed: " << SDL_GetError() << std::endl;
                return 1;
            }
        }
        constexpr uint32_t kBatch = 1u << 20; // a dispatch: 16384 groups of 64
        std::mt19937 rng(seed);
        std::vector<uint32_t> a, b, want, got;
        size_t checked = 0, differ = 0;
        bool failed = false;
        for (int kind = 0; kind < 5 && !failed; ++kind)
        {
            makeCases(kind, cases, rng, a, b);
            const size_t n = a.size();
            want.resize(n);
            got.resize(n);
            for (uint32_t op = 0; op < kFloatOps && !failed; ++op)
            {
                reference(op, a.data(), b.data(), want.data(), n);
                for (Way &way : ways)
                {
                    for (size_t at = 0; at < n && !failed; at += kBatch)
                    {
                        const uint32_t count = static_cast<uint32_t>(std::min<size_t>(kBatch, n - at));
                        failed = !way.runner.run(op, a.data() + at, b.data() + at, got.data() + at, count);
                    }
                    if (failed)
                    {
                        std::cerr << "[render] geometry fuzz: the GPU run failed: " << SDL_GetError() << std::endl;
                        break;
                    }
                    size_t here = 0;
                    for (size_t i = 0; i < n; ++i)
                        if (got[i] != want[i])
                        {
                            if (here < 3)
                                std::cerr << "[render] geometry fuzz: " << way.name << " " << kOpNames[op] << " kind " << kind << ": a "
                                          << std::hex << a[i] << " b " << b[i] << " want " << want[i] << " got " << got[i] << std::dec
                                          << std::endl;
                            ++here;
                        }
                    if (here != 0)
                        std::cerr << "[render] geometry fuzz: " << way.name << " " << kOpNames[op] << " kind " << kind << ": " << here
                                  << " of " << n << " differ" << std::endl;
                    checked += n;
                    differ += here;
                }
            }
            std::cerr << "[render] geometry fuzz: kind " << kind << " done (" << n << " cases x " << kFloatOps << " ops x 2 ways)"
                      << std::endl;
        }
        for (Way &way : ways)
        {
            way.runner.release();
            SDL_ReleaseGPUComputePipeline(device, way.runner.pipeline);
        }
        std::cerr << "[render] geometry fuzz: " << (failed ? "FAILED to run" : differ == 0 ? "ALL EQUAL" : "DIFFERENCES") << ", " << checked
                  << " results checked, " << differ << " differ" << std::endl;
        return failed || differ != 0 ? 1 : 0;
#endif
    }
}
