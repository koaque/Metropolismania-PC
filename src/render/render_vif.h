#pragma once

// The renderer's VIF1 (plan N4): the VIF codes of a transfer, in order. DIRECT payloads go to the GS; UNPACK fills the
// renderer's copy of VU1 data memory with the hardware's write cycle, mask and row modes; MSCAL and MSCNT run the native
// version of the loaded VU1 program (render_vu1.h) with the double buffer's TOP as the VIF sets it.

#include "render_gs.h"
#include "render_vif_late.h"
#include "render_vu1.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#endif

namespace mm::render
{
    // The chain walker marks a DMA CALL into a microcode upload packet with two NOPs that carry the packet's address (VIF
    // NOP ignores its NUM and IMMEDIATE fields), so the VIF knows which program the next MPG loads.
    constexpr uint32_t kProgramMarkLow = 0xA5, kProgramMarkHigh = 0xA6;
    // And a tag the port marked (port::enhance::markFrameList, widened frames only) with one carrying the span: the HUD or a
    // backdrop starts, or the world camera's packet follows (its upload is adjusted, see m_adjustCamera).
    constexpr uint32_t kSpanMark = 0xA7;
    // And, for the in-between picture (MMPC_HIGH_REFRESH), an instance slot's tag with two that carry which part of which
    // person, vehicle or ride it holds (port::enhance::instancePart).
    constexpr uint32_t kPartMarkLow = 0xA8, kPartMarkHigh = 0xA9;
    // And where a mesh the renderer keeps (render_mesh.h) stood in the chain, a quadword that starts with one: the Mesh's address
    // follows in its upper half.
    constexpr uint32_t kMeshMark = 0xAA;
    // The copied list leaves out what it has already, each time with a quadword that starts with one of these: a chain called again
    // (where its first copy lies in this transfer, and its bytes); a microcode packet, whose program the marks before name (only
    // which one it is matters here); and a list kept in a buffer of its own (its bytes, its address).
    constexpr uint32_t kAgainMark = 0xAB, kLoadedMark = 0xAC, kSpliceMark = 0xAD;

    // Where VIF1 hands what it produces, in the order it meets it: DIRECT payloads, each program run's packets, and the span
    // marks. The GS model itself (DirectGsInput, one render thread) or the stream to a GS thread of its own (render_native.cpp,
    // MMPC_GS_THREAD). VIF1 reads nothing back.
    class GsInput
    {
    public:
        virtual ~GsInput() = default;
        // A DIRECT payload. `data` lies in the transfer being run; it stays valid until the transfer is done with.
        virtual void gif(const uint8_t *data, size_t bytes) = 0;
        // The list the next program run fills (emptied first by VIF1), and then that run's packets.
        virtual VuPacketList &packetsForRun() = 0;
        virtual void vuPackets(VuPacketList &packets) = 0;
        virtual void beginSpan(uint8_t span) = 0;
        virtual void tintExtras(bool on) = 0;
    };

    // MMPC_HIGH_REFRESH: the program runs of the in-between VIF1 (Vif1::setBetween), which takes each transfer beside the main
    // one, on a thread of its own when the transfer is long: their packets in order, one list a run, taken by the main VIF1's
    // output run for run (the runs match one for one, since both take the same VIF codes). One thread writes and one reads;
    // whichever is ahead waits. The in-between one's DIRECT payloads and spans are the main one's to send, so they are dropped.
    class BetweenRuns final : public GsInput
    {
    public:
        // Room for the runs of a transfer short enough to be taken whole by one thread after the other (kShortTransfer: a run
        // takes a VIF code of 4 bytes at least).
        static constexpr uint32_t kRuns = 512;
        static constexpr size_t kShortTransfer = 4u * (kRuns - 1);

        // Room for `runs` runs (a power of two), before any run: for both VIF1s on one thread whatever the transfer.
        void setRoom(uint32_t runs) { m_runs = std::vector<VuPacketList>(runs); }

        void gif(const uint8_t *, size_t) override {}
        VuPacketList &packetsForRun() override { return m_current; }
        void vuPackets(VuPacketList &packets) override
        {
            const uint32_t at = m_written.load(std::memory_order_relaxed);
            for (uint32_t tries = 0; at - m_taken.load(std::memory_order_acquire) >= m_runs.size(); ++tries)
                pause(tries);
            std::swap(m_runs[at % m_runs.size()], packets);
            m_written.store(at + 1, std::memory_order_release);
        }
        void beginSpan(uint8_t) override {}
        void tintExtras(bool) override {}

