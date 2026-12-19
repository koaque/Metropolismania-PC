// The city map: 128 x 128 tiles, the placed objects and the per-tile object lists, and the people.

#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"

#include <cstddef>

namespace mm
{
    using packet::addressOf;

    // ---- the map

    // Everyone goes home: each person leaves the building lists of the tile they stand on and stands at the middle of
    // their home's tile (height 0), outside, with walk tiles and flags reset; residents lose their target, vehicles get
    // 6000 (no driver).
    void Map_ReturnPeopleHome(GuestPtr<CityMap> map)
    {
        for (int i = 0; i < kPersonSlots; ++i)
        {
            const GuestPtr<MapPerson> person = map->people + i;
            if (person->charType == 0)
                continue;
            const uint16_t index = person->index;
            const int z = sdk::fptosi(ps2f(64.0f) - ps2f(person->z));
            const int x = sdk::fptosi(ps2f(64.0f) + ps2f(person->x));
            GuestPtr<MapObject> obj = Map_GetTileFirstObject(map, static_cast<uint32_t>(x + (z << 7)));
            while (People_UnlinkFromList(map, GuestPtr<uint16_t>::of(obj->firstPerson), index) == 0 && obj->nextOnTile != kNoObject)
                obj = map->objects + obj->nextOnTile;
            const GuestPtr<MapObject> home = Map_GetRecord(map, person->home);
            person->x = ps2f(0.5f) + (fromInt(home->tile % 128) - ps2f(64.0f));
            person->y = 0.0f;
            person->z = (fromInt(128 - home->tile / 128) - ps2f(64.0f)) - ps2f(0.5f);
            person->inside = kNoObject;
            person->destination = kNoObject;
            person->walkTile = kNoTile;
            person->previousTile = kNoTile;
            person->cooldown = 0;
            person->flags &= ~(person_flag::kAwayByCar | person_flag::kHeldByEvent | person_flag::kUmbrella | person_flag::kRuns |
                               person_flag::kWalking | person_flag::kWaitsForFollow);
            const GuestPtr<CharClass> cls = globals::charClass(person->charType);
            person->target = (cls->flags & class_flag::kVehicle) != 0 ? kNoPerson : kNoObject;
        }
    }

    void Map_SetPlacementHighlight(GuestPtr<CityMap> map, int mode, GuestPtr<TileRect> rect, GuestPtr<Vec4> colour)
    {
        PlacementLayer_Set(map->placement, mode, rect, colour);
    }

    namespace
    {
        constexpr int kMapSize = 128;

        bool onMap(int x, int z) { return x >= 0 && x < kMapSize && z >= 0 && z < kMapSize; }

        MapTile &tileAt(GuestPtr<CityMap> map, int x, int z) { return map->tiles[x + z * kMapSize]; }

        uint16_t tileFlag(GuestPtr<CityMap> map, int x, int z, uint16_t flag)
        {
            return onMap(x, z) ? static_cast<uint16_t>(tileAt(map, x, z).flags & flag) : 0;
        }
    }

    uint16_t Map_TileIsCorner(GuestPtr<CityMap> map, int x, int z) { return tileFlag(map, x, z, 0x01); }

    uint16_t Map_TileIsLeveled(GuestPtr<CityMap> map, int x, int z) { return tileFlag(map, x, z, 0x08); }

    uint16_t Map_TileWalkable(GuestPtr<CityMap> map, int x, int z) { return tileFlag(map, x, z, 0x10); }

    uint16_t Map_TileIsSea(GuestPtr<CityMap> map, int x, int z) { return tileFlag(map, x, z, 0x20); }

    // Walkable flag (0x10) of a tile, 0 for indices off the map.
    uint16_t Map_TileIndexWalkable(GuestPtr<CityMap> map, uint32_t tile)
    {
        return tile < 0x4000u ? static_cast<uint16_t>(map->tiles[tile].flags & tile_flag::kWalkable) : 0;
    }

    // The side the tile's building faces, 0..3 (-z, +x, +z, -x as BldgType_FindEntrance numbers them), in flags 4
    // (high bit) and 2 (low bit).
    int Map_GetTileFacing(GuestPtr<CityMap> map, int tile)
    {
        const uint16_t flags = map->tiles[tile].flags;
        return ((flags & tile_flag::kFacingHigh) ? 2 : 0) + ((flags & tile_flag::kFacingLow) ? 1 : 0);
    }

    // Roads go on even tiles only (2x2 blocks), owned by nobody.
    void Map_PlaceRoad(GuestPtr<CityMap> map, uint32_t x, uint32_t z, GuestPtr<CityScene> city)
    {
        Map_PlaceObject(map, 0, types::kRoad, static_cast<int>(x & ~1u), static_cast<int>(z & ~1u), city);
    }

    void Map_SetTileHeight(GuestPtr<CityMap> map, uint32_t tile, ps2f height)
    {
        map->tiles[tile].height = height;
        const int index = static_cast<int>(tile);
        Map_UpdateTileGeometry(map, index % kMapSize, index / kMapSize);
    }

    void Map_SetTileFacing(GuestPtr<CityMap> map, int tile, uint32_t facing)
    {
        uint16_t flags = map->tiles[tile].flags & ~tile_flag::kFacing;
        if (facing & 2)
            flags |= tile_flag::kFacingHigh;
        if (facing & 1)
            flags |= tile_flag::kFacingLow;
        map->tiles[tile].flags = flags;
    }

    ps2f Map_GetTileHeightWord(GuestPtr<CityMap> map, int tile) { return map->tiles[tile].height; }

    namespace
    {
        int clampToMap(int v) { return v < 0 ? 0 : v >= kMapSize ? kMapSize - 1 : v; }
    }

    ps2f Map_GetHeightAt(GuestPtr<CityMap> map, int x, int z) { return tileAt(map, clampToMap(x), clampToMap(z)).height; }

    // The drawn bottom's height over lowered ground (heights grow downwards): the copy the water bottom draws, at 0.6
    // of the depth plus 0.08. People and goods on lowered ground stand on it (Map_SampleHeight).
    ps2f Map_BottomHeight(ps2f height) { return ps2f(0.08f) + ps2f(0.6f) * height; }

    // Clears a size x size square at (x, z): each tile loses its first object (the map's clearObject slot)
    // until a type-2 object (wasteland) comes first.
    void Map_ClearArea(GuestPtr<CityMap> map, int x, int z, int size)
    {
        for (int tz = z; tz < z + size; ++tz)
            for (int tx = x; tx < x + size; ++tx)
            {
                const int tile = tx + tz * kMapSize;
                do
                    port::callGuest<void>(map->vtable->clearObject, map.address, map->tiles[tile].firstObject);
                while (map->objects[map->tiles[tile].firstObject].type != 2);
            }
    }

    // The ground height at world (x, z): the tile's four corner heights make two triangles split along a
    // diagonal, and the plane of the one the point is in gives the height (the drawn bottom's, Map_BottomHeight, on
    // lowered ground: above 0, heights grow downwards). Off the map, the edge tile and edge coordinate are used. The corners and the plane go through
    // stack vectors as in the original: their w lanes are never written and VU0 loads them.
    ps2f Map_SampleHeight(GuestPtr<CityMap> map, ps2f x, ps2f z)
    {
        // Declared in this order, they take the original's slots, entry sp - 0x10 down to - 0x50.
        port::GuestLocal<Vec4> plane;
        port::GuestLocal<Vec4> d;
        port::GuestLocal<Vec4> c;
        port::GuestLocal<Vec4> b;
        port::GuestLocal<Vec4> a;
        ps2f pz = z + ps2f(0.001f);
        ps2f px = x + ps2f(0.001f);
        int ix = sdk::fptosi(ps2f(64.0f) + px);
        int iz = sdk::fptosi(ps2f(64.0f) - pz);
        if (ix < 0)
        {
            px = -64.0f;
            ix = 0;
        }
        else if (ix >= kMapSize)
        {
            px = 64.0f;
            ix = kMapSize - 1;
        }
        if (iz < 0)
        {
            pz = 64.0f;
            iz = 0;
        }
        else if (iz >= kMapSize)
        {
            pz = -64.0f;
            iz = kMapSize - 1;
        }
        const ps2f half = 0.5f;
        const ps2f xMid = half + (fromInt(ix) - ps2f(64.0f));
        const ps2f x0 = xMid - half;
        const ps2f zMid = (fromInt(kMapSize - iz) - ps2f(64.0f)) - half;
        const ps2f z0 = half + zMid;
        const ps2f x1 = half + xMid;
        const ps2f z1 = zMid - half;
        a->x = x0;
        a->z = z0;
        b->x = x1;
        b->z = z0;
        c->x = x1;
        c->z = z1;
        d->x = x0;
        d->z = z1;
        const MapTile &tile = map->tiles[ix + iz * kMapSize];
        a->y = tile.verts[0];
        b->y = tile.verts[1];
        c->y = tile.verts[2];
        d->y = tile.verts[3];
        GuestPtr<Vec4> corner;
        if (pz <= d->z + (px - d->x))
        {
            Math_TriangleNormal(plane, b, c, d);
            corner = b;
        }
        else
        {
            Math_TriangleNormal(plane, a, b, d);
            corner = a;
        }
        plane->w = (-plane->x * corner->x - plane->y * corner->y) - plane->z * corner->z;
        const ps2f height = -(plane->w + (plane->x * px + plane->z * pz)) / plane->y;
        if (height <= ps2f(0.0f))
            return height;
        return Map_BottomHeight(height);
    }

