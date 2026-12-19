// The ground: the stage's terrain made from its map (mm_TerrainGen_*), and the VU1 packets that draw it.

#include "enhance.h"
#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <algorithm>

namespace mm
{
    using packet::addressOf;
    using packet::putFloats;
    using packet::putWords;
    using packet::tagAddress;

    // ---- making the terrain

    namespace
    {
        constexpr int kMapSize = 128;

        MapTile &tileAt(GuestPtr<CityMap> map, int x, int z) { return map->tiles[x + z * kMapSize]; }
    }

    // Terrain generation: marks the objects of the low tiles (height 0.1 or below) whose centres lie within
    // `radius` of tile (x, z)'s with a weed row (the object's look[4]). Kind 2 only where none is set,
    // kind 0 clears; other kinds take each tile with a chance falling off with the distance (a random 0..9 at
    // most ten times the fraction of the radius left). Distances on VU0; the original's frame is reserved
    // whole and its two points kept at their offsets.
    void TerrainGen_ScatterObjects(GuestPtr<CityMap> map, int x, int z, int kind, ps2f radius)
    {
        using namespace vu0;
        port::GuestFrame<0xC0> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> centre{sp + 0x80u}, point{sp + 0x90u}, distance{sp + 0xB0u};
        const ps2f half = 0.5f, middle = 64.0f;
        const auto toFloat = [](int v) { return ps2f(static_cast<float>(v)); };
        const auto place = [&](GuestPtr<Vec4> at, int tx, int tz) {
            at->x = half + (toFloat(tx) - middle);
            at->y = 0.0f;
            at->z = (toFloat(kMapSize - tz) - middle) - half;
            at->w = 1.0f;
        };
        place(centre, x, z);
        const int reach = sdk::fptosi(ps2f(1.0f) + radius);
        const int x0 = std::max(x - reach - 4, 0);
        const int z0 = std::max(z - reach - 4, 0);
        const int x1 = x + reach + 4 < kMapSize ? x + reach + 4 : kMapSize - 1;
        const int z1 = z + reach + 4 < kMapSize ? z + reach + 4 : kMapSize - 1;
        for (int tz = z0; tz < z1; ++tz)
        {
            if (tz < 0 || tz >= kMapSize)
                continue;
            for (int tx = x0; tx < x1; ++tx)
            {
                if (tx < 0 || tx >= kMapSize)
                    continue;
                if (ps2f(0.1f) < tileAt(map, tx, tz).height)
                    continue;
                place(point, tx, tz);
                vf(4) = load(centre);
                vf(5) = load(point);
                set(vf(6), sub(vf(5), vf(4)), XYZW);
                set(vf(7), mul(vf(6), vf(6)), XYZ);
                set(vf(8), add(vf(7), lane(vf(7), 1)), X);
                set(vf(8), add(vf(8), lane(vf(7), 2)), X);
                q() = sqrtQ(vu0::x(vf(8)));
                set(vf(9), add(vf(0), _mm_set1_ps(q())), XYZW);
                store(distance, vf(9));
                const ps2f d = distance->x;
                if (!(d < radius))
                    continue;
                const GuestPtr<uint8_t> mark = Map_GetTileObject(map, tx, tz).field(&MapObject::look) + 4; // the weed row
                if (kind == 2)
                {
                    if (*mark == 0)
                        *mark = 2;
                }
                else if (kind == 0)
                    *mark = 0;
                else
                {
                    const int chance = sdk::fptosi(ps2f(10.0f) * (ps2f(1.0f) - d / radius));
                    const int roll = static_cast<int32_t>(Random_Next()) % 10;
                    if (!(chance < roll))
                        *mark = static_cast<uint8_t>(kind);
                }
            }
        }
    }

    // Terrain generation: how far, in tiles, the nearest water lies from tile (x, z) along the four axes: a lowered tile,
    // height above 0, which is below ground level since heights grow downwards. Up to 15 (100 when there is none; the
    // distance counts the steps all four directions were clear for).
    ps2f TerrainGen_StepsToWater(GuestPtr<CityMap> map, int x, int z)
    {
        const auto lowered = [&](int tx, int tz) {
            if (tx < 0 || tx >= kMapSize || tz < 0 || tz >= kMapSize)
                return false;
            return !(tileAt(map, tx, tz).height <= ps2f(0.0f));
        };
        ps2f steps(0.0f);
        for (int d = 0; d < 16; ++d)
        {
            if (lowered(x + d, z) || lowered(x - d, z) || lowered(x, z + d) || lowered(x, z - d))
                return steps;
            steps = steps + ps2f(1.0f);
        }
        return ps2f(100.0f);
    }

    // Terrain generation: raises the land within `radius` of tile (x, z)'s centre (the tiles in a window `reach` + 4
    // wide) into a hill. Heights grow downwards, so higher is smaller: a tile `s` steps from the water (StepsToWater,
    // above 0; water is left alone) takes strength * (radius - distance) / radius, but rises no higher than 0.022 * s *
    // s (the slope down to the shore) and than `top`, where that is higher than the tile stands. Distances on VU0, as
    // the scatter; the original's frame is reserved whole and its points kept at their offsets.
    void TerrainGen_Hill(GuestPtr<CityMap> map, int cx, int cz, ps2f strength, ps2f radius, ps2f top)
    {
        using namespace vu0;
        port::GuestFrame<0x90> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> centre{sp + 0x50u}, point{sp + 0x60u}, distance{sp + 0x80u};
        const ps2f half = 0.5f, middle = 64.0f;
        const auto place = [&](GuestPtr<Vec4> at, int tx, int tz) {
            at->x = half + (fromInt(tx) - middle);
            at->y = 0.0f;
            at->z = (fromInt(kMapSize - tz) - middle) - half;
            at->w = 1.0f;
        };
        place(centre, cx, cz);
        const int reach = sdk::fptosi(ps2f(1.0f) + radius);
        const int x0 = std::max(cx - reach - 4, 0);
        const int z0 = std::max(cz - reach - 4, 0);
        const int x1 = cx + reach + 4 < kMapSize ? cx + reach + 4 : kMapSize;
        const int z1 = cz + reach + 4 < kMapSize ? cz + reach + 4 : kMapSize;
        for (int z = z0; z < z1; ++z)
        {
            if (z < 0 || z >= kMapSize)
                continue;
            for (int x = x0; x < x1; ++x)
            {
                if (x < 0 || x >= kMapSize)
                    continue;
                place(point, x, z);
                vf(4) = load(centre);
                vf(5) = load(point);
                set(vf(6), sub(vf(5), vf(4)), XYZW);
                set(vf(7), mul(vf(6), vf(6)), XYZ);
                set(vf(8), add(vf(7), lane(vf(7), 1)), X);
                set(vf(8), add(vf(8), lane(vf(7), 2)), X);
                q() = sqrtQ(vu0::x(vf(8)));
                set(vf(9), add(vf(0), _mm_set1_ps(q())), XYZW);
                store(distance, vf(9));
                const ps2f d = distance->x;
                if (!(d < radius))
                    continue;
                const ps2f steps = TerrainGen_StepsToWater(map, x, z);
                if (steps <= ps2f(0.0f))
                    continue;
                const ps2f squared = steps * steps;
                ps2f pull = (strength * (radius - d)) / radius;
                const ps2f cap = -(ps2f(0.022f) * squared);
                if (pull <= cap)
                    pull = cap;
                if (pull <= top)
                    pull = top;
                if (pull < tileAt(map, x, z).height)
                    tileAt(map, x, z).height = pull;
            }
        }
    }

