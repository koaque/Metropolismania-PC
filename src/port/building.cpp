// Building types (STRTYPE.BIN): the base class with its default slots (mm_BldgType_*), the shared building behavior
// (mm_Bldg_*) and the classes of the kinds that differ. Each constructor runs its base's (the shared one, or the business one
// for the types built on the business type) with the same arguments, then puts its own table in vtable and takes what else it
// needs from the record.

#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <cstddef>
#include <initializer_list>

namespace mm
{
    // ---- the base class of every building type

    namespace
    {
        // Fills the type object `btype` from its record in the building data file (`record`) for type number `id`: the table, the
        // name, the sizes, the opening hours, the meshes, and the four people spots, each turned for the four views (through the
        // view matrices at 0x1B2590, keeping the record's heading). The first type made loads the shared file 0x1B8040 and copies
        // the shared models; later ones only count (0x1BDBBC). A type with spots for any group of people also gets flag 0x800.
        // BldgType_BaseCtor's frame.
        struct BaseCtorFrame
        {
            uint8_t gap_00[0xA0];
            Vec4 spot;                 // +0xA0 a people spot from the record, turned for each facing
            GameFile file;             // +0xB0 the shared file
            uint8_t gap_B8[4];
            int32_t size;              // +0xBC its size (mm_File_LoadWhole)
        };
        static_assert(offsetof(BaseCtorFrame, spot) == 0xA0 && offsetof(BaseCtorFrame, file) == 0xB0 &&
                      offsetof(BaseCtorFrame, size) == 0xBC && sizeof(BaseCtorFrame) == 0xC0);
    }