    // The tile's four vertex values; returns the last one.
    ps2f Map_GetTileVertex(GuestPtr<CityMap> map, int tile, GuestPtr<ps2f> out)
    {
        for (int i = 0; i < 4; ++i)
            out[i] = map->tiles[tile].verts[i];
        return out[3];
    }

    void Map_GetTileVertexClamped(GuestPtr<CityMap> map, int x, int z, GuestPtr<ps2f> out)
    {
        const MapTile &tile = tileAt(map, clampToMap(x), clampToMap(z));
        for (int i = 0; i < 4; ++i)
            out[i] = tile.verts[i];
    }

    GuestPtr<MapObject> Map_GetRecord(GuestPtr<CityMap> map, int object) { return map->objects + object; }

    // The tile's first object; for a tile without one (firstObject 0x3F80) this is the record past the end.
    GuestPtr<MapObject> Map_GetTileFirstObject(GuestPtr<CityMap> map, int tile) { return map->objects + map->tiles[tile].firstObject; }

    // As Map_GetTileFirstObject by coordinates; off the map it is record 0.
    GuestPtr<MapObject> Map_GetTileObject(GuestPtr<CityMap> map, int x, int z)
    {
        if (!onMap(x, z))
            return map->objects;
        return map->objects + tileAt(map, x, z).firstObject;
    }

    GuestPtr<uint16_t> Map_GetTileList(GuestPtr<CityMap> map, int list, GuestPtr<uint32_t> count) { return TileLists_Get(map->tileLists, list, count); }

    // Position of `object` in the tile's object list (it must be on the tile).
    int Map_CountObjectsBefore(GuestPtr<CityMap> map, int x, int z, uint16_t object)
    {
        int count = 0;
        for (const uint16_t *link = &tileAt(map, x, z).firstObject; *link != object; link = &map->objects[*link].nextOnTile)
            ++count;
        return count;
    }

    // The home of a family: an object of a type that has people inside (type flag 0x40) whose family is
    // `family`. Record 0 is not searched.
    GuestPtr<MapObject> Map_FindFamilyHome(GuestPtr<CityMap> map, uint16_t family)
    {
        for (int i = 1; i < kObjectSlots; ++i)
        {
            const MapObject &obj = map->objects[i];
            if (obj.type != types::kNone && obj.family == family && (globals::buildingTypeFlags(obj.type) & type_flag::kPeopleInside) != 0)
                return map->objects + i;
        }
        return GuestPtr<MapObject>{0};
    }

    // Takes `person` out of the person list of whichever object on `tile` holds it, and flags it 0x800.
    // Returns that object's id, or 0x3F80 when no object on the tile has the person.
    uint16_t Map_UnlinkPersonFromTile(GuestPtr<CityMap> map, int tile, uint32_t person)
    {
        for (GuestPtr<MapObject> obj = Map_GetTileFirstObject(map, tile);; obj = map->objects + obj->nextOnTile)
        {
            for (uint16_t *link = &obj->firstPerson; *link != kNoPerson; link = &map->people[*link].nextHere)
                if (*link == person)
                {
                    MapPerson &entry = map->people[*link];
                    *link = entry.nextHere;
                    entry.nextHere = kNoPerson;
                    entry.flags |= person_flag::kOffTile;
                    return obj->id;
                }
            if (obj->nextOnTile == kNoObject)
                return kNoObject;
        }
    }

    // Whether `type` can stand at (x, z): 1 yes, 2 when its type rule forbids the tile, 0 when its footprint leaves the
    // map, the map holds 0x3F80 objects, the neighbours forbid it (mm_Placement_CheckNeighbours, which also widens
    // `rect`), or a footprint tile's object is of the same type, locked (flag 1), of a type without flag 4, on ground
    // that is not lowered (at or below 0) for a type with flag 0x10 (a port stands in the water), or refused by the
    // type (acceptsOn slot). Other than wasteland (2) and leveled land (3), a type placed under the water (deeper than
    // 0.5; heights grow downwards) also needs dry ground beside it (mm_Placement_LandBeside).
    int Map_CheckPlacement(GuestPtr<CityMap> map, uint32_t type, int x, int z, GuestPtr<TileRect> rect)
    {
        port::GuestFrame<0xE0> frame;
        const int tile = x + z * 128;
        const GuestPtr<BuildingType> btype{globals::buildingTypeAddress(type)};
        const int size = btype->size;
        if (x < 0 || z < 0 || x + size >= 0x80 || z + size >= 0x80)
            return 0;
        if (map->objectCount >= kObjectSlots)
            return 0;
        if (Placement_CheckTypeRule(map, static_cast<int>(type), tile) != 0)
            return 2;
        if (Placement_CheckNeighbours(map, x, z, size, rect) == 0)
            return 0;
        for (int tz = z; tz < z + size; ++tz)
            for (int tx = x; tx < x + size; ++tx)
            {
                const GuestPtr<MapObject> obj = map->objects + map->tiles[tx + tz * 128].firstObject;
                if (type == obj->type || (obj->flags & object_flag::kHighlight) != 0)
                    return 0;
                if ((typeOf(obj)->flags & type_flag::kBuildOver) == 0)
                    return 0;
                if ((btype->flags & type_flag::kPort) != 0 && Map_GetHeightAt(map, tx, tz) <= ps2f(0.0f))
                    return 0;
                const uint32_t accepts = btype->vtable->acceptsOn;
                if (port::callGuest<int64_t>(accepts, btype, obj, type, map, tx, tz) == 0)
                    return 0;
            }
        if (type == 2 || type == 3)
            return 1;
        if (Map_GetTileHeightWord(map, tile) <= ps2f(0.5f))
            return 1;
        return Placement_LandBeside(map, x, z, size) != 0 ? 1 : 0;
    }

    // Links `object` at the end of tile `tile`'s object list.
    void Map_AppendObjectToTile(GuestPtr<CityMap> map, int tile, uint16_t object)
    {
        uint16_t *link = &map->tiles[tile].firstObject;
        while (*link != kNoObject)
            link = &map->objects[*link].nextOnTile;
        *link = object;
    }

    namespace
    {
        // Map_PlaceObject's frame.
        struct PlaceObjectFrame
        {
            uint8_t gap_00[0x70];
            TileRect rebuild;          // +0x70 the tiles whose geometry is rebuilt (mm_Placement_CheckNeighbours)
        };
        static_assert(offsetof(PlaceObjectFrame, rebuild) == 0x70 && sizeof(PlaceObjectFrame) == 0x80);
    }

    // Places an object of `type` at (x, z) for `owner` when the placement test allows it (0x3F80 when not):
    // result 1 clears the footprint and creates the object normally; any other result puts a new record on top
    // of the tile's list. The touched area's geometry is then rebuilt and the type is told (tick slot, with
    // the city and the object).
    int Map_PlaceObject(GuestPtr<CityMap> map, int owner, int type, int x, int z, GuestPtr<CityScene> city)
    {
        port::GuestFrameOf<PlaceObjectFrame> frame;
        const GuestPtr<TileRect> rect = frame.at(&PlaceObjectFrame::rebuild);
        *rect = TileRect{0x7F, 0x7F, 0, 0};
        const int placement = Map_CheckPlacement(map, static_cast<uint32_t>(type), x, z, rect);
        if (placement == 0)
            return kNoObject;
        int object;
        if (placement == 1)
        {
            Map_ClearArea(map, x, z, GuestPtr<BuildingType>{globals::buildingTypeAddress(static_cast<uint32_t>(type))}->size);
            object = Map_CreateObject(map, owner, type, x, z);
        }
        else
        {
            const int tile = x + z * 128;
            object = MapObj_FindFreeSlot(map);
            MapObj_Init(map, object, type, static_cast<uint16_t>(owner), static_cast<uint16_t>(tile));
            Map_AppendObjectToTile(map, tile, static_cast<uint16_t>(object));
        }
        Map_UpdateAreaGeometry(map, rect);
        if (object != kNoObject)
        {
            const GuestPtr<MapObject> obj = map->objects + object;
            const GuestPtr<BuildingType> btype = typeOf(obj);
            port::callGuest<void>(btype->vtable->tick, btype, city, obj, 0);
        }
        map->applicantWait = 0;
        return object;
    }

    // Unlinks `object` from the object list of `tile`, ending its own link.
    void Map_RemoveObjectFromTile(GuestPtr<CityMap> map, int tile, uint32_t object)
    {
        for (uint16_t *link = &map->tiles[tile].firstObject; *link != kNoObject; link = &map->objects[*link].nextOnTile)
            if (*link == object)
            {
                MapObject &obj = map->objects[*link];
                const uint16_t next = obj.nextOnTile;
                obj.nextOnTile = kNoObject;
                *link = next;
                return;
            }
    }