    // Terrain generation: a round bump of strength `height` and reach `radius` at tile (x, z)'s centre. Each tile
    // within the radius takes a pull: the height scaled by the fraction of the radius left (at most 3.2), or for mode 3
    // the fourth power of that fraction cut to 0..1 after scaling by 4, and from then on, for every later tile too, the
    // mode is 0. When the pull is larger in size than the tile's height (soft doubles), mode 0 averages the two, 1
    // takes the smaller, 2 the larger, other modes leave the tile; every tile is then held to 3.2 at most (the
    // deepest), and with flag 0x20 a tile lowered below ground level (above 0) gets tile flag 0x20 (the sea). (The
    // original leaves a float in f0, which its callers do not read.)
    void TerrainGen_ApplyBump(GuestPtr<CityMap> map, int x, int z, int mode, uint32_t flags, ps2f height, ps2f radius)
    {
        using namespace vu0;
        port::GuestFrame<0xD0> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> centre{sp + 0x90u}, point{sp + 0xA0u}, distance{sp + 0xC0u};
        const ps2f half = 0.5f, middle = 64.0f;
        const auto place = [&](GuestPtr<Vec4> at, int tx, int tz) {
            at->x = half + (fromInt(tx) - middle);
            at->y = 0.0f;
            at->z = (fromInt(kMapSize - tz) - middle) - half;
            at->w = 1.0f;
        };
        place(centre, x, z);
        const int reach = sdk::fptosi(ps2f(1.0f) + radius);
        const int x0 = std::max(x - reach - 4, 0);
        const int z0 = std::max(z - reach - 4, 0);
        const int x1 = x + reach + 4 < kMapSize ? x + reach + 4 : kMapSize;
        const int z1 = z + reach + 4 < kMapSize ? z + reach + 4 : kMapSize;
        const ps2f cap(3.2f);
        for (int tz = z0; tz < z1; ++tz)
        {
            if (tz < 0 || tz >= kMapSize)
                continue;
            for (int tx = x0; tx < x1; ++tx)
            {
                if (tx < 0 || tx >= kMapSize)
                    continue;
                place(point, tx, tz);
                vf(4) = load(centre);
                vf(5) = load(point);
                set(vf(6), sub(vf(5), vf(4)), XYZW);
                set(vf(7), mul(vf(6), vf(6)), XYZ);
                set(vf(8), add(vf(7), lane(vf(7), 1)), X);
                set(vf(8), add(vf(8), lane(vf(7), 2)), X);
                q() = sqrtQ(vu0::x(vf(8)));
                set(vf(9), add(vf(0), _mm_set1_ps(q())), XYZW);
                store(distance, vf(9));
                const ps2f d = distance->x;
                if (!(d < radius))
                    continue;
                ps2f pull;
                if (mode != 3)
                {
                    pull = (height * (radius - d)) / radius;
                    if (!(pull <= cap))
                        pull = cap;
                }
                else
                {
                    ps2f t = ps2f(1.0f) - d / radius;
                    if (ps2f(4.0f) * t < ps2f(0.0f))
                        t = ps2f(0.0f);
                    else if (ps2f(4.0f) * t <= ps2f(1.0f))
                        t = ps2f(4.0f) * t;
                    else
                        t = ps2f(1.0f);
                    t = t * t;
                    mode = 0; // the original's register: every tile after the first one takes the plain formula and the average
                    pull = height * (t * t);
                }
                MapTile &tile = tileAt(map, tx, tz);
                const uint64_t tileSize = sdk::fabs(sdk::fptodp(tile.height));
                const uint64_t pullSize = sdk::fabs(sdk::fptodp(pull));
                if (sdk::fpLtdf2(tileSize, pullSize) == 0)
                    continue;
                if (mode == 2)
                    tile.height = pull <= tile.height ? tile.height : pull;
                else if (mode == 1)
                    tile.height = pull < tile.height ? pull : tile.height;
                else if (mode == 0)
                    tile.height = (pull + tile.height) / ps2f(2.0f);
                if (!(tile.height <= cap))
                    tile.height = cap;
                if ((flags & 0x20u) != 0 && !(tile.height <= ps2f(0.0f)))
                    tile.flags = static_cast<uint16_t>(tile.flags | tile_flag::kSea);
            }
        }
    }

