// The renderer's geometry on the GPU. See render_geometry.h.

#include "render_geometry.h"

#include "render_shaders.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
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