    // The object on a tile whose people list holds `person`; none for a person marked removed (0x800).
    GuestPtr<MapObject> Map_FindPersonObjectOnTile(GuestPtr<CityMap> map, uint32_t person, uint32_t tile)
    {
        const uint16_t id = static_cast<uint16_t>(person);
        if ((map->people[id].flags & person_flag::kOffTile) == 0)
            for (uint16_t o = map->tiles[tile & 0xFFFFu].firstObject; o != kNoObject; o = map->objects[o].nextOnTile)
                for (uint16_t p = map->objects[o].firstPerson; p != kNoPerson; p = map->people[p].nextHere)
                    if (map->people[p].index == id)
                        return map->objects + o;
        return GuestPtr<MapObject>{0};
    }

    // A vehicle (class_flag::kVehicle) of building `home` among the people listed at the tile's objects.
    GuestPtr<MapPerson> Map_FindVehicleOnTile(GuestPtr<CityMap> map, uint16_t home, uint32_t tile)
    {
        for (uint16_t o = map->tiles[tile & 0xFFFFu].firstObject; o != kNoObject; o = map->objects[o].nextOnTile)
            for (uint16_t p = map->objects[o].firstPerson; p != kNoPerson; p = map->people[p].nextHere)
            {
                const MapPerson &person = map->people[p];
                const GuestPtr<CharClass> cls = globals::charClass(person.charType);
                if (home == person.home && (cls->flags & class_flag::kVehicle) != 0)
                    return map->people + p;
            }
        return GuestPtr<MapPerson>{0};
    }

    // A tile's four corner heights (verts 0..3: the corners towards (x-1, z-1), (x+1, z-1), (x+1, z+1) and
    // (x-1, z+1)), from the 3 x 3 block of heights around it (edges clamped). A tile with flag 8 is flat at its
    // own height. Otherwise each corner is the mean of the four tiles sharing it, or, for a tile with flag 0x10,
    // the mean of those that also have flag 0x10, summed in the vertex itself one tile at a time.
    void Map_UpdateTileGeometry(GuestPtr<CityMap> map, int x, int z)
    {
        x = clampToMap(x);
        z = clampToMap(z);
        MapTile &tile = tileAt(map, x, z);
        if ((tile.flags & tile_flag::kLeveled) != 0)
        {
            for (int v = 0; v < 4; ++v)
                tile.verts[v] = tile.height;
            return;
        }
        ps2f height[9];
        bool flagged[9];
        for (int r = 0; r < 3; ++r)
        {
            const int row = x + clampToMap(z + r - 1) * kMapSize;
            const int cells[3] = {row - (x != 0 ? 1 : 0), row, row + (x != kMapSize - 1 ? 1 : 0)};
            for (int c = 0; c < 3; ++c)
            {
                height[3 * r + c] = map->tiles[cells[c]].height;
                flagged[3 * r + c] = (map->tiles[cells[c]].flags & tile_flag::kWalkable) != 0;
            }
        }
        if ((tile.flags & tile_flag::kWalkable) == 0)
        {
            const ps2f four = 4.0f;
            tile.verts[0] = (height[4] + (height[3] + (height[0] + height[1]))) / four;
            tile.verts[1] = (height[5] + (height[4] + (height[1] + height[2]))) / four;
            tile.verts[2] = (height[8] + (height[7] + (height[4] + height[5]))) / four;
            tile.verts[3] = (height[7] + (height[6] + (height[3] + height[4]))) / four;
            return;
        }
        static constexpr int kCorner[4][4] = {{0, 1, 3, 4}, {1, 2, 4, 5}, {4, 5, 7, 8}, {3, 4, 6, 7}};
        for (int v = 0; v < 4; ++v)
            tile.verts[v] = 0.0f;
        for (int v = 0; v < 4; ++v)
        {
            ps2f count = 0.0f;
            for (const int i : kCorner[v])
                if (flagged[i])
                {
                    count = count + ps2f(1.0f);
                    tile.verts[v] = tile.verts[v] + height[i];
                }
            tile.verts[v] = tile.verts[v] / count;
        }
    }

    // Places a new `type` object for `owner` at (x, z): the next free object record (the search wraps from 0x3F80
    // to 1 and gives record 0 after 0x3F81 tries) is filled (MapObj_Init) and covers the size x size block. Each
    // tile's old object is deleted, the tile points at the new one, keeps only flag 0x20 and gains 8 (type flag 1)
    // or 0x10 (type flag 2). The block is levelled to the mean over its tiles of each one's average neighbour
    // height (the eight around it that are on the map), and the corner tile gets flag 1. Returns the record.
    int Map_CreateObject(GuestPtr<CityMap> map, int owner, int type, int x, int z)
    {
        const int corner = x + z * kMapSize;
        const GuestPtr<BuildingType> btype{globals::buildingTypeAddress(static_cast<uint32_t>(type))};
        const int size = btype->size;
        int object;
        for (int tries = 0;;)
        {
            object = map->nextId;
            if (map->objects[object].type == 0)
                break;
            ++tries;
            map->nextId = map->nextId + 1;
            if (tries >= 0x3F81)
            {
                object = 0;
                break;
            }
            if (map->nextId >= kObjectSlots)
                map->nextId = 1;
        }
        MapObj_Init(map, object, type, static_cast<uint16_t>(owner), static_cast<uint16_t>(corner));
        const int xEnd = x + size, zEnd = z + size;
        for (int tz = z; tz < zEnd; ++tz)
            for (int tx = x; tx < xEnd; ++tx)
            {
                MapTile &tile = map->tiles[tx + tz * kMapSize];
                MapObj_Delete(map, tile.firstObject);
                tile.firstObject = static_cast<uint16_t>(object);
                tile.flags &= tile_flag::kSea;
                if ((btype->flags & type_flag::kLeveled) != 0)
                    tile.flags |= tile_flag::kLeveled;
                else if ((btype->flags & type_flag::kWalkable) != 0)
                    tile.flags |= tile_flag::kWalkable;
            }
        ps2f total = 0.0f;
        for (int tz = z; tz < zEnd; ++tz)
            for (int tx = x; tx < xEnd; ++tx)
            {
                ps2f sum = 0.0f, count = 0.0f;
                for (uint32_t k = 0; k < 8; ++k)
                {
                    const int nz = tz + port::load<int32_t>(globals::kRingStepZ + 4u * k);
                    if (nz < 0 || nz >= kMapSize)
                        continue;
                    const int nx = tx + port::load<int32_t>(globals::kRingStepX + 4u * k);
                    if (nx < 0 || nx >= kMapSize)
                        continue;
                    count = count + ps2f(1.0f);
                    sum = sum + map->tiles[nx + nz * kMapSize].height;
                }
                total = total + sum / count;
            }
        total = total / fromInt(size * size);
        for (int tz = z; tz < zEnd; ++tz)
            for (int tx = x; tx < xEnd; ++tx)
                map->tiles[tx + tz * kMapSize].height = total;
        map->tiles[corner].flags |= tile_flag::kCorner;
        return object;
    }

    // Sets the height of a size x size block of tiles from (x, z), skipping tiles off the map, and rebuilds
    // each one's geometry.
    void Map_SetAreaHeight(GuestPtr<CityMap> map, int x, int z, int size, ps2f height)
    {
        for (int row = 0; row < size; ++row)
            for (int col = 0; col < size; ++col)
            {
                const int tz = z + row, tx = x + col;
                if (!onMap(tx, tz))
                    continue;
                tileAt(map, tx, tz).height = height;
                Map_UpdateTileGeometry(map, tx, tz);
            }
    }

    // Recomputes the geometry of every tile in the block (x1 and z1 inside it).
    void Map_UpdateAreaGeometry(GuestPtr<CityMap> map, GuestPtr<TileRect> rect)
    {
        for (int z = rect->z0; z <= rect->z1; ++z)
            for (int x = rect->x0; x <= rect->x1; ++x)
                Map_UpdateTileGeometry(map, x, z);
    }

    namespace
    {
        // Map_CanPlace's frame.
        struct CanPlaceFrame
        {
            uint8_t gap_00[0x10];
            TileRect rebuild;          // +0x10 mm_Map_CheckPlacement's block, not used after
        };
        static_assert(offsetof(CanPlaceFrame, rebuild) == 0x10 && sizeof(CanPlaceFrame) == 0x20);
    }

    // Whether type `typeIndex` can be placed at (x, z) (mm_Map_CheckPlacement, its block in this frame).
    int Map_CanPlace(GuestPtr<CityMap> map, int, int typeIndex, int x, int z)
    {
        port::GuestFrameOf<CanPlaceFrame> frame;
        return Map_CheckPlacement(map, static_cast<uint32_t>(typeIndex), x, z, frame.at(&CanPlaceFrame::rebuild));
    }

    // The resident (not a vehicle) of the family and member, or 0.
    GuestPtr<MapPerson> Map_FindPersonEntry(GuestPtr<CityMap> map, int16_t family, uint16_t member)
    {
        for (int i = 0; i < kNoPerson; ++i)
        {
            const GuestPtr<MapPerson> person = map->people + i;
            if (person->charType == 0)
                continue;
            const GuestPtr<CharClass> cls = globals::charClass(person->charType);
            if ((cls->flags & class_flag::kVehicle) == 0 && person->family == static_cast<uint16_t>(family) && person->member == member)
                return person;
        }
        return GuestPtr<MapPerson>{0};
    }

