#pragma once

// The renderer's VIF1 (plan N4): the VIF codes of a transfer, in order. DIRECT payloads go to the GS; UNPACK fills the
// renderer's copy of VU1 data memory with the hardware's write cycle, mask and row modes; MSCAL and MSCNT run the native
// version of the loaded VU1 program (render_vu1.h) with the double buffer's TOP as the VIF sets it.

#include "render_gs.h"
#include "render_vu1.h"

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <vector>

namespace mm::render
{
    // The chain walker marks a DMA CALL into a microcode upload packet with two NOPs that carry the packet's address (VIF
    // NOP ignores its NUM and IMMEDIATE fields), so the VIF knows which program the next MPG loads.
    constexpr uint32_t kProgramMarkLow = 0xA5, kProgramMarkHigh = 0xA6;
    // And a tag the port marked (port::enhance::markFrameList, widened frames only) with one carrying the span: the HUD or a
    // backdrop starts, or the world camera's packet follows (its upload is adjusted, see m_adjustCamera).
    constexpr uint32_t kSpanMark = 0xA7;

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

    // MMPC_HIGH_REFRESH: the program runs of the in-between VIF1 (Vif1::setBetween), which runs each transfer just before the
    // main one does: their packets in order, one list a run, taken by the main VIF1's output run for run (the runs match one
    // for one, since both take the same VIF codes). Its DIRECT payloads and spans are the main one's to send, so they are
    // dropped here. Render thread only.
    class BetweenRuns final : public GsInput
    {
    public:
        void gif(const uint8_t *, size_t) override {}
        VuPacketList &packetsForRun() override { return m_current; }
        void vuPackets(VuPacketList &packets) override
        {
            m_runs.push_back(std::move(packets));
            if (!m_spare.empty())
            {
                packets = std::move(m_spare.back());
                m_spare.pop_back();
            }
            else
                packets = VuPacketList{};
        }
        void beginSpan(uint8_t) override {}
        void tintExtras(bool) override {}
        // The in-between packets of the main VIF1's next run (null when none is waiting), then taken off with pop().
        VuPacketList *front() { return m_runs.empty() ? nullptr : &m_runs.front(); }
        void pop()
        {
            if (m_runs.empty())
                return;
            if (m_spare.size() < 16)
            {
                m_runs.front().clear();
                m_spare.push_back(std::move(m_runs.front()));
            }
            m_runs.pop_front();
        }

    private:
        VuPacketList m_current;
        std::deque<VuPacketList> m_runs;
        std::vector<VuPacketList> m_spare;
    };

    class DirectGsInput final : public GsInput
    {
    public:
        explicit DirectGsInput(Gs &gs) : m_gs(gs) {}
        void gif(const uint8_t *data, size_t bytes) override { m_gs.gif(data, bytes); }
        VuPacketList &packetsForRun() override { return m_packets; }
        void vuPackets(VuPacketList &packets) override
        {
            // with an in-between VIF1: its packets of the same run, packet for packet when the run made as many
            VuPacketList *between = m_between != nullptr ? m_between->front() : nullptr;
            if (between != nullptr && between->size() != packets.size())
                between = nullptr;
            size_t i = 0;
            for (const VuPacket &packet : packets)
                m_gs.vuPacket(packet, between != nullptr ? &(*between)[i++] : nullptr);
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
        // From here on the output goes to `out` (the split's stream) instead of the GS model; nullptr goes back to it.
        void setOutput(GsInput *out) { m_out = out != nullptr ? out : &m_direct; }
        // The GS model's own output (no GS thread) pairs each run with the in-between VIF1's (MMPC_HIGH_REFRESH).
        void pairWith(BetweenRuns *between) { m_direct.pairWith(between); }

        // MMPC_HIGH_REFRESH: this is the in-between VIF1. At each upload of the world camera (Span::WorldCamera) it keeps the
        // camera's screen and clip matrices as the frame has them, and sets them halfway from the frame before's (the same
        // upload by count in the frame), so its programs draw the world as seen halfway between the two frames. frameEnd()
        // starts the next frame; movedThisFrame() says whether any camera differed from the frame before's.
        void setBetween(bool on) { m_between = on; }
        void frameEnd()
        {
            m_previousCameras.swap(m_cameras);
            m_cameras.clear();
            m_movedLast = m_moved;
            m_moved = false;
        }
        bool movedLastFrame() const { return m_movedLast; }

        // Per frame: program runs that had no native version (upload packet -> runs), for the stats.
        std::map<uint32_t, uint32_t> &missingRuns() { return m_missing; }
        VuMemory &memory() { return m_memory; }

    private:
        size_t unpack(uint32_t code, const uint8_t *data, size_t available);
        void start(int32_t entry);

        DirectGsInput m_direct;
        GsInput *m_out;
        VuMemory m_memory;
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
        std::map<uint32_t, uint32_t> m_missing;
    };
}