    // Terrain generation: a basin, the sea or a lake, on the 16-tile block (cx, cz); heights grow downwards, so its
    // bumps dig. A bump of depth 5 and reach 9 at its middle, then a ring of radius 7 walked as a midpoint circle (x
    // from 7 down, y from 0 up) with a size-and-position-jittered bump (mode 2, the deeper) on each of the eight mirror
    // points of every step. The jitter is up to 2 tiles either way and the size wobbles by up to 5 (the first bump of a
    // step) or 3 (the rest); `sea` sets tile flag 0x20 on the tiles the bumps lower below ground level. The original
    // returns whatever its last bump left in v0, which its one caller (Generate) never reads.
    void TerrainGen_Basin(GuestPtr<CityMap> map, int cx, int cz, int sea)
    {
        port::GuestFrame<0x110> frame;
        const int centreX = (cx << 4) + 8, centreZ = (cz << 4) + 8;
        const uint32_t flags = sea != 0 ? 0x20u : 0u;
        const ps2f wobbleUnit(0.0001f), shrink(0.3f), base(5.0f);
        const auto draw = [] { return static_cast<int32_t>(Random_Next()); };
        const auto jitter = [&] { return draw() % 4 - 2; };
        // The draws come in this order: the size, the x jitter, the z jitter.
        const auto bump = [&](int modulus, int offsetX, int offsetZ) {
            const ps2f wobble = wobbleUnit * fromInt(draw() % modulus);
            const int dx = jitter();
            const int dz = jitter();
            const ps2f radius = base + wobble;
            TerrainGen_ApplyBump(map, dx + (centreX + offsetX), dz + (centreZ + offsetZ), 2, flags, shrink * radius, radius);
        };
        TerrainGen_ApplyBump(map, centreX, centreZ, 0, flags, base, ps2f(9.0f));
        int x = 7, y = 0, error = 7;
        do
        {
            bump(0xC350, x, y);
            bump(0x7530, x, -y);
            bump(0x7530, -x, y);
            bump(0x7530, -x, -y);
            bump(0x7530, y, x);
            bump(0x7530, y, -x);
            bump(0x7530, -y, x);
            bump(0x7530, -y, -x);
            error -= 2 * y - 1;
            ++y;
            if (error < 0)
            {
                error += 2 * (x - 1);
                --x;
            }
        } while (x >= y);
    }

    namespace
    {
        bool onMap(int x, int z) { return x >= 0 && x < kMapSize && z >= 0 && z < kMapSize; }
    }

    // Terrain generation: one river. It starts on the map's edge at a point set by `start` and walks in steps. Each
    // step moves the position by (0, 0, 1.5 + width) turned by two Y rotations, one swaying with sin(phase) and one
    // turning with cos(heading), and drops a mode 3 bump of reach 1.5 + width + |cos(phase)| (and 1.4 times that for
    // height, at least 3.2) at the tile the position falls on. `edge` says how the walk's axes lie on the map (0 to 3),
    // `direction` where the heading starts (0, 90, 180, -90 degrees). The first bump waits for a tile at or below
    // height 1 (no deeper than 1: heights grow downwards); later bumps stop the river when they land on tiles deeper
    // than 1.6, and so does leaving the map by more than four tiles. curveA, curveB, wobbleA and wobbleB are the
    // river's shape (the turning rate and the sway). The original's frame is kept for its two matrices and the position
    // vectors.
    void TerrainGen_River(GuestPtr<CityMap> map, int edge, int start, int width, int curveA, int curveB, int direction,
                          int wobbleA, int wobbleB)
    {
        using namespace vu0;
        port::GuestFrame<0x190> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> position{sp + 0x160u}, step{sp + 0x170u}, moved{sp + 0x180u};
        const GuestPtr<Vec4> turnA{sp + 0xE0u}, turnB{sp + 0x120u};
        const ps2f widthF = fromInt(width);
        position->x = ps2f(0.5f) + (fromInt(start << 5) - ps2f(64.0f));
        position->y = 0.0f;
        position->z = ps2f(-69.0f);
        position->w = ps2f(1.0f);
        const ps2f three = ps2f(3.0f);
        const ps2f curveB_F = fromInt(curveB), curveA_F = fromInt(curveA);
        // The soft doubles are the original's: the turning scale, the heading's step and the sway.
        const ps2f turnBase = sdk::dptofp(sdk::dpadd(0x3FDC28F5C28F5C29ull, sdk::fptodp(ps2f(0.04f) * (three - widthF))));
        const ps2f turnScale = curveB_F * turnBase;
        const ps2f headingStep = ((ps2f(0.025f) + ps2f(0.0217f) * widthF) + curveA_F * (ps2f(0.015f) + ps2f(0.0084f) * widthF)) +
                                 (three - curveB_F) * (ps2f(0.013f) + ps2f(0.009f) * widthF);
        ps2f heading(0.0f);
        switch (direction)
        {
        case 3: heading = ps2f(-1.5707964f); break;
        case 2: heading = ps2f(3.1415927f); break;
        case 1: heading = ps2f(1.5707964f); break;
        case 0: heading = ps2f(0.0f); break;
        }
        const ps2f wobbleF = fromInt(wobbleA);
        const ps2f lead = sdk::dptofp(sdk::dpadd(0x3FC999999999999Aull, sdk::fptodp(ps2f(0.067f) * widthF)));
        const ps2f phaseStep = lead + wobbleF * (ps2f(0.035f) + ps2f(0.045f) * widthF);
        const uint64_t swayBase = sdk::dpmul(0x3FD5604189374BC7ull, sdk::fptodp(fromInt(wobbleB)));
        const ps2f swayScale = sdk::dptofp(sdk::dpadd(swayBase, sdk::fptodp(ps2f(0.1f) * wobbleF)));
        const ps2f reach = ps2f(1.5f) + widthF;
        const ps2f pi = ps2f(3.1415927f), twoPi = ps2f(6.2831855f), mapHalf = ps2f(64.0f);
        ps2f phase(0.0f);
        bool first = true;
        int x = 0, z = 0; // kept between steps for an `edge` outside 0 to 3
        for (;;)
        {
            step->x = 0.0f;
            step->y = 0.0f;
            step->z = reach;
            step->w = 0.0f;
            sdk::sceVu0RotMatrixY(turnA.address, globals::kIdentityMatrix, swayScale * sdk::sinf(phase));
            sdk::sceVu0RotMatrixY(turnB.address, globals::kIdentityMatrix, turnScale * sdk::cosf(heading));
            applyMatrix(turnA, step, moved);
            applyMatrix(turnB, moved, moved);
            vf(4) = load(position);
            vf(5) = load(moved);
            set(vf(4), add(vf(4), vf(5)), XYZW);
            store(position, vf(4));
            const ps2f across = sdk::dptofp(sdk::fabs(sdk::fptodp(sdk::cosf(phase))));
            const int tileX = sdk::fptosi(mapHalf + position->x);
            const int tileZ = sdk::fptosi(mapHalf + position->z);
            switch (edge)
            {
            case 3: x = kMapSize - tileZ; z = tileX; break;
            case 2: x = tileX; z = tileZ; break;
            case 1: x = tileZ; z = tileX; break;
            case 0: x = tileX; z = kMapSize - tileZ; break;
            }
            const auto bump = [&] {
                const ps2f radius = reach + across;
                ps2f height = ps2f(1.4f) * radius;
                if (height < ps2f(3.2f))
                    height = ps2f(3.2f);
                TerrainGen_ApplyBump(map, x, z, 3, 0, height, radius);
            };
            if (first)
            {
                if (onMap(x, z) && tileAt(map, x, z).height <= ps2f(1.0f))
                {
                    bump();
                    first = false;
                }
            }
            else
            {
                ps2f ground(0.0f);
                if (onMap(x, z))
                    ground = tileAt(map, x, z).height;
                bump();
                if (!(ground <= ps2f(1.6f)))
                    return;
            }
            if (tileX < -4 || tileX >= kMapSize + 4 || tileZ < -4 || tileZ >= kMapSize + 4)
                return;
            phase = phase + phaseStep;
            if (!(phase <= pi))
                phase = phase - twoPi;
            heading = heading + headingStep;
            if (!(heading <= pi))
                heading = heading - twoPi;
        }
    }