    // The vehicle (class_flag::kVehicle) that person `driver` drives (a vehicle's target is its driver), or 0.
    GuestPtr<MapPerson> Map_FindVehicleOfDriver(GuestPtr<CityMap> map, int16_t driver)
    {
        const uint32_t end = map->people.address + 6000u * 0x30u;
        for (uint32_t p = map->people.address; p < end; p += 0x30u)
        {
            const GuestPtr<MapPerson> person{p};
            if (person->charType == 0)
                continue;
            const GuestPtr<CharClass> cls = globals::charClass(person->charType);
            if ((cls->flags & class_flag::kVehicle) != 0 && person->target == static_cast<uint16_t>(driver))
                return person;
        }
        return GuestPtr<MapPerson>{0};
    }

    namespace
    {
        // The top object of each tile of a size x size area (the last in the tile list) gets or loses flag 1.
        void markArea(GuestPtr<CityMap> map, int x, int z, int size, bool on)
        {
            for (int dz = 0; dz < size; ++dz)
            {
                for (int dx = 0; dx < size; ++dx)
                {
                    uint16_t object = map->tiles[(z + dz) * 128 + x + dx].firstObject;
                    while (map->objects[object].nextOnTile != kNoObject)
                        object = map->objects[object].nextOnTile;
                    if (on)
                        map->objects[object].flags |= object_flag::kHighlight;
                    else
                        map->objects[object].flags &= ~object_flag::kHighlight;
                }
            }
        }
    }

    void Map_HighlightArea(GuestPtr<CityMap> map, int x, int z, int size) { markArea(map, x, z, size, true); }

    void Map_UnhighlightArea(GuestPtr<CityMap> map, int x, int z, int size) { markArea(map, x, z, size, false); }

    namespace
    {
        // Places object type `type` on every tile of a size x size area.
        void fillArea(GuestPtr<CityMap> map, int x, int z, int size, int type, GuestPtr<CityScene> city)
        {
            for (int dz = 0; dz < size; ++dz)
                for (int dx = 0; dx < size; ++dx)
                    Map_PlaceObject(map, 0, type, x + dx, z + dz, city);
        }
    }

    void Map_LevelArea(GuestPtr<CityMap> map, int x, int z, int size, GuestPtr<CityScene> city) { fillArea(map, x, z, size, 3, city); }

    void Map_PlaceRubbleArea(GuestPtr<CityMap> map, int x, int z, int size, GuestPtr<CityScene> city) { fillArea(map, x, z, size, 0xA, city); }

    // Places small goods of `kind` (types 0x115 on) and gives the new object its props mesh (goodsMesh).
    void Map_PlaceSmallGoods(GuestPtr<CityMap> map, int x, int z, GuestPtr<CityScene> city, uint8_t value, int kind)
    {
        const int object = Map_PlaceObject(map, 0, kind + 0x115, x, z, city);
        if (object != kNoObject)
            map->objects[object].goodsMesh = value;
    }

    void Map_SaveState(GuestPtr<CityMap> map, GuestPtr<McManager> mc)
    {
        SaveFile_Write(mc, static_cast<int>(map->packedTiles.address), 0x18000);
        SaveFile_Write(mc, static_cast<int>(addressOf(map->nextId)), 0x20); // nextId .. newBuildings, refreshDelay
        SaveFile_Write(mc, static_cast<int>(map->objects.address), static_cast<int>(kObjectTableBytes));
        TileLists_SaveState(map->tileLists, mc);
        SaveFile_Write(mc, static_cast<int>(map->people.address), 0x46500);
        SaveFile_Write(mc, static_cast<int>(addressOf(map->freePerson)), 0xC); // freePerson, peopleInUse, population
    }

    // The map: packed tiles, the 0x20 bytes from nextId on, the objects, the tile lists, the people and the three
    // words freePerson, peopleInUse and population.
    void Map_LoadState(GuestPtr<CityMap> map, GuestPtr<McManager> mc)
    {
        SaveFile_Read(mc, static_cast<int>(map->packedTiles.address), 0x18000);
        SaveFile_Read(mc, static_cast<int>(map.field(&CityMap::nextId).address), 0x20);
        SaveFile_Read(mc, static_cast<int>(map->objects.address), static_cast<int>(kObjectTableBytes));
        TileLists_LoadState(map->tileLists, mc);
        SaveFile_Read(mc, static_cast<int>(map->people.address), 0x46500);
        SaveFile_Read(mc, static_cast<int>(map.field(&CityMap::freePerson).address), 0xC);
    }

    // ---- the map with its new buildings

    // The renderer constructor and deleting destructor entered through the map's class (table at 0x1BCED0).
    GuestPtr<CityMap> CityMap_ctor(GuestPtr<CityMap> map)
    {
        CityRender_ctor(map);
        map->vtable = globals::kCityMapVtable;
        return map;
    }

    // Clears an object off the map: its people (its own list and everyone tied to it), then, unless it is wasteland
    // (type 2), its tile link and footprint, whose tiles take the first object left on its tile; the record is
    // deleted, and a footprint left empty is filled with wasteland. A type with flag 8 marks the objects
    // changed.
    void CityMap_ClearObject(GuestPtr<CityMap> map, int object)
    {
        const uint16_t tile = map->objects[object].tile;
        const GuestPtr<BuildingType> btype{globals::buildingTypeAddress(map->objects[object].type)};
        if ((btype->flags & type_flag::kFamilyMovesIn) != 0)
            map->objectsChanged = 1;
        People_RemoveChain(map, GuestPtr<uint16_t>::of(map->objects[object].firstPerson));
        MapPeople_RemoveForObject(map, static_cast<uint32_t>(object));
        if (map->objects[object].type == 2)
            return;
        Map_RemoveObjectFromTile(map, tile, static_cast<uint32_t>(object));
        const uint16_t first = map->tiles[tile].firstObject;
        const int size = btype->size;
        const int tileX = tile & 0x7F, tileZ = tile >> 7;
        for (int z = tileZ; z < tileZ + size; ++z)
            for (int x = tileX; x < tileX + size; ++x)
                map->tiles[x + z * 128].firstObject = first;
        MapObj_Delete(map, object);
        if (map->tiles[tile].firstObject != kNoObject)
            return;
        const int refill = btype->size;
        for (int z = tileZ; z < tileZ + refill; ++z)
            for (int x = tileX; x < tileX + refill; ++x)
                Map_CreateObject(map, 0, 2, x, z);
    }

    // The new-object history: one period older (the bytes move up one) and an empty newest period.
    void CityMap_PushNewBuildings(GuestPtr<CityMap> map)
    {
        sdk::memmove((map.field(&CityMap::newBuildings) + 1).address, map.field(&CityMap::newBuildings).address, 5);
        map->newBuildings[0] = 0;
    }

    int CityMap_SumNewBuildings(GuestPtr<CityMap> map)
    {
        int sum = 0;
        for (const uint8_t count : map->newBuildings)
            sum += count;
        return sum;
    }