        // The main VIF1's side: begin() before a transfer is handed to the in-between one, which calls finish() at its end.
        void begin() { m_running.store(true, std::memory_order_relaxed); }
        void finish() { m_running.store(false, std::memory_order_release); }
        void waitFinished() const
        {
            for (uint32_t tries = 0; m_running.load(std::memory_order_acquire); ++tries)
                pause(tries);
        }
        // The in-between packets of the main VIF1's next run, once they are there (null when the transfer had no more), then
        // taken off with pop().
        VuPacketList *front()
        {
            const uint32_t at = m_taken.load(std::memory_order_relaxed);
            for (uint32_t tries = 0; m_written.load(std::memory_order_acquire) == at; ++tries)
            {
                if (!m_running.load(std::memory_order_acquire) && m_written.load(std::memory_order_acquire) == at)
                    return nullptr;
                pause(tries);
            }
            return &m_runs[at % m_runs.size()];
        }
        void pop()
        {
            const uint32_t at = m_taken.load(std::memory_order_relaxed);
            if (m_written.load(std::memory_order_acquire) != at)
                m_taken.store(at + 1, std::memory_order_release);
        }

    private:
        // The other side is a run or so away: a short spin, then the rest of the time slice to whoever can use it.
        static void pause(uint32_t tries)
        {
            if (tries < 2000)
                spinPause();
            else
                std::this_thread::yield();
        }
        static void spinPause()
        {
#if defined(_M_X64) || defined(__x86_64__)
            _mm_pause();
#endif
        }

        VuPacketList m_current;
        std::vector<VuPacketList> m_runs = std::vector<VuPacketList>(kRuns);
        alignas(64) std::atomic<uint32_t> m_written{0};
        alignas(64) std::atomic<uint32_t> m_taken{0};
        alignas(64) std::atomic<bool> m_running{false};
    };

    // MMPC_HIGH_REFRESH: `take(packet, twin)` for each packet of a run, with the in-between run's packet it pairs with (null for
    // none). The same data makes the same packets in both runs, so a run pairs packet for packet when both made as many;
    // only the buildings' clipping mode differs, where the halfway camera may cut other triangles than the frame's: there the
    // strips pair in order (when both runs made as many) and a fan only with the in-between run's fan of the same triangle cut
    // by the same planes, whose corners come out in the same order (VuPacket::fan; by place in the run, a fan could take
    // another triangle's corners).
    template <typename Take>
    void pairRun(const VuPacketList &packets, const VuPacketList *between, Take &&take)
    {
        bool fans = false;
        size_t strips = 0, betweenStrips = 0;
        if (between != nullptr)
        {
            for (const VuPacket &packet : packets)
                fans = fans || packet.fan != 0, strips += packet.fan == 0 ? 1u : 0u;
            for (const VuPacket &packet : *between)
                fans = fans || packet.fan != 0, betweenStrips += packet.fan == 0 ? 1u : 0u;
            if (fans ? strips != betweenStrips : between->size() != packets.size())
                between = nullptr;
        }
        if (between == nullptr || !fans)
        {
            size_t i = 0;
            for (const VuPacket &packet : packets)
                take(packet, between != nullptr ? &(*between)[i++] : nullptr);
            return;
        }
        size_t nextStrip = 0;
        for (const VuPacket &packet : packets)
        {
            const VuPacket *twin = nullptr;
            if (packet.fan == 0)
            {
                while (nextStrip < between->size() && (*between)[nextStrip].fan != 0)
                    ++nextStrip;
                if (nextStrip < between->size())
                    twin = &(*between)[nextStrip++];
            }
            else
                for (const VuPacket &other : *between)
                    if (other.fan == packet.fan && other.fanClip == packet.fanClip && other.vertices.size() == packet.vertices.size())
                    {
                        twin = &other;
                        break;
                    }
            take(packet, twin);
        }
    }

    class DirectGsInput final : public GsInput
    {
    public:
        explicit DirectGsInput(Gs &gs) : m_gs(gs) {}
        void gif(const uint8_t *data, size_t bytes) override { m_gs.gif(data, bytes); }
        VuPacketList &packetsForRun() override { return m_packets; }
        void vuPackets(VuPacketList &packets) override
        {
            // with an in-between VIF1: its packets of the same run (pairRun)
            pairRun(packets, m_between != nullptr ? m_between->front() : nullptr,
                    [this](const VuPacket &packet, const VuPacket *twin) { m_gs.vuPacket(packet, twin); });
            if (m_between != nullptr)
                m_between->pop();
        }
        void beginSpan(uint8_t span) override { m_gs.beginSpan(span); }
        void tintExtras(bool on) override { m_gs.tintExtras(on); }
        void pairWith(BetweenRuns *between) { m_between = between; }

    private:
        Gs &m_gs;
        VuPacketList m_packets; // one list, reused run after run (its buffers are kept)
        BetweenRuns *m_between = nullptr;
    };

    class Vif1
    {
    public:
        // `set`: the native programs' instances it runs (render_vu1.h nativeProgram); 1 for the in-between VIF1.
        explicit Vif1(Gs &gs, int set = 0) : m_direct(gs), m_out(&m_direct), m_set(set) {}
        Vif1(const Vif1 &) = delete; // m_out may point at its own m_direct
        Vif1 &operator=(const Vif1 &) = delete;