    // Terrain generation: builds the whole map from a 10 x 10 grid of cells (16 tiles each) behind a 4-byte river
    // header (`params`). A cell byte holds the terrain type in bits 0..2 (1 to 4: hills of four heights, by the tables
    // at kHillStrength/Radius/Top; 6 a lake and 7 the sea, dug by TerrainGen_Basin) and a plant style in bits 4..6,
    // plants only on cells below 5. In turn: the basins, the two rivers (header bytes 0..3), the hills, 16 plant spots
    // per cell (style 0 none, 1 kind 2, 2 and 3 a kind drawn from a table, any other keeps the last kind) each with a
    // scatter of kind 2 and the drawn kind, the border objects (type 11) on the edge tiles, and every tile's geometry.
    void TerrainGen_Generate(GuestPtr<CityMap> map, GuestPtr<uint8_t> params)
    {
        port::GuestFrame<0x110> frame;
        const auto cell = [&](int row, int column) -> unsigned { return params[4 + row * 10 + column]; };
        for (int row = 8; row >= -1; --row)
            for (int column = 8; column >= -1; --column)
            {
                const unsigned type = cell(8 - row, 8 - column) & 7u;
                if (type == 7)
                    TerrainGen_Basin(map, column, row, 1);
                else if (type == 6)
                    TerrainGen_Basin(map, column, row, 0);
            }
        for (int i = 0; i < 2; ++i)
        {
            const unsigned b0 = params[2 * i], b1 = params[2 * i + 1];
            if ((b0 & 3u) != 0)
                TerrainGen_River(map, (b0 >> 2) & 3, b0 & 3, (b0 >> 4) & 3, (b0 >> 6) & 3, b1 & 3, (b1 >> 2) & 3,
                                 (b1 >> 4) & 3, b1 >> 6);
        }
        for (int row = 0; row < 10; ++row)
            for (int column = 0; column < 10; ++column)
            {
                const unsigned type = cell(row, column) & 7u;
                if (type == 0 || type >= 5)
                    continue;
                TerrainGen_Hill(map, 0x88 - 16 * column, 0x88 - 16 * row,
                                  port::load<float>(globals::kHillStrength + 4 * type),
                                  port::load<float>(globals::kHillRadius + 4 * type),
                                  port::load<float>(globals::kHillTop + 4 * type));
            }
        int kind = 0; // the original's register: styles 4 to 7 keep whatever was drawn last
        for (int row = 0; row < 10; ++row)
            for (int column = 0; column < 10; ++column)
            {
                const unsigned data = cell(row, column);
                if ((data & 7u) >= 5)
                    continue;
                const unsigned style = (data >> 4) & 7u;
                for (int i = 0; i < 4; ++i)
                    for (int j = 0; j < 4; ++j)
                    {
                        if (style == 3)
                            kind = port::load<int32_t>(globals::kScatterKindsStyle3 + 4 * (static_cast<int32_t>(Random_Next()) % 16));
                        else if (style == 2)
                            kind = port::load<int32_t>(globals::kScatterKindsStyle2 + 4 * (static_cast<int32_t>(Random_Next()) % 16));
                        else if (style == 1)
                            kind = 2;
                        else if (style == 0)
                            kind = 0;
                        const int x = 0x80 - 16 * column + 4 * i + 2;
                        const int z = 0x80 - 16 * row + 4 * j + 2;
                        TerrainGen_ScatterObjects(map, x, z, 2, ps2f(4.0f));
                        TerrainGen_ScatterObjects(map, x, z, kind, ps2f(4.0f));
                    }
            }
        for (int i = 1, p = 0x10; i < 8; ++i, p += 0x10)
        {
            Map_CreateObject(map, 0, 0xB, 2, p);
            Map_CreateObject(map, 0, 0xB, 0x7D, p);
            Map_CreateObject(map, 0, 0xB, p, 2);
            Map_CreateObject(map, 0, 0xB, p, 0x7D);
        }
        for (int z = 0; z < kMapSize; ++z)
            for (int x = 0; x < kMapSize; ++x)
                Map_UpdateTileGeometry(map, x, z);
    }

    // ---- drawing the terrain

    // The cliff sides' parameters: triangles, their texture coordinates along s only.
    void Terrain_InitParams(GuestPtr<CityMap> map)
    {
        putFloats(map->sideColour, 128.0f, 128.0f, 128.0f, 128.0f);
        putWords(map->sideTex0, {0x99308000u, 0x4004B085u, 0, 0});
        putWords(map->sideOutputOffset, {0x6Cu, 0, 0, 0});
        putWords(map->sideGifTag, {0x8024u, 0xA05DC000u, 0x24124126u, 0x41u}); // 36 loops of 10
        putFloats(map->sideScale, 0.25f, 0.25f, 0, 0);
        static constexpr float kS[12] = {0, 0.5f, 0, 0.5f, 0.5f, 0, 0.5f, 1, 0.5f, 1, 1, 0.5f};
        for (int i = 0; i < 12; ++i)
            putFloats(map->sideStq[i], kS[i], 0, 1.0f, 0);
    }