    GuestPtr<CityMap> CityMap_DeletingDtor(GuestPtr<CityMap> map, int16_t deleteFlag)
    {
        if (map)
        {
            map->vtable = globals::kCityMapVtable;
            CityRender_dtor(map, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(map.address);
        }
        return map;
    }

    // ---- the tile array

    // Allocates the 0x4000 tiles (0x18 bytes each, after a 0x10-byte header) and constructs each with MapTile_ctor.
    GuestPtr<CityMap> MapTiles_ctor(GuestPtr<CityMap> map)
    {
        BaseObject_ctor(static_cast<int>(map.address));
        const uint32_t block = sdk::mw_NewArray(0x60010u);
        map->tiles = GuestPtr<MapTile>{sdk::construct_new_array(block, addr::MapTile_ctor, 0u, 0x18u, 0x4000u)};
        return map;
    }

    // Deletes the tile array (its block starts 0x10 bytes before the first tile), then the base object.
    GuestPtr<CityMap> MapTiles_dtor(GuestPtr<CityMap> map, int16_t deleteFlag)
    {
        if (map)
        {
            if (map->tiles)
                sdk::mw_DeleteArray(map->tiles.address - 0x10u);
            BaseObject_dtor(static_cast<int>(map.address), 0);
            if (0 < deleteFlag)
                sdk::operator_delete(map.address);
        }
        return map;
    }

    // The element constructors the array allocations below call through a pointer (code labels without a Ghidra function:
    // config/platform_signatures.txt). A tile starts flat, with no object and not walkable.
    GuestPtr<MapTile> MapTile_ctor(GuestPtr<MapTile> tile)
    {
        tile->firstObject = kNoObject;
        tile->flags = 0;
        tile->height = 0.0f;
        return tile;
    }

    // ---- the object array

    // The map's object part: the tile array first, then the counters cleared, the tile lists (0x8040 bytes), and the 0x3F80
    // object records constructed in one block; object 0 is the "none" object, and the rest of the set-up creates the grass
    // (type 2) on tiles 2 to 0x7D and the border walls (type 9) round the map on every second tile of its four edges.
    GuestPtr<CityMap> MapObjects_ctor(GuestPtr<CityMap> map)
    {
        MapTiles_ctor(map);
        map->vtable = globals::kMapObjectsVtable;
        map->nextId = 1;
        map->tickSlice = 0;
        map->flag8Objects = 0;
        map->flag8Pending = 0;
        map->objectsChanged = 0;
        map->claimRecheck = 0;
        map->objectCount = 0;
        sdk::memset(addressOf(map->newBuildings), 0, 6);
        map->refreshDelay = 0;
        map->applicantWait = 0;
        for (int32_t &count : map->categoryCount)
            count = 0;
        map->bigCategory5Count = 0;
        uint32_t lists = sdk::operator_new(0x8040u);
        if (lists != 0u)
            lists = TileLists_Clear(GuestPtr<TileLists>{lists}).address;
        map->tileLists = GuestPtr<TileLists>{lists};
        const uint32_t block = sdk::mw_NewArray(0x6F210u);
        map->objects = GuestPtr<MapObject>{sdk::construct_new_array(block, addr::MapObject_ctor, 0u, 0x1Cu, 0x3F80u)};
        MapObj_Init(map, 0, 1, 0, 0x4000);
        for (int z = 2; z < 0x7E; ++z)
            for (int x = 2; x < 0x7E; ++x)
                Map_CreateObject(map, 0, 2, x, z);
        for (int z = 0; z < 0x7E; z += 2)
            Map_CreateObject(map, 0, 9, 0, z);
        for (int z = 0; z < 0x7E; z += 2)
            Map_CreateObject(map, 0, 9, 0x7E, z);
        for (int x = 2; x < 0x7E; x += 2)
            Map_CreateObject(map, 0, 9, x, 0);
        for (int x = 0; x < 0x80; x += 2)
            Map_CreateObject(map, 0, 9, x, 0x7E);
        return map;
    }

    void MapObjects_ClearObject(GuestPtr<CityMap>) {}

    // Every object that stands in the scan's current column of 128 (tickSlice, stepping through 128 stripes; the scan is
    // 0x3F80 records) asks its building type (tick slot, with the "any flag-8 object" word) whether it falls down; if
    // so, a sound is requested (unless the type is flag 0x80), the minimap plots the lot, the object is removed (the map's
    // clearObject slot) and rubble is laid where it stood. After the scan has covered all 128 columns the flag-8 count and the
    // approval it gave drop by one, the applicants' counter is reset when nobody waits or the clock is outside
    // 7:36..18:12 (or counts to 4 then wraps), and the claim re-check counter counts down.
    void MapObjects_Tick(GuestPtr<CityMap> map, GuestPtr<CityScene> city)
    {
        port::GuestFrame<0x60> frame; // the original's frame: the type slots' callees keep the stack they read
        if (map->refreshDelay > 0)
        {
            map->refreshDelay = static_cast<int16_t>(map->refreshDelay - 1);
            if (!(map->refreshDelay > 0))
                map->objectsChanged = 1;
        }
        if (map->objectsChanged != 0)
        {
            map->claimRecheck = 0x80;
            map->objectsChanged = 0;
        }
        for (int32_t scan = map->tickSlice; scan < kObjectSlots; scan += 0x80)
        {
            const GuestPtr<MapObject> obj = map->objects + scan;
            if (obj->type == types::kNone)
                continue;
            const GuestPtr<BuildingType> btype = typeOf(obj);
            const int64_t falls = port::callGuest<int64_t>(btype->vtable->tick, btype, city, obj, map->flag8Pending);
            if (falls == 0)
                continue;
            if ((btype->flags & type_flag::kField) == 0)
                Se_RequestForObject(map->objects[scan].tile, 3, 0x44, 0, 1, 10);
            Minimap_Plot(city->minimap, map->objects[scan].tile, btype->size, 4, 0);
            port::callGuest<void>(map->vtable->clearObject, map, map->objects[scan].id);
            const uint32_t tile = map->objects[scan].tile;
            Map_PlaceRubbleArea(map, static_cast<int>(tile & 0x7Fu), static_cast<int>(tile >> 7), btype->size, city);
        }
        map->tickSlice = map->tickSlice + 1;
        if (map->tickSlice >= 0x80)
        {
            if (map->flag8Pending != 0 && map->flag8Objects > 0)
            {
                map->flag8Objects = map->flag8Objects - 1;
                city->pendingApproval = city->pendingApproval - 1;
            }
            map->flag8Pending = map->flag8Objects > 0 ? 1 : 0;
            map->tickSlice = 0;
            if (Applicants_AnyWaiting(city->applicants) == 0)
                map->applicantWait = 0;
            if (city->clock < clockTime(7) || !(city->clock < clockTime(19)))
                map->applicantWait = 0;
            map->applicantWait = map->applicantWait + 1;
            if (!(map->applicantWait < 5))
                map->applicantWait = 0;
        }
        if (map->claimRecheck > 0)
            map->claimRecheck = static_cast<int16_t>(map->claimRecheck - 1);
    }

    // The object array (its block starts 0x10 bytes before the first object) and the tile lists are deleted, then
    // the tile array and the base object through MapTiles_dtor.
    GuestPtr<CityMap> MapObjects_dtor(GuestPtr<CityMap> map, int16_t deleteFlag)
    {
        if (map)
        {
            map->vtable = globals::kMapObjectsVtable;
            const uint32_t objects = map->objects.address;
            if (objects != 0u)
            {
                sdk::mw_DeleteArray(objects - 0x10u);
                map->objects = GuestPtr<MapObject>{0u};
            }
            const uint32_t tileLists = map->tileLists.address;
            if (tileLists != 0u)
            {
                sdk::operator_delete(tileLists);
                map->tileLists = GuestPtr<TileLists>{0u};
            }
            MapTiles_dtor(map, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(map.address);
        }
        return map;
    }

    // An object starts as type 0.
    GuestPtr<MapObject> MapObject_ctor(GuestPtr<MapObject> object)
    {
        object->type = types::kNone;
        return object;
    }

    // Objects on one tile stack: each one sits 0.8 above the one before it in the tile's list (0.8 less: heights grow
    // downwards). 0 when the object is not in its own tile's list.
    ps2f MapObj_GetHeight(GuestPtr<CityMap> map, uint32_t object)
    {
        const uint16_t tile = map->objects[object].tile;
        ps2f height = Map_GetTileHeightWord(map, tile);
        for (uint16_t id = map->tiles[tile].firstObject; id != kNoObject; id = map->objects[id].nextOnTile)
        {
            if (id == object)
                return height;
            height = height - ps2f(0.8f);
        }
        return 0.0f;
    }

    void MapObj_AddPerson(GuestPtr<CityMap> map, int object, int person)
    {
        const uint16_t first = map->objects[object].firstPerson;
        map->objects[object].firstPerson = static_cast<uint16_t>(person);
        map->people[person].nextHere = first;
        map->people[person].flags &= ~person_flag::kOffTile;
    }

    // Moves the next-record index on to a free object record (type 0), wrapping from 0x3F80 to 1, and returns it;
    // 0 when 0x3F81 tries find none.
    int MapObj_FindFreeSlot(GuestPtr<CityMap> map)
    {
        for (int tries = 0; map->objects[map->nextId].type != 0;)
        {
            ++map->nextId;
            if (++tries >= 0x3F81)
                return 0;
            if (map->nextId >= kObjectSlots)
                map->nextId = 1;
        }
        return map->nextId;
    }

    // Fills object record `object` for a new `type` object owned by `owner` (a family) on `tile` and runs the
    // type's initRecord slot, then counts it the way MapObj_Delete uncounts it: a type with flag 8 adds to
    // the flag-8 objects and this period's history entry (up to 255) and marks the objects changed, one with flag
    // 2 starts the refresh delay (0x81 ticks); the object goes into its claim section's tile lists, the object
    // count and its category count.
    void MapObj_Init(GuestPtr<CityMap> map, int object, int type, uint16_t owner, uint16_t tile)
    {
        const auto record = [&] { return map->objects + object; };
        record()->type = static_cast<uint16_t>(type);
        record()->id = static_cast<uint16_t>(map->nextId);
        record()->tile = tile;
        record()->firstPerson = kNoPerson;
        record()->nextOnTile = kNoObject;
        record()->flags = 0;
        port::store<uint32_t>(record().address + 0x10u, 0);
        port::store<uint32_t>(record().address + 0x14u, 0);
        port::store<uint32_t>(record().address + 0x18u, 0);
        record()->family = owner;
        const GuestPtr<BuildingType> btype{globals::buildingTypeAddress(static_cast<uint32_t>(type))};
        port::callGuest<void>(btype->vtable->initRecord, btype.address, record().address);
        if ((btype->flags & type_flag::kFamilyMovesIn) != 0)
        {
            ++map->flag8Objects;
            map->objectsChanged = 1;
            if (map->newBuildings[0] < 0xFF)
                ++map->newBuildings[0];
        }
        else if ((btype->flags & type_flag::kWalkable) != 0)
            map->refreshDelay = 0x81;
        TileLists_InsertAll(map->tileLists, static_cast<uint16_t>(object),
                            GuestPtr<uint16_t>{Claim_GetSupplies(btype->claimC).address});
        ++map->objectCount;
        const GuestPtr<int32_t> categoryCount = GuestPtr<int32_t>::of(map->categoryCount[0]) + btype->category;
        if (btype->category == category::kField)
        {
            if ((btype->flags & type_flag::kField) == 0)
                ++*categoryCount;
            return;
        }
        if (btype->category == category::kHome && btype->size >= 3)
            ++map->bigCategory5Count;
        ++*categoryCount;
    }

    // Removes object record `object` (1..0x3F7F): out of its claim section's tile lists, type cleared, and the
    // map's object and category counts lowered.
    void MapObj_Delete(GuestPtr<CityMap> map, int object)
    {
        if (object <= 0 || object >= kNoObject)
            return;
        const GuestPtr<BuildingType> btype{globals::buildingTypeAddress(map->objects[object].type)};
        TileLists_RemoveAll(map->tileLists, object, GuestPtr<int16_t>{Claim_GetSupplies(btype->claimC).address});
        map->objects[object].type = 0;
        --map->objectCount;
        const GuestPtr<int32_t> categoryCount = GuestPtr<int32_t>::of(map->categoryCount[0]) + btype->category;
        if (btype->category == category::kField)
        {
            if ((btype->flags & type_flag::kField) == 0)
                --*categoryCount;
            return;
        }
        if (btype->category == category::kHome && btype->size >= 3)
            --map->bigCategory5Count;
        --*categoryCount;
    }

    // Whether a ray hits the first object on `tile` (record 0 off the map): the object's type tests it (rayHit
    // slot, passed the ray's ends, the hit record and the object's matrix: the matrix of its facing with the
    // footprint's middle as translation, y 0). 1 or 0. The game's slots answer by type only.
    int MapObj_RayHit(GuestPtr<CityMap> map, uint32_t tile, int from, int to, int hit)
    {
        port::GuestFrame<0x90> frame;
        const GuestPtr<Vec4> matrix{frame.ptr().address + 0x50u};
        const int tx = static_cast<int>(tile & 0x7Fu), tz = static_cast<int>((tile & 0xFFFFu) >> 7);
        const GuestPtr<MapObject> obj = tz < 0x80 && tx < 0x80 ? map->objects + map->tiles[tx + tz * 128].firstObject : map->objects;
        const int facing = Map_GetTileFacing(map, obj->tile);
        for (int row = 0; row < 4; ++row)
            matrix[row] = GuestPtr<Vec4>{globals::kBuildingMatrices + 0x40u * static_cast<uint32_t>(facing)}[row];
        const GuestPtr<BuildingType> btype = typeOf(obj);
        const ps2f half = fromInt(btype->size) / ps2f(2.0f);
        matrix[3].x = static_cast<float>((fromInt(xOf(obj->tile)) - ps2f(64.0f)) + half);
        port::store<uint32_t>(addressOf(matrix[3].y), 0);
        matrix[3].z = static_cast<float>((fromInt(128 - zOf(obj->tile)) - ps2f(64.0f)) - half);
        const uint32_t test = btype->vtable->rayHit;
        return port::callGuest<int64_t>(test, btype, obj, from, to, matrix, hit) != 0 ? 1 : 0;
    }

    // The object matrix: the matrix of its facing, moved to the footprint centre on the terrain.
    void MapObj_GetMatrix(GuestPtr<CityMap> map, int object, GuestPtr<Vec4> matrix)
    {
        const GuestPtr<MapObject> obj = map->objects + object;
        const int facing = Map_GetTileFacing(map, obj->tile);
        for (int row = 0; row < 4; ++row)
            matrix[row] = GuestPtr<Vec4>{globals::kBuildingMatrices + 0x40u * static_cast<uint32_t>(facing)}[row];
        const int x = xOf(obj->tile), z = zOf(obj->tile);
        const ps2f half = fromInt(typeOf(obj)->size) / ps2f(2.0f);
        matrix[3].x = fromInt(x) - ps2f(64.0f) + half;
        matrix[3].y = Map_GetHeightAt(map, x, z);
        matrix[3].z = fromInt(128 - z) - ps2f(64.0f) - half;
    }

    // ---- tile lists

    // Takes `item` out of the tile lists named by a zero-terminated list of (list, unused) halfword pairs.
    void TileLists_RemoveAll(GuestPtr<TileLists> lists, int item, GuestPtr<int16_t> pairs)
    {
        for (; *pairs != 0; pairs = pairs + 2)
            TileLists_Remove(lists, static_cast<uint32_t>(item), static_cast<uint16_t>(*pairs));
    }

    // Inserts `item` at the start of each list in `pairs` (list ids at even positions, 0 ends): the items
    // after it move up one place and the later lists start one item later.
    void TileLists_InsertAll(GuestPtr<TileLists> lists, uint16_t item, GuestPtr<uint16_t> pairs)
    {
        const GuestPtr<uint16_t> items = GuestPtr<uint16_t>::of(lists->items[0]);
        const GuestPtr<uint16_t> start = GuestPtr<uint16_t>::of(lists->start[0]);
        const GuestPtr<uint16_t> count = GuestPtr<uint16_t>::of(lists->count[0]);
        for (uint16_t list = *pairs; list != 0; list = *pairs)
        {
            const uint16_t at = start[list];
            for (int i = 0x3F7F; i > at; --i)
                items[i] = items[i - 1];
            for (int l = list + 1; l < 0x50; ++l)
                ++start[l];
            pairs = pairs + 2;
            ++count[list];
            items[at] = item;
        }
    }

    GuestPtr<TileLists> TileLists_Clear(GuestPtr<TileLists> lists)
    {
        for (uint16_t &item : lists->items)
            item = 0;
        for (int i = 0; i < 0x50; ++i)
        {
            lists->start[i] = 0;
            lists->count[i] = 0;
        }
        return lists;
    }

    // The items of a list (their count through `count`).
    GuestPtr<uint16_t> TileLists_Get(GuestPtr<TileLists> lists, int list, GuestPtr<uint32_t> count)
    {
        *count = lists->count[list];
        return GuestPtr<uint16_t>{lists.address + 2u * lists->start[list]};
    }

    // Removes the first `item` of a list: everything after it moves down one and the later lists start one
    // earlier. Returns 1 if it was there.
    int TileLists_Remove(GuestPtr<TileLists> lists, uint32_t item, int list)
    {
        const uint32_t start = lists->start[list], count = lists->count[list];
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t at = start + i;
            if (lists->items[at] != item)
                continue;
            for (uint32_t j = at; j < 0x3F7Eu; ++j)
                lists->items[j] = lists->items[j + 1];
            for (int k = list + 1; k < 0x50; ++k)
                lists->start[k] = static_cast<uint16_t>(lists->start[k] - 1);
            lists->count[list] = static_cast<uint16_t>(lists->count[list] - 1);
            return 1;
        }
        return 0;
    }

    void TileLists_SaveState(GuestPtr<TileLists> lists, GuestPtr<McManager> mc)
    {
        SaveFile_Write(mc, static_cast<int>(lists.address), 0x7F00);
        SaveFile_Write(mc, static_cast<int>(addressOf(lists->start)), 0xA0);
        SaveFile_Write(mc, static_cast<int>(addressOf(lists->count)), 0xA0);
    }

    void TileLists_LoadState(GuestPtr<TileLists> lists, GuestPtr<McManager> mc)
    {
        SaveFile_Read(mc, static_cast<int>(lists.address), 0x7F00);
        SaveFile_Read(mc, static_cast<int>(GuestPtr<uint16_t>::of(lists->start[0]).address), 0xA0);
        SaveFile_Read(mc, static_cast<int>(GuestPtr<uint16_t>::of(lists->count[0]).address), 0xA0);
    }

    // ---- the people array, and the people lists of the tiles (6000 ends a list)

    // The object map, then the table of 6000 people (0x30 bytes each, constructed through 0x143630); the counts start at 0.
    GuestPtr<CityMap> MapPeople_ctor(GuestPtr<CityMap> map)
    {
        MapObjects_ctor(map);
        map->vtable = globals::kMapPeopleVtable;
        map->freePerson = 0;
        const uint32_t block = sdk::mw_NewArray(0x46510u);
        map->people = GuestPtr<MapPerson>{sdk::construct_new_array(block, addr::MapPerson_ctor, 0u, 0x30u, 6000u)};
        map->peopleInUse = 0;
        map->population = 0;
        return map;
    }

    // A building goes. Its people (home = object) are taken off the tile they stand on and freed (charType 0);
    // for residents (not vehicles) the building they were heading for loses one from headingHere,
    // the one they were in (a type with flag 0x40) one from occupants, and the population drops. Everyone else in it
    // is put outside, and targets and destinations naming it are cleared. If one of its own went, the building's
    // family moves away.
    void MapPeople_RemoveForObject(GuestPtr<CityMap> map, uint32_t object)
    {
        bool ownLeft = false;
        for (int i = 0; i < kPersonSlots; ++i)
        {
            MapPerson &person = map->people[i];
            if (person.charType == 0)
                continue;
            const GuestPtr<CharClass> cls = globals::charClass(person.charType);
            if (person.home != object)
            {
                if (person.inside == object)
                {
                    person.inside = kNoObject;
                    person.destination = kNoObject;
                    person.walkTile = kNoTile;
                    person.previousTile = kNoTile;
                    person.flags &= ~person_flag::kWalking;
                }
                if ((cls->flags & class_flag::kVehicle) == 0 && person.target == object)
                    person.target = kNoObject;
                if (person.destination == object)
                    person.destination = kNoObject;
                continue;
            }

            const int z = sdk::fptosi(ps2f(64.0f) - person.z);
            const int x = sdk::fptosi(ps2f(64.0f) + person.x);
            for (GuestPtr<MapObject> obj = Map_GetTileFirstObject(map, x + z * 128);; obj = map->objects + obj->nextOnTile)
                if (People_UnlinkFromList(map, GuestPtr<uint16_t>::of(obj->firstPerson), static_cast<uint32_t>(i)) != 0 ||
                    obj->nextOnTile == kNoObject)
                    break;
            person.charType = 0;
            if ((cls->flags & class_flag::kVehicle) == 0)
            {
                if (person.target != kNoObject && person.target != object)
                {
                    const GuestPtr<MapObject> heading = Map_GetRecord(map, person.target);
                    if (heading->headingHere != 0)
                        --heading->headingHere;
                }
                const uint16_t inside = person.inside;
                if (inside != kNoObject && inside != object && inside != person.target)
                {
                    const GuestPtr<MapObject> in = Map_GetRecord(map, inside);
                    if ((typeOf(in)->flags & type_flag::kPeopleInside) != 0 && in->occupants != 0)
                        --in->occupants;
                }
                --map->population;
            }
            --map->peopleInUse;
            ownLeft = true;
        }
        if (ownLeft)
            Family_MoveAway(map->objects[object].family);
    }

    // Once a second: bit 1 flags the 600-tick marks (every 600 ticks, and with at least two people on the map and
    // the city flag 4 the intro call timer restarts at a random point in the first half of the people), 2 the hours, 4
    // the days and 8 the first day of a twelve-month cycle. Every person's class then ticks it (update slot), the
    // member statuses follow and the map's objects tick.
    void MapPeople_Tick(GuestPtr<CityMap> map, GuestPtr<CityScene> city)
    {
        port::GuestFrame<0x60> frame; // the original's frame, as for the objects
        uint32_t marks = 0;
        if (remainder(city->clock, 600) == 0)
        {
            const int32_t inUse = map->peopleInUse;
            marks = 1;
            if (inUse >= 2 && (city->flags & city_flag::kPopular) != 0)
            {
                const int32_t random = static_cast<int32_t>(Random_Next());
                globals::introCallTick.set(0);
                globals::introCallDue.set(remainder(random, (inUse >= 0 ? inUse : inUse + 1) >> 1) + 1);
            }
        }
        const int32_t clock = city->clock;
        if (remainder(clock, 0xE10) == 0)
            marks |= 2;
        if (remainder(clock, 0x15180) == 0)
            marks |= 4;
        if (clock == 0 && remainder(city->monthCount, 12) == 0)
            marks |= 8;
        for (int32_t i = 0; i < kPersonSlots; ++i)
        {
            const GuestPtr<MapPerson> person = map->people + i;
            if (person->charType == 0)
                continue;
            const GuestPtr<CharClass> cls = globals::charClass(person->charType);
            port::callGuest<void>(cls->vtable->update, cls, city, person, marks);
        }
        MemberStatus_Tick(city->clock, city->monthCount);
        MapObjects_Tick(map, city);
    }

    // The people array (its block starts 0x10 bytes before the first person) is deleted, then the object map below it.
    GuestPtr<CityMap> MapPeople_dtor(GuestPtr<CityMap> map, int16_t deleteFlag)
    {
        if (map)
        {
            map->vtable = globals::kMapPeopleVtable;
            const uint32_t people = map->people.address;
            if (people != 0u)
            {
                sdk::mw_DeleteArray(people - 0x10u);
                map->people = GuestPtr<MapPerson>{0u};
            }
            MapObjects_dtor(map, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(map.address);
        }
        return map;
    }

    // A person starts with no character type and the friendship status byte at 0xE0.
    GuestPtr<MapPerson> MapPerson_ctor(GuestPtr<MapPerson> person)
    {
        person->status = 0xE0;
        person->charType = 0;
        return person;
    }

    // The person at the cursor, advancing the cursor along the list; null at the end.
    GuestPtr<MapPerson> People_Next(GuestPtr<CityMap> map, GuestPtr<uint16_t> cursor)
    {
        if (*cursor == kNoPerson)
            return GuestPtr<MapPerson>{0};
        const GuestPtr<MapPerson> person = map->people + *cursor;
        *cursor = person->nextHere;
        return person;
    }

    // Marks every person in the list removed (flag 0x800) and empties the list.
    void People_RemoveChain(GuestPtr<CityMap> map, GuestPtr<uint16_t> head)
    {
        while (*head != kNoPerson)
        {
            MapPerson &person = map->people[*head];
            person.flags |= person_flag::kOffTile;
            *head = kNoPerson;
            head = GuestPtr<uint16_t>::of(person.nextHere);
        }
    }

    // Takes `person` out of the list at `head`, ending its link and flagging it removed (0x800); 1 if it was in it.
    int People_UnlinkFromList(GuestPtr<CityMap> map, GuestPtr<uint16_t> head, uint32_t person)
    {
        for (uint16_t *link = &*head; *link != kNoPerson;)
        {
            MapPerson &entry = map->people[*link];
            if (*link == person)
            {
                *link = entry.nextHere;
                entry.nextHere = kNoPerson;
                entry.flags |= person_flag::kOffTile;
                return 1;
            }
            link = &entry.nextHere;
        }
        return 0;
    }

    // ---- the placement search

    // Whether dry ground (less than 0.5 deep, above the water: heights grow downwards) lies just outside the footprint:
    // one tile beyond each side, at the side's corner, (x, z - 1), (x + size, z), (x, z + size) and (x - 1, z),
    // counting tiles on the map only.
    int Placement_LandBeside(GuestPtr<CityMap> map, int x, int z, int size)
    {
        port::GuestFrame<0x70> frame;
        const int xs[4] = {x, x + size, x, x - 1};
        const int zs[4] = {z - 1, z, z + size, z};
        for (int i = 0; i < 4; ++i)
        {
            if (xs[i] < 0 || xs[i] >= 0x80 || zs[i] < 0 || zs[i] >= 0x80)
                continue;
            const GuestPtr<MapObject> obj = map->objects + map->tiles[xs[i] + zs[i] * 128].firstObject;
            if (Map_GetTileHeightWord(map, obj->tile) < ps2f(0.5f))
                return 1;
        }
        return 0;
    }

    // Before placing over the size x size block at (x, z): the box around every object standing there
    // (its tiles, x1 and z1 inside, widened by two tiles within the map) and whether the cells those
    // objects cover stay below the free object records plus the objects found. A tile whose first object is
    // record 0 counts as empty, and an object is counted once per tile of the block it covers, as in the
    // original.
    int Placement_CheckNeighbours(GuestPtr<CityMap> map, int x, int z, int size, GuestPtr<TileRect> box)
    {
        box->z1 = 0;
        box->x1 = 0;
        box->z0 = 0x7F;
        box->x0 = 0x7F;
        int cells = 0, objects = 0;
        for (int row = z; row < z + size; ++row)
            for (int col = x, tile = x + row * kMapSize; col < x + size; ++col, ++tile)
            {
                const uint16_t id = map->tiles[tile].firstObject;
                if (id == 0)
                    continue;
                ++objects;
                const MapObject &obj = map->objects[id];
                const int objSize = globals::buildingType(obj.type)->size;
                const int ox = xOf(obj.tile), oz = zOf(obj.tile);
                for (int cz = oz; cz < oz + objSize; ++cz)
                    for (int cx = ox; cx < ox + objSize; ++cx)
                    {
                        if (cx < box->x0)
                            box->x0 = cx;
                        if (cz < box->z0)
                            box->z0 = cz;
                        if (box->x1 < cx)
                            box->x1 = cx;
                        if (box->z1 < cz)
                            box->z1 = cz;
                        ++cells;
                    }
            }
        if (box->x0 >= 2)
            box->x0 -= 2;
        if (box->z0 >= 2)
            box->z0 -= 2;
        if (box->x1 < 0x7F)
            box->x1 += 2;
        if (box->z1 < 0x7F)
            box->z1 += 2;
        return cells < (kObjectSlots - map->objectCount) + objects;
    }

    // Placement rule (the type's rule) for stacking: the tile's top object must be built (0x20), not
    // highlighted (1), of a type with the same rule, and the stack below the type's limit - 1.
    int Placement_CheckTypeRule(GuestPtr<CityMap> map, int type, int tile)
    {
        const GuestPtr<BuildingType> btype = globals::buildingType(static_cast<uint32_t>(type));
        const int8_t rule = static_cast<int8_t>(btype->rule);
        if (rule == 0 || (map->tiles[tile].flags & tile_flag::kCorner) == 0)
            return 0;
        uint16_t top = map->tiles[tile].firstObject;
        if (top == kNoObject)
            return 0;
        int below = 0;
        for (; map->objects[top].nextOnTile != kNoObject; top = map->objects[top].nextOnTile)
            ++below;
        const MapObject &obj = map->objects[top];
        return (obj.flags & object_flag::kBuilt) != 0 && below < static_cast<int>(btype->maxStack) - 1 && (obj.flags & object_flag::kHighlight) == 0 &&
               static_cast<int8_t>(globals::buildingType(obj.type)->rule) == rule;
    }

    // A spot to put a building of the family's type near (x, z): for a size 2 home the four tiles from one back
    // along each axis, for size 3 the 5 x 5 tiles starting from the side of the player (a start of -3 when the
    // player stands left of the tile `half` from x, or beyond the one `half` from z, else -1; wrapping 2 and up
    // round to the other end), the first where the map answers 2 (placeable and highlighted). The rectangle (x, z,
    // x + size, z + size) is filled in and 1 returned; other sizes and failures give 0.
    int Placement_FindSpot(GuestPtr<Player> player, GuestPtr<CityScene> city, int family, int typeIndex, int x, int z, int half,
                           GuestPtr<TileRect> rect)
    {
        const GuestPtr<BuildingType> type{globals::buildingTypeAddress(typeIndex)};
        const auto found = [&](int tileX, int tileZ) {
            rect->x0 = tileX;
            rect->z0 = tileZ;
            rect->x1 = rect->x0 + type->size;
            rect->z1 = rect->z0 + type->size;
            return 1;
        };
        if (type->size == 2)
        {
            for (int dz = -1; dz < 2; ++dz)
                for (int dx = -1; dx < 2; ++dx)
                    if (Map_CanPlace(city->map, family, typeIndex, x + dx, z + dz) == 2)
                        return found(x + dx, z + dz);
        }
        else if (type->size == 3)
        {
            const int startX = ps2f(player->position.x) < fromInt(x - half) - ps2f(64.0f) + ps2f(1.5f) ? -3 : -1;
            const int startZ = fromInt(0x80 - (z - half)) - ps2f(64.0f) - ps2f(1.5f) < ps2f(player->position.z) ? -3 : -1;
            for (int j = 0; j < 5; ++j)
            {
                int dz = startZ + j;
                if (dz > 1)
                    dz -= 5;
                for (int i = 0; i < 5; ++i)
                {
                    int dx = startX + i;
                    if (dx > 1)
                        dx -= 5;
                    if (Map_CanPlace(city->map, family, typeIndex, x + dx, z + dz) == 2)
                        return found(x + dx, z + dz);
                }
            }
        }
        return 0;
    }

    // ---- packing the tile array for the save file

    // The save buffer: 6 bytes per tile for 0x4000 tiles.
    void MapSave_AllocBuffer(GuestPtr<CityMap> map)
    {
        map->packedTiles = GuestPtr<void>{sdk::malloc(0x18000u)};
    }

    void MapSave_FreeBuffer(GuestPtr<CityMap> map)
    {
        if (map->packedTiles)
        {
            sdk::free(map->packedTiles.address);
            map->packedTiles = GuestPtr<void>{0u};
        }
    }

    // Packs the 0x4000 tiles into the save buffer (malloc 0x18000): per tile three halfwords, the height in 1/2048 units, the
    // tile's first object and its flags.
    void MapSave_PackTiles(GuestPtr<CityMap> map)
    {
        map->packedTiles = GuestPtr<void>{sdk::malloc(0x18000u)};
        for (int i = 0; i < kMapTiles; ++i)
        {
            const GuestPtr<MapTile> tile = map->tiles + i;
            const GuestPtr<uint16_t> packed = GuestPtr<uint16_t>{map->packedTiles.address} + 3 * i;
            packed[0] = static_cast<uint16_t>(sdk::fptosi(ps2f(2048.0f) * tile->height));
            packed[1] = tile->firstObject;
            packed[2] = tile->flags;
        }
    }

    // Unpacks the save buffer into the tiles, rebuilds every tile's corner heights, frees the buffer, and recounts the buildings
    // per category from the objects (category 4 only without type flag 0x80; category 5 of size 3 and up also counted apart).
    void MapSave_UnpackTiles(GuestPtr<CityMap> map)
    {
        for (int i = 0; i < kMapTiles; ++i)
        {
            const GuestPtr<MapTile> tile = map->tiles + i;
            const GuestPtr<uint16_t> packed = GuestPtr<uint16_t>{map->packedTiles.address} + 3 * i;
            tile->height = fromInt(static_cast<int16_t>(packed[0])) / ps2f(2048.0f);
            tile->firstObject = packed[1];
            tile->flags = packed[2];
        }
        for (int z = 0; z < 0x80; ++z)
            for (int x = 0; x < 0x80; ++x)
                Map_UpdateTileGeometry(map, x, z);
        if (map->packedTiles)
        {
            sdk::free(map->packedTiles.address);
            map->packedTiles = GuestPtr<void>{0u};
        }
        for (int32_t &count : map->categoryCount)
            count = 0;
        map->bigCategory5Count = 0;
        for (int i = 0; i < kObjectSlots; ++i)
        {
            const uint32_t type = map->objects[i].type;
            if (type == 0)
                continue;
            const GuestPtr<BuildingType> btype = globals::buildingType(type);
            const uint32_t category = btype->category;
            if (category == 4)
            {
                if ((btype->flags & type_flag::kField) == 0)
                    map->categoryCount[4] = map->categoryCount[4] + 1;
                continue;
            }
            if (category == 5 && btype->size >= 3)
                map->bigCategory5Count = map->bigCategory5Count + 1;
            const GuestPtr<int32_t> counts = GuestPtr<int32_t>::of(map->categoryCount[0]); // a category past 10 counts past the array, as in the original
            counts[static_cast<int32_t>(category)] = counts[static_cast<int32_t>(category)] + 1;
        }
    }

    PORT_FN(Map_ReturnPeopleHome);
    PORT_FN(Map_SetPlacementHighlight);
    PORT_FN(Map_TileIsCorner);
    PORT_FN(Map_TileIsLeveled);
    PORT_FN(Map_TileWalkable);
    PORT_FN(Map_TileIsSea);
    PORT_FN(Map_TileIndexWalkable);
    PORT_FN(Map_GetTileFacing);
    PORT_FN(Map_PlaceRoad);
    PORT_FN(Map_SetTileHeight);
    PORT_FN(Map_SetTileFacing);
    PORT_FN(Map_GetTileHeightWord);
    PORT_FN(Map_GetHeightAt);
    PORT_FN(Map_BottomHeight);
    PORT_FN(Map_ClearArea);
    PORT_FN(Map_SampleHeight);
    PORT_FN(Map_GetTileVertex);
    PORT_FN(Map_GetTileVertexClamped);
    PORT_FN(Map_GetRecord);
    PORT_FN(Map_GetTileFirstObject);
    PORT_FN(Map_GetTileObject);
    PORT_FN(Map_GetTileList);
    PORT_FN(Map_CountObjectsBefore);
    PORT_FN(Map_FindFamilyHome);
    PORT_FN(Map_UnlinkPersonFromTile);
    PORT_FN(Map_CheckPlacement);
    PORT_FN(Map_AppendObjectToTile);
    PORT_FN(Map_PlaceObject);
    PORT_FN(Map_RemoveObjectFromTile);
    PORT_FN(Map_FindPersonObjectOnTile);
    PORT_FN(Map_FindVehicleOnTile);
    PORT_FN(Map_UpdateTileGeometry);
    PORT_FN(Map_CreateObject);
    PORT_FN(Map_SetAreaHeight);
    PORT_FN(Map_UpdateAreaGeometry);
    PORT_FN(Map_CanPlace);
    PORT_FN(Map_FindPersonEntry);
    PORT_FN(Map_FindVehicleOfDriver);
    PORT_FN(Map_HighlightArea);
    PORT_FN(Map_UnhighlightArea);
    PORT_FN(Map_LevelArea);
    PORT_FN(Map_PlaceRubbleArea);
    PORT_FN(Map_PlaceSmallGoods);
    PORT_FN(Map_SaveState);
    PORT_FN(Map_LoadState);
    PORT_FN(CityMap_ctor);
    PORT_FN(CityMap_ClearObject);
    PORT_FN(CityMap_PushNewBuildings);
    PORT_FN(CityMap_SumNewBuildings);
    PORT_FN(CityMap_DeletingDtor);
    PORT_FN(MapTiles_ctor);
    PORT_FN(MapTiles_dtor);
    PORT_FN(MapTile_ctor);
    PORT_FN(MapObjects_ctor);
    PORT_FN(MapObjects_ClearObject);
    PORT_FN(MapObjects_Tick);
    PORT_FN(MapObjects_dtor);
    PORT_FN(MapObject_ctor);
    PORT_FN(MapObj_GetHeight);
    PORT_FN(MapObj_AddPerson);
    PORT_FN(MapObj_FindFreeSlot);
    PORT_FN(MapObj_Init);
    PORT_FN(MapObj_Delete);
    PORT_FN(MapObj_RayHit);
    PORT_FN(MapObj_GetMatrix);
    PORT_FN(TileLists_RemoveAll);
    PORT_FN(TileLists_InsertAll);
    PORT_FN(TileLists_Clear);
    PORT_FN(TileLists_Get);
    PORT_FN(TileLists_Remove);
    PORT_FN(TileLists_SaveState);
    PORT_FN(TileLists_LoadState);
    PORT_FN(MapPeople_ctor);
    PORT_FN(MapPeople_RemoveForObject);
    PORT_FN(MapPeople_Tick);
    PORT_FN(MapPeople_dtor);
    PORT_FN(MapPerson_ctor);
    PORT_FN(People_Next);
    PORT_FN(People_RemoveChain);
    PORT_FN(People_UnlinkFromList);
    PORT_FN(Placement_LandBeside);
    PORT_FN(Placement_CheckNeighbours);
    PORT_FN(Placement_CheckTypeRule);
    PORT_FN(Placement_FindSpot);
    PORT_FN(MapSave_AllocBuffer);
    PORT_FN(MapSave_FreeBuffer);
    PORT_FN(MapSave_PackTiles);
    PORT_FN(MapSave_UnpackTiles);
}