        void run(const uint8_t *data, size_t size);
        // The model strips of the runs from here on are put off into `store` (render_vu1.h StripStore); null: made at once.
        void setStore(StripStore *store) { m_store = store; }
        // From here on the output goes to `out` (the split's stream) instead of the GS model; nullptr goes back to it.
        void setOutput(GsInput *out) { m_out = out != nullptr ? out : &m_direct; }
        // The GS model's own output (no GS thread) pairs each run with the in-between VIF1's (MMPC_HIGH_REFRESH).
        void pairWith(BetweenRuns *between) { m_direct.pairWith(between); }

        // MMPC_HIGH_REFRESH: this is the in-between VIF1. At each upload of the world camera (Span::WorldCamera) it keeps the
        // camera's screen and clip matrices as the frame has them, and sets them halfway from the frame before's (the same
        // upload by count in the frame), so its programs draw the world as seen halfway between the two frames. frameEnd()
        // starts the next frame; movedThisFrame() says whether any camera differed from the frame before's.
        void setBetween(bool on) { m_between = on; }
        // The in-between VIF1 back from a rest (render_native.cpp betweenFrameEnd: a display under 90 Hz), at a frame end:
        // `main`'s memory and registers, as it would have them had it run the transfers it missed, and its halfway
        // bookkeeping from nothing (no camera or part of a frame before, so its first frame back is drawn as the frame is).
        void followFrom(const Vif1 &main);
        void frameEnd()
        {
            m_previousCameras.swap(m_cameras);
            m_cameras.clear();
            m_movedLast = m_moved;
            m_moved = false;
            m_countsLast = m_counts;
            m_counts = {};
            ++m_frame;
            if ((m_frame & 0x3FFu) == 0) // those long gone
                std::erase_if(m_parts, [this](const auto &entry) { return entry.second.frame + 1 < m_frame; });
        }
        bool movedLastFrame() const { return m_movedLast; }
        // The parts of the frame before last frameEnd(): shown halfway, left because they jumped, and not drawn the frame before.
        struct PartCounts
        {
            uint32_t halfway = 0, jumped = 0, fresh = 0;
        };
        const PartCounts &partsLastFrame() const { return m_countsLast; }

        // Per frame: program runs that had no native version (upload packet -> runs), for the stats.
        std::map<uint32_t, uint32_t> &missingRuns() { return m_missing; }
        VuMemory &memory() { return m_memory; }

    private:
        void codes(const uint8_t *data, size_t size);
        void mesh(const Mesh &mesh);
        void settleLate();
        size_t unpack(uint32_t code, const uint8_t *data, size_t available);
        void start(int32_t entry);

        DirectGsInput m_direct;
        GsInput *m_out;
        StripStore *m_store = nullptr;
        VuMemory m_memory;
        LateUnpacks m_late; // empty between transfers: their data lies in the transfer
        const uint8_t *m_transfer = nullptr; // where the transfer run starts (kAgainMark)
        uint32_t m_cl = 1, m_wl = 1, m_mode = 0, m_mask = 0;
        uint32_t m_row[4] = {}, m_col[4] = {};
        uint32_t m_base = 0, m_ofst = 0, m_tops = 0, m_itops = 0;
        bool m_dbf = false;
        uint32_t m_markLow = 0, m_pending = 0, m_program = 0;
        // Widescreen and view distance (port::enhance::Span::WorldCamera): the next upload of the camera block to VU1 0 gets
        // its screen matrix (0x00-0x03) and clip matrix (0x04-0x07) narrowed in x by the widescreen factor k about the
        // screen centre, so the programs draw the k times wider view into the 640 pixels the renderer then shows k times
        // as wide; and with a view distance d, its far plane and fog moved out d times.
        bool m_adjustCamera = false;
        void adjustWorldCamera(uint32_t count);
        int m_set = 0;
        bool m_between = false, m_moved = false, m_movedLast = false;
        std::vector<std::array<float, 32>> m_cameras, m_previousCameras; // rows 0 to 7 of each world camera upload
        void moveFarPlane(float d);
        // The parts of the people, vehicles and rides drawn, for the in-between VIF1: each one's matrix in the last frame that
        // drew it and in the one before that.
        struct Part
        {
            std::array<float, 16> now{}, before{};
            uint32_t frame = 0;     // the frame `now` is from
            bool continued = false; // `before` is from the frame before it
        };
        std::unordered_map<uint32_t, Part> m_parts;
        uint32_t m_frame = 1;
        uint32_t m_partLow = 0, m_part = 0; // the part whose instance is uploaded next
        PartCounts m_counts, m_countsLast;
        void betweenInstance();
        std::map<uint32_t, uint32_t> m_missing;
    };
}