    // Terrain packet A, the cliff sides (program 0x1A76F0): a header that uploads the side parameters, then the first side
    // buffer in 20 chunks of 0x6C0 bytes (2 groups of 8, 4 singles) and a RET, the header again and the second buffer the
    // same. The map keeps the start in both side packet slots (the second section's start is never kept). Returns the end.
    GuestPtr<uint32_t> Terrain_BuildSidePackets(GuestPtr<CityMap> map, GuestPtr<uint32_t> packet)
    {
        const uint32_t tag = tagAddress(map->sideColour);
        const auto header = [&](uint32_t at) {
            putWords(at + 0x0u, {0x10000000u, 0x0u, 0x0u, 0x11000000u});
            putWords(at + 0x10u, {0x50000000u, 0x1A76F0u, 0x0u, 0x0u});
            putWords(at + 0x20u, {0x30000011u, tag, 0x1000101u, 0x6C11001Cu});
            putWords(at + 0x30u, {0x10000000u, 0x0u, 0x3000056u, 0x20001D5u});
            putWords(at + 0x40u, {0x10000000u, 0x0u, 0x14000000u, 0x11000000u});
            putWords(at + 0x50u, {0x10000000u, 0x0u, 0x1000101u, 0x0u});
        };
        const auto chunk = [](uint32_t at, uint32_t source) {
            putWords(at + 0x0u, {0x3000006Cu, source & 0x7FFFFFFFu, 0x0u, 0x6C6C8000u});
            putWords(at + 0x10u, {0x10000000u, 0x0u, 0x0u, 0x17000000u});
        };
        uint32_t at = packet.address;
        map->sidePackets[0] = at;
        header(at);
        at += 0x60u;
        for (int section = 0; section < 2; ++section)
        {
            uint32_t source = map->sideBuffers[section].address;
            uint32_t chunks = 0;
            for (; chunks < 0xC; chunks += 8)
            {
                for (uint32_t k = 0; k < 8; ++k)
                    chunk(at + 0x20u * k, source + 0x6C0u * k);
                at += 0x100u;
                source += 0x3600u;
            }
            for (; chunks < 0x14; ++chunks)
            {
                chunk(at, source);
                at += 0x20u;
                source += 0x6C0u;
            }
            putWords(at + 0x0u, {0x60000000u, 0x0u, 0x0u, 0x0u});
            if (section == 1)
                return GuestPtr<uint32_t>{at + 0x10u};
            map->sidePackets[1] = packet.address; // the game's: the first section's start again
            header(at + 0x10u);
            at += 0x70u;
        }
        return GuestPtr<uint32_t>{at};
    }

    // Terrain packet B: the base ground pass (program 0x1A5EB0 and the ground parameters, ending in a RET), then for each
    // terrain buffer the chunk packet that every pass CALLs: its quads in 24 chunks of 0x680 bytes (3 groups of 8, each
    // chunk a REF, the UNPACK and an MSCNT) and a RET. Returns the end.
    GuestPtr<uint32_t> Terrain_BuildGroundPackets(GuestPtr<CityMap> map, GuestPtr<uint32_t> packet)
    {
        const auto chunk = [](uint32_t at, uint32_t source) {
            putWords(at + 0x0u, {0x30000068u, source & 0x7FFFFFFFu, 0x0u, 0x6C688000u});
            putWords(at + 0x10u, {0x10000000u, 0x0u, 0x0u, 0x17000000u});
        };
        uint32_t at = packet.address;
        map->groundPacket = at;
        putWords(at + 0x0u, {0x10000000u, 0x0u, 0x0u, 0x11000000u});
        putWords(at + 0x10u, {0x50000000u, 0x1A5EB0u, 0x0u, 0x0u});
        putWords(at + 0x20u, {0x30000012u, tagAddress(map->groundParams), 0x1000101u, 0x6C12001Cu});
        putWords(at + 0x30u, {0x10000000u, 0x0u, 0x3000056u, 0x20001D5u});
        putWords(at + 0x40u, {0x10000000u, 0x0u, 0x14000000u, 0x11000000u});
        putWords(at + 0x50u, {0x60000000u, 0x0u, 0x0u, 0x0u});
        at += 0x60u;
        map->chunkPackets[0] = at;
        for (int section = 0; section < 2; ++section)
        {
            uint32_t source = map->terrainBuffers[section].address;
            for (uint32_t chunks = 0; chunks < 0x18; chunks += 8)
            {
                for (uint32_t k = 0; k < 8; ++k)
                    chunk(at + 0x20u * k, source + 0x680u * k);
                at += 0x100u;
                source += 0x3400u;
            }
            putWords(at + 0x0u, {0x60000000u, 0x0u, 0x0u, 0x0u});
            if (section == 1)
                return GuestPtr<uint32_t>{at + 0x10u};
            at += 0x10u;
            map->chunkPackets[1] = at;
        }
        return GuestPtr<uint32_t>{at};
    }

    // Appends a quad (four vertices) to the terrain buffer while there is room (0x9BD vertices). The w words carry draw
    // data (docs/RENDER_PIPELINE.md): the first TEX0's low word from `texture` (1 on, the base at 0x1BD990), the second
    // the VU1 address of texture-coordinate set `coordSet` (0x21 plus its entry of the table at 0x1AF360), the third the
    // quad's `flags`; the fourth vertex is copied whole.
    void Terrain_AddQuad(GuestPtr<CityMap> map, GuestPtr<Vec4> a, GuestPtr<Vec4> b, GuestPtr<Vec4> c, GuestPtr<Vec4> d, int texture, int coordSet, int flags)
    {
        if (map->terrainQuads >= 0x9BD)
            return;
        auto put = [&](GuestPtr<Vec4> src, const uint32_t *w)
        {
            const GuestPtr<Vec4> dst{map->terrainWrite.address};
            *dst = *src;
            if (w)
                port::store<uint32_t>(addressOf(dst->w), *w);
            map->terrainWrite.address += 16u;
        };
        const uint32_t w0 = port::load<uint32_t>(globals::kTerrainQuadWord) | static_cast<uint32_t>((texture - 1) * 0x40 / 4 + 0x2588);
        const uint32_t w1 = port::load<uint32_t>(globals::kTerrainCoordSets + 4u * static_cast<uint32_t>(coordSet)) + 0x21u;
        const uint32_t w2 = static_cast<uint32_t>(flags);
        put(a, &w0);
        put(b, &w1);
        put(c, &w2);
        put(d, nullptr);
        map->terrainQuads += 4;
    }

