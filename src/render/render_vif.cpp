// The renderer's VIF1. See render_vif.h.

#include "render_vif.h"
#include "render_vif_unpack.h"

#include "enhance.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace mm::render
{
    void Vif1::followFrom(const Vif1 &main)
    {
        m_memory = main.m_memory;
        m_cl = main.m_cl, m_wl = main.m_wl, m_mode = main.m_mode, m_mask = main.m_mask;
        std::copy(std::begin(main.m_row), std::end(main.m_row), std::begin(m_row));
        std::copy(std::begin(main.m_col), std::end(main.m_col), std::begin(m_col));
        m_base = main.m_base, m_ofst = main.m_ofst, m_tops = main.m_tops, m_itops = main.m_itops;
        m_dbf = main.m_dbf;
        m_markLow = main.m_markLow, m_pending = main.m_pending, m_program = main.m_program;
        m_adjustCamera = main.m_adjustCamera;
        m_cameras.clear();
        m_previousCameras.clear();
        m_parts.clear();
        m_moved = m_movedLast = false;
        m_counts = m_countsLast = {};
        m_partLow = m_part = 0;
        m_frame += 2; // nothing a program or part keeps is from the frame before
    }

    void Vif1::run(const uint8_t *data, size_t size)
    {
        m_transfer = data;
        codes(data, size);
        settleLate();
    }

    void Vif1::codes(const uint8_t *data, size_t size)
    {
        size_t pos = 0;
        while (pos + 4 <= size)
        {
            uint32_t code;
            std::memcpy(&code, data + pos, 4);
            pos += 4;
            const uint32_t imm = code & 0xFFFF, num = (code >> 16) & 0xFF, cmd = (code >> 24) & 0x7F;
            if (cmd >= 0x60)
            {
                pos += unpack(code, data + pos, size - pos);
                continue;
            }
            switch (cmd)
            {
            case 0x00: // NOP, or the walker's mark of a program upload
                if (num == kProgramMarkLow)
                    m_markLow = imm;
                else if (num == kMeshMark)
                {
                    if (pos + 12 > size)
                        return;
                    const Mesh *kept;
                    std::memcpy(&kept, data + pos + 4, sizeof(kept));
                    pos += 12;
                    mesh(*kept);
                }
                else if (num == kAgainMark || num == kSpliceMark)
                {
                    if (pos + 12 > size)
                        return;
                    uint32_t bytes;
                    std::memcpy(&bytes, data + pos, 4);
                    if (num == kAgainMark)
                    {
                        uint32_t at;
                        std::memcpy(&at, data + pos + 4, 4);
                        codes(m_transfer + at, bytes);
                    }
                    else
                    {
                        const uint8_t *list;
                        std::memcpy(&list, data + pos + 4, sizeof(list));
                        const uint8_t *const before = std::exchange(m_transfer, list);
                        codes(list, bytes);
                        m_transfer = before;
                    }
                    pos += 12;
                }
                else if (num == kLoadedMark)
                {
                    if (m_pending != 0) // as its MPG does
                        m_program = m_pending;
                    m_player = false; // another program: what it draws has an instance of its own, or none
                }
                else if (num == kProgramMarkHigh)
                    m_pending = (imm << 16) | m_markLow;
                else if (num == kPartMarkLow)
                    m_partLow = imm;
                else if (num == kPartMarkHigh)
                    m_part = (imm << 16) | m_partLow;
                else if (num == kSpanMark && imm == static_cast<uint32_t>(port::enhance::Span::WorldCamera))
                {
                    m_adjustCamera = true;
                    if (std::exchange(m_sky, false))
                        m_out->beginSpan(0);
                }
                else if (num == kSpanMark && imm == static_cast<uint32_t>(port::enhance::Span::Extras))
                    m_out->tintExtras(true);
                else if (num == kSpanMark)
                {
                    m_sky = imm == static_cast<uint32_t>(port::enhance::Span::Sky);
                    m_out->beginSpan(static_cast<uint8_t>(imm));
                }
                break;
            case 0x01: // STCYCL
                m_cl = imm & 0xFF;
                m_wl = (imm >> 8) & 0xFF;
                break;
            case 0x02: // OFFSET: also clears the double buffer flag and points TOPS at BASE
                m_ofst = imm & 0x3FF;
                m_tops = m_base;
                m_dbf = false;
                break;
            case 0x03: // BASE
                m_base = imm & 0x3FF;
                break;
            case 0x04: // ITOP
                m_itops = imm & 0x3FF;
                break;
            case 0x05: // STMOD
                m_mode = imm & 3;
                break;
            case 0x14: // MSCAL
            case 0x15: // MSCALF
                start(static_cast<int32_t>(imm) * 8);
                break;
            case 0x17: // MSCNT
                start(-1);
                break;
            case 0x20: // STMASK
                if (pos + 4 > size)
                    return;
                std::memcpy(&m_mask, data + pos, 4);
                pos += 4;
                break;
            case 0x30: // STROW
            case 0x31: // STCOL
                if (pos + 16 > size)
                    return;
                std::memcpy(cmd == 0x30 ? m_row : m_col, data + pos, 16);
                pos += 16;
                break;
            case 0x4A: // MPG: the program comes in with it
                pos += static_cast<size_t>(num != 0 ? num : 256) * 8u;
                if (m_pending != 0)
                    m_program = m_pending;
                m_player = false;
                break;
            case 0x50: // DIRECT
            case 0x51: // DIRECTHL
            {
                pos = (pos + 15) & ~static_cast<size_t>(15);
                const size_t bytes = static_cast<size_t>(imm != 0 ? imm : 65536) * 16u;
                if (pos + bytes > size)
                    return;
                m_out->gif(data + pos, bytes);
                pos += bytes;
                break;
            }
            default:
                break; // MSKPATH3, MARK, FLUSHE, FLUSH, FLUSHA: no data
            }
        }
    }

    // The UNPACKs put off done now. MMPC_MESH_VERIFY=1: every one of them in order as well, on a copy, and the two compared.
    void Vif1::settleLate()
    {
        static const bool s_verify = [] {
            const char *v = std::getenv("MMPC_MESH_VERIFY");
            return v != nullptr && v[0] == '1';
        }();
        if (!s_verify || m_late.empty())
        {
            m_late.settle(m_memory);
            return;
        }
        static std::atomic<uint64_t> s_settled{0}, s_differ{0};
        VuMemory all = m_memory;
        m_late.settleAll(all);
        m_late.settle(m_memory);
        if (std::memcmp(all.words, m_memory.words, sizeof(all.words)) != 0 && ++s_differ <= 10)
            std::cerr << "[render] mesh verify: VU1 memory is not what every UNPACK in turn leaves" << std::endl;
        if (++s_settled % 20000u == 0u)
            std::cerr << "[render] mesh verify: VU1 memory settled " << s_settled << " times, " << s_differ << " different" << std::endl;
    }

    // A mesh from its own copy: as one run of the loaded program when that can take it whole (VuProgram::mesh), else its VIF codes
    // one by one. Either way VIF1 is left as the codes leave it.
    void Vif1::mesh(const Mesh &mesh)
    {
        VuProgram *program = nativeProgram(m_program, m_set);
        const LateUnpacks::Buffers buffers{m_tops, m_base, m_ofst, m_dbf};
        if (program != nullptr && m_store != nullptr && m_mode == 0 && buffers.high() + 2u + 4u * mesh.most <= kVuQwords &&
            program->leavesLate(buffers.low()))
        {
            if (!m_late.empty() && !program->leavesLate(m_late.low()))
                settleLate();
            VuPacketList &packets = m_out->packetsForRun();
            packets.clear();
            packets.setStore(m_store);
            packets.setPlayer(m_player);
            packets.setLate(nullptr);
            if (program->mesh(m_memory, mesh, packets))
            {
                m_late.add(mesh, buffers);
                const auto batches = static_cast<uint32_t>(mesh.batches.size());
                m_tops = buffers.top(batches); // where the next batch would go
                m_dbf = m_dbf != ((batches & 1u) != 0);
                m_cl = mesh.cl, m_wl = mesh.wl;
                if (mesh.setsMask)
                    m_mask = mesh.mask;
                if (mesh.setsRow)
                    std::copy(std::begin(mesh.row), std::end(mesh.row), std::begin(m_row));
                m_out->vuPackets(packets);
                return;
            }
        }
        codes(mesh.stream.data(), mesh.stream.size());
    }

    // One UNPACK: returns the bytes of data it takes. As the runtime's VIF1 does it: with CL >= WL, WL vectors written of
    // every CL; with CL < WL, CL vectors of every WL from the data and the rest filled (from ROW, or as the mask says).
    size_t Vif1::unpack(uint32_t code, const uint8_t *data, size_t available)
    {
        const uint32_t imm = code & 0xFFFF, cmd = (code >> 24) & 0x7F;
        const uint32_t vn = (cmd >> 2) & 3, vl = cmd & 3, components = vn + 1;
        const bool masked = (cmd & 0x10) != 0;
        const uint32_t count = ((code >> 16) & 0xFF) != 0 ? (code >> 16) & 0xFF : 256;
        const bool v45 = vl == 3;
        const uint32_t vectorBytes = v45 ? 2u : components * ((32u >> vl) / 8u);
        const uint32_t cl = m_cl != 0 ? m_cl : 1, wl = m_wl != 0 ? m_wl : 1;
        uint32_t sourceVectors = count;
        if (cl < wl)
            sourceVectors = (count / wl) * cl + std::min(count % wl, cl);
        const size_t bytes = (static_cast<size_t>(sourceVectors) * vectorBytes + 3u) & ~static_cast<size_t>(3);
        if (bytes > available)
            return available;
        uint32_t address = imm & 0x3FF;
        if (imm & 0x8000)
            address = (address + m_tops) & 0x3FF;
        const bool zeroExtend = (imm & 0x4000) != 0;

        const uint32_t past = address + (cl >= wl ? (count - 1) / wl * cl + (count - 1) % wl : count - 1); // the last qword it writes
        const bool late = m_store != nullptr && !v45 && cl == 4 && wl == 1;
        if (!late && !m_late.empty() && (past >= kVuQwords || m_late.touches(address, past)))
            settleLate();

        // The common case, without a write mask or the row modes and with a write cycle the same as the read one: each vector
        // whole into the next qword (V4-32 a plain copy), as the general loop below would write it.
        if (!masked && m_mode == 0 && cl == wl && !v45)
        {
            const uint32_t size = 32u >> vl;
            for (uint32_t i = 0; i < count; ++i)
            {
                uint32_t *lanes = m_memory.qword((address + i) & 0x3FF);
                const uint8_t *v = data + static_cast<size_t>(i) * vectorBytes;
                if (vl == 0 && components == 4)
                {
                    std::memcpy(lanes, v, 16);
                    continue;
                }
                uint32_t value[4] = {lanes[0], lanes[1], lanes[2], lanes[3]};
                for (uint32_t c = 0; c < components; ++c)
                {
                    if (size == 32)
                        std::memcpy(&value[c], v + c * 4u, 4);
                    else if (size == 16)
                    {
                        uint16_t raw;
                        std::memcpy(&raw, v + c * 2u, 2);
                        value[c] = zeroExtend ? raw : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(raw)));
                    }
                    else
                        value[c] = zeroExtend ? v[c] : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(v[c])));
                }
                if (components == 1)
                    value[1] = value[2] = value[3] = value[0];
                else if (components == 2) // the hardware writes x y x y
                    value[2] = value[0], value[3] = value[1];
                std::memcpy(lanes, value, 16);
            }
            if (m_adjustCamera && address == 0 && count >= 8)
                adjustWorldCamera(count);
            instanceUploaded(address, count);
            return bytes;
        }

        // Everything else (masks, row modes, CL != WL, V4-5): render_vif_unpack.h, made per format and row mode.
        unpack::Job job;
        job.memory = m_memory.qword(0);
        job.data = data;
        job.address = address;
        job.count = count;
        job.sourceVectors = sourceVectors;
        job.vectorBytes = vectorBytes;
        job.cl = cl;
        job.wl = wl;
        job.zeroExtend = zeroExtend;
        job.masked = masked;
        job.mask = m_mask;
        job.row = m_row;
        job.col = m_col;
        if (late && LateUnpacks::takes(job, vl, m_mode))
        {
            m_late.add(m_memory, job, vn, vl);
            return bytes;
        }
        if (late && !m_late.empty())
            settleLate();
        unpack::general(job, vn, vl, m_mode);
        if (m_adjustCamera && address == 0 && count >= 8)
            adjustWorldCamera(count);
        instanceUploaded(address, count);
        return bytes;
    }

    // A matrix row maps a world point to (x, y, z, w) by the sum of the rows times its coordinates; the screen matrix's x
    // is the camera space x times the screen scale plus the screen centre (2048, mm_Camera_ctor) times w, the clip
    // matrix's x has no centre. A view k times as wide at the same height: the scale part divided by k in both.
    // With a longer view distance (MMPC_VIEW_DISTANCE, factor d) the far plane moves out by d (moveFarPlane), and so does
    // the fog: the programs take fog = a + b / w, so b (0x11.w, in the same upload) times d gives at distance d x what was
    // had at x.
    void Vif1::adjustWorldCamera(uint32_t count)
    {
        m_adjustCamera = false;
        if (const float d = port::enhance::viewDistance(); d != 1.0f)
        {
            moveFarPlane(d);
            if (count >= 0x12)
                m_memory.setReal(0x11, 3, m_memory.real(0x11, 3) * d);
        }
        if (const float k = port::enhance::widescreen(); k != 1.0f)
        {
            constexpr float kScreenCentre = 2048.0f;
            const float a = 1.0f / k, b = kScreenCentre * (1.0f - a);
            for (uint32_t row = 0; row < 4; ++row)
                m_memory.setReal(row, 0, m_memory.real(row, 0) * a + m_memory.real(row, 3) * b);
            for (uint32_t row = 4; row < 8; ++row)
                m_memory.setReal(row, 0, m_memory.real(row, 0) * a);
        }
        // The in-between VIF1 (frame_rate above the game's): the screen and clip matrices the same upload had in the frame before, so
        // its programs show where everything was then, and the pictures drawn between the two frames blend from there
        // (render_draw.hlsl). A camera that went somewhere else altogether (another view, another place) is left as it is.
        if (m_between)
        {
            std::array<float, 32> now;
            for (uint32_t row = 0; row < 8; ++row)
                for (uint32_t lane = 0; lane < 4; ++lane)
                    now[row * 4 + lane] = m_memory.real(row, lane);
            const size_t k = m_cameras.size();
            m_cameras.push_back(now);
            if (k == 0) // the city's; the extras pass's are the same
            {
                std::copy_n(now.begin(), 16, m_view.now.begin());
                m_view.before = m_view.now;
                m_view.known = true;
            }
            if (k < m_previousCameras.size() && m_previousCameras[k] != now && sameView(m_previousCameras[k], now))
            {
                const std::array<float, 32> &before = m_previousCameras[k];
                if (k == 0)
                    std::copy_n(before.begin(), 16, m_view.before.begin());
                for (uint32_t row = 0; row < 8; ++row)
                    for (uint32_t lane = 0; lane < 4; ++lane)
                        m_memory.setReal(row, lane, before[row * 4 + lane]);
                m_moved = true;
            }
        }
    }

    // An UNPACK to `address` done: an instance slot's (0x2B on), of a part of a person, vehicle or ride when one was marked.
    void Vif1::instanceUploaded(uint32_t address, uint32_t count)
    {
        if (address != 0x2B || count < 5)
            return;
        m_instanceKnown = false;
        m_player = (m_part >> 28) == static_cast<uint32_t>(port::enhance::Mover::Player);
        if (m_between && m_part != 0)
            betweenInstance();
        m_part = 0;
    }

    // Whether two cameras (rows 0 to 3 to the screen, 4 to 7 to the clip volume, a row for each world axis and one for the origin)
    // are the same one a frame later: looking within 30 degrees of the same way, its eye within 4 tiles. A clip matrix gives a
    // point's depth along the view as its w; the eye is where the clip x, y and w are all 0.
    bool Vif1::sameView(const std::array<float, 32> &before, const std::array<float, 32> &now)
    {
        struct View
        {
            double way[3], eye[3];
            bool known;
        };
        const auto view = [](const std::array<float, 32> &camera) {
            const auto at = [&](int row, int lane) { return static_cast<double>(camera[16 + row * 4 + lane]); };
            View v{};
            const int lanes[3] = {0, 1, 3};
            double a[3][3], b[3];
            for (int i = 0; i < 3; ++i)
            {
                for (int k = 0; k < 3; ++k)
                    a[i][k] = at(k, lanes[i]);
                b[i] = -at(3, lanes[i]);
            }
            const double length = std::sqrt(a[2][0] * a[2][0] + a[2][1] * a[2][1] + a[2][2] * a[2][2]);
            const auto det = [](const double (&m)[3][3]) {
                return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
            };
            const double whole = det(a);
            v.known = length > 0.0 && whole != 0.0;
            if (!v.known)
                return v;
            for (int k = 0; k < 3; ++k)
            {
                v.way[k] = a[2][k] / length;
                double with[3][3];
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        with[i][j] = j == k ? b[i] : a[i][j];
                v.eye[k] = det(with) / whole;
            }
            return v;
        };
        const View a = view(before), b = view(now);
        if (!a.known || !b.known)
            return false;
        double turn = 0.0, step = 0.0;
        for (int k = 0; k < 3; ++k)
            turn += a.way[k] * b.way[k], step += (a.eye[k] - b.eye[k]) * (a.eye[k] - b.eye[k]);
        return turn >= 0.866 && step <= 16.0;
    }

    // The in-between VIF1: the instance matrix just uploaded (0x2C to 0x2F, the last w being the draw mode) as the same part had it
    // in the frame before. A part that was not drawn then, or that
    // jumped (more than a tile, or an axis turned by over 60 degrees: placed somewhere else, or its animation started over),
    // stays where the frame has it.
    void Vif1::betweenInstance()
    {
        constexpr uint32_t kMatrix = 0x2C;
        std::array<float, 16> now;
        for (uint32_t row = 0; row < 4; ++row)
            for (uint32_t lane = 0; lane < 4; ++lane)
                now[row * 4 + lane] = m_memory.real(kMatrix + row, lane);
        m_instanceNow = now;
        m_instanceKnown = true;
        Part &part = m_parts[m_part];
        if (part.frame != m_frame)
        {
            part.continued = part.frame + 1 == m_frame;
            part.before = part.now;
            part.now = now;
            part.frame = m_frame;
        }
        const std::array<float, 16> &before = part.before;
        if (!part.continued)
            ++m_counts.fresh;
        if (!part.continued || now == before)
            return;
        ++m_counts.jumped; // until it proves not to have
        const auto dot = [](const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
        const float step[3] = {now[12] - before[12], now[13] - before[13], now[14] - before[14]};
        if (!(dot(step, step) <= 1.0f))
            return;
        for (int axis = 0; axis < 3; ++axis)
        {
            const float *a = &now[axis * 4], *b = &before[axis * 4];
            if (!(dot(a, b) >= 0.5f * std::sqrt(dot(a, a) * dot(b, b))))
                return;
        }
        for (uint32_t row = 0; row < 4; ++row)
            for (uint32_t lane = 0; lane < 3; ++lane)
                m_memory.setReal(kMatrix + row, lane, before[row * 4 + lane]);
        --m_counts.jumped;
        ++m_counts.moving;
        m_moved = true;
    }

    // The far plane d times farther. The programs drop a triangle when a corner fails the clip test, +z included, and the
    // depth past the far plane falls below the far depth (the renderer takes it as 0), so what the extras pass draws past
    // the camera's far plane (50 for the city camera, while the game's own terrain stops at 28 to 35) would not show.
    // The clip matrix's z is P z + Q of the camera space z (its w), with P = (f + n) / (f - n) and Q = -2 f n / (f - n);
    // the screen matrix's z is A + B z, so after the divide by w = z the depth is A / z + B: the near depth at n and the far
    // depth at f (Camera_UpdateProjection). Under a camera's view (affine) rows 0 to 2 have z = P w and z = B w, and row 3
    // gives Q and A; n, f and the two depths follow. Both are rebuilt for d f and applied to each row as z' = alpha z +
    // beta w, which keeps the rest of the matrices as the game made them.
    void Vif1::moveFarPlane(float d)
    {
        // z / w of the row among rows 0 to 2 with the largest w (the view direction's largest component)
        const auto ratio = [&](uint32_t first) {
            uint32_t best = first;
            for (uint32_t row = first + 1; row < first + 3; ++row)
                if (std::fabs(m_memory.real(row, 3)) > std::fabs(m_memory.real(best, 3)))
                    best = row;
            return static_cast<double>(m_memory.real(best, 2)) / m_memory.real(best, 3);
        };
        const auto constant = [&](uint32_t first, double r) {
            return static_cast<double>(m_memory.real(first + 3, 2)) - r * m_memory.real(first + 3, 3);
        };
        const double p = ratio(4), q = constant(4, p);
        const double n = -q / (p + 1.0), f = -q / (p - 1.0);
        const double b = ratio(0), a = constant(0, b);
        const double nearDepth = a / n + b, farDepth = a / f + b;
        static std::atomic<bool> s_logged{false}; // the first camera's values, once, to see what the upload holds
        if (!s_logged.exchange(true, std::memory_order_relaxed))
        {
            std::cerr << "[render] view distance: the world camera's near " << n << ", far " << f << " (depth " << nearDepth << " to "
                      << farDepth << "), far moved to " << f * d << std::endl;
        }
        if (!(n > 0.0 && f > n && std::isfinite(f)) || a == 0.0)
            return; // not a perspective camera of this kind: left as it is
        const double far = f * static_cast<double>(d);
        const double p2 = (far + n) / (far - n), q2 = -2.0 * far * n / (far - n);
        const double a2 = far * n * (nearDepth - farDepth) / (far - n), b2 = (farDepth * far - nearDepth * n) / (far - n);
        const auto apply = [&](uint32_t first, double alpha, double beta) {
            for (uint32_t row = first; row < first + 4; ++row)
                m_memory.setReal(row, 2, static_cast<float>(alpha * m_memory.real(row, 2) + beta * m_memory.real(row, 3)));
        };
        const double alphaClip = q2 / q, alphaScreen = a2 / a;
        apply(4, alphaClip, p2 - alphaClip * p);
        apply(0, alphaScreen, b2 - alphaScreen * b);
    }

    // MSCAL / MSCNT: the run gets TOPS as TOP, then the double buffer flips.
    void Vif1::start(int32_t entry)
    {
        const uint32_t top = m_tops & 0x3FF, itop = m_itops & 0x3FF;
        m_tops = (m_dbf ? m_base : m_base + m_ofst) & 0x3FF;
        m_dbf = !m_dbf;
        VuProgram *program = nativeProgram(m_program, m_set);
        if (program == nullptr)
        {
            ++m_missing[m_program];
            return;
        }
        VuPacketList &packets = m_out->packetsForRun();
        packets.clear();
        packets.setStore(m_store);
        packets.setPlayer(m_player);
        if (!m_late.empty() && !program->leavesLate(m_late.low()))
            settleLate();
        packets.setLate(m_late.empty() ? nullptr : &m_late);
        if (m_between)
        {
            program->inFrame(m_frame);
            program->decideBy(m_cameras.empty() ? nullptr : m_cameras.back().data(), m_instanceKnown ? m_instanceNow.data() : nullptr);
        }
        runVuProgram(*program, m_memory, entry, top, itop, packets);
        if (m_between && program->inFrame(m_frame))
            m_moved = true;
        m_out->vuPackets(packets);
    }
}