    GuestPtr<BuildingType> BldgType_BaseCtor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, uint16_t id)
    {
        port::GuestFrameOf<BaseCtorFrame> frame;
        btype->vtable = globals::kBldgTypeVtable;
        if (globals::buildingTypeInstances.get() == 0)
        {
            const uint32_t models[] = {globals::charObjBusiness.address, globals::charObjBlock.address,
                                       globals::charObjWasteland.address, globals::charObjCityParts.address,
                                       globals::charObjProps.address, globals::charObjField.address};
            for (uint32_t i = 0; i < 6u; ++i)
                port::store<uint32_t>(globals::businessModel.address + 4u * i, port::load<uint32_t>(models[i]));
            globals::collisionData.set(globals::colliBlock.get());
            const GuestPtr<GameFile> file = frame.at(&BaseCtorFrame::file);
            File_ctor(file, 0);
            globals::buildingTypeShared.set(static_cast<uint32_t>(File_LoadWhole(file,
                    GuestPtr<char>{globals::kPathPostNameBin}, frame.at(&BaseCtorFrame::size))));
            File_dtor(file, -1);
        }
        globals::buildingTypeInstances.set(globals::buildingTypeInstances.get() + 1);
        btype->kind = id;
        sdk::strcpy(port::guest(btype->name), port::guest(record->name));
        btype->size = record->size;
        btype->groundTexture = record->groundTexture;
        btype->rule = record->rule;
        btype->flags = record->flags;
        btype->maxStack = record->maxStack;
        btype->category = record->category;
        btype->postGroup = record->postGroup;
        btype->claimB = record->claimB;
        btype->claimC = record->claimC;
        btype->unk_149 = record->unk_2C;
        btype->maxVisitors = record->maxVisitors;
        btype->schedule = record->schedule;
        btype->activity = record->activity;
        btype->fieldType = record->fieldType;
        btype->openMinute = record->openMinute;
        btype->closeMinute = record->closeMinute;
        btype->capacity = record->capacity;
        btype->cooldown = record->cooldown;
        btype->ambientSound = record->ambientSound;
        btype->builtMesh = record->builtMesh;
        btype->stageMesh = record->stageMesh;
        btype->openNode = record->openNode;
        btype->modelNode = record->modelNode;
        btype->builtCollision = record->builtCollision;
        btype->stageCollision = record->stageCollision;
        btype->talkEye = record->talkEye;
        sdk::memcpy(port::guest(&btype->callFlags), port::guest(&record->callFlags), 4);
        sdk::memcpy(port::guest(btype->groupSpots), port::guest(record->groupSpots), 4);
        const GuestPtr<Vec4> spot = frame.at(&BaseCtorFrame::spot);
        for (int k = 0; k < 4; ++k)
        {
            *spot = record->peopleSpots[k];
            for (int facing = 0; facing < 4; ++facing)
            {
                const GuestPtr<Vec4> matrix = GuestPtr<Vec4>{globals::kBuildingMatrices} + 4 * facing;
                matrix[3] = *GuestPtr<Vec4>{globals::kOriginPoint}; // no translation
                const GuestPtr<Vec4> out = GuestPtr<Vec4>::of(btype->peopleSpots[4 * k + facing]);
                Math_MulMatVecVu0(out, matrix, spot);
                out->w = spot->w; // the heading stays
            }
        }
        if (btype->groupSpots[0] + btype->groupSpots[1] + btype->groupSpots[2] + btype->groupSpots[3] != 0)
            btype->flags = static_cast<uint16_t>(btype->flags | type_flag::kPeopleSpots);
        return btype;
    }

    // Makes the building type object for the data record `record` with number `id`, of the class in byte 0x20 of the record (0
    // and 5 the base class, 1 wasteland, 2 leveled, 3 road, 4 field, 6 business, 7 office, 8 housing, 9 port, 10 my home, 11
    // amusement park, 12 ranch, 13 pig farm, 14 small goods, 15 keep-out); 0 when the memory is not there, and what the register
    // held for any other class.
    GuestPtr<BuildingType> BldgType_Create(int id, GuestPtr<BuildingRecord> record)
    {
        const uint32_t kind = record->typeClass;
        if (kind >= building_class::kCount)
            return GuestPtr<BuildingType>{static_cast<uint32_t>(port::guestV0())};
        constexpr uint32_t sizes[building_class::kCount] = {0x160, 0x160, 0x170, 0x170, 0x210, 0x160, 0x160, 0x170,
                                                            0x160, 0x160, 0x160, 0x160, 0x160, 0x160, 0x160, 0x160};
        const uint32_t memory = sdk::operator_new(sizes[kind]);
        if (memory == 0u)
            return GuestPtr<BuildingType>{0u};
        const GuestPtr<BuildingType> btype{memory};
        switch (kind)
        {
        case building_class::kWasteland:
            return BldgWasteland_ctor(btype, record, id);
        case building_class::kLeveledLand:
            return BldgLeveled_ctor(btype, record, id);
        case building_class::kRoad:
            return BldgRoad_ctor(btype, record, id);
        case building_class::kField:
            return BldgField_ctor(btype, record, id);
        case building_class::kBusiness:
            return BldgBusiness_ctor(btype, record, id);
        case building_class::kOffice:
            return BldgOffice_ctor(btype, record, id);
        case building_class::kHousing:
            return BldgHousing_ctor(btype, record, id);
        case building_class::kPort:
            return BldgPort_ctor(btype, record, id);
        case building_class::kMyHome:
            return BldgMyHome_ctor(btype, record, id);
        case building_class::kAmusementPark:
            return BldgAmusementPark_ctor(btype, record, id);
        case building_class::kRanch:
            return BldgRanch_ctor(btype, record, id);
        case building_class::kPigFarm:
            return BldgPigFarm_ctor(btype, record, id);
        case building_class::kSmallGoods:
            return BldgSmallGoods_ctor(btype, record, id);
        case building_class::kKeepOut:
            return BldgKeepOut_ctor(btype, record, id);
        default:
            return BldgType_BaseCtor(btype, record, static_cast<uint16_t>(id));
        }
    }

    // Deletes every building type object (its virtual deleting destructor) and the table.
    void BldgType_DeleteAll()
    {
        for (int32_t i = 0; i < globals::buildingTypeCount.get(); ++i)
        {
            const uint32_t slot = globals::buildingTypeTable.get() + 4u * static_cast<uint32_t>(i);
            const GuestPtr<BuildingType> object{port::load<uint32_t>(slot)};
            if (!object)
                continue;
            port::callGuest<void>(object->vtable->dtor, object, 1);
            port::store<uint32_t>(globals::buildingTypeTable.get() + 4u * static_cast<uint32_t>(i), 0u);
        }
        sdk::mw_DeleteArray(globals::buildingTypeTable.get());
    }

    namespace
    {
        int blockStepX(int dir) { return port::load<int32_t>(globals::kBlockStepX + 4u * static_cast<uint32_t>(dir)); }

        int blockStepZ(int dir) { return port::load<int32_t>(globals::kBlockStepZ + 4u * static_cast<uint32_t>(dir)); }
    }

    // The walkable tile next to a building's footprint (size tiles from (x, z)), trying the four sides at
    // distance 0, then 1 and 2 blocks out. Returns its object's tile and the side, or 0x4000 and side 0.
    uint16_t BldgType_FindEntrance(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, int x, int z, GuestPtr<int32_t> side)
    {
        for (int ring = 0; ring < 3; ++ring)
            for (int s = 0; s < 4; ++s)
            {
                int tx = x + ring * blockStepX(s), tz = z + ring * blockStepZ(s);
                if (s == 0)
                    tz -= 1;
                else if (s == 1)
                    tx += btype->size;
                else if (s == 2)
                    tz += btype->size;
                else
                    tx -= 1;
                if (Map_TileWalkable(city->map, tx, tz) != 0)
                {
                    *side = s;
                    return Map_GetTileObject(city->map, tx, tz)->tile;
                }
            }
        *side = 0;
        return kNoTile;
    }

    // Whether a building of type flag 8 stands on the blocks beyond `side` of a footprint, up to two blocks
    // out; a walkable tile in between ends the search.
    int BldgType_BuildingBeyondSide(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, int x, int z, int side)
    {
        for (int ring = 0; ring < 3; ++ring)
        {
            int tz = z + ring * blockStepZ(side), tx = x + ring * blockStepX(side);
            if (side == 3)
                tx -= 1;
            else if (side == 2)
                tz += btype->size;
            else if (side == 1)
                tx += btype->size;
            else if (side == 0)
                tz -= 1;
            if (Map_TileWalkable(city->map, tx, tz) != 0)
                return 0;
            if ((globals::buildingTypeFlags(Map_GetTileObject(city->map, tx, tz)->type) & type_flag::kFamilyMovesIn) != 0)
                return 1;
        }
        return 0;
    }

    // Every frame: each building type's animate method with the time of day (the ride animations; others do nothing).
    void BldgType_CallAll(int time)
    {
        for (int i = 0; i < globals::buildingTypeCount.get(); ++i)
        {
            const GuestPtr<BuildingType> btype{port::load<uint32_t>(globals::buildingTypeTable.get() + 4u * static_cast<uint32_t>(i))};
            if (!btype)
                continue;
            port::callGuest<void>(btype->vtable->animate, btype, time);
        }
    }

    // The colour of `person` (or of the player, whose position passes for one): the light (mm_BldgType_LightAt, called
    // directly) of the first lit object (flag 0x10: street lamps, open businesses after dark) on the person's tile or
    // on the four tiles beside the block (north, east, south, west); otherwise untinted with w 0. (The original also
    // fetches a fifth tile, from past the end of its offset table, and never looks at it.)
    void BldgType_PersonLight(GuestPtr<BuildingType> btype, GuestPtr<Vec4> colour, GuestPtr<MapPerson> person, GuestPtr<CityScene> city)
    {
        const int x = sdk::fptosi(ps2f(64.0f) + person->x);
        const int z = sdk::fptosi(ps2f(64.0f) - person->z);
        GuestPtr<MapObject> obj = Map_GetTileObject(city->map, x, z);
        const int tile = obj->tile;
        const int size = btype->size;
        const int stepX[4] = {0, size, 0, -1};
        const int stepZ[4] = {-1, 0, size, 0};
        for (int i = 0;; ++i)
        {
            if ((obj->flags & object_flag::kLit) != 0)
            {
                BldgType_LightAt(typeOf(obj), colour, GuestPtr<Vec4>{person.address}, obj->tile);
                return;
            }
            if (i == 4)
                break;
            obj = Map_GetTileObject(city->map, (tile & 0x7F) + stepX[i], (tile >> 7) + stepZ[i]);
        }
        *colour = *GuestPtr<Vec4>{globals::kDefaultColour};
        colour->w = 0.0f;
    }

    // The base drawPeople slot: the people at a building, each one's colour (mm_BldgType_PersonLight), then its
    // character class's draw slot at its position and heading, in pose 6 (flag 0x40), 1 (running, 0x80) or 0.
    void BldgType_DrawPeople(GuestPtr<BuildingType> btype, int, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                                 GuestPtr<uint32_t>, int mode, GuestPtr<MapPerson> people)
    {
        port::GuestLocal<Vec4> colour; // the original's slots: entry sp - 0x10 and - 0x20
        port::GuestLocal<Vec4> position;
        for (GuestPtr<uint16_t> link = GuestPtr<uint16_t>::of(obj->firstPerson); *link != kNoPerson;
             link = GuestPtr<uint16_t>::of(people[*link].nextHere))
        {
            const GuestPtr<MapPerson> person = people + *link;
            *colour = *GuestPtr<Vec4>{globals::kDefaultColour};
            const GuestPtr<CharClass> cls = globals::charClass(person->charType);
            position->x = person->x;
            position->y = person->y;
            position->z = person->z;
            position->w = person->heading;
            int pose = 0;
            if ((person->flags & person_flag::kUmbrella) != 0)
                pose = 6;
            else if ((person->flags & person_flag::kRuns) != 0)
                pose = 1;
            BldgType_PersonLight(btype, colour, person, city);
            const uint32_t draw = cls->vtable->draw;
            port::callGuest<void>(draw, cls.address, city.address, person.address, colour.ptr().address, mode, position.ptr().address, pose);
        }
    }

    // Building type base class: slots the subclasses override.
    void BldgType_InitRecord(GuestPtr<BuildingType>) {}

    int BldgType_Tick(GuestPtr<BuildingType>) { return 0; }

    void BldgType_Draw(GuestPtr<BuildingType>) {}

    uint8_t BldgType_GroundTexture(GuestPtr<BuildingType> btype) { return btype->groundTexture; }

    int BldgType_AcceptsOn(GuestPtr<BuildingType>) { return 1; }

    int BldgType_FloorBelow(GuestPtr<BuildingType>) { return 0; }

    int BldgType_NearestHit(GuestPtr<BuildingType>) { return 0; }

    void BldgType_Animate(GuestPtr<BuildingType>) {}

    // Whether a building type is open now: between its opening and closing minute, the clock shifted by the
    // object's id (so neighbours do not all open at once); never on a holiday (city flag 2) for types with
    // flag 0x2000.
    int BldgType_IsOpenAt(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        int open = 1;
        int32_t time = city->clock;
        if (obj)
        {
            time = city->clock + obj->id % 3600;
            if (time >= 86400)
                time -= 86400;
        }
        if (time < static_cast<int32_t>(btype->openMinute * 60u))
            open = 0;
        else if (time > static_cast<int32_t>(btype->closeMinute * 60u))
            open = 0;
        if ((city->flags & city_flag::kHolidayMonth) != 0 && (btype->flags & type_flag::kHolidays) != 0)
            open = 0;
        return open;
    }

    // The My Home types are kinds 5 to 8.
    int BldgType_IsMyHome(GuestPtr<BuildingType> btype) { return btype->kind > 4 && btype->kind < 9; }

    // The name of a post (job) at a building type, from POSTNAME.BIN (loaded at 0x1BDBC0): an offset table by
    // post group (the type's postGroup), each group an offset table by post.
    GuestPtr<char> BldgType_GetPostName(GuestPtr<BuildingType> btype, int post)
    {
        const uint32_t names = globals::buildingTypeShared.get();
        const uint32_t group = names + port::load<uint16_t>(names + 2u * btype->postGroup);
        return GuestPtr<char>{names + port::load<uint16_t>(group + 2u * static_cast<uint32_t>(post))};
    }

    int BldgType_RayHit(GuestPtr<BuildingType>) { return 0; }

    // The light a lit object (at `tile`, of type `btype`) gives a person at `position`: 2.5 - min(max(d, 0), 1.5) in
    // every lane, d being the horizontal distance from the footprint's centre to `position`; the last word then becomes
    // the integer 12. The centre (height 1.5, w 2.5) goes through the stack and VU0 is left as the original leaves it
    // (vf4 to vf11, Q).
    void BldgType_LightAt(GuestPtr<BuildingType> btype, GuestPtr<Vec4> colour, GuestPtr<Vec4> position, uint32_t tile)
    {
        using namespace vu0;
        const ps2f size = fromInt(btype->size);
        const int tileX = static_cast<int>(tile & 0xFFFFu) % 128, tileZ = static_cast<int>(tile & 0xFFFFu) / 128;
        port::GuestLocal<Vec4> centre;
        centre->x = (fromInt(tileX) - ps2f(64.0f)) + size / ps2f(2.0f);
        centre->y = 1.5f;
        centre->z = (fromInt(128 - tileZ) - ps2f(64.0f)) - size / ps2f(2.0f);
        centre->w = 2.5f;
        vf(4) = load(centre);
        vf(5) = load(position);
        set(vf(6), sub(vf(5), vf(4)), XYZW);
        set(vf(7), mul(vf(6), vf(6)), X | Z);
        set(vf(8), add(vf(7), lane(vf(7), 2)), X);
        q() = sqrtQ(x(vf(8)));
        set(vf(10), add(vf(0), lane(vf(4), 1)), XYZW);
        set(vf(11), add(vf(0), lane(vf(0), 3)), XYZW);
        set(vf(9), add(vf(0), _mm_set1_ps(q())), XYZW);
        vf(9) = _mm_max_ps(vf(9), lane(vf(0), 0)); // vmaxx and vminiy, as the runtime evaluates them
        vf(9) = _mm_min_ps(vf(9), lane(vf(4), 1));
        set(vf(9), sub(vf(10), vf(9)), XYZW);
        set(vf(9), add(vf(9), lane(vf(0), 3)), XYZW);
        store(colour, vf(9));
        port::store<int32_t>(colour.field(&Vec4::w).address, 12); // colour table entry 12: lit
    }

    namespace
    {
        GuestPtr<CharClass> classOf(GuestPtr<MapPerson> person)
        {
            return globals::charClass(person->charType);
        }

        // The character class's draw method for `person`: drawn at `position` (x, y, z, heading)
        // with `colour` in the given pose.
        void drawPerson(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, uint32_t colour, int mode, uint32_t position, int pose)
        {
            port::callGuest<void>(cls->vtable->draw, cls.address, city.address, person.address, colour, mode, position, pose);
        }
    }

    // One person at a building, drawn by its character class's draw slot in the light of mm_BldgType_PersonLight, at
    // its own position and heading, in pose 6 (flag 0x40), 1 (flag 0x80) or 0.
    void BldgType_DrawPerson(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject>, GuestPtr<MapPerson> person, int mode)
    {
        port::GuestFrame<0x80> frame; // the colour at +0x60 and the position at +0x70
        const uint32_t base = frame.ptr().address;
        const GuestPtr<Vec4> colour{base + 0x60u}, position{base + 0x70u};
        *colour = *GuestPtr<Vec4>{globals::kDefaultColour};
        const GuestPtr<CharClass> cls = classOf(person);
        position->x = person->x;
        position->y = person->y;
        position->z = person->z;
        position->w = person->heading;
        int pose = 0;
        if ((person->flags & person_flag::kUmbrella) != 0)
            pose = 6;
        else if ((person->flags & person_flag::kRuns) != 0)
            pose = 1;
        BldgType_PersonLight(btype, colour, person, city);
        drawPerson(cls, city, person, colour.address, mode, position.address, pose);
    }

    // Loads the building data file (0x1B8150) and makes a type object for each of its 156-byte records into a new table (the
    // pointer at 0x1BDBF8, the count at 0x1BDBFC); the file's data are freed again.
    void BldgType_LoadAll()
    {
        port::GuestFrame<0x60> frame;
        const uint32_t file = frame.ptr().address + 0x50u, size = frame.ptr().address + 0x5Cu;
        File_ctor(GuestPtr<GameFile>{file}, 0);
        const uint32_t data = static_cast<uint32_t>(File_LoadWhole(GuestPtr<GameFile>{file},
                                                                   GuestPtr<char>{globals::kPathStrTypeBin},
                                                                   GuestPtr<int32_t>{size}));
        const uint32_t count = port::load<uint32_t>(size) / 0x9Cu;
        globals::buildingTypeCount.set(static_cast<int32_t>(count));
        globals::buildingTypeTable.set(sdk::mw_NewArray(static_cast<uint32_t>(globals::buildingTypeCount.get()) << 2));
        for (uint32_t i = 0; i < static_cast<uint32_t>(globals::buildingTypeCount.get()); ++i)
            port::store<uint32_t>(globals::buildingTypeTable.get() + 4u * i,
                                  BldgType_Create(static_cast<int>(i), GuestPtr<BuildingRecord>{data + 0x9Cu * i}).address);
        if (data != 0u)
            sdk::free(data);
        File_dtor(GuestPtr<GameFile>{file}, -1);
    }

    // The building types share one block (allocated by the first), which goes with the last.
    GuestPtr<BuildingType> BldgType_BaseDtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        if (btype)
        {
            btype->vtable = globals::kBldgTypeVtable;
            globals::buildingTypeInstances.set(globals::buildingTypeInstances.get() - 1);
            if (globals::buildingTypeInstances.get() == 0 && globals::buildingTypeShared.get() != 0u)
            {
                sdk::free(globals::buildingTypeShared.get());
                globals::buildingTypeShared.set(0u);
            }
            if (0 < deleteFlag)
                sdk::operator_delete(btype.address);
        }
        return btype;
    }

    // The building's footprint widened by `margin` on each side (x1 and z1 past the last tile).
    void Building_GetFootprint(GuestPtr<MapObject> building, int margin, GuestPtr<TileRect> rect)
    {
        const int size = typeOf(building)->size;
        rect->x0 = xOf(building->tile);
        rect->z0 = zOf(building->tile);
        rect->x1 = margin + (rect->x0 + size);
        rect->z1 = margin + (rect->z0 + size);
        rect->x0 = rect->x0 - margin;
        rect->z0 = rect->z0 - margin;
    }

    // ---- built buildings

    namespace
    {
        constexpr uint32_t kBaseCtor = 0, kBldg = 1, kBusiness = 2;

        GuestPtr<BuildingType> constructBuildingType(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id, int base, uint32_t table)
        {
            if (base == kBaseCtor)
                BldgType_BaseCtor(btype, record, static_cast<uint16_t>(id));
            else if (base == kBldg)
                Bldg_ctor(btype, record, id);
            else
                BldgBusiness_ctor(btype, record, id);
            btype->vtable = GuestPtr<BuildingTypeVtable>{table};
            return btype;
        }
    }

    GuestPtr<BuildingType> Bldg_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        return constructBuildingType(btype, record, id, kBaseCtor, globals::kBldgVtable);
    }

    // A building part each tick (the type's tick slot). The main part (its tile's first object) finds its entrance tile
    // (entranceTile) and side; unless the type has flag 0x20 and the second entrance test fails, the side is then set
    // from where the footprint sits in the 4-tile grid of road blocks, and kept as the tile's facing. The ground under
    // the footprint is levelled: lowered ground (above 0) to 0.1, raised ground onto a multiple of 0.5 (with fmodf),
    // and the geometry around it rebuilt when that changed it. Other parts take the main part's entrance tile. A built
    // part (flag 0x20) clears occupants from 23:00:01, between 6:00 and 7:00 drops flag 0x100 (newly built; minimap
    // colour 5), and returns mm_BldgClaims_Evaluate's result; a part being built counts its work (variant) up from 7:00
    // to 18:59, and at 24 it is built and new (flags 0x120) and the count starts again. Last, the minimap colour by the
    // claim meter's level (2: 10, 1: 9, else 5). The original's frame is reserved whole: the side and the rectangle are
    // its slots.
    int Bldg_Tick(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj, int timeFlags)
    {
        port::GuestFrame<0xB0> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<int32_t> side{sp + 0xACu};
        const int x = obj->tile % 128, z = obj->tile / 128;
        int result = 0;
        const GuestPtr<MapObject> first = Map_GetTileFirstObject(city->map, obj->tile);
        if (first->id != obj->id)
            obj->entranceTile = first->entranceTile;
        else
        {
            obj->entranceTile = BldgType_FindEntrance(btype, city, x, z, side);
            if ((btype->flags & type_flag::kEntrance) == 0 || BldgType_BuildingBeyondSide(btype, city, x, z, *side) != 0)
            {
                const int size = btype->size;
                if ((*side & 1) != 0)
                {
                    const int z4 = z % 4;
                    *side = z4 == 2 ? 0 : (z + size) % 4 == 1 ? 2 : z4 == 1 ? 0 : 2;
                }
                else
                {
                    const int x4 = x % 4;
                    *side = x4 == 2 ? 1 : (x + size) % 4 == 1 ? 3 : x4 == 1 ? 1 : 3;
                }
            }
            Map_SetTileFacing(city->map, obj->tile, static_cast<uint32_t>(*side));
            const ps2f height = Map_GetTileHeightWord(city->map, obj->tile);
            ps2f level = height;
            if (!(height <= ps2f(0.0f)))
                level = 0.1f;
            else
            {
                const ps2f frac = sdk::fmodf(height, 0.5f);
                if (!(ps2f(0.0f) == frac))
                {
                    if (!(frac <= ps2f(0.1f)))
                        level = height - ps2f(0.1f);
                    else if (frac <= ps2f(-0.4f))
                        level = (height - frac) - ps2f(0.5f);
                    else
                        level = height - frac;
                }
            }
            if (!(level == height))
            {
                Map_SetAreaHeight(city->map, x, z, btype->size, level);
                const GuestPtr<TileRect> rect{sp + 0x90u};
                rect->x0 = x - 1;
                rect->z0 = z + btype->size - 1;
                rect->x1 = rect->x0 + btype->size + 2;
                rect->z1 = rect->z0 + btype->size + 2;
                Map_UpdateAreaGeometry(city->map, rect);
            }
        }
        if ((obj->flags & object_flag::kBuilt) != 0)
        {
            if (!(city->clock < clockTime(23) + 1))
                obj->occupants = 0;
            const uint16_t flags = obj->flags;
            if ((flags & object_flag::kNewlyBuilt) != 0 && city->clock < clockTime(7) && !(city->clock < clockTime(6)))
            {
                obj->flags = static_cast<uint16_t>(flags & ~object_flag::kNewlyBuilt);
                Minimap_Plot(city->minimap, obj->tile, btype->size, 5, 0);
            }
            result = BldgClaims_Evaluate(btype, city, obj, timeFlags);
        }
        else if (!(city->clock < clockTime(7)) && city->clock < clockTime(19))
        {
            obj->variant = static_cast<uint8_t>(obj->variant + 1); // the construction work
            if (obj->variant >= 24)
            {
                obj->flags |= object_flag::kBuilt | object_flag::kNewlyBuilt;
                obj->variant = 0;
            }
        }
        const int meter = ClaimMeter_Level(obj->claimMeter);
        if (meter == 2)
            Minimap_Plot(city->minimap, obj->tile, btype->size, 10, 0);
        else if (meter == 1)
            Minimap_Plot(city->minimap, obj->tile, btype->size, 9, 1);
        else
            Minimap_Plot(city->minimap, obj->tile, btype->size, 5, 1);
        return result;
    }

    namespace
    {
        // Collision against a building's mesh: the built collision mesh once built (flag 0x20), else the one of its
        // construction stage (variant >> 3); the mesh index is doubled.
        int collisionMesh(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj)
        {
            if ((obj->flags & object_flag::kBuilt) != 0)
                return btype->builtCollision * 2;
            return (btype->stageCollision + (obj->variant >> 3)) * 2;
        }
    }

    int Bldg_FloorBelow(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> point, GuestPtr<Vec4> matrix,
                      GuestPtr<Vec4> hit, ps2f lift)
    {
        return Collide_MeshFloorBelow(static_cast<int>(btype.address), collisionMesh(btype, obj), point, matrix, hit, lift);
    }

    int Bldg_NearestHit(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> point, GuestPtr<Vec4> matrix,
                      GuestPtr<Vec4> hit, GuestPtr<ps2f> distance, ps2f range)
    {
        return Collide_MeshNearestHit(static_cast<int>(btype.address), collisionMesh(btype, obj), point, matrix, hit, distance, range);
    }

    // Open hours apply to the building as a whole (no object) and to a built object; one being built is never open.
    int Bldg_IsOpen(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        if (!obj)
            return BldgType_IsOpenAt(btype, city, obj);
        if ((obj->flags & object_flag::kBuilt) == 0)
            return 0;
        return BldgType_IsOpenAt(btype, city, obj);
    }

    void Bldg_InitRecordBase(GuestPtr<BuildingType>, GuestPtr<MapObject> obj) { obj->claimSlot = kNoClaim; }

    void Bldg_InitRecord(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj)
    {
        Bldg_InitRecordBase(btype, obj);
        obj->entranceTile = kNoTile;
    }

    int Bldg_RayHit(GuestPtr<BuildingType>) { return 1; }

    // Built buildings (flag 0x20) of type flag 0x800: the people standing in it (or outside, on it) are sorted into
    // four groups, by vehicles and by whether this is their home: 0 residents living here, 1 other
    // residents, 2 vehicles of this building, 3 other vehicles. Each group has room for `groupSpots[group]` people (up
    // to four) that are placed at the type's people spots for its facing (x, y, z, a heading added to the facing's),
    // drawn in pose 4. Group 0 is kept in order of the people's member numbers, the others by person index, but a
    // person inserted always lands in slot 0 (the original writes slot 0 after shifting the ones below it up). While
    // the building is not open (isOpen slot) the groups are skipped, except group 2. The spot record number runs on
    // over the groups drawn.
    void Bldg_DrawPeople(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                         GuestPtr<uint32_t>, int mode, GuestPtr<MapPerson> people, ps2f x, ps2f y, ps2f z)
    {
        port::GuestFrame<0x250> frame;
        const uint32_t base = frame.ptr().address;
        // The groups' counts and lists (0x20 people each), the slots of the group being placed, the position and colour
        // handed to the draw.
        const GuestPtr<int32_t> counts{base + 0x110u};
        const GuestPtr<uint16_t> lists{base + 0x120u}, slots{base + 0x248u};
        const GuestPtr<Vec4> position{base + 0x220u}, colour{base + 0x230u};
        const auto list = [&](uint32_t group) { return lists + static_cast<int32_t>(0x20u * group); };
        const GuestPtr<float> headings{globals::kFacingHeadings}; // by facing
        if ((btype->flags & type_flag::kPeopleSpots) == 0 || (obj->flags & object_flag::kBuilt) == 0)
            return;
        const int32_t open = static_cast<int32_t>(port::callGuest<int64_t>(btype->vtable->isOpen, btype, city, obj));
        for (int32_t k = 0; k < 4; ++k)
            counts[k] = 0;
        for (GuestPtr<uint16_t> link = GuestPtr<uint16_t>::of(obj->firstPerson); *link != kNoPerson;)
        {
            const GuestPtr<MapPerson> person = people + *link;
            link = GuestPtr<uint16_t>::of(person->nextHere);
            if (person->inside != obj->id && person->inside != kNoObject)
                continue;
            const bool flagged = (classOf(person)->flags & class_flag::kVehicle) != 0;
            const uint32_t group = (flagged ? 2u : 0u) + (person->home == obj->id ? 0u : 1u);
            const int32_t n = counts[static_cast<int32_t>(group)];
            list(group)[n] = person->index;
            counts[static_cast<int32_t>(group)] = n + 1;
        }
        uint32_t running = static_cast<uint32_t>(facing); // the spots come in fours, one for each facing
        for (uint32_t group = 0; group < 4; ++group)
        {
            if (open == 0 && group != 2)
                continue;
            const uint32_t limit = btype->groupSpots[group];
            if (limit == 0 || counts[static_cast<int32_t>(group)] == 0)
                continue;
            for (uint32_t i = 0; i < limit; ++i)
                slots[static_cast<int32_t>(i)] = kNoPerson;
            for (int32_t c = 0; c < counts[static_cast<int32_t>(group)]; ++c)
            {
                const uint32_t candidate = list(group)[c];
                for (uint32_t pos = 0; pos < limit; ++pos)
                {
                    const uint32_t held = slots[static_cast<int32_t>(pos)];
                    if (held != kNoPerson)
                    {
                        const bool before = group == 0 ? (people[static_cast<int32_t>(candidate)].member < people[static_cast<int32_t>(held)].member)
                                                       : candidate < held;
                        if (!before)
                            continue;
                    }
                    for (uint32_t k = limit - 1; pos < k; --k)
                        slots[static_cast<int32_t>(k)] = slots[static_cast<int32_t>(k - 1)];
                    slots[0] = static_cast<uint16_t>(candidate);
                    break;
                }
            }
            for (uint32_t i = 0; i < limit; ++i, running += 4u)
            {
                const uint32_t held = slots[static_cast<int32_t>(i)];
                if (held == kNoPerson)
                    continue;
                const GuestPtr<MapPerson> person = people + held;
                // Spot `running` of the type; past the sixteen it reads on into the type's later fields, as the game does.
                const GuestPtr<Vec4> spot = GuestPtr<Vec4>::of(btype->peopleSpots[0]) + static_cast<int32_t>(running);
                position->x = static_cast<float>(x + spot->x);
                position->y = static_cast<float>(y + spot->y);
                position->z = static_cast<float>(z + spot->z);
                const ps2f heading = ps2f(headings[facing]) + spot->w;
                person->heading = heading;
                const ps2f pi = ps2f(3.1415927f);
                if (heading <= -pi)
                    position->w = static_cast<float>(heading + pi);
                else if (heading <= pi)
                    position->w = static_cast<float>(heading);
                else
                {
                    position->w = static_cast<float>(heading);
                    position->w = static_cast<float>(ps2f(position->w) - ps2f(6.2831855f));
                }
                *colour = *GuestPtr<Vec4>{globals::kDefaultColour};
                BldgType_PersonLight(btype, colour, person, city);
                drawPerson(classOf(person), city, person, colour.address, mode, position.address, 4);
            }
        }
    }

    namespace
    {
        // The destructor of a building type class: the vtable pointer (vtable) steps down the class chain (the
        // derived class's vtable first, the base class's last), then the base destructor and the delete.
        GuestPtr<BuildingType> destroyBuildingType(GuestPtr<BuildingType> btype, int16_t deleteFlag,
                                                   std::initializer_list<uint32_t> vtables)
        {
            if (btype)
            {
                for (const uint32_t vtable : vtables)
                    btype->vtable = GuestPtr<BuildingTypeVtable>{vtable};
                BldgType_BaseDtor(btype, 0);
                if (0 < deleteFlag)
                    sdk::operator_delete(btype.address);
            }
            return btype;
        }
    }

    GuestPtr<BuildingType> Bldg_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag, {globals::kBldgVtable});
    }

    // ---- businesses

    GuestPtr<BuildingType> BldgBusiness_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        return constructBuildingType(btype, record, id, kBldg, globals::kBldgBusinessVtable);
    }

    namespace
    {
        GuestPtr<Vec4> facingMatrix(uint32_t facing) { return GuestPtr<Vec4>{globals::kBuildingMatrices + 0x40u * facing}; }

        // The draw slots' instance colour: the claim icon tint while the city shows claims (flag 1), else untinted.
        void buildingColour(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj, GuestPtr<Vec4> colour)
        {
            if ((city->flags & city_flag::kTintByClaim) != 0)
                BldgClaims_DrawIcon(btype, obj, colour);
            else
                *colour = *GuestPtr<Vec4>{globals::kDefaultColour};
        }

        // A lit instance: colour w word 12.
        void setLit(GuestPtr<Vec4> colour) { port::store<int32_t>(colour.field(&Vec4::w).address, 12); } // colour table entry 12

        // Business hours lighting: unlit 4:00..16:59 and while closed, by the object's shifted clock.
        bool litAfterDark(int time, int open, int close)
        {
            const bool daytime = time < 0xEF10 && time >= 0x3840;
            return !(daytime || time < open || time >= close);
        }

        // The matrix of the building's facing, placed at its position.
        GuestPtr<Vec4> placeFacing(int facing, ps2f x, ps2f y, ps2f z)
        {
            const GuestPtr<Vec4> matrix = facingMatrix(static_cast<uint32_t>(facing));
            matrix[3].x = x;
            matrix[3].y = y;
            matrix[3].z = z;
            return matrix;
        }

        // An object being built: its construction stage (variant >> 3) from the city parts model.
        void drawPlainPart(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> matrix, GuestPtr<Vec4> colour, int mode)
        {
            Instance_DrawMesh(globals::cityPartsModel.get(), matrix, colour, btype->stageMesh + (obj->variant >> 3), mode);
        }
    }

    void BldgBusiness_Draw(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                           GuestPtr<uint32_t>, int mode, ps2f x, ps2f y, ps2f z)
    {
        port::GuestLocal<Vec4> colour;
        buildingColour(btype, city, obj, colour);
        const int time = Clock_AddWrap(static_cast<int>(btype.address), city->clock, obj->id);
        const int open = btype->openMinute * 60, close = btype->closeMinute * 60;
        if (litAfterDark(time, open, close) && (obj->flags & object_flag::kBuilt) != 0)
        {
            setLit(colour);
            obj->flags |= object_flag::kLit;
        }
        else
            obj->flags &= ~object_flag::kLit;
        const GuestPtr<Vec4> matrix = placeFacing(facing, x, y, z);
        if ((obj->flags & object_flag::kBuilt) == 0)
        {
            drawPlainPart(btype, obj, matrix, colour, mode);
            return;
        }
        int mesh = btype->builtMesh;
        if ((btype->flags & type_flag::kClosedSign) != 0 && (time < open || close < time))
            ++mesh;
        Instance_DrawMesh(globals::businessModel.get(), matrix, colour, mesh, mode);
    }

    // The business classes derive from the business base class, which derives from the building base class.
    GuestPtr<BuildingType> BldgBusiness_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag, {globals::kBldgBusinessVtable, globals::kBldgVtable});
    }

    // ---- housing

    GuestPtr<BuildingType> BldgHousing_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        return constructBuildingType(btype, record, id, kBusiness, globals::kBldgHousingVtable);
    }

    // Housing ticks like any building; once built it recounts the units, and a part still being built that is no
    // longer its tile's first object is finished at once (0x120) with its work count cleared.
    int BldgHousing_Tick(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj, int timeFlags)
    {
        const int result = Bldg_Tick(btype, city, obj, timeFlags);
        if ((obj->flags & object_flag::kBuilt) != 0)
            BldgHousing_CountUnits(btype, city, obj);
        else if (obj->id != Map_GetTileFirstObject(city->map, obj->tile)->id)
        {
            obj->flags |= object_flag::kBuilt | object_flag::kNewlyBuilt;
            obj->variant = 0;
        }
        return result;
    }

    namespace
    {
        // Office and housing blocks: windows lit from 17:00 to 23:00 while someone is inside.
        void litWhileOccupied(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj, GuestPtr<Vec4> colour)
        {
            const int time = Clock_AddWrap(static_cast<int>(btype.address), city->clock, obj->id);
            if (time >= 0xEF10 && time < 82801 && obj->firstPerson != kNoPerson)
                setLit(colour);
        }

        // The highlight frame of a selected block (object flag 1), sized by the type.
        void drawBlockHighlight(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> matrix, GuestPtr<Vec4> colour, int mode)
        {
            if ((obj->flags & object_flag::kHighlight) != 0)
                Instance_DrawMesh(globals::cityPartsModel.get(), matrix, colour, btype->size + 0x19, mode);
        }
    }

    // Housing: parts 0..4 take one mesh (parts 3 and 4 two) from the built mesh on, offset per unit shape
    // (unitShape, table 0x1B14F0) and by 26 per style (style).
    void BldgHousing_Draw(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                          GuestPtr<uint32_t> part, int mode, ps2f x, ps2f y, ps2f z)
    {
        const int shape = obj->unitShape;
        const int base = btype->builtMesh + obj->style * 26;
        const auto partMesh = [&](int index) { return base + port::load<int8_t>(globals::kHousingPartMesh + 4u * shape + index); };
        int first = -1, second = -1;
        switch (*part & 7u)
        {
        case 0: first = partMesh(0); break;
        case 1: first = partMesh(1); break;
        case 2: first = partMesh(2); break;
        case 3:
        case 4: first = partMesh(2); second = partMesh(3); break;
        default: break;
        }
        port::GuestLocal<Vec4> colour;
        buildingColour(btype, city, obj, colour);
        litWhileOccupied(btype, city, obj, colour);
        const GuestPtr<Vec4> matrix = placeFacing(facing, x, y, z);
        if ((*part & 7u) == 0 && (obj->flags & object_flag::kBuilt) == 0)
        {
            drawPlainPart(btype, obj, matrix, GuestPtr<Vec4>{globals::kDefaultColour}, mode);
            return;
        }
        if (first != -1)
            Instance_DrawMesh(globals::blockModel.get(), matrix, colour, first, mode);
        if (second != -1)
            Instance_DrawMesh(globals::blockModel.get(), matrix, colour, second, mode);
        drawBlockHighlight(btype, obj, matrix, colour, mode);
    }

    // Whether the tile (x, z) holds a unit of the same housing block: same rule, flag-1 tile, facing and
    // height, and a built object (then *isUnit = 1). Returns its unit shape when more than `count` objects
    // come before it on the tile, else 6.
    uint8_t BldgHousing_UnitAt(GuestPtr<BuildingType>, int facing, int x, int z, int count, uint16_t rule, GuestPtr<CityScene> city,
                               GuestPtr<uint32_t> isUnit, ps2f height)
    {
        constexpr uint8_t kNone = 6;
        const GuestPtr<MapObject> obj = Map_GetTileObject(city->map, x, z);
        const GuestPtr<BuildingType> type = typeOf(obj);
        *isUnit = 0;
        if (rule != type->rule)
            return kNone;
        if (Map_TileIsCorner(city->map, x, z) == 0)
            return kNone;
        if (facing != Map_GetTileFacing(city->map, obj->tile))
            return kNone;
        if (!(height == ps2f(Map_GetTileHeightWord(city->map, obj->tile))))
            return kNone;
        if ((obj->flags & object_flag::kBuilt) == 0)
            return kNone;
        *isUnit = 1;
        if (count < Map_CountObjectsBefore(city->map, x, z, kNoObject))
            return obj->unitShape;
        return kNone;
    }

    // Works out a housing object's unit shape (variant high byte) from the units two tiles away on either side
    // along the street it faces (table 0x1B1480, 7 x 7), merged with the shape of the tile's first object
    // when they differ (table 0x1B14C0, 6 per row). When the shape changed, the neighbouring units take or give
    // the style (mesh low byte) and are worked out again in turn, each object on their tiles. An object that
    // is not its tile's first takes that one's style.
    void BldgHousing_CountUnits(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        const auto shapeOf = [](GuestPtr<MapObject> o) { return o->unitShape; };
        const auto setShape = [](GuestPtr<MapObject> o, uint8_t shape) { o->unitShape = shape; };
        const auto styleOf = [](GuestPtr<MapObject> o) { return o->style; };
        const auto setStyle = [](GuestPtr<MapObject> o, uint8_t style) { o->style = style; };

        port::GuestFrame<0xF0> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<uint32_t> isUnitA{sp + 0xE8u}, isUnitB{sp + 0xECu};
        const uint8_t oldShape = shapeOf(obj);
        const int x = xOf(obj->tile), z = zOf(obj->tile);
        const int count = Map_CountObjectsBefore(city->map, x, z, obj->id);
        const int facing = Map_GetTileFacing(city->map, obj->tile);
        const ps2f height = Map_GetTileHeightWord(city->map, obj->tile);
        const GuestPtr<BuildingType> own = typeOf(obj);
        int xA = x, zA = z, xB = x, zB = z;
        switch (facing)
        {
        case 0: xA = x - 2, xB = x + 2; break;
        case 1: zA = z - 2, zB = z + 2; break;
        case 2: xA = x + 2, xB = x - 2; break;
        case 3: zA = z + 2, zB = z - 2; break;
        }
        const uint8_t shapeA = BldgHousing_UnitAt(btype, facing, xA, zA, count, own->rule, city, isUnitA, height);
        const uint8_t shapeB = BldgHousing_UnitAt(btype, facing, xB, zB, count, own->rule, city, isUnitB, height);
        setShape(obj, port::load<uint8_t>(globals::kHousingShapeByPair + 7u * shapeB + shapeA));
        const GuestPtr<MapObject> first = Map_GetTileObject(city->map, x, z);
        if (shapeOf(first) != shapeOf(obj))
            setShape(obj, port::load<uint8_t>(globals::kHousingShapeByFirst + 6u * shapeOf(obj) + shapeOf(first)));
        if (shapeOf(obj) != oldShape)
        {
            if (*isUnitA != 0)
            {
                GuestPtr<MapObject> unit = Map_GetTileObject(city->map, xA, zA);
                setStyle(obj, styleOf(unit));
                for (;; unit = Map_GetRecord(city->map, unit->nextOnTile))
                {
                    BldgHousing_CountUnits(own, city, unit);
                    if (unit->nextOnTile == kNoObject)
                        break;
                }
            }
            if (*isUnitB != 0)
            {
                GuestPtr<MapObject> unit = Map_GetTileObject(city->map, xB, zB);
                setStyle(unit, styleOf(obj));
                for (;; unit = Map_GetRecord(city->map, unit->nextOnTile))
                {
                    BldgHousing_CountUnits(own, city, unit);
                    if (unit->nextOnTile == kNoObject)
                        break;
                }
            }
        }
        if (first->id != obj->id)
            setStyle(obj, styleOf(first));
    }

    // Housing blocks take one of three styles by their tile ((tile / 2) % 3).
    void BldgHousing_InitRecord(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj)
    {
        Bldg_InitRecord(btype, obj);
        obj->style = static_cast<uint8_t>((obj->tile / 2) % 3);
    }

    namespace
    {
        // The variant part of a building's collision mesh (the variant byte in steps of 8).
        uint32_t variantMesh(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj)
        {
            return btype->stageCollision + (obj->variant >> 3);
        }

        // Housing: part 0 is its construction stage while being built; once built, parts 0 and 1 take the unit
        // shape's first mesh and the others its second (signed offsets from the type's built collision mesh, table
        // 0x1B1520 by the unit shape).
        int housingMesh(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, uint32_t part)
        {
            const uint32_t which = part & 7u;
            const uint32_t shape = globals::kFieldGroundByShape + 2u * obj->unitShape;
            if (which == 0)
            {
                if ((obj->flags & object_flag::kBuilt) == 0)
                    return static_cast<int>(variantMesh(btype, obj) * 2u);
                return (btype->builtCollision + port::load<int8_t>(shape)) * 2;
            }
            return (btype->builtCollision + port::load<int8_t>(shape + (which == 1 ? 0u : 1u))) * 2;
        }
    }

    int BldgHousing_FloorBelow(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> point, GuestPtr<Vec4> matrix,
                             GuestPtr<Vec4> hit, GuestPtr<uint32_t> part, ps2f lift)
    {
        return Collide_MeshFloorBelow(static_cast<int>(btype.address), housingMesh(btype, obj, *part), point, matrix, hit, lift);
    }

    int BldgHousing_NearestHit(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> point, GuestPtr<Vec4> matrix,
                             GuestPtr<Vec4> hit, GuestPtr<ps2f> distance, GuestPtr<uint32_t> part, ps2f range)
    {
        return Collide_MeshNearestHit(static_cast<int>(btype.address), housingMesh(btype, obj, *part), point, matrix, hit, distance, range);
    }

    GuestPtr<BuildingType> BldgHousing_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag,
                                   {globals::kBldgHousingVtable, globals::kBldgBusinessVtable, globals::kBldgVtable});
    }

    // ---- offices

    // The office keeps its extra mesh.
    GuestPtr<BuildingType> BldgOffice_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        constructBuildingType(btype, record, id, kBusiness, globals::kBldgOfficeVtable);
        btype.as<OfficeType>()->extraMesh = record->extraMesh;
        return btype;
    }

    // Offices tick like any building; a part still being built that is no longer its tile's first object (another
    // was stacked on it) is finished at once: built and new (0x120), its work count cleared.
    int BldgOffice_Tick(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj, int timeFlags)
    {
        const int result = Bldg_Tick(btype, city, obj, timeFlags);
        if ((obj->flags & object_flag::kBuilt) == 0 && obj->id != Map_GetTileFirstObject(city->map, obj->tile)->id)
        {
            obj->flags |= object_flag::kBuilt | object_flag::kNewlyBuilt;
            obj->variant = 0;
        }
        return result;
    }

    // Offices: `part` is the block part being drawn (bits 0-2: 0..4; bit 3, set here for kind 0xC3, adds mesh
    // 0x67 on the parts with a second mesh). Parts choose up to two meshes from the built mesh on, varied by
    // the block's position along the street ((tile / size) % 3); the type's extra mesh goes with the first.
    // Part 0 of an object being built draws its construction stage, untinted.
    void BldgOffice_Draw(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                         GuestPtr<uint32_t> part, int mode, ps2f x, ps2f y, ps2f z)
    {
        if (btype->kind == 0xC3)
            *part |= 8u;
        int first = 0, second = 0;
        const int base = btype->builtMesh;
        switch (*part & 7u)
        {
        case 0: first = base; second = base + 3; break;
        case 1: first = base; break;
        case 2: first = base + 1; break;
        case 3: first = base + 1; second = base + 2; break;
        case 4: first = base + 1; second = base + 3; break;
        default: break;
        }
        port::GuestLocal<Vec4> colour;
        buildingColour(btype, city, obj, colour);
        litWhileOccupied(btype, city, obj, colour);
        const GuestPtr<Vec4> matrix = placeFacing(facing, x, y, z);
        if ((*part & 7u) == 0 && (obj->flags & object_flag::kBuilt) == 0)
        {
            drawPlainPart(btype, obj, matrix, GuestPtr<Vec4>{globals::kDefaultColour}, mode);
            return;
        }
        const int shift = divide(obj->tile, btype->size) % 3 * 4;
        if (first != 0)
        {
            Instance_DrawMesh(globals::blockModel.get(), matrix, colour, first + shift, mode);
            const int extra = btype.as<OfficeType>()->extraMesh;
            if (extra != 0)
                Instance_DrawMesh(globals::blockModel.get(), matrix, colour, extra, mode);
        }
        if (second != 0)
        {
            Instance_DrawMesh(globals::blockModel.get(), matrix, colour, second + shift, mode);
            if ((*part & 8u) != 0)
                Instance_DrawMesh(globals::blockModel.get(), matrix, colour, 0x67, mode);
        }
        drawBlockHighlight(btype, obj, matrix, colour, mode);
    }

    namespace
    {
        // Offices: the block's mesh set (three per set) from the size's table of three by the tile, then part 0 the
        // block (the set's second once built, else its construction mesh), parts 1 and 2 the set's first, 3 its third,
        // 4 its second.
        int officeMesh(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, uint32_t part, uint32_t table)
        {
            const int size = btype->size;
            const int column = remainder(divide(obj->tile, size), 3);
            const uint32_t set = port::load<uint32_t>(table + 12u * static_cast<uint32_t>(size) + 4u * static_cast<uint32_t>(column));
            uint32_t mesh = btype->builtCollision + 3u * set;
            switch (part & 7u)
            {
            case 0:
                mesh = (obj->flags & object_flag::kBuilt) != 0 ? mesh + 1u : variantMesh(btype, obj);
                break;
            case 3:
                mesh += 2u;
                break;
            case 4:
                mesh += 1u;
                break;
            default:
                break;
            }
            return static_cast<int>(mesh * 2u);
        }
    }

    int BldgOffice_FloorBelow(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> point, GuestPtr<Vec4> matrix,
                            GuestPtr<Vec4> hit, GuestPtr<uint32_t> part, ps2f lift)
    {
        return Collide_MeshFloorBelow(static_cast<int>(btype.address),
                                      officeMesh(btype, obj, *part, globals::kOfficeFloorMeshes), point, matrix, hit,
                                      lift);
    }

    int BldgOffice_NearestHit(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> point, GuestPtr<Vec4> matrix,
                            GuestPtr<Vec4> hit, GuestPtr<ps2f> distance, GuestPtr<uint32_t> part, ps2f range)
    {
        return Collide_MeshNearestHit(static_cast<int>(btype.address),
                                      officeMesh(btype, obj, *part, globals::kOfficeHitMeshes), point, matrix, hit,
                                      distance, range);
    }

    GuestPtr<BuildingType> BldgOffice_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag,
                                   {globals::kBldgOfficeVtable, globals::kBldgBusinessVtable, globals::kBldgVtable});
    }

    // ---- the player's home

    GuestPtr<BuildingType> BldgMyHome_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        return constructBuildingType(btype, record, id, kBusiness, globals::kBldgMyHomeVtable);
    }

    // My Home: the common tick, and when it has nothing to report, the objects of type 2 along the side the home
    // faces (the row or column next to it, one tile past each corner) lose their weeds (look[4] cleared).
    int BldgMyHome_Tick(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        const int result = Bldg_Tick(btype, city, obj, 0);
        const int facing = Map_GetTileFacing(city->map, obj->tile);
        if (result != 0)
            return result;
        const int tileX = obj->tile % 128, tileZ = obj->tile / 128, size = btype->size;
        for (int i = -1; i < size + 1; ++i)
        {
            GuestPtr<MapObject> beside{0};
            if (facing == 3)
                beside = Map_GetTileObject(city->map, tileX - 1, tileZ + i);
            else if (facing == 2)
                beside = Map_GetTileObject(city->map, tileX + i, tileZ + size);
            else if (facing == 1)
                beside = Map_GetTileObject(city->map, tileX + size, tileZ + i);
            else if (facing == 0)
                beside = Map_GetTileObject(city->map, tileX + i, tileZ - 1);
            if (beside->type == types::kWasteland)
                beside->look[4] = 0;
        }
        return result;
    }

    GuestPtr<BuildingType> BldgMyHome_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag,
                                   {globals::kBldgMyHomeVtable, globals::kBldgBusinessVtable, globals::kBldgVtable});
    }

    // ---- small goods

    GuestPtr<BuildingType> BldgSmallGoods_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        return constructBuildingType(btype, record, id, kBaseCtor, globals::kBldgSmallGoodsVtable);
    }

    // Small goods collide only from props mesh 0x27 on, one collision mesh each.
    int BldgSmallGoods_FloorBelow(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> point, GuestPtr<Vec4> matrix,
                                GuestPtr<Vec4> hit, ps2f lift)
    {
        const uint8_t count = obj->goodsMesh;
        if (count < 0x27)
            return 0;
        return Collide_MeshFloorBelow(static_cast<int>(btype.address), (btype->builtCollision + count - 0x27) * 2, point, matrix, hit, lift);
    }

    int BldgSmallGoods_NearestHit(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> point, GuestPtr<Vec4> matrix,
                                GuestPtr<Vec4> hit, GuestPtr<ps2f> distance, ps2f range)
    {
        const uint8_t count = obj->goodsMesh;
        if (count < 0x27)
            return 0;
        return Collide_MeshNearestHit(static_cast<int>(btype.address), (btype->builtCollision + count - 0x27) * 2, point, matrix, hit, distance, range);
    }

    // Small goods: their props mesh, on lowered ground at the drawn bottom's height (Map_BottomHeight) unless the type
    // has flag 1. At night (before 4:00 or from 17:00) the colour's last word becomes the integer 12.
    void BldgSmallGoods_Draw(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                             GuestPtr<uint32_t>, int mode, ps2f x, ps2f y, ps2f z)
    {
        if ((btype->flags & type_flag::kLeveled) == 0 && !(y <= ps2f(0.0f)))
            y = Map_BottomHeight(y);
        const GuestPtr<Vec4> matrix = placeFacing(facing, x, y, z);
        port::GuestLocal<Vec4> colour;
        *colour = *GuestPtr<Vec4>{globals::kDefaultColour};
        const int time = Clock_AddWrap(static_cast<int>(btype.address), city->clock, obj->id);
        if (time >= 0xEF10 || time < 0x3840)
            port::store<int32_t>(colour.ptr().field(&Vec4::w).address, 12); // colour table entry 12: lit
        Instance_DrawMesh(globals::propsModel.get(), matrix, colour, obj->goodsMesh, mode);
    }

    namespace
    {
        // The height a flat building settles to (heights grow downwards). On lowered ground (a positive tile height) it
        // is `lowered`, just below ground level. Raised ground is cut to the half-unit grid: a remainder (fmod 0.5) over
        // 0.1 takes 0.1 off, one of -0.4 or less goes on to the next half unit up, any other takes the remainder off.
        ps2f settledHeight(ps2f height, ps2f lowered)
        {
            if (!(height <= ps2f(0.0f)))
                return lowered;
            const ps2f remainder = sdk::fmodf(height, ps2f(0.5f));
            if (ps2f(0.0f) == remainder)
                return height;
            if (!(remainder <= ps2f(0.1f)))
                return height - ps2f(0.1f);
            if (remainder <= ps2f(-0.4f))
                return (height - remainder) - ps2f(0.5f);
            return height - remainder;
        }
    }

    // Small goods: the facing from the entrance search, and for a type with flag 1 the ground under it settles
    // (lowered ground to 0.1) and the area around it is rebuilt; then the minimap shows it (colour 1).
    int BldgSmallGoods_Tick(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        port::GuestFrame<0x90> frame;
        const uint32_t sp = frame.ptr().address;
        const int x = xOf(obj->tile), z = zOf(obj->tile);
        const GuestPtr<int32_t> side{sp + 0x8Cu};
        BldgType_FindEntrance(btype, city, x, z, side);
        Map_SetTileFacing(city->map, obj->tile, static_cast<uint32_t>(*side));
        if ((btype->flags & type_flag::kLeveled) != 0)
        {
            const ps2f ground = Map_GetTileHeightWord(city->map, obj->tile);
            const ps2f height = settledHeight(ground, ps2f(0.1f));
            if (height != ground)
            {
                Map_SetAreaHeight(city->map, x, z, btype->size, height);
                const GuestPtr<TileRect> rect{sp + 0x70u};
                rect->x0 = x - 1;
                rect->z0 = z + btype->size - 1;
                rect->x1 = rect->x0 + btype->size + 2;
                rect->z1 = rect->z0 + btype->size + 2;
                Map_UpdateAreaGeometry(city->map, rect);
            }
        }
        Minimap_Plot(city->minimap, obj->tile, btype->size, 1, 0);
        return 0;
    }

    GuestPtr<BuildingType> BldgSmallGoods_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag, {globals::kBldgSmallGoodsVtable});
    }

    // ---- fishing ports

    GuestPtr<BuildingType> BldgPort_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        return constructBuildingType(btype, record, id, kBusiness, globals::kBldgPortVtable);
    }

    // Ports dig their 3x3 block down to 2.5 (heights grow downwards) and rebuild the ground around it, the rectangle
    // reaching four tiles beyond the building (offset by its size towards +z, as in the original).
    int BldgPort_Tick(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj, int timeFlags)
    {
        const int result = Bldg_Tick(btype, city, obj, timeFlags);
        const int x = xOf(obj->tile), z = zOf(obj->tile);
        Map_SetAreaHeight(city->map, x, z, 3, 2.5f);
        port::GuestLocal<TileRect> rect;
        rect->x0 = x - 4;
        rect->z0 = z + btype->size - 4;
        rect->x1 = rect->x0 + btype->size + 8;
        rect->z1 = rect->z0 + btype->size + 8;
        Map_UpdateAreaGeometry(city->map, rect);
        return result;
    }

    // Ports: like a business, lit after dark while open (hours of the object's own type), drawn 2.5 higher (at ground
    // level over their dug block); once built from the business model.
    void BldgPort_Draw(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                       GuestPtr<uint32_t>, int mode, ps2f x, ps2f y, ps2f z)
    {
        const GuestPtr<BuildingType> type = typeOf(obj);
        port::GuestLocal<Vec4> colour;
        buildingColour(btype, city, obj, colour);
        const int time = Clock_AddWrap(static_cast<int>(btype.address), city->clock, obj->id);
        if (litAfterDark(time, type->openMinute * 60, type->closeMinute * 60))
        {
            setLit(colour);
            obj->flags |= object_flag::kLit;
        }
        else
            obj->flags &= ~object_flag::kLit;
        const GuestPtr<Vec4> matrix = placeFacing(facing, x, y - ps2f(2.5f), z);
        if ((obj->flags & object_flag::kBuilt) != 0)
            Instance_DrawMesh(globals::businessModel.get(), matrix, colour, btype->builtMesh, mode);
        else
            drawPlainPart(btype, obj, matrix, colour, mode);
    }

    // Ports collide 2.5 higher (at ground level over their dug block): 2.5 is taken off the matrix's translation y
    // first (heights grow downwards), and it stays so.
    int BldgPort_FloorBelow(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> point, GuestPtr<Vec4> matrix,
                          GuestPtr<Vec4> hit, ps2f lift)
    {
        const int mesh = (obj->flags & object_flag::kBuilt) != 0 ? btype->builtCollision * 2 : static_cast<int>(variantMesh(btype, obj) * 2u);
        matrix[3].y = ps2f(matrix[3].y) - ps2f(2.5f);
        return Collide_MeshFloorBelow(static_cast<int>(btype.address), mesh, point, matrix, hit, lift);
    }

    int BldgPort_NearestHit(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> point, GuestPtr<Vec4> matrix,
                          GuestPtr<Vec4> hit, GuestPtr<ps2f> distance, ps2f range)
    {
        const int mesh = (obj->flags & object_flag::kBuilt) != 0 ? btype->builtCollision * 2 : static_cast<int>(variantMesh(btype, obj) * 2u);
        matrix[3].y = ps2f(matrix[3].y) - ps2f(2.5f);
        return Collide_MeshNearestHit(static_cast<int>(btype.address), mesh, point, matrix, hit, distance, range);
    }

    GuestPtr<BuildingType> BldgPort_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag,
                                   {globals::kBldgPortVtable, globals::kBldgBusinessVtable, globals::kBldgVtable});
    }

    // ---- the amusement park

    // The amusement park shares the ride model at 0x1F3B4C (kept at 0x1BDBE0).
    GuestPtr<BuildingType> BldgAmusementPark_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        constructBuildingType(btype, record, id, kBusiness, globals::kBldgAmusementParkVtable);
        globals::parkRideModel.set(globals::charObjParkRide.get());
        return btype;
    }

    // Theme parks: lit like a port; once built, the animated ride model, moved to the building.
    void BldgAmusementPark_Draw(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                                GuestPtr<uint32_t>, int mode, ps2f x, ps2f y, ps2f z)
    {
        const GuestPtr<BuildingType> type = typeOf(obj);
        port::GuestLocal<Vec4> colour;
        buildingColour(btype, city, obj, colour);
        const int time = Clock_AddWrap(static_cast<int>(btype.address), city->clock, obj->id);
        if (litAfterDark(time, type->openMinute * 60, type->closeMinute * 60))
        {
            setLit(colour);
            obj->flags |= object_flag::kLit;
        }
        else
            obj->flags &= ~object_flag::kLit;
        const GuestPtr<Vec4> matrix = placeFacing(facing, x, y, z);
        if ((obj->flags & object_flag::kBuilt) == 0)
        {
            drawPlainPart(btype, obj, matrix, colour, mode);
            return;
        }
        const GuestPtr<A3DObject> ride = globals::parkRideModel.get();
        for (int row = 0; row < 4; ++row)
            ride->matrix[row] = matrix[row];
        Instance_DrawModel(ride, colour, 0, mode);
    }

    namespace
    {
        // Theme park and ranch rides: the animation runs while open (stopping 1000 seconds before closing),
        // finishes its cycle after hours and wraps at the length the model keeps in mesh 0 (+0xC).
        void drawRide(GuestPtr<BuildingType> btype, int time, GuestVar<GuestPtr<A3DObject>> model, GuestVar<float> frame)
        {
            const int open = btype->openMinute * 60, close = btype->closeMinute * 60;
            if (open < time && time < close)
            {
                if (time < close - 1000)
                    frame.set(static_cast<float>(ps2f(frame.get()) + ps2f(1.0f)));
            }
            else if (ps2f(frame.get()) != ps2f(0.0f))
                frame.set(static_cast<float>(ps2f(frame.get()) + ps2f(1.0f)));
            if (!model.get())
                return;
            const ps2f length = A3D_GetAnimLength(model.get(), 0);
            if (!(ps2f(frame.get()) < length))
                frame.set(0.0f);
            A3D_AnimateIfRoom(model.get(), 0, frame.get());
            A3DObject_UpdateMatrices(model.get());
        }
    }

    void BldgAmusementPark_DrawAnim(GuestPtr<BuildingType> btype, int time)
    {
        drawRide(btype, time, globals::parkRideModel, globals::parkRideTime);
    }

    GuestPtr<BuildingType> BldgAmusementPark_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag, {globals::kBldgAmusementParkVtable, globals::kBldgBusinessVtable,
                                                       globals::kBldgVtable});
    }

    // ---- ranches

    // The ranch shares the animal models at 0x1F3B50, 0x1F3B54 and 0x1F3B58 (kept at 0x1BDBE8, 0x1BDBEC and 0x1BDBF0).
    GuestPtr<BuildingType> BldgRanch_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        constructBuildingType(btype, record, id, kBusiness, globals::kBldgRanchVtable);
        globals::ranchModelA.set(globals::charObjRanchA.get());
        globals::ranchModelB.set(globals::charObjRanchB.get());
        globals::ranchModelC.set(globals::charObjRanchC.get());
        return btype;
    }

    void BldgRanch_DrawAnim(GuestPtr<BuildingType> btype, int time)
    {
        drawRide(btype, time, globals::ranchModelB, globals::ranchTime);
    }

    // The ranch: while being built its plain part from the city parts model, once built (flag 0x20) the ranch models (the first always, then one
    // of two by the type's isOpen answer), each at the building's place.
    void BldgRanch_Draw(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                        GuestPtr<uint32_t>, int mode, ps2f x, ps2f y, ps2f z)
    {
        port::GuestFrame<0x80> frame; // the colour at +0x70
        const GuestPtr<Vec4> colour{frame.ptr().address + 0x70u};
        buildingColour(btype, city, obj, colour);
        Clock_AddWrap(static_cast<int>(btype.address), city->clock, obj->id);
        const GuestPtr<Vec4> matrix = placeFacing(facing, x, y, z);
        if ((obj->flags & object_flag::kBuilt) == 0)
        {
            drawPlainPart(btype, obj, matrix, colour, mode);
            return;
        }
        const auto drawAt = [&](GuestPtr<A3DObject> model) {
            for (int row = 0; row < 4; ++row)
                model->matrix[row] = matrix[row];
            Instance_DrawModel(model, colour, 0, mode);
        };
        drawAt(globals::ranchModelA.get());
        const int64_t open = port::callGuest<int64_t>(btype->vtable->isOpen, btype, city, obj);
        drawAt(open == 0 ? globals::ranchModelC.get() : globals::ranchModelB.get());
    }

    GuestPtr<BuildingType> BldgRanch_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag,
                                   {globals::kBldgRanchVtable, globals::kBldgBusinessVtable, globals::kBldgVtable});
    }

    // ---- the pig farm

    // The pig farm shares the model at 0x1F3B5C (kept at 0x1BDC00).
    GuestPtr<BuildingType> BldgPigFarm_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        constructBuildingType(btype, record, id, kBusiness, globals::kBldgPigFarmVtable);
        globals::pigFarmModel.set(globals::charObjPigFarm.get());
        return btype;
    }

    // Pig farms are drawn like theme parks: lit after dark within the opening hours of the object's type, the
    // built one from its own model (placed by the object's matrix), one being built from the city parts.
    void BldgPigFarm_Draw(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                          GuestPtr<uint32_t>, int mode, ps2f x, ps2f y, ps2f z)
    {
        const GuestPtr<BuildingType> type = typeOf(obj);
        port::GuestLocal<Vec4> colour;
        buildingColour(btype, city, obj, colour);
        const int time = Clock_AddWrap(static_cast<int>(btype.address), city->clock, obj->id);
        if (litAfterDark(time, type->openMinute * 60, type->closeMinute * 60))
        {
            setLit(colour);
            obj->flags |= object_flag::kLit;
        }
        else
            obj->flags &= ~object_flag::kLit;
        const GuestPtr<Vec4> matrix = placeFacing(facing, x, y, z);
        if ((obj->flags & object_flag::kBuilt) == 0)
        {
            drawPlainPart(btype, obj, matrix, colour, mode);
            return;
        }
        const GuestPtr<A3DObject> model = globals::pigFarmModel.get();
        for (int row = 0; row < 4; ++row)
            model->matrix[row] = matrix[row];
        Instance_DrawModel(model, colour, 0, mode);
    }

    GuestPtr<BuildingType> BldgPigFarm_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag,
                                   {globals::kBldgPigFarmVtable, globals::kBldgBusinessVtable, globals::kBldgVtable});
    }

    // ---- fields

    // The field reads the record's four people spots (each x, y, z and a heading, the heading divided by pi) as its own: the
    // first two as its lifts and its first six growing heights, the last two (made bytes) as its six crop meshes and its
    // first two growing meshes; the group spot bytes are its last four growing meshes.
    GuestPtr<BuildingType> BldgField_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        constructBuildingType(btype, record, id, kBaseCtor, globals::kBldgFieldVtable);
        const GuestPtr<FieldType> field = btype.as<FieldType>();
        const ps2f pi(3.1415927f);
        const auto meshOf = [](ps2f v) { return static_cast<uint8_t>(sdk::fptoui(v)); };
        field->cropLift = record->peopleSpots[0].x;
        field->peopleLift = record->peopleSpots[0].y;
        field->growingHeight[0] = record->peopleSpots[0].z;
        field->growingHeight[1] = record->peopleSpots[0].w / pi;
        field->growingHeight[2] = record->peopleSpots[1].x;
        field->growingHeight[3] = record->peopleSpots[1].y;
        field->growingHeight[4] = record->peopleSpots[1].z;
        field->growingHeight[5] = record->peopleSpots[1].w / pi;
        field->cropMesh[0] = meshOf(record->peopleSpots[2].x);
        field->cropMesh[1] = meshOf(record->peopleSpots[2].y);
        field->cropMesh[2] = meshOf(record->peopleSpots[2].z);
        field->cropMesh[3] = meshOf(record->peopleSpots[2].w / pi);
        field->cropMesh[4] = meshOf(record->peopleSpots[3].x);
        field->cropMesh[5] = meshOf(record->peopleSpots[3].y);
        field->growingMesh[0] = meshOf(record->peopleSpots[3].z);
        field->growingMesh[1] = meshOf(record->peopleSpots[3].w / pi);
        for (int i = 0; i < 4; ++i)
            field->growingMesh[2 + i] = record->groupSpots[i];
        return btype;
    }

    // A field is worked from 7:00 to 15:59 on ordinary days (weather 0 or 1, not a holiday): its meter (claimMeter, signed)
    // drops by 1 (8 when its family is not in the city) and every person on it who is headed for it adds 6,
    // or 25 once the field is established (claimSlot); at 120 it becomes established with the meter at 250.
    // Marks the field on the minimap and returns 1 when the meter has fallen below -49.
    int BldgField_Tick(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        if ((city->flags & city_flag::kHolidayMonth) != 0)
            return 0;
        if (city->weatherToday != 0 && city->weatherToday != 1)
            return 0;
        const int hour = city->clock / kSecondsPerHour;
        if (hour < 7 || hour >= 16)
            return 0;
        port::GuestLocal<uint16_t> cursor;
        *cursor = obj->firstPerson;
        int16_t &meter = reinterpret_cast<int16_t &>(obj->claimMeter);
        meter = static_cast<int16_t>(meter - (Family_InCity(obj->family) != 0 ? 1 : 8));
        for (;;)
        {
            const GuestPtr<MapPerson> person = People_Next(city->map, cursor);
            if (!person)
                break;
            if (person->target != obj->id)
                continue;
            meter = static_cast<int16_t>(meter + (obj->claimSlot != 0 ? 25 : 6));
            if (meter >= 120)
            {
                obj->claimSlot = 1;
                meter = 250;
                break;
            }
        }
        Minimap_Plot(city->minimap, obj->tile, btype->size, 1, 0);
        return meter < -49 ? 1 : 0;
    }

    // A field's ground texture by its claim: the type's own while a claim is set, else by the claim meter: below 2,
    // 30 and 60, then the full one.
    uint8_t BldgField_GroundTexture(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj)
    {
        if (obj->claimSlot != 0)
            return btype->groundTexture;
        const int16_t meter = static_cast<int16_t>(obj->claimMeter);
        if (meter < 2)
            return 0x11;
        if (meter < 30)
            return 0x16;
        return meter < 60 ? 0x17 : 0x18;
    }

    // The people of a field: residents that are not class-flag-1 and stand on it (outside, or inside it) with no activity
    // are laid out at fixed spots round the field (the spot by their member, the first two members have their own, the
    // rest share the second) and drawn in pose 5 (9 when the field has a claim, lifted by the type's people lift);
    // anyone else is drawn as an occupant.
    void BldgField_DrawPeople(GuestPtr<BuildingType> btype, int, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                              GuestPtr<uint32_t>, int mode, GuestPtr<MapPerson> people, ps2f x, ps2f y, ps2f z)
    {
        port::GuestFrame<0xA0> frame;
        const GuestPtr<Vec4> colour{frame.ptr().address + 0x80u}, position{frame.ptr().address + 0x90u};
        const GuestPtr<Vec4> spots{globals::kFieldPeopleSpots}; // the first two members' spots, the rest share the second
        for (GuestPtr<uint16_t> link = GuestPtr<uint16_t>::of(obj->firstPerson); *link != kNoPerson;)
        {
            const GuestPtr<MapPerson> person = people + *link;
            const GuestPtr<CharClass> cls = classOf(person);
            const bool onField = (cls->flags & class_flag::kVehicle) == 0 && person->activity == 0 && (person->inside == kNoObject || person->inside == obj->id);
            if (!onField)
            {
                BldgType_DrawPerson(btype, city, obj, person, mode);
                link = GuestPtr<uint16_t>::of(person->nextHere);
                continue;
            }
            *colour = *GuestPtr<Vec4>{globals::kDefaultColour};
            const GuestPtr<Vec4> spot = spots + (person->member < 2 ? static_cast<int32_t>(person->member) : 1);
            const ps2f px = x + ps2f(spot->x);
            person->x = px;
            position->x = static_cast<float>(px);
            const ps2f py = y + ps2f(spot->y);
            person->y = py;
            position->y = static_cast<float>(py);
            const ps2f pz = z + ps2f(spot->z);
            person->z = pz;
            position->z = static_cast<float>(pz);
            position->w = static_cast<float>(person->heading);
            int pose = 5;
            if (obj->claimSlot != 0)
            {
                pose = 9;
                position->y = static_cast<float>(ps2f(position->y) + btype.as<FieldType>()->peopleLift);
            }
            drawPerson(cls, city, person, colour.address, mode, position.address, pose);
            link = GuestPtr<uint16_t>::of(person->nextHere);
        }
    }

    // The crops of a field (nothing while its object has no claim slot): the matrix of its facing is put at the field's
    // place (a little higher by the type's crop lift), and the month cycle (twelve steps, two to a stage of six) picks
    // the stage: its crop mesh is drawn as it is; its growing mesh follows with its height blended between this stage
    // and the next by the day's progress (the clock over two days, the second day of a two day cycle counting double),
    // the facing matrix scaled by it.
    void BldgField_Draw(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                        GuestPtr<uint32_t>, int mode, ps2f x, ps2f y, ps2f z)
    {
        using namespace vu0;
        port::GuestFrame<0xD0> frame; // the scale matrix at +0x90, then the product with the facing matrix
        const uint32_t base = frame.ptr().address;
        if (obj->claimSlot == 0)
            return;
        int step = remainder(city->monthCount, 12) + 1;
        if (step == 12)
            step = 0;
        const GuestPtr<FieldType> field = btype.as<FieldType>();
        const GuestPtr<Vec4> matrix = facingMatrix(static_cast<uint32_t>(facing));
        matrix[3].x = x;
        matrix[3].y = y + field->cropLift;
        matrix[3].z = z;
        const int stage = step >> 1;
        const uint8_t mesh = field->cropMesh[stage];
        if (mesh != 0)
            Instance_DrawMesh(globals::fieldModel.get(), matrix, GuestPtr<Vec4>{globals::kDefaultColour}, mesh, mode);
        if (field->growingMesh[stage] == 0)
            return;
        const ps2f progress = fromInt(static_cast<int32_t>(static_cast<uint32_t>((step & 1) + 1) * static_cast<uint32_t>(city->clock))) / ps2f(172800.0f);
        const GuestPtr<Vec4> scale{base + 0x90u};
        Mat4_Copy(scale, GuestPtr<Vec4>{globals::kIdentityMatrix});
        const int next = stage + 1 < 6 ? stage + 1 : 0;
        const ps2f following = field->growingHeight[next];
        const ps2f current = field->growingHeight[stage];
        scale[1].y = progress * following + (ps2f(1.0f) - progress) * current; // the growing mesh's height
        for (int row = 0; row < 4; ++row)
            vf(1 + row) = load(matrix + row);
        for (int row = 0; row < 4; ++row)
            vf(5 + row) = load(scale + row);
        for (int row = 0; row < 3; ++row)
        {
            set(acc(), mul(vf(5), lane(vf(1 + row), 0)), XYZW);
            set(acc(), add(acc(), mul(vf(6), lane(vf(1 + row), 1))), XYZW);
            set(acc(), add(acc(), mul(vf(7), lane(vf(1 + row), 2))), XYZW);
            set(vf(9 + row), add(acc(), mul(vf(8), lane(vf(1 + row), 3))), XYZW);
        }
        for (int row = 0; row < 4; ++row)
            store(scale + row, vf(9 + row));
        scale[3] = matrix[3];
        Instance_DrawMesh(globals::fieldModel.get(), scale, GuestPtr<Vec4>{globals::kDefaultColour}, field->growingMesh[stage], mode);
    }

    GuestPtr<BuildingType> BldgField_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag, {globals::kBldgFieldVtable});
    }

    // ---- roads

    GuestPtr<BuildingType> BldgRoad_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        constructBuildingType(btype, record, id, kBaseCtor, globals::kBldgRoadVtable);
        const GuestPtr<RoadType> road = btype.as<RoadType>();
        road->lampMesh = record->builtMesh;
        road->lightMesh = record->stageMesh;
        road->slopeMesh = record->extraMesh;
        return btype;
    }

    namespace
    {
        // Straight road pieces (shapes 5 and 10) continue a road; anything else ends it.
        bool isStraightRoad(uint16_t shape) { return shape == 5 || shape == 10; }
    }

    // A road piece's links (one tile per direction, 0x4000 = none): for each direction its shape opens to
    // (bit d), the first road block along it that is not straight road.
    void BldgRoad_FindNeighbours(GuestPtr<BuildingType>, GuestPtr<CityScene> city, GuestPtr<MapObject> obj, int x, int z)
    {
        for (int dir = 0; dir < 4; ++dir)
        {
            obj->roadLinks[dir] = kNoTile;
            if ((obj->roadShape & (1u << dir)) == 0)
                continue;
            int tx = x, tz = z;
            for (;;)
            {
                tz += blockStepZ(dir);
                tx += blockStepX(dir);
                const uint32_t tile = static_cast<uint32_t>(tx + tz * 0x80);
                if (Map_TileIndexWalkable(city->map, tile) == 0)
                    break;
                const GuestPtr<MapObject> next = Map_GetTileFirstObject(city->map, static_cast<int>(tile));
                if (next->roadShape == 0)
                    break;
                if (!isStraightRoad(next->roadShape))
                {
                    obj->roadLinks[dir] = next->tile;
                    break;
                }
            }
        }
    }

    namespace
    {
        // Street lamps light up at 18:00 after three flickers (18:00:01-29, 18:01:21-39, 18:02:01-19, on from
        // 18:02:41) and stay on until 5:00. `time` is seconds of the day.
        bool streetLampLit(int time)
        {
            return (time > 0xFD20 && time < 0xFD3E) || (time > 0xFD70 && time < 0xFD84) || (time > 0xFD98 && time < 0xFDAC) ||
                   time > 0xFDC0 || time < 18000;
        }
    }

    // A road piece: its mesh under the facing 0 matrix (a half turn). Street lamps (four meshes from the type's
    // lampMesh) are drawn lit (colour w word 12, object flag 0x10) after dark, each block a little later than the last;
    // traffic lights (five meshes from lightMesh) are drawn lit as two signal meshes chosen by the light phase (the
    // city's trafficPhase, 0..3) from the table at 0x1B1540, the second under the facing 3 matrix.
    void BldgRoad_Draw(GuestPtr<BuildingType> btype, int, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                       GuestPtr<uint32_t>, int mode, ps2f x, ps2f y, ps2f z)
    {
        const GuestPtr<Vec4> matrix = facingMatrix(0);
        matrix[3].x = x;
        matrix[3].y = y;
        matrix[3].z = z;
        if (obj->roadMesh == 0)
            return;
        port::GuestLocal<Vec4> colour;
        *colour = *GuestPtr<Vec4>{globals::kDefaultColour};
        const auto drawLit = [&] { port::store<int32_t>(colour.ptr().field(&Vec4::w).address, 12); }; // colour table entry 12
        obj->flags &= ~object_flag::kLit;
        const int mesh = obj->roadMesh;
        const int lamps = btype.as<RoadType>()->lampMesh;
        if (mesh >= lamps && mesh <= lamps + 3)
        {
            const int tile = obj->tile;
            int time = city->clock + ((tile % 128 + tile / 128) / 2) * 60;
            if (time >= 86400)
                time -= 86400;
            if (streetLampLit(time))
            {
                drawLit();
                obj->flags |= object_flag::kLit;
            }
            Instance_DrawMesh(globals::cityPartsModel.get(), matrix, colour, obj->roadMesh, mode);
            return;
        }
        const auto lights = [&] { return btype.as<RoadType>()->lightMesh; };
        if (mesh < lights() || mesh > lights() + 4)
        {
            Instance_DrawMesh(globals::cityPartsModel.get(), matrix, colour, mesh, mode);
            return;
        }
        drawLit();
        const uint32_t signals = globals::kRoadSignalMeshes + 4u * static_cast<uint32_t>(city->trafficPhase * 2 + (obj->roadMesh - lights()) * 8);
        Instance_DrawMesh(globals::cityPartsModel.get(), matrix, colour, lights() + port::load<int32_t>(signals), mode);
        const GuestPtr<Vec4> second = facingMatrix(3);
        second[3].x = x;
        second[3].y = y;
        second[3].z = z;
        Instance_DrawMesh(globals::cityPartsModel.get(), second, colour, lights() + port::load<int32_t>(signals + 4u), mode);
    }

    // A road block each tick. Its shape (variant) gets bit d for each direction d whose next block is road
    // (Map_TileWalkable) and its links are refreshed. When any of its four tiles lies below ground level (height above
    // 0: heights grow downwards), all four are set to 0 and the ground from one tile before to three after is rebuilt.
    // The mesh follows the shape: traffic lights (+0 to +4) at crossings and T-junctions; on straight road the slope
    // mesh (+1 along x) where the ground on either side lies more than 0.8 below the road (an embankment), else a
    // street lamp (+0/+1 along z, +2/+3 along x) on every eighth tile and the one two after it; none on bends and dead
    // ends. The block is then plotted on the minimap. Returns 0.
    int BldgRoad_Tick(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        const int x = xOf(obj->tile), z = zOf(obj->tile);
        int shape = 0;
        for (int dir = 0; dir < 4; ++dir)
            if (Map_TileWalkable(city->map, x + blockStepX(dir), z + blockStepZ(dir)) != 0)
                shape += port::load<int32_t>(globals::kBlockDirBit + 4u * static_cast<uint32_t>(dir));
        obj->roadShape = static_cast<uint16_t>(shape);
        BldgRoad_FindNeighbours(btype, city, obj, x, z);
        const ps2f level = 0.0f;
        if (!(Map_GetHeightAt(city->map, x, z) <= level && Map_GetHeightAt(city->map, x + 1, z) <= level &&
              Map_GetHeightAt(city->map, x, z + 1) <= level && Map_GetHeightAt(city->map, x + 1, z + 1) <= level))
        {
            Map_SetAreaHeight(city->map, x, z, 1, level);
            Map_SetAreaHeight(city->map, x + 1, z, 1, level);
            Map_SetAreaHeight(city->map, x, z + 1, 1, level);
            Map_SetAreaHeight(city->map, x + 1, z + 1, 1, level);
            port::GuestLocal<TileRect> rect;
            rect->x0 = x - 1;
            rect->z0 = z - 1;
            rect->x1 = x + 3;
            rect->z1 = z + 3;
            Map_UpdateAreaGeometry(city->map, rect);
        }
        obj->roadMesh = 0;
        const GuestPtr<RoadType> road = btype.as<RoadType>();
        const int lamps = static_cast<int16_t>(road->lampMesh); // the low halves, as the game reads them here
        const int lights = static_cast<int16_t>(road->lightMesh);
        const int slope = static_cast<int16_t>(road->slopeMesh);
        const ps2f rise = 0.8f;
        switch (obj->roadShape)
        {
        case 0xF:
            obj->roadMesh = static_cast<uint16_t>(lights);
            break;
        case 0xE:
            obj->roadMesh = static_cast<uint16_t>(lights + 1);
            break;
        case 0xD:
            obj->roadMesh = static_cast<uint16_t>(lights + 2);
            break;
        case 0xB:
            obj->roadMesh = static_cast<uint16_t>(lights + 3);
            break;
        case 0x7:
            obj->roadMesh = static_cast<uint16_t>(lights + 4);
            break;
        case 0x5: // along z
        {
            const ps2f road = Map_GetTileHeightWord(city->map, obj->tile);
            const ps2f before = Map_GetHeightAt(city->map, x - 1, z);
            const ps2f after = Map_GetHeightAt(city->map, x + btype->size, z);
            if (!(before - road <= rise) || !(after - road <= rise))
                obj->roadMesh = static_cast<uint16_t>(slope);
            else if (z % 8 == 0)
                obj->roadMesh = static_cast<uint16_t>(lamps);
            else if (z % 8 == 2)
                obj->roadMesh = static_cast<uint16_t>(lamps + 1);
            break;
        }
        case 0xA: // along x
        {
            const ps2f road = Map_GetTileHeightWord(city->map, obj->tile);
            const ps2f before = Map_GetHeightAt(city->map, x, z - 1);
            const ps2f after = Map_GetHeightAt(city->map, x, z + btype->size);
            if (!(before - road <= rise) || !(after - road <= rise))
                obj->roadMesh = static_cast<uint16_t>(slope + 1);
            else if (x % 8 == 0)
                obj->roadMesh = static_cast<uint16_t>(lamps + 2);
            else if (x % 8 == 2)
                obj->roadMesh = static_cast<uint16_t>(lamps + 3);
            break;
        }
        default:
            break;
        }
        Minimap_Plot(city->minimap, obj->tile, btype->size, 3, 0);
        return 0;
    }

    // The road class adds the object's road shape to the type's ground texture.
    int BldgRoad_GroundTexture(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj)
    {
        return btype->groundTexture + obj->roadShape;
    }

    void BldgRoad_InitRecord(GuestPtr<BuildingType>, GuestPtr<MapObject> obj)
    {
        for (uint16_t &link : obj->roadLinks)
            link = kNoTile;
    }

    // A road: with the city flag 8 off its people are drawn as in a building (BldgType_DrawPeople); with it on, the
    // residents that are neither class flag 1 nor person flag 0x100 are gathered by person index (up to four are drawn)
    // and placed on the road by its shape (the corner table at 0x1B1670, 4 slots a shape) in pose 8, each at its ground
    // height facing the table's way; the others are drawn as occupants.
    void BldgRoad_DrawPeople(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                             GuestPtr<uint32_t> part, int mode, GuestPtr<MapPerson> people, ps2f x, ps2f y, ps2f z)
    {
        port::GuestFrame<0x120> frame;
        const uint32_t base = frame.ptr().address;
        const GuestPtr<uint16_t> list{base + 0xC0u}; // the people gathered, by person index
        const GuestPtr<Vec4> position{base + 0x100u}, colour{base + 0x110u};
        if (CityScene_InFarewellParty(city) == 0)
        {
            BldgType_DrawPeople(btype, facing, city, obj, part, mode, people);
            return;
        }
        int count = 0;
        for (GuestPtr<uint16_t> link = GuestPtr<uint16_t>::of(obj->firstPerson); *link != kNoPerson;)
        {
            const GuestPtr<MapPerson> person = people + *link;
            if ((classOf(person)->flags & class_flag::kVehicle) != 0 || (person->flags & person_flag::kWalking) != 0)
            {
                BldgType_DrawPerson(btype, city, obj, person, mode);
                link = GuestPtr<uint16_t>::of(person->nextHere);
                continue;
            }
            int place = 0;
            while (count > 0)
            {
                if (person->index < list[place])
                {
                    for (int k = count; k > place; --k)
                        list[k] = list[k - 1];
                    break;
                }
                ++place;
                if (!(place < count))
                    break;
            }
            list[place] = person->index;
            ++count;
            link = GuestPtr<uint16_t>::of(person->nextHere);
        }
        // Each road shape has four corner numbers; by corner, its x and z offsets and its heading number (the headings
        // are the table the building people use by facing).
        const GuestPtr<uint32_t> shapeCorners{globals::kRoadShapeCorners}, cornerHeading{globals::kRoadCornerHeadings};
        const GuestPtr<float> cornerX{globals::kRoadCornerX}, cornerZ{globals::kRoadCornerZ}, headings{globals::kFacingHeadings};
        for (int i = 0; i < count && i < 4; ++i)
        {
            const GuestPtr<MapPerson> person = people + list[i];
            const uint32_t corner = shapeCorners[4 * static_cast<int32_t>(obj->roadShape) + i];
            const ps2f px = x + ps2f(cornerX[static_cast<int32_t>(corner)]);
            person->x = px;
            position->x = static_cast<float>(px);
            const ps2f pz = z + ps2f(cornerZ[static_cast<int32_t>(corner)]);
            person->z = pz;
            position->z = static_cast<float>(pz);
            const ps2f py = Map_SampleHeight(city->map, person->x, person->z);
            person->y = py;
            position->y = static_cast<float>(py);
            const float heading = headings[static_cast<int32_t>(cornerHeading[static_cast<int32_t>(corner)])];
            person->heading = heading;
            position->w = heading;
            *colour = *GuestPtr<Vec4>{globals::kDefaultColour};
            BldgType_PersonLight(btype, colour, person, city);
            drawPerson(classOf(person), city, person, colour.address, mode, position.address, 8);
        }
    }

    GuestPtr<BuildingType> BldgRoad_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag, {globals::kBldgRoadVtable});
    }

    // ---- leveled ground

    GuestPtr<BuildingType> BldgLeveled_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        constructBuildingType(btype, record, id, kBaseCtor, globals::kBldgLeveledVtable);
        btype.as<LeveledType>()->mesh = record->builtMesh;
        return btype;
    }

    // Leveled ground: the type's mesh, when the object's flag 1 is set.
    void BldgLeveled_Draw(GuestPtr<BuildingType> btype, int facing, GuestPtr<CityScene>, GuestPtr<MapObject> obj,
                          GuestPtr<uint32_t>, int mode, ps2f x, ps2f y, ps2f z)
    {
        if ((obj->flags & object_flag::kHighlight) == 0)
            return;
        const GuestPtr<Vec4> matrix = facingMatrix(static_cast<uint32_t>(facing));
        matrix[3].x = x;
        matrix[3].y = y;
        matrix[3].z = z;
        Instance_DrawMesh(globals::cityPartsModel.get(), matrix, GuestPtr<Vec4>{globals::kDefaultColour},
                          btype.as<LeveledType>()->mesh, mode);
    }

    // Whether leveled ground can go on an area of `size` at (x, z): the ring around it is counted per side, how
    // many of the `size` tiles along each side carry an object of a type with flag 2, with flag 0x40, and
    // that are not roads (type 3). Sides that are full count; which sides are needed depends on how long applicants
    // have waited (CityMap.applicantWait): below 2 two sides of flag 2 or 0x40 (and with `needsFlag2`, one of flag 2), 2 the same
    // or one of flag 2 with another not road, above that any two sides of the three kinds with one of flag 2 or 0x40.
    int BldgLeveled_CheckArea(GuestPtr<BuildingType>, GuestPtr<CityScene> city, int x, int z, int size, int needsFlag2)
    {
        int stop[4] = {}, flag2[4] = {}, notRoad[4] = {};
        for (int i = 0; i < size; ++i)
        {
            const GuestPtr<MapObject> beside[4] = {
                Map_GetTileObject(city->map, x + i, z - 1), Map_GetTileObject(city->map, x + size, z + i),
                Map_GetTileObject(city->map, x + i, z + size), Map_GetTileObject(city->map, x - 1, z + i)};
            for (int side = 0; side < 4; ++side)
            {
                const uint16_t flags = typeOf(beside[side])->flags;
                if ((flags & type_flag::kWalkable) != 0)
                    ++flag2[side];
                if ((flags & type_flag::kPeopleInside) != 0)
                    ++stop[side];
                if (beside[side]->type != types::kLeveledLand)
                    ++notRoad[side];
            }
        }
        int fullFlag2 = 0, fullStop = 0, fullNotRoad = 0;
        for (int side = 0; side < 4; ++side)
        {
            if (size <= flag2[side])
                ++fullFlag2;
            if (size <= stop[side])
                ++fullStop;
            if (size <= notRoad[side])
                ++fullNotRoad;
        }
        const int mode = city->map->applicantWait;
        if (mode < 2)
        {
            if (needsFlag2 == 0 || fullFlag2 != 0)
                return fullFlag2 + fullStop > 1 ? 1 : 0;
            return 0;
        }
        if (mode == 2)
            return (fullFlag2 + fullStop > 1 || (fullFlag2 != 0 && fullFlag2 + fullNotRoad > 1)) ? 1 : 0;
        return (fullStop + fullFlag2 != 0 && fullFlag2 + fullNotRoad + fullStop > 1) ? 1 : 0;
    }

    // Leveled ground: openSize (the side of the open square of leveled land from here) takes the smallest of the
    // neighbours' (x + 1, z), (x + 1, z + 1) and (x, z + 1) that are leveled ground at the same height (else 0), plus
    // one while the object has no flag 1. The ground settles (lowered ground to 0.05), and every waiting applicant
    // (state 2) whose home would fit (its size within that word, CheckArea and Map_CanPlace) gets the area
    // highlighted and its state 3 with this tile. The minimap shows it (colour 4).
    int BldgLeveled_Tick(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        port::GuestFrame<0xC0> frame; // the original's frame; the applicant cursor sits at +0xBC
        const int x = xOf(obj->tile), z = zOf(obj->tile);
        const ps2f ground = Map_GetTileHeightWord(city->map, obj->tile);
        const uint16_t flags = obj->flags;
        const GuestPtr<MapObject> neighbour[3] = {Map_GetTileObject(city->map, x + 1, z), Map_GetTileObject(city->map, x + 1, z + 1),
                                                  Map_GetTileObject(city->map, x, z + 1)};
        const ps2f heightAt[3] = {Map_GetHeightAt(city->map, x + 1, z), Map_GetHeightAt(city->map, x + 1, z + 1), Map_GetHeightAt(city->map, x, z + 1)};
        int32_t word[3];
        for (int k = 0; k < 3; ++k)
        {
            const bool open = neighbour[k]->type == types::kLeveledLand && (neighbour[k]->flags & object_flag::kHighlight) == 0;
            word[k] = open && heightAt[k] == ground ? neighbour[k]->openSize : 0;
        }
        int32_t least = word[0] < word[1] ? (word[2] <= word[0] ? word[2] : word[0]) : (word[2] <= word[1] ? word[2] : word[1]);
        obj->openSize = least + ((flags & object_flag::kHighlight) == 0 ? 1 : 0);
        const ps2f height = settledHeight(ground, ps2f(0.05f));
        if (height != ground)
            Map_SetTileHeight(city->map, obj->tile, height);
        const GuestPtr<uint32_t> cursor{frame.ptr().address + 0xBCu};
        *cursor = 0;
        for (uint32_t applicant = static_cast<uint32_t>(Applicants_FindFrom(city->applicants, cursor, 2)); applicant != 0;
             applicant = static_cast<uint32_t>(Applicants_FindFrom(city->applicants, cursor, 2)))
        {
            const uint32_t family = GuestPtr<ApplicantEntry>{applicant}->family;
            const GuestPtr<BuildingType> home{globals::buildingTypeAddress(static_cast<uint16_t>(Family_GetTypeIndex(static_cast<int>(family))))};
            const uint32_t claim = static_cast<uint32_t>(obj->openSize);
            if (!(home->size <= claim))
                continue;
            if (BldgLeveled_CheckArea(btype, city, x, z, home->size, home->flags & type_flag::kEntrance) == 0)
                continue;
            if (Map_CanPlace(city->map, static_cast<int>(family), GuestPtr<ApplicantEntry>{applicant}->type, x, z) == 0)
                continue;
            Map_HighlightArea(city->map, x, z, home->size);
            GuestPtr<ApplicantEntry>{applicant}->state = 3;
            GuestPtr<ApplicantEntry>{applicant}->tile = obj->tile;
        }
        Minimap_Plot(city->minimap, obj->tile, btype->size, 4, 0);
        return 0;
    }

    GuestPtr<BuildingType> BldgLeveled_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag, {globals::kBldgLeveledVtable});
    }

    // ---- wasteland

    GuestPtr<BuildingType> BldgWasteland_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        return constructBuildingType(btype, record, id, kBaseCtor, globals::kBldgWastelandVtable);
    }

    // Wasteland plots get a random look, kept in the bytes other buildings use for their claim.
    void BldgWasteland_InitRecord(GuestPtr<BuildingType>, GuestPtr<MapObject> obj)
    {
        const auto random = [] { return static_cast<int32_t>(Random_Next()); };
        obj->look[0] = static_cast<uint8_t>(random());
        obj->look[1] = static_cast<uint8_t>(random());
        obj->look[2] = static_cast<uint8_t>(random() % 4);
        obj->look[3] = 0;
        obj->look[4] = 0;
        obj->look[5] = static_cast<uint8_t>(random() % 3);
        obj->look[6] = static_cast<uint8_t>(random() % 10);
    }

    // Wasteland: one of the weed and rock meshes (row look[4] - 1, column look[5]) under one of the four facings'
    // matrices (look[2]), nudged by look[0] and look[1] / 400 (see mm_BldgWasteland_InitRecord). Nothing while look[4]
    // is 0.
    void BldgWasteland_Draw(GuestPtr<BuildingType>, int, GuestPtr<CityScene>, GuestPtr<MapObject> obj, GuestPtr<uint32_t>, int mode,
                            ps2f x, ps2f y, ps2f z)
    {
        if (obj->look[4] == 0)
            return;
        facingMatrix(obj->look[2])[3].x = x + fromInt(obj->look[0]) / ps2f(400.0f);
        facingMatrix(obj->look[2])[3].y = y;
        facingMatrix(obj->look[2])[3].z = z + fromInt(obj->look[1]) / ps2f(400.0f);
        Instance_DrawMesh(globals::wastelandModel.get(), facingMatrix(obj->look[2]), GuestPtr<Vec4>{globals::kDefaultColour},
                          obj->look[5] + (obj->look[4] - 1) * 3, mode);
    }

    // A straight road within three blocks of (x, z), searching outwards. Each direction is given up at the
    // first walkable block that is not straight road, and the search of a ring stops at the first direction
    // given up. Returns 1 with the direction in `spot`.
    int BldgWasteland_FindSpot(GuestPtr<BuildingType>, GuestPtr<CityScene> city, int, uint32_t x, uint32_t z, GuestPtr<uint32_t> spot)
    {
        const int bx = static_cast<int>(x & 0xFFFEu), bz = static_cast<int>(z & 0xFFFEu);
        uint32_t open = 0xF;
        for (int ring = 0; ring < 4; ++ring)
            for (int dir = 0; dir < 4; ++dir)
            {
                const uint32_t bit = 1u << dir;
                if ((open & bit) == 0)
                    break;
                const int tx = bx + ring * blockStepX(dir), tz = bz + ring * blockStepZ(dir);
                if (Map_TileWalkable(city->map, tx, tz) == 0)
                    continue;
                if (isStraightRoad(Map_GetTileObject(city->map, tx, tz)->roadShape))
                {
                    *spot = static_cast<uint32_t>(dir);
                    return 1;
                }
                open &= ~bit;
            }
        return 0;
    }

    // Wasteland each tick. A marked one (weeds, look[4]) loses its mark unless both triangles of its tile face straight
    // up within 0.96 (normals towards -y, as y points down; VU0 cross products of the corner edges). The tile and its
    // four neighbours under the water (deeper than waterLevel) are counted: all five plot colour 0 on the minimap, some
    // 8. With none, dry land, a roll of 6..10 out of 32 by a straight road (mm_BldgWasteland_FindSpot) whose block is
    // walkable or leveled ground (tile flags 0x10, 8) levels this tile (a type 3 object, leveled land), and the colour
    // goes by the mark: 0 gives 1, 1, 3 and 7 up give 2, the others 6. Returns 0.
    int BldgWasteland_Tick(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        port::GuestFrame<0x120> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<ps2f> corners{sp + 0x70u};
        const GuestPtr<uint32_t> spot{sp + 0x11Cu};
        const int x = xOf(obj->tile), z = zOf(obj->tile);
        Map_GetTileVertex(city->map, obj->tile, corners);
        if (obj->look[4] != 0)
        {
            using namespace vu0;
            Map_GetTileVertex(city->map, obj->tile, corners);
            const ps2f half = 0.5f, centre = 64.0f;
            const ps2f cx = half + (fromInt(x) - centre);
            const ps2f cz = (fromInt(128 - z) - centre) - half;
            const ps2f left = cx - half, right = half + cx, near = half + cz, far = cz - half;
            const auto corner = [&](ps2f px, int i, ps2f pz) {
                return _mm_setr_ps(static_cast<float>(px), static_cast<float>(corners[i]), static_cast<float>(pz), 1.0f);
            };
            const __m128 a = corner(left, 0, near), b = corner(right, 1, near), c = corner(right, 2, far), d = corner(left, 3, far);
            const auto difference = [](__m128 to, __m128 from) {
                vf(4) = to;
                vf(5) = from;
                set(vf(4), sub(vf(4), vf(5)), XYZW);
                return vf(4);
            };
            const auto normal = [](__m128 u, __m128 v) {
                vf(1) = u;
                vf(2) = v;
                set(acc(), mul(yzx(vf(1)), zxy(vf(2))), XYZ);
                set(vf(3), sub(acc(), mul(yzx(vf(2)), zxy(vf(1)))), XYZ);
                set(vf(4), mul(vf(3), vf(3)), XYZW);
                set(vf(4), add(vf(4), lane(vf(4), 1)), X);
                set(vf(4), add(vf(4), lane(vf(4), 2)), X);
                q() = rsqrt(vu0::x(vf(4)));
                set(vf(4), mul(vf(3), _mm_set1_ps(q())), XYZ);
                return ps2f(vu0::x(lane(vf(4), 1)));
            };
            const __m128 ab = difference(a, b), cb = difference(c, b), cd = difference(c, d);
            const ps2f firstY = normal(ab, cb);
            const ps2f secondY = normal(cb, cd);
            const ps2f steep = -0.96f;
            if (!(firstY <= steep) || !(secondY <= steep))
                obj->look[4] = 0;
        }

        Map_GetTileHeightWord(city->map, obj->tile);
        int wet = 0;
        const auto count = [&](ps2f height) {
            if (!(height <= ps2f(city->waterLevel)))
                ++wet;
        };
        count(Map_GetTileHeightWord(city->map, obj->tile));
        count(Map_GetHeightAt(city->map, x + 1, z));
        count(Map_GetHeightAt(city->map, x - 1, z));
        count(Map_GetHeightAt(city->map, x, z + 1));
        count(Map_GetHeightAt(city->map, x, z - 1));
        int colour = 0;
        if (wet != 5)
        {
            colour = 8;
            if (wet == 0)
            {
                const int roll = static_cast<int32_t>(Random_Next()) & 0x1F;
                if (roll >= 6 && roll < 11 && BldgWasteland_FindSpot(btype, city, static_cast<int>(obj.address), static_cast<uint32_t>(x),
                                                                     static_cast<uint32_t>(z), spot) != 0)
                {
                    const int sx = x + port::load<int32_t>(globals::kWastelandStepX + 4u * *spot);
                    const int sz = z + port::load<int32_t>(globals::kWastelandStepZ + 4u * *spot);
                    if (Map_TileWalkable(city->map, sx, sz) != 0 || Map_TileIsLeveled(city->map, sx, sz) != 0)
                        Map_PlaceObject(city->map, 0, 3, x, z, city);
                }
                const uint8_t mark = obj->look[4];
                colour = mark == 1 || mark == 3 || mark >= 7 ? 2 : (mark != 0 ? 6 : 1);
            }
        }
        Minimap_Plot(city->minimap, obj->tile, btype->size, colour, 0);
        return 0;
    }

    GuestPtr<BuildingType> BldgWasteland_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag, {globals::kBldgWastelandVtable});
    }

    // ---- keep out signs

    GuestPtr<BuildingType> BldgKeepOut_ctor(GuestPtr<BuildingType> btype, GuestPtr<BuildingRecord> record, int id)
    {
        return constructBuildingType(btype, record, id, kBaseCtor, globals::kBldgKeepOutVtable);
    }

    // Keep-out parts face into the map from the edge they stand on (facing 1 at x 2, 2 at z 2, 3 at x 125, else 0). On
    // low ground (tile height 0.8 or less) the type's built mesh; otherwise its stage mesh, at the water level.
    void BldgKeepOut_Draw(GuestPtr<BuildingType> btype, int, GuestPtr<CityScene> city, GuestPtr<MapObject> obj,
                          GuestPtr<uint32_t>, int mode, ps2f x, ps2f y, ps2f z)
    {
        const int tileX = obj->tile % 128, tileZ = obj->tile / 128;
        const uint32_t facing = tileX == 2 ? 1u : tileZ == 2 ? 2u : tileX == 125 ? 3u : 0u;
        const GuestPtr<Vec4> matrix = facingMatrix(facing);
        matrix[3].x = x;
        matrix[3].y = y;
        matrix[3].z = z;
        if (Map_GetTileHeightWord(city->map, obj->tile) <= ps2f(0.8f))
        {
            Instance_DrawMesh(globals::propsModel.get(), matrix, GuestPtr<Vec4>{globals::kDefaultColour}, btype->builtMesh, mode);
            return;
        }
        matrix[3].y = city->waterLevel;
        Instance_DrawMesh(globals::propsModel.get(), matrix, GuestPtr<Vec4>{globals::kDefaultColour}, btype->stageMesh, mode);
    }

    GuestPtr<BuildingType> BldgKeepOut_dtor(GuestPtr<BuildingType> btype, int16_t deleteFlag)
    {
        return destroyBuildingType(btype, deleteFlag, {globals::kBldgKeepOutVtable});
    }

    PORT_FN(BldgType_BaseCtor);
    PORT_FN(BldgType_Create);
    PORT_FN(BldgType_DeleteAll);
    PORT_FN(BldgType_FindEntrance);
    PORT_FN(BldgType_BuildingBeyondSide);
    PORT_FN(BldgType_CallAll);
    PORT_FN(BldgType_PersonLight);
    PORT_FN(BldgType_DrawPeople);
    PORT_FN(BldgType_InitRecord);
    PORT_FN(BldgType_Tick);
    PORT_FN(BldgType_Draw);
    PORT_FN(BldgType_GroundTexture);
    PORT_FN(BldgType_AcceptsOn);
    PORT_FN(BldgType_FloorBelow);
    PORT_FN(BldgType_NearestHit);
    PORT_FN(BldgType_Animate);
    PORT_FN(BldgType_IsOpenAt);
    PORT_FN(BldgType_IsMyHome);
    PORT_FN(BldgType_GetPostName);
    PORT_FN(BldgType_RayHit);
    PORT_FN(BldgType_LightAt);
    PORT_FN(BldgType_DrawPerson);
    PORT_FN(BldgType_LoadAll);
    PORT_FN(BldgType_BaseDtor);
    PORT_FN(Building_GetFootprint);
    PORT_FN(Bldg_ctor);
    PORT_FN(Bldg_Tick);
    PORT_FN(Bldg_FloorBelow);
    PORT_FN(Bldg_NearestHit);
    PORT_FN(Bldg_IsOpen);
    PORT_FN(Bldg_InitRecordBase);
    PORT_FN(Bldg_InitRecord);
    PORT_FN(Bldg_RayHit);
    PORT_FN(Bldg_DrawPeople);
    PORT_FN(Bldg_dtor);
    PORT_FN(BldgBusiness_ctor);
    PORT_FN(BldgBusiness_Draw);
    PORT_FN(BldgBusiness_dtor);
    PORT_FN(BldgHousing_ctor);
    PORT_FN(BldgHousing_Tick);
    PORT_FN(BldgHousing_Draw);
    PORT_FN(BldgHousing_UnitAt);
    PORT_FN(BldgHousing_CountUnits);
    PORT_FN(BldgHousing_InitRecord);
    PORT_FN(BldgHousing_FloorBelow);
    PORT_FN(BldgHousing_NearestHit);
    PORT_FN(BldgHousing_dtor);
    PORT_FN(BldgOffice_ctor);
    PORT_FN(BldgOffice_Tick);
    PORT_FN(BldgOffice_Draw);
    PORT_FN(BldgOffice_FloorBelow);
    PORT_FN(BldgOffice_NearestHit);
    PORT_FN(BldgOffice_dtor);
    PORT_FN(BldgMyHome_ctor);
    PORT_FN(BldgMyHome_Tick);
    PORT_FN(BldgMyHome_dtor);
    PORT_FN(BldgSmallGoods_ctor);
    PORT_FN(BldgSmallGoods_FloorBelow);
    PORT_FN(BldgSmallGoods_NearestHit);
    PORT_FN(BldgSmallGoods_Draw);
    PORT_FN(BldgSmallGoods_Tick);
    PORT_FN(BldgSmallGoods_dtor);
    PORT_FN(BldgPort_ctor);
    PORT_FN(BldgPort_Tick);
    PORT_FN(BldgPort_Draw);
    PORT_FN(BldgPort_FloorBelow);
    PORT_FN(BldgPort_NearestHit);
    PORT_FN(BldgPort_dtor);
    PORT_FN(BldgAmusementPark_ctor);
    PORT_FN(BldgAmusementPark_Draw);
    PORT_FN(BldgAmusementPark_DrawAnim);
    PORT_FN(BldgAmusementPark_dtor);
    PORT_FN(BldgRanch_ctor);
    PORT_FN(BldgRanch_DrawAnim);
    PORT_FN(BldgRanch_Draw);
    PORT_FN(BldgRanch_dtor);
    PORT_FN(BldgPigFarm_ctor);
    PORT_FN(BldgPigFarm_Draw);
    PORT_FN(BldgPigFarm_dtor);
    PORT_FN(BldgField_ctor);
    PORT_FN(BldgField_Tick);
    PORT_FN(BldgField_GroundTexture);
    PORT_FN(BldgField_DrawPeople);
    PORT_FN(BldgField_Draw);
    PORT_FN(BldgField_dtor);
    PORT_FN(BldgRoad_ctor);
    PORT_FN(BldgRoad_FindNeighbours);
    PORT_FN(BldgRoad_Draw);
    PORT_FN(BldgRoad_Tick);
    PORT_FN(BldgRoad_GroundTexture);
    PORT_FN(BldgRoad_InitRecord);
    PORT_FN(BldgRoad_DrawPeople);
    PORT_FN(BldgRoad_dtor);
    PORT_FN(BldgLeveled_ctor);
    PORT_FN(BldgLeveled_Draw);
    PORT_FN(BldgLeveled_CheckArea);
    PORT_FN(BldgLeveled_Tick);
    PORT_FN(BldgLeveled_dtor);
    PORT_FN(BldgWasteland_ctor);
    PORT_FN(BldgWasteland_InitRecord);
    PORT_FN(BldgWasteland_Draw);
    PORT_FN(BldgWasteland_FindSpot);
    PORT_FN(BldgWasteland_Tick);
    PORT_FN(BldgWasteland_dtor);
    PORT_FN(BldgKeepOut_ctor);
    PORT_FN(BldgKeepOut_Draw);
    PORT_FN(BldgKeepOut_dtor);
}