    namespace
    {
        // One side of a terrain tile with corners a and b: where the neighbouring tile's corners on that side stand
        // higher (heightA, heightB), up to two triangles close the gap into the cliff-side buffer (0x86E vertices).
        // The w words carry draw data: the first vertex a texture entry (0x2698 with the base at 0x1BD990), the
        // second 0x21 or 0x24 (+6 on odd rows or columns), the third 1. `raisedFirst` (the +z side) starts each
        // triangle with the raised corner instead of the tile's own.
        void terrainSide(GuestPtr<CityMap> map, GuestPtr<Vec4> a, ps2f heightA, GuestPtr<Vec4> b, ps2f heightB, uint32_t odd,
                         bool raisedFirst)
        {
            const auto raise = [](GuestPtr<Vec4> corner, ps2f height) {
                Vec4 v = *corner;
                v.y = static_cast<float>(height);
                v.w = 1.0f;
                return v;
            };
            const auto triangle = [&](const Vec4 &v0, const Vec4 &v1, uint32_t w1, const Vec4 &v2) {
                if (map->sideVertices >= 0x86E)
                    return;
                const uint32_t w[3] = {port::load<uint32_t>(globals::kTerrainQuadWord) | 0x2698u, w1, 1u};
                const Vec4 *v[3] = {&v0, &v1, &v2};
                for (int i = 0; i < 3; ++i)
                {
                    const GuestPtr<Vec4> dst{map->sideWrite.address};
                    *dst = *v[i];
                    port::store<uint32_t>(addressOf(dst->w), w[i]);
                    map->sideWrite.address += 16u;
                }
                map->sideVertices += 3;
            };
            const uint32_t near = odd * 6 + 0x21, far = odd * 6 + 0x24;
            if (!(heightA <= a->y))
            {
                const Vec4 upA = raise(a, heightA);
                if (raisedFirst)
                    triangle(upA, *a, far, *b);
                else
                    triangle(*a, upA, far, *b);
                if (!(heightB <= b->y))
                {
                    const Vec4 upB = raise(b, heightB);
                    if (raisedFirst)
                        triangle(upB, upA, near, *b);
                    else
                        triangle(*b, upA, near, upB);
                }
            }
            else if (!(heightB <= b->y))
            {
                const Vec4 upB = raise(b, heightB);
                if (raisedFirst)
                    triangle(upB, *a, far, *b);
                else
                    triangle(*b, *a, near, upB);
            }
        }
    }

    // The cliff sides of terrain tile (x, z), whose corners are corner0 (-x,-z), corner1 (+x,-z), corner2 (+x,+z)
    // and corner3 (-x,+z): towards -z, +z, -x and +x in turn, against the neighbouring tile's facing corners (the
    // tile itself at the map's edge).
    void Terrain_BuildStrip(GuestPtr<CityMap> map, int x, int z, GuestPtr<Vec4> corner0, GuestPtr<Vec4> corner1,
                            GuestPtr<Vec4> corner2, GuestPtr<Vec4> corner3)
    {
        const auto tile = [&](int tx, int tz) -> const MapTile & { return map->tiles[tx + tz * 128]; };
        const uint32_t oddX = static_cast<uint32_t>(x) & 1u, oddZ = static_cast<uint32_t>(z) & 1u;
        const MapTile &back = tile(x, z < 1 ? 0 : z - 1);
        terrainSide(map, corner0, back.verts[3], corner1, back.verts[2], oddX, false);
        const MapTile &front = tile(x, z > 0x7E ? 0x7F : z + 1);
        terrainSide(map, corner3, front.verts[0], corner2, front.verts[1], oddX, true);
        const MapTile &left = tile(x < 1 ? 0 : x - 1, z);
        terrainSide(map, corner3, left.verts[2], corner0, left.verts[1], oddZ, false);
        const MapTile &right = tile(x < 0x7F ? x + 1 : 0x7F, z);
        terrainSide(map, corner1, right.verts[0], corner2, right.verts[3], oddZ, false);
    }

    // One terrain tile's quad around (centreX, centreZ): its corners take the tile's corner heights. With no object
    // (outside the map) the nearest tile's are used, flattened along the edge it lies beyond. The draw flags (t3 of
    // mm_Terrain_AddQuad) start at 8: +1 when the object's type gives a texture (groundTexture slot, with the object;
    // passed on as the texture), 2 when a corner lies under the water (above `level`: heights grow downwards), 0x20 or
    // 0x40 (the sea, tile flag 0x20, or a lake) when a corner lies below ground level (above 0) on a type without flag
    // 1 (the water bottom's sand or rock), 4 inside the placement layer's tile rectangle, 0x10 when the tile is
    // walkable and its first object lit (both flags 0x10: a road with its street lamps on, the lit roads' pass). A tile
    // with an object also gets its cliff sides.
    void Terrain_DrawPatch(GuestPtr<CityMap> map, int x, int z, int object, ps2f centreX, ps2f centreZ, ps2f level)
    {
        port::GuestFrame<0xE0> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> a{sp + 0xA0u}, b{sp + 0xB0u}, c{sp + 0xC0u}, d{sp + 0xD0u};
        const ps2f half = 0.5f;
        const ps2f left = centreX - half, right = half + centreX, near = half + centreZ, far = centreZ - half;
        *a = Vec4{static_cast<float>(left), 0.0f, static_cast<float>(near), 1.0f};
        *b = Vec4{static_cast<float>(right), 0.0f, static_cast<float>(near), 1.0f};
        *c = Vec4{static_cast<float>(right), 0.0f, static_cast<float>(far), 1.0f};
        *d = Vec4{static_cast<float>(left), 0.0f, static_cast<float>(far), 1.0f};
        int tile;
        if (object == 0)
        {
            tile = std::clamp(x, 0, 0x7F) + std::clamp(z, 0, 0x7F) * 128;
            const MapTile &t = map->tiles[tile];
            a->y = t.verts[0];
            b->y = t.verts[1];
            c->y = t.verts[2];
            d->y = t.verts[3];
            if (x < 0)
            {
                b->y = a->y;
                c->y = d->y;
            }
            else if (x >= 0x80)
            {
                a->y = b->y;
                d->y = c->y;
            }
            if (z < 0)
            {
                d->y = a->y;
                c->y = b->y;
            }
            else if (z >= 0x80)
            {
                a->y = d->y;
                b->y = c->y;
            }
        }
        else
        {
            tile = x + z * 128;
            const MapTile &t = map->tiles[tile];
            a->y = t.verts[0];
            b->y = t.verts[1];
            c->y = t.verts[2];
            d->y = t.verts[3];
        }

        const GuestPtr<BuildingType> btype{globals::buildingTypeAddress(map->objects[object].type)};
        const int64_t texture = port::callGuest<int64_t>(btype->vtable->groundTexture, btype, map->objects + object);
        uint32_t flags = texture != 0 ? 9u : 8u;
        const ps2f heights[4] = {a->y, b->y, c->y, d->y};
        for (const ps2f h : heights)
            if (level < h)
            {
                flags |= 2u;
                break;
            }
        if ((btype->flags & type_flag::kLeveled) == 0)
            for (const ps2f h : heights)
                if (ps2f(0.0f) < h)
                {
                    flags |= (map->tiles[tile].flags & tile_flag::kSea) != 0 ? 0x20u : 0x40u;
                    break;
                }
        if (PlacementLayer_InTileRect(map->placement, x, z) != 0)
            flags |= 4u;
        if ((map->tiles[tile].flags & tile_flag::kWalkable) != 0 && (map->objects[map->tiles[tile].firstObject].flags & object_flag::kLit) != 0)
            flags |= 0x10u;
        Terrain_AddQuad(map, a, b, c, d, static_cast<int>(texture), (z & 1) + (x & 1) * 2, static_cast<int>(flags));
        if (object != 0)
            Terrain_BuildStrip(map, x, z, a, b, c, d);
    }

