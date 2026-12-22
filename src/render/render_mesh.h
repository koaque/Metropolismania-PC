#pragma once

// The game's models as the renderer keeps them (plan GG, docs/RENDERER.md). A mesh is a DMA chain inside its .A3D file: GS
// register writes for its materials, then strips, each a header of two qwords and three or four arrays of vertex data, and an
// MSCNT. Every instance in a frame list CALLs that chain again, so the same megabytes went through the game thread's copy of the
// list, two VIF1s and an upload, every frame.
//
// Here the chain is read once. The frame list's copy gets a mark in its place (render_vif.h kMeshMark), VIF1 hands the whole mesh
// to the model program as one run, and its vertices stay on the GPU. What it holds is read again only when the game writes to
// the memory it lies in, which the runtime watches (ps2_guest_snapshot.h).

#include <atomic>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mm::render
{
    // One strip of a mesh.
    struct MeshBatch
    {
        uint32_t header[8] = {}; // its first two qwords: the GIF tag, the vertex count, a colour-table index and two more tag words
        uint32_t at = 0;         // its vertices in Mesh::vertices: positions, normals, colours and, when textured, S and T
        uint32_t count = 0;      // vertices (the count in the header)
        uint32_t brought = 0;    // vertices its UNPACKs bring: as many, or a few more to fill a quadword
        uint32_t from[4] = {};   // and where in Mesh::stream: positions, normals, colours, S and T
        bool textured = false;   // it brings S and T
        bool signedColour = false;
        uint32_t q = 0, w = 0;   // and the words its UNPACK puts beside them, from ROW

        int32_t colour() const { return static_cast<int16_t>(header[6]); }
    };

    // GS register writes, then strips.
    struct MeshPart
    {
        uint32_t gif = 0, gifBytes = 0; // a DIRECT's data in Mesh::stream (none: 0 bytes)
        uint32_t first = 0, batches = 0;
    };

    struct Mesh
    {
        const uint64_t id = next();    // no two have the same, ever: what the GPU's copy of its vertices is known by
        std::vector<uint8_t> stream;   // what the chain sends, as the frame list's copy would have it
        std::vector<uint8_t> vertices; // 28 bytes a vertex, 20 without S and T
        std::vector<MeshBatch> batches;
        std::vector<MeshPart> parts;
        uint32_t most = 0;                            // the most vertices a batch brings
        int32_t lowestColour = 0, highestColour = 0;  // the batches' colour-table indices
        // what it leaves in VIF1's registers
        uint32_t cl = 1, wl = 1;
        bool setsMask = false, setsRow = false;
        uint32_t mask = 0, row[4] = {};

        static uint64_t next()
        {
            static std::atomic<uint64_t> s_last{0};
            return s_last.fetch_add(1, std::memory_order_relaxed) + 1u;
        }
    };

    // Reads what `mesh.stream` holds into the rest of it; false when it is not a mesh as the game's are (then it goes through
    // VIF1 as any other data).
    bool readMesh(Mesh &mesh);

    // The game thread's: the meshes met, by the address of their chain.
    class MeshCache
    {
    public:
        // Before the chains of a transfer are walked: what was written since the last time. False when the cache is of no use here
        // (writes cannot be watched).
        bool begin(uint8_t *rdram);
        // The mesh whose chain starts at `address`, null when there is none there. It lives on while a frame that used it does
        // (takeUsed).
        const Mesh *find(uint32_t address);
        // The meshes found since the last call, each once.
        std::vector<std::shared_ptr<const Mesh>> takeUsed();

        struct Counts
        {
            uint64_t found = 0, read = 0, again = 0, refused = 0; // found; read new; looked at again and unchanged; not meshes
        };
        const Counts &counts() const { return m_counts; }

    private:
        struct Entry
        {
            std::shared_ptr<const Mesh> mesh; // null: no mesh there
            std::vector<std::pair<uint32_t, uint32_t>> pages; // the pages its chain and data lie in: first, count
            uint64_t readAt = 0;  // the transfer it was last read (or compared) in
            uint64_t foundAt = 0; // and last found in
            bool used = false;    // since takeUsed
        };
        bool startsMesh(uint32_t address) const;
        bool walk(uint32_t address, std::vector<uint8_t> &stream, std::vector<std::pair<uint32_t, uint32_t>> &ranges) const;
        void watch(const std::vector<std::pair<uint32_t, uint32_t>> &pages);
        bool written(const Entry &entry) const;
        void dropUnused();

        uint8_t *m_rdram = nullptr;
        uint64_t m_transfer = 0;
        std::unordered_map<uint32_t, Entry> m_entries;
        std::vector<Entry *> m_used;
        std::vector<std::shared_ptr<const Mesh>> m_usedMeshes; // and what they were then (an entry may be read anew meanwhile)
        std::vector<uint8_t> m_watched;       // per page: a mesh lies in it
        std::vector<uint64_t> m_writtenAt;    // per watched page: the last transfer before which it was written
        std::vector<uint32_t> m_pages;        // scratch
        std::vector<uint8_t> m_stream;
        std::vector<std::pair<uint32_t, uint32_t>> m_ranges;
        Counts m_counts;
    };
}