    // Terrain drawing: the city's terrain patches around the camera, one frame. `zoom` is the camera step; steps 0 and 1 read
    // their projection and reach straight from the tables, the others blend between two table rows by the camera height
    // (`variant` picks the far-distance and height tables). Two projection matrices (the second 200 wider) are built, the
    // view direction moved to the camera's tile gives the window of tiles (reach tiles around it), and for every tile in the
    // window the distance to the camera (VU0, with the clip flags of the tile's centre against both projections) decides
    // whether the patch is drawn: it is linked into the distance bucket (a quarter-tile each, 150 buckets) and handed to
    // mm_Terrain_DrawPatch, until 600 tiles or the quad buffer are full. Tiles with an object that has flag 0x80 are skipped,
    // tiles with an object are centred on its footprint. The unused rest of both buffers gets its draw flag cleared.
    // The original's frame holds the matrices and vectors; vf1 to vf9 keep the two matrices and the camera through the
    // loop (the callees leave them alone), `extra` is passed on to the patch in a register it ignores.
    void Terrain_Draw(GuestPtr<CityMap> map, GuestPtr<Vec4> view, GuestPtr<Vec4> camera, int zoom, int variant, int extra,
                      ps2f level)
    {
        using namespace vu0;
        (void)extra;
        port::GuestFrame<0x1A0> frame;
        const uint32_t sp = frame.ptr().address;
        const uint32_t farTable = variant == 0 ? globals::kTerrainFarA : globals::kTerrainFarB;
        const uint32_t heights = variant == 0 ? globals::kTerrainZoomHeightsA : globals::kTerrainZoomHeightsB;
        const GuestPtr<Vec4> screen{sp + 0x80u}, offset{sp + 0x90u}, distance{sp + 0xA0u};
        const GuestPtr<Vec4> projection{sp + 0xB0u}, projectionWide{sp + 0xF0u}, inverse{sp + 0x140u};
        const GuestPtr<Vec4> here{sp + 0x180u}, centre{sp + 0x190u};
        screen->z = ps2f(1.0f);
        screen->w = ps2f(1.0f);
        offset->x = ps2f(0.0f);
        offset->y = ps2f(0.0f);
        offset->z = ps2f(0.0f);
        offset->w = ps2f(1.0f);
        ps2f farDistance;
        int reach;
        if (zoom < 2)
        {
            const uint32_t i = 4u * static_cast<uint32_t>(zoom);
            screen->x = port::load<float>(globals::kTerrainScreenX + i);
            screen->y = port::load<float>(globals::kTerrainScreenY + i);
            offset->z = port::load<float>(globals::kTerrainCameraZ + i);
            farDistance = port::load<float>(farTable + i);
            reach = port::load<int32_t>(globals::kTerrainReach + i);
        }
        else
        {
            // The first step whose height the camera has reached; the blend runs from there to the next.
            int k = 1;
            while (camera->y < port::load<float>(heights + 4u * static_cast<uint32_t>(k + 1)))
                ++k;
            const uint32_t i = 4u * static_cast<uint32_t>(k);
            const ps2f low = port::load<float>(heights + i), high = port::load<float>(heights + i + 4u);
            const ps2f t = (ps2f(camera->y) - low) / (high - low);
            const ps2f rest = ps2f(1.0f) - t;
            const auto blend = [&](uint32_t table) {
                return (rest * port::load<float>(table + i)) + t * port::load<float>(table + i + 4u);
            };
            screen->x = blend(globals::kTerrainScreenX);
            screen->y = blend(globals::kTerrainScreenY);
            farDistance = blend(farTable);
            offset->z = blend(globals::kTerrainCameraZ);
            reach = t < ps2f(0.5f) ? port::load<int32_t>(globals::kTerrainReach + i)
                                       : port::load<int32_t>(globals::kTerrainReach + i + 4u);
        }
        // Enhancements (widescreen, view distance) leave this walk as the original's, so the game's logic stays the PS2's:
        // they record its tiles here, and the extras pass draws the rest of the wider or longer view (extras.cpp).
        const bool record = port::enhance::extrasOn();
        if (record)
            port::enhance::clearPs2Tiles();
        Math_ProjectionMatrix(GuestPtr<ps2f>{projection.address}, GuestPtr<ps2f>{screen.address}, ps2f(768.0f), ps2f(0.1f), farDistance);
        sdk::sceVu0MulMatrix(projection.address, projection.address, view.address);
        screen->x = ps2f(screen->x) + ps2f(200.0f);
        Math_ProjectionMatrix(GuestPtr<ps2f>{projectionWide.address}, GuestPtr<ps2f>{screen.address}, ps2f(768.0f), ps2f(0.1f), farDistance);
        sdk::sceVu0MulMatrix(projectionWide.address, projectionWide.address, view.address);
        // The view's rotation, inverted, turns the offset to where the camera looks from.
        std::memcpy(inverse.get(), view.get(), 3 * sizeof(Vec4));
        store(inverse + 3, vf(0));
        sdk::sceVu0InversMatrix(inverse.address, inverse.address);
        applyMatrix(inverse, offset, offset);
        offset->x = ps2f(offset->x) + ps2f(camera->x);
        offset->z = ps2f(offset->z) + ps2f(camera->z);
        const ps2f mapHalf = ps2f(64.0f), half = ps2f(0.5f), one = ps2f(1.0f);
        const int tileX = sdk::fptosi(mapHalf + ps2f(offset->x));
        const int tileZ = sdk::fptosi(mapHalf - ps2f(offset->z));
        const int left = tileX - reach, top = tileZ - reach, right = tileX + reach, bottom = tileZ + reach;
        const ps2f startX = (fromInt(left) - mapHalf) - half;
        // The distance buckets: a chain of 150 empty nodes.
        for (int i = 0; i < 150; ++i)
        {
            TerrainNode &node = map->buckets[i];
            const uint32_t at = GuestPtr<TerrainNode>::of(node).address;
            node.next = i == 149 ? 0u : at + sizeof(TerrainNode);
            node.prev = i == 0 ? 0u : at - sizeof(TerrainNode);
            node.object = 0;
        }
        map->sortedCount = 0;
        map->terrainQuads = 0;
        const uint32_t parity = globals::frameParity.get() & 1u;
        map->terrainWrite = map->terrainBuffers[parity];
        map->sideVertices = 0;
        map->sideWrite = map->sideBuffers[parity];
        vf(1) = load(projection);
        vf(2) = load(projection + 1);
        vf(3) = load(projection + 2);
        vf(4) = load(projection + 3);
        vf(5) = load(projectionWide);
        vf(6) = load(projectionWide + 1);
        vf(7) = load(projectionWide + 2);
        vf(8) = load(projectionWide + 3);
        vf(9) = load(camera);
        here->z = half + (fromInt(0x80 - top) - mapHalf);
        here->w = one;
        bool full = false;
        for (int row = top; row < bottom && !full; ++row)
        {
            here->z = ps2f(here->z) - one;
            here->x = startX;
            for (int col = left; col < right; ++col)
            {
                here->x = ps2f(here->x) + one;
                const ps2f height = Map_GetHeightAt(map, col, row);
                here->y = height;
                uint32_t object = 0;
                if (onMap(col, row))
                {
                    object = tileAt(map, col, row).firstObject;
                    const GuestPtr<MapObject> placed = map->objects + static_cast<int>(object);
                    const GuestPtr<BuildingType> type{
                        port::load<uint32_t>(globals::buildingTypeTable.get() + 4u * static_cast<uint32_t>(placed->type))};
                    if ((placed->flags & object_flag::kHidden) != 0)
                        continue;
                    const ps2f size = fromInt(type->size);
                    centre->x = ((fromInt(xOf(placed->tile)) - mapHalf) + size / ps2f(2.0f));
                    centre->y = height;
                    centre->z = (fromInt(0x80 - zOf(placed->tile)) - mapHalf) - size / ps2f(2.0f);
                }
                else
                {
                    centre->x = here->x;
                    centre->y = here->y;
                    centre->z = here->z;
                }
                vf(10) = load(centre);
                vf(11) = load(here);
                set(vf(10), sub(vf(10), vf(9)), XYZW);
                set(acc(), mul(vf(1), lane(vf(11), 0)), XYZW);
                set(acc(), add(acc(), mul(vf(2), lane(vf(11), 1))), XYZW);
                set(acc(), add(acc(), mul(vf(3), lane(vf(11), 2))), XYZW);
                set(vf(10), mul(vf(10), vf(10)), X | Z);
                set(vf(12), add(acc(), mul(vf(4), lane(vf(11), 3))), XYZW);
                set(acc(), mul(vf(5), lane(vf(11), 0)), XYZW);
                set(acc(), add(acc(), mul(vf(6), lane(vf(11), 1))), XYZW);
                set(vf(10), add(vf(10), lane(vf(10), 2)), X);
                set(acc(), add(acc(), mul(vf(7), lane(vf(11), 2))), XYZW);
                set(vf(13), add(acc(), mul(vf(8), lane(vf(11), 3))), XYZW);
                clipw(12);
                q() = sqrtQ(vu0::x(vf(10)));
                clipw(13);
                set(vf(10), add(vf(0), _mm_set1_ps(q())), XYZW);
                const uint32_t clip = clipFlags();
                store(distance, vf(10));
                const ps2f dist = distance->x;
                bool draw;
                if (!(ps2f(camera->y) <= ps2f(-10.0f)))
                {
                    if (dist < ps2f(9.0f))
                        draw = (clip & 0x3Bu) == 0 || dist <= ps2f(2.0f);
                    else
                        draw = dist <= farDistance && (clip & 0xFC0u) == 0;
                }
                else
                    draw = (clip & 0xFC0u) == 0;
                if (!draw)
                    continue;
                const int entry = map->sortedCount;
                TerrainEntry &node = map->sorted[entry];
                node.object = object;
                node.distance = dist;
                int bucket = sdk::fptosi(ps2f(4.0f) * dist);
                bucket = bucket < 0 ? 0 : bucket >= 150 ? 149 : bucket;
                TerrainNode &head = map->buckets[bucket];
                const uint32_t at = GuestPtr<TerrainEntry>::of(node).address;
                node.next = head.next;
                head.next = at;
                node.prev = head.prev;
                head.prev = at;
                Terrain_DrawPatch(map, col, row, static_cast<int>(object), here->x, here->z, level);
                if (record)
                    port::enhance::notePs2Tile(col, row);
                map->sortedCount = entry + 1;
                if (map->sortedCount >= 600 || map->terrainQuads >= 0x9C0)
                {
                    full = true;
                    break;
                }
            }
        }
        // What the frame did not fill is not drawn: each quad's flags (vertex 2's w) and each side triangle's draw word
        // (vertex 2's w) are cleared.
        for (int quads = map->terrainQuads; quads < 0x9C0; quads += 4)
        {
            port::store<uint32_t>(addressOf(GuestPtr<Vec4>{map->terrainWrite.address}[2].w), 0u);
            map->terrainWrite = GuestPtr<void>{map->terrainWrite.address + 0x40u};
        }
        for (int sides = map->sideVertices; sides < 0x870; sides += 3)
        {
            port::store<uint32_t>(addressOf(GuestPtr<Vec4>{map->sideWrite.address}[2].w), 0u);
            map->sideWrite = GuestPtr<void>{map->sideWrite.address + 0x30u};
        }
    }

    PORT_FN(TerrainGen_ScatterObjects);
    PORT_FN(TerrainGen_StepsToWater);
    PORT_FN(TerrainGen_Hill);
    PORT_FN(TerrainGen_ApplyBump);
    PORT_FN(TerrainGen_Basin);
    PORT_FN(TerrainGen_River);
    PORT_FN(TerrainGen_Generate);
    PORT_FN(Terrain_InitParams);
    PORT_FN(Terrain_BuildSidePackets);
    PORT_FN(Terrain_BuildGroundPackets);
    PORT_FN(Terrain_AddQuad);
    PORT_FN(Terrain_BuildStrip);
    PORT_FN(Terrain_DrawPatch);
    PORT_FN(Terrain_Draw);
}
