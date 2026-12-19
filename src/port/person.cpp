// The people of the city: the character classes (CHARTYPE.BIN), each person's update, the path through the road blocks, the
// schedules that say where a person goes at which hour, and the drawing.

#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <bit>
#include <cmath>
#include <cstddef>

namespace mm
{
    // ---- character types: the class every character kind derives from, and the 25 slots of people turned to the player

    // A character type from its CHARTYPE.BIN record.
    GuestPtr<CharClass> CharType_ctor(GuestPtr<CharClass> cls, GuestPtr<CharTypeRecord> record)
    {
        const auto part = [](uint8_t index) { return GuestPtr<void>{port::load<uint32_t>(globals::kCharParts + 4u * index)}; };
        cls->vtable = globals::kCharTypeVtable;
        cls->parts[0] = part(record->parts[0]);
        cls->parts[1] = part(record->parts[1]);
        cls->parts[2] = part(record->parts[2]);
        cls->parts[3] = part(record->part3);
        for (int i = 0; i < 3; ++i)
            cls->restartFrames[i] = record->restartFrames[i];
        cls->voice = record->voice;
        cls->flags = record->flags;
        cls->traits = record->traits;
        return cls;
    }

    // Counts down the 25 character type slot timers and frees a slot (6000) when its time is up.
    void CharType_TickSlots()
    {
        for (uint32_t i = 0; i < 25; ++i)
        {
            const uint32_t timer = globals::kCharTypeTimers + 4u * i;
            if (port::load<int32_t>(timer) != 0)
                port::store<int32_t>(timer, port::load<int32_t>(timer) - 1);
            if (port::load<int32_t>(timer) == 0)
                port::store<int32_t>(globals::kCharTypeSlots + 4u * i, kNoPerson);
        }
    }

    // Frees all 25 character type slots.
    void CharType_ClearSlots()
    {
        for (uint32_t i = 0; i < 25; ++i)
        {
            port::store<int32_t>(globals::kCharTypeSlots + 4u * i, kNoPerson);
            port::store<int32_t>(globals::kCharTypeTimers + 4u * i, 0);
        }
    }

    void CharType_Draw(GuestPtr<CharClass>) {}

    void CharType_DrawAt(GuestPtr<CharClass>) {}

    void CharType_Slot18(GuestPtr<CharClass>) {}

    int CharType_Update(GuestPtr<CharClass>) { return 0; }

    // Reads DATA\BIN\CHARTYPE.BIN (24-byte records) and builds one character class object per record: kind 0 a plain type
    // (0x24 bytes), 1 a person (0x28 bytes), 2 a vehicle (0x24 bytes); the table at 0x1BDA3C holds the objects and 0x1BDA40
    // their number. A record of any other kind repeats the previous object (the compiler left the last one in a register).
    void CharType_LoadAll()
    {
        Schedule_Load();
        port::GuestLocal<GameFile> file;
        port::GuestLocal<uint32_t> size;
        File_ctor(file, 0);
        const uint32_t data = static_cast<uint32_t>(File_LoadWhole(file, GuestPtr<char>{globals::kPathCharTypeBin},
                                                                   GuestPtr<int32_t>{size.ptr().address}));
        const uint32_t count = *size / 0x18u;
        globals::charClassCount.set(count);
        const uint32_t table = sdk::mw_NewArray(count << 2);
        globals::charClassTable.set(table);
        uint32_t cls = port::guestS2();
        for (int32_t i = 0; i < static_cast<int32_t>(globals::charClassCount.get()); ++i)
        {
            const GuestPtr<CharTypeRecord> record = GuestPtr<CharTypeRecord>{data} + i;
            const uint8_t kind = record->kind;
            if (kind == 2)
            {
                const uint32_t memory = sdk::operator_new(0x24u);
                cls = memory != 0u ? Vehicle_ctor(GuestPtr<CharClass>{memory}, record).address : 0u;
            }
            else if (kind == 1)
            {
                const uint32_t memory = sdk::operator_new(0x28u);
                cls = memory != 0u ? Person_ctor(GuestPtr<PersonClass>{memory}, record).address : 0u;
            }
            else if (kind == 0)
            {
                const uint32_t memory = sdk::operator_new(0x24u);
                cls = memory != 0u ? CharType_ctor(GuestPtr<CharClass>{memory}, record).address : 0u;
            }
            port::store<uint32_t>(globals::charClassTable.get() + 4u * static_cast<uint32_t>(i), cls);
        }
        if (data != 0u)
            sdk::free(data);
        CharType_ClearSlots();
        File_dtor(file, -1);
    }

    // The vtable goes back to the base class's before the object is deleted.
    GuestPtr<CharClass> CharType_dtor(GuestPtr<CharClass> cls, int16_t deleteFlag)
    {
        if (cls)
        {
            cls->vtable = globals::kCharTypeVtable;
            if (0 < deleteFlag)
                sdk::operator_delete(cls.address);
        }
        return cls;
    }

    // ---- people

    // The person type adds its walking speed (the record's, in millionths).
    GuestPtr<PersonClass> Person_ctor(GuestPtr<PersonClass> cls, GuestPtr<CharTypeRecord> record)
    {
        CharType_ctor(GuestPtr<CharClass>::of(cls->base), record);
        cls->base.vtable = globals::kPersonVtable;
        cls->walkSpeed = fromInt(record->walkSpeed) / ps2f(1000000.0f);
        return cls;
    }

    // Turns a person's model to face the player. The direction from the person to the player (or, when
    // the model's matrix faces away from the player, the way its first node faces already), blended 9:1 with
    // the direction its slot keeps from before, becomes the rotation of nodes 0 and 3 of the model part chosen
    // by flags & 3 (part 3 when that is 0 and the family's bit 0 is clear). The person's slot (timer 2) keeps
    // the new direction; a person without a slot claims every free one, as in the original. The original's
    // frame is reserved whole and its vectors and matrices kept at their offsets.
    void Person_TurnToPlayer(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        using namespace vu0;
        port::GuestFrame<0xF0> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> direction{sp + 0x40u}, facing{sp + 0x50u}, playerMatrix{sp + 0x60u}, turn{sp + 0xA0u}, dot{sp + 0xE0u};
        const int pose = static_cast<int16_t>(person->flags) & person_flag::kLook;
        const int part = (pose != 0 || (person->family & 1u) != 0) ? pose : 3;
        const GuestPtr<A3DObject> model{cls->parts[part].address};
        Player_GetMatrix(city->player, playerMatrix);
        *direction = *GuestPtr<Vec4>{globals::kOriginPoint};
        direction->x = playerMatrix[3].x - person->x;
        direction->z = playerMatrix[3].z - person->z;
        Vec3_Normalize(direction, direction);
        *facing = *GuestPtr<Vec4>{globals::kOriginPoint};
        facing->x = model->matrix[0].z;
        facing->z = -model->matrix[0].x;
        vf(4) = load(direction);
        vf(5) = load(facing);
        set(vf(4), mul(vf(4), vf(5)), XYZ);
        set(vf(4), add(vf(4), lane(vf(4), 1)), X);
        set(vf(4), add(vf(4), lane(vf(4), 2)), X);
        store(dot, vf(4));
        const auto root = [&] { return modelNode(model, 0); }; // read again for each use, as in the original
        if (dot->x < ps2f(0.0f))
        {
            direction->x = root()->slot.matrix[0].z;
            direction->z = -root()->slot.matrix[0].x;
            Vec3_Normalize(direction, direction);
        }
        const auto slotPerson = [](int i) { return GuestPtr<int32_t>{globals::kCharTypeSlots + 4u * static_cast<uint32_t>(i)}; };
        const auto slotTimer = [](int i) { return GuestPtr<int32_t>{globals::kCharTypeTimers + 4u * static_cast<uint32_t>(i)}; };
        const auto slotFacing = [](int i) { return GuestPtr<Vec4>{globals::kCharTypeFacings + 0x10u * static_cast<uint32_t>(i)}; };
        int slot = -1;
        for (int i = 0; i < 25; ++i)
            if (*slotPerson(i) == person->index)
            {
                slot = i;
                break;
            }
        if (slot != -1)
        {
            const ps2f keep = 0.9f, take = 0.1f;
            direction->x = keep * slotFacing(slot)->x + take * direction->x;
            direction->z = keep * slotFacing(slot)->z + take * direction->z;
            Vec3_Normalize(direction, direction);
        }
        Mat4_Copy(turn, GuestPtr<Vec4>{globals::kIdentityMatrix});
        const ps2f dz = -direction->z;
        turn[0].x = dz;
        turn[0].z = direction->x;
        turn[2].x = -direction->x;
        turn[2].z = dz;
        for (int row = 0; row < 3; ++row) // the turn into nodes 0 and 3's world matrices
            worldMatrix(modelNode(model, 0))[row] = turn[row];
        for (int row = 0; row < 3; ++row)
            worldMatrix(modelNode(model, 3))[row] = turn[row];
        const int index = person->index;
        if (slot != -1)
        {
            *slotPerson(slot) = index;
            *slotTimer(slot) = 2;
            *slotFacing(slot) = *direction;
            return;
        }
        for (int i = 0; i < 25; ++i)
        {
            if (*slotTimer(i) != 0)
                continue;
            *slotPerson(i) = index;
            *slotTimer(i) = 2;
            *slotFacing(i) = *direction;
        }
    }

    // The nearest building (city-block distance from (x, z), within the list's own range at 0x1B0D30)
    // of tile list `list` whose family lives in the city, other than skipA and skipB. Mode 0 also wants
    // room for visitors (headingHere below the type's maxVisitors), mode 1 room for occupants (occupants below the capacity).
    // Ties go to the later entry. Returns 0x3F80 when none qualifies.
    int16_t Person_FindBuildingInList(GuestPtr<CityScene> city, int list, int x, int z, int mode, int16_t skipA, int16_t skipB)
    {
        uint16_t best = kNoObject;
        int bestDistance = port::load<uint16_t>(globals::kBuildingListRanges + 2u * static_cast<uint32_t>(list));
        port::GuestLocal<uint32_t> count;
        const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, count);
        for (int i = 0; i < static_cast<int>(*count); ++i)
        {
            const uint16_t id = items[i];
            if (id == static_cast<uint16_t>(skipA) || id == static_cast<uint16_t>(skipB))
                continue;
            const GuestPtr<MapObject> obj = Map_GetRecord(city->map, id);
            if (Family_InCity(obj->family) == 0)
                continue;
            const GuestPtr<BuildingType> btype = typeOf(obj);
            if (mode == 0 && obj->headingHere >= btype->maxVisitors)
                continue;
            if (mode == 1 && obj->occupants >= btype->capacity)
                continue;
            const int distance = sdk::abs(xOf(obj->tile) - x) + sdk::abs(zOf(obj->tile) - z);
            if (distance <= bestDistance)
            {
                best = items[i];
                bestDistance = distance;
            }
        }
        return static_cast<int16_t>(best);
    }

    // A person without a target of its own (none, or home) picks the school nearest home from the tile list for
    // its schedule: daycare, primary school, junior high or high school, else university. The chosen school counts one more
    // visitor (headingHere). Returns the target.
    uint16_t Person_TargetSchool(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        if (person->target != kNoObject && person->target != person->home)
            return person->target;
        const GuestPtr<MapObject> home = Map_GetRecord(city->map, person->home);
        int list = tile_list::kUniversities;
        switch (person->schedState)
        {
        case schedule::kDaycare: list = tile_list::kDaycare; break;
        case schedule::kPrimarySchool: list = tile_list::kPrimarySchools; break;
        case schedule::kJuniorHigh: list = tile_list::kJuniorHighs; break;
        case schedule::kHighSchool: list = tile_list::kHighSchools; break;
        default: break;
        }
        person->target = static_cast<uint16_t>(
            Person_FindBuildingInList(city, list, xOf(home->tile), zOf(home->tile), 0, static_cast<int16_t>(person->home), kNoObject));
        if (person->target != kNoObject)
        {
            const GuestPtr<MapObject> target = Map_GetRecord(city->map, person->target);
            ++target->headingHere;
        }
        return person->target;
    }

    // A farmer's field, kept in its target field. The current one stands while it is a field (type flag 0x80) of
    // the person's family with its claim meter below 120. Otherwise, around home (the farm; 24 offsets, 0x1B0C50 and
    // 0x1B0CB0): a field of the family with the meter below 60 is taken, or, where the four tiles of the block (0x1B0D10
    // and 0x1B0D20) are ground, wasteland or type 10 lying flat (corners within 0.05), a new field of the farm type's
    // field type is placed. Failing all, home. Returns the field.
    uint32_t Person_TargetField(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        const auto homeOfFamily = [&](GuestPtr<MapObject> obj, int meterBelow) {
            return (typeOf(obj)->flags & type_flag::kField) != 0 &&
                   obj->family == person->family && obj->claimMeter < meterBelow;
        };
        if (person->target != kNoObject && person->target != person->home &&
            homeOfFamily(Map_GetRecord(city->map, person->target), 120))
            return person->target;

        port::GuestFrame<0xD0> frame;
        const GuestPtr<ps2f> corners{frame.ptr().address + 0xC0u};
        const GuestPtr<MapObject> home = Map_GetRecord(city->map, person->home);
        const GuestPtr<BuildingType> homeType = typeOf(home);
        const int x = xOf(home->tile), z = zOf(home->tile);
        for (int i = 0; i < 24; ++i)
        {
            const int bx = x + port::load<int32_t>(globals::kFieldBlockStepX + 4u * i);
            const int bz = z + port::load<int32_t>(globals::kFieldBlockStepZ + 4u * i);
            const GuestPtr<MapObject> here = Map_GetTileObject(city->map, bx, bz);
            if (homeOfFamily(here, 60))
            {
                person->target = here->id;
                return here->id;
            }
            bool open = true;
            for (int k = 0; k < 4 && open; ++k)
            {
                const int tx = bx + port::load<int32_t>(globals::kFieldTileStepX + 4u * k);
                const int tz = bz + port::load<int32_t>(globals::kFieldTileStepZ + 4u * k);
                const uint16_t type = Map_GetTileObject(city->map, tx, tz)->type;
                if (type != 2 && type != 3 && type != 10)
                {
                    open = false;
                    break;
                }
                Map_GetTileVertexClamped(city->map, tx, tz, corners);
                for (int c = 0; c < 4; ++c)
                    if (!(corners[c] <= ps2f(0.05f)))
                    {
                        open = false;
                        break;
                    }
            }
            if (!open)
                continue;
            const int placed = Map_PlaceObject(city->map, person->family, homeType->fieldType, bx, bz, city);
            if (placed != kNoObject)
            {
                person->target = static_cast<uint16_t>(placed);
                return static_cast<uint32_t>(placed) & 0xFFFFu;
            }
        }
        person->target = person->home;
        return person->home;
    }

    // A resident's tick. The talk status ticks (status), the cooldown runs down, and while the city has
    // flag 4 the introduction calls go on: when the tick count reaches the next call's, the family this resident
    // introduces phones about moving in, provided it can apply, the applicants have room (under 32) and its type
    // phones (callFlags bit 7); each call lowers the city's pending approval, and after four they stop. The wait
    // grows by one tick after every try.
    void Person_TickCounters(GuestPtr<CharClass>, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        TalkStatus_Tick(GuestPtr<uint8_t>::of(person->status));
        if (person->cooldown != 0)
            --person->cooldown;
        if (globals::introCallDue.get() == 0)
            return;
        globals::introCallTick.set(globals::introCallTick.get() + 1);
        if (globals::introCallTick.get() != globals::introCallDue.get())
            return;
        if ((city->flags & city_flag::kPopular) == 0)
        {
            globals::introCallDue.set(0);
            return;
        }
        if (city->applicants->count < 0x20 && Family_CanApply(person->introduces, city) != 0)
        {
            const uint32_t type = port::load<uint32_t>(globals::buildingTypeTable.get() + 4u * static_cast<uint32_t>(Family_GetTypeIndex(person->introduces)));
            if (GuestPtr<BuildingType>{type}->callFlags < 0 && PhoneCall_Post(city->phoneCalls, kNoPerson, person->introduces, 0, 1) != 0)
            {
                globals::introCallCount.set(globals::introCallCount.get() + 1);
                if (globals::introCallCount.get() >= 4)
                {
                    globals::introCallDue.set(0);
                    globals::introCallCount.set(0);
                }
                --city->pendingApproval;
            }
        }
        if (globals::introCallDue.get() != 0)
            globals::introCallDue.set(globals::introCallDue.get() + 1);
    }

    // On every 8th frame (by the person's index), turns the person towards the middle of the building on
    // the tile it walks to and moves it one step along its facing (VU0, the matrix times the step vector): the
    // class's walking speed plus (index & 3) / 2000, times 8, doubled while running (flag 0x80). A person that
    // left `tile` is unlinked from it, unless flag 0x800 holds it there. The heading follows the facing.
    void Person_UpdatePose(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, int, int tile)
    {
        using namespace vu0;
        if ((person->index & 7) != (globals::frameCounter.get() & 7))
            return;
        // Declared in this order, they take the original's slots (entry sp - 0x10 down to - 0x70).
        port::GuestLocal<Vec4> moved;
        port::GuestLocal<Vec4> row3;
        port::GuestLocal<Vec4> row2;
        port::GuestLocal<Vec4> row1;
        port::GuestLocal<Vec4> row0;
        port::GuestLocal<Vec4> position;
        port::GuestLocal<Vec4> facing;
        const GuestPtr<Vec4> matrix = row0.ptr();
        const int walkTile = person->walkTile;
        const GuestPtr<MapObject> obj = Map_GetTileFirstObject(city->map, walkTile);
        const GuestPtr<BuildingType> type{port::load<uint32_t>(globals::buildingTypeTable.get() + 4u * obj->type)};
        const ps2f size = fromInt(type->size);
        facing->w = 1.0f;
        facing->z = (fromInt(128 - (walkTile >> 7)) - ps2f(64.0f)) - size / ps2f(2.0f);
        facing->y = 0.0f;
        facing->x = (fromInt(walkTile & 0x7F) - ps2f(64.0f)) + size / ps2f(2.0f);
        position->w = 1.0f;
        position->z = person->z;
        position->y = 0.0f;
        position->x = person->x;
        vf(4) = load(facing);
        vf(5) = load(position);
        set(vf(4), sub(vf(4), vf(5)), XYZW);
        store(facing, vf(4));
        vf(1) = load(facing);
        set(vf(2), mul(vf(1), vf(1)), XYZW);
        set(vf(2), add(vf(2), lane(vf(2), 1)), X);
        set(vf(2), add(vf(2), lane(vf(2), 2)), X);
        q() = rsqrt(x(vf(2)));
        set(vf(2), mul(vf(1), _mm_set1_ps(q())), XYZ);
        store(facing, vf(2));
        Mat4_Copy(matrix, GuestPtr<Vec4>{globals::kIdentityMatrix});
        const ps2f fz = facing->z, fx = facing->x;
        matrix[0].x = -fz;
        matrix[0].z = fx;
        matrix[2].x = -fx;
        matrix[2].z = -fz;
        const ps2f walkSpeed = GuestPtr<PersonClass>{cls.address}->walkSpeed;
        ps2f step = ps2f(8.0f) * -(walkSpeed + fromInt(person->index & 3) / ps2f(2000.0f));
        if ((person->flags & person_flag::kRuns) != 0)
            step = step * ps2f(2.0f);
        const GuestPtr<Vec4> walkStep{globals::kWalkStep};
        walkStep->z = step;
        for (int row = 0; row < 4; ++row)
            vf(1 + row) = load(matrix + row);
        vf(5) = load(walkStep);
        set(acc(), mul(vf(1), lane(vf(5), 0)), XYZW);
        set(acc(), add(acc(), mul(vf(2), lane(vf(5), 1))), XYZW);
        set(acc(), add(acc(), mul(vf(3), lane(vf(5), 2))), XYZW);
        set(vf(9), add(acc(), mul(vf(4), lane(vf(5), 3))), XYZW);
        store(moved, vf(9));
        person->x = person->x + moved->x;
        person->z = person->z + moved->z;
        if ((person->flags & person_flag::kOffTile) == 0)
        {
            const int x = sdk::fptosi(ps2f(64.0f) + person->x);
            const int z = sdk::fptosi(ps2f(64.0f) - person->z);
            if (tile != x + z * 128)
                Map_UnlinkPersonFromTile(city->map, tile, person->index);
        }
        person->heading = sdk::atan2f(-facing->x, -facing->z);
    }

    // A person's walk each frame. It aims at the middle of the building on the tile it walks to; when
    // following (flag 0x20) someone now on its own tile (the player when it follows no one, kept within 62 of
    // the middle), at that one instead, though as in the original the followed z lands in the aim's y, so only
    // x follows. The aim runs straight along an axis when within 0.01. On road it keeps to a pavement lane by
    // its offset across its two-tile block (0 to 2), heading pi/8 to one side or the other: one way in 0.5 to 1
    // or above 1.875, the other in 1 to 1.5 or below 0.125; in between straight on, unless the tile ahead is
    // taken (mm_Person_ProbeTile), when the quarter it is in decides. It turns by the gap scaled by its
    // distance to the aim (up to 2) over 2 (a gap past pi wrapped as the original does), taking the aim
    // outright when that is within 0.04, else turning by the gap squared over 40 but at least 0.04. It steps
    // the class's walking speed plus (index & 3) / 2000 (twice when running, flag 0x80) along its heading,
    // through the shared step vector, and a person that left `tile` is unlinked from it unless flag 0x800
    // holds it there. The original's frame is reserved whole.
    void Person_Walk(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, GuestPtr<MapObject> obj, int tile)
    {
        using namespace vu0;
        port::GuestFrame<0x150> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> goal{sp + 0x80u}, here{sp + 0x90u}, way{sp + 0xA0u}, playerMatrix{sp + 0xB0u};
        const GuestPtr<Vec4> turn{sp + 0xF0u}, moved{sp + 0x130u}, distance{sp + 0x140u};
        const ps2f pi = 3.1415927f, twoPi = 6.2831855f, halfPi = 1.5707964f;
        const ps2f quarterPi = 0.7853982f, threeQuartersPi = 2.3561945f;
        const ps2f eighthPi = 0.3926991f, threeEighthsPi = 1.1780972f;
        const ps2f fiveEighthsPi = 1.9634955f, sevenEighthsPi = 2.7488937f;
        const ps2f centre = 64.0f, two = 2.0f;

        const GuestPtr<MapObject> target = Map_GetTileFirstObject(city->map, person->walkTile);
        const ps2f size = fromInt(typeOf(target)->size);
        goal->w = 1.0f;
        goal->z = (fromInt(128 - person->walkTile / 128) - centre) - size / two;
        goal->y = 0.0f;
        goal->x = (fromInt(person->walkTile % 128) - centre) + size / two;
        if ((person->flags & person_flag::kHeldByEvent) != 0)
        {
            ps2f fx, fz;
            if (person->follow == kNoPerson)
            {
                Player_GetMatrix(city->player, playerMatrix);
                const ps2f edge = 62.0f;
                const auto clampToMap = [&](ps2f v) {
                    if (v < -edge)
                        return -edge;
                    return v <= edge ? v : edge;
                };
                fx = clampToMap(playerMatrix[3].x);
                fz = clampToMap(playerMatrix[3].z);
            }
            else
            {
                const MapPerson &followed = city->map->people[person->follow];
                fx = followed.x;
                fz = followed.z;
            }
            const int tileZ = sdk::fptosi(centre - fz);
            const int tileX = sdk::fptosi(centre + fx);
            if (Map_GetTileObject(city->map, tileX, tileZ)->tile == obj->tile)
            {
                goal->x = fx;
                goal->y = fz;
            }
        }
        here->w = 1.0f;
        here->z = person->z;
        here->y = 0.0f;
        here->x = person->x;
        vf(4) = load(goal);
        vf(5) = load(here);
        set(vf(4), sub(vf(4), vf(5)), XYZW);
        store(way, vf(4));
        const ps2f nearZero = 0.01f;
        ps2f aim = 0.0f;
        if (way->x < nearZero && !(way->x <= -nearZero))
            aim = way->z <= aim ? aim : -pi;
        else if (way->z < nearZero && !(way->z <= -nearZero))
            aim = way->x <= ps2f(0.0f) ? halfPi : -halfPi;
        else
        {
            Vec3_Normalize(way, way);
            aim = sdk::atan2f(-way->x, -way->z);
        }

        const ps2f offset = 128.0f;
        const ps2f acrossX = sdk::fmodf(offset + person->x, two);
        const ps2f acrossZ = sdk::fmodf(offset + person->z, two);
        const int blocked = Person_ProbeTile(cls, city, person, obj->tile);
        if (Map_TileIndexWalkable(city->map, obj->tile) != 0)
        {
            const auto pavement = [&](ps2f f, ps2f oneSide, ps2f otherSide, ps2f straight) {
                if ((!(f < ps2f(0.5f)) && f <= ps2f(1.0f)) || !(f <= ps2f(1.875f)))
                    return oneSide;
                if ((!(f <= ps2f(1.0f)) && f <= ps2f(1.5f)) || f < ps2f(0.125f))
                    return otherSide;
                if (blocked == 0)
                    return straight;
                if (f < ps2f(0.25f))
                    return otherSide;
                if (f < ps2f(1.0f))
                    return oneSide;
                return f < ps2f(1.75f) ? otherSide : oneSide;
            };
            if (!(aim < -quarterPi) && aim < quarterPi)
                aim = pavement(acrossX, eighthPi, -eighthPi, 0.0f);
            else if (!(aim < -quarterPi) && aim < threeQuartersPi)
                aim = pavement(acrossZ, threeEighthsPi, fiveEighthsPi, halfPi);
            else if (!(aim < -threeQuartersPi) && aim < threeQuartersPi)
                aim = pavement(acrossZ, -threeEighthsPi, -fiveEighthsPi, -halfPi);
            else
                aim = pavement(acrossX, sevenEighthsPi, -sevenEighthsPi, -pi);
        }

        vf(4) = load(goal);
        vf(5) = load(here);
        set(vf(6), sub(vf(5), vf(4)), XYZW);
        set(vf(7), mul(vf(6), vf(6)), XYZ);
        set(vf(8), add(vf(7), lane(vf(7), 1)), X);
        set(vf(8), add(vf(8), lane(vf(7), 2)), X);
        q() = sqrtQ(x(vf(8)));
        set(vf(9), add(vf(0), _mm_set1_ps(q())), XYZW);
        store(distance, vf(9));
        ps2f reach = distance->x;
        if (!(reach <= two))
            reach = two;
        ps2f gap = aim - person->heading;
        const ps2f scale = reach / two;
        if (!(gap <= pi))
            gap = pi - gap;
        else if (gap <= -pi)
            gap = -pi - gap;
        const ps2f step = gap * scale, least = 0.04f;
        if (step <= least && !(step < -least))
            person->heading = aim;
        else
        {
            ps2f amount = gap * gap / ps2f(40.0f);
            if (amount < least)
                amount = least;
            if (!(gap <= ps2f(0.0f)))
            {
                const ps2f h = person->heading + amount;
                person->heading = h;
                if (!(h < pi))
                    person->heading = h - twoPi;
            }
            else
            {
                const ps2f h = person->heading - amount;
                person->heading = h;
                if (h <= -pi)
                    person->heading = h + twoPi;
            }
        }

        sdk::sceVu0RotMatrixY(turn.address, globals::kIdentityMatrix, person->heading);
        const ps2f walkSpeed = GuestPtr<PersonClass>{cls.address}->walkSpeed;
        ps2f stride = -(walkSpeed + fromInt(person->index & 3) / ps2f(2000.0f));
        if ((person->flags & person_flag::kRuns) != 0)
            stride = stride * two;
        const GuestPtr<Vec4> walkStride{globals::kWalkStride};
        walkStride->z = stride;
        Math_MulMatVecVu0(moved, turn, walkStride);
        person->x = person->x + moved->x;
        person->z = person->z + moved->z;
        if ((person->flags & person_flag::kOffTile) != 0)
            return;
        const int tileX = sdk::fptosi(centre + person->x);
        const int tileZ = sdk::fptosi(centre - person->z);
        if (static_cast<uint32_t>(tile) != static_cast<uint32_t>(tileX) + (static_cast<uint32_t>(tileZ) << 7))
            Map_UnlinkPersonFromTile(city->map, tile, person->index);
    }

    namespace
    {
        // How far `other` stands from `person` on the ground, on VU0 through the 16-byte stack slot as in the
        // original: only x and z are stored, so the slot's y and w (the last result, or what was there) go into
        // vf4 as well, and the slot ends up holding the distance in every lane.
        ps2f groundDistance(const MapPerson &person, const MapPerson &other, GuestPtr<Vec4> slot)
        {
            using namespace vu0;
            slot->x = other.x - person.x;
            slot->z = other.z - person.z;
            vf(4) = load(slot);
            set(vf(5), mul(vf(4), vf(4)), X | Z);
            set(vf(6), add(vf(5), lane(vf(5), 2)), X);
            q() = sqrtQ(x(vf(6)));
            set(vf(7), add(vf(0), _mm_set1_ps(q())), XYZW);
            store(slot, vf(7));
            return slot->x;
        }
    }

    // Whether someone with a higher index stands within 0.25 of `person` on the tile it would step onto.
    // The list is walked in index order: the first lower or equal index ends the search.
    int Person_ProbeTile(GuestPtr<CharClass>, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, uint32_t tile)
    {
        port::GuestLocal<uint16_t> cursor; // declared first: the offset lands on the original's stack slot
        port::GuestLocal<Vec4> offset;
        const int t = static_cast<int32_t>(tile);
        *cursor = Map_GetTileObject(city->map, t % 128, t / 128)->firstPerson;
        while (const GuestPtr<MapPerson> other = People_Next(city->map, cursor))
        {
            if (!(person->index < other->index))
                return 0;
            if (groundDistance(*person, *other, offset) <= ps2f(0.25f))
                return 1;
        }
        return 0;
    }

    namespace
    {
        bool isResidentClass(GuestPtr<MapPerson> person)
        {
            const GuestPtr<CharClass> cls = globals::charClass(person->charType);
            return (cls->flags & class_flag::kVehicle) == 0;
        }
    }

    // Whether the building on a walkable tile has room: fewer than four residents inside (those still
    // walking not counted).
    int Person_BuildingHasRoom(GuestPtr<CityScene> city, GuestPtr<MapPerson>, GuestPtr<MapObject> building)
    {
        if (Map_TileIndexWalkable(city->map, building->tile) == 0)
            return 0;
        port::GuestLocal<uint16_t> cursor;
        *cursor = building->firstPerson;
        int inside = 0;
        for (;;)
        {
            const GuestPtr<MapPerson> person = People_Next(city->map, cursor);
            if (!person)
                return 1;
            if ((person->flags & person_flag::kWalking) != 0 || person->inside != building->id || !isResidentClass(person))
                continue;
            if (++inside >= 4)
                return 0;
        }
    }

    // Where the person goes visiting: a target kept while the building there has room, else (friendship 48 and
    // up, the home's claim meter at level 0, its entrance building with room) the entrance building, else home.
    // Home itself is never kept as a target.
    uint16_t Person_TargetVisit(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        if (person->target == person->home)
            person->target = kNoObject;
        const GuestPtr<MapObject> home = Map_GetRecord(city->map, person->home);
        if (person->target != kNoObject)
        {
            if (Person_BuildingHasRoom(city, person, Map_GetRecord(city->map, person->target)) == 0)
                person->target = person->home;
            return person->target;
        }
        if (Family_GetFriendship(person->family, person->member) < 48 || ClaimMeter_Level(home->claimMeter) != 0 ||
            home->entranceTile == kNoObject)
        {
            person->target = person->home;
            return person->target;
        }
        const GuestPtr<MapObject> entrance = Map_GetTileFirstObject(city->map, home->entranceTile);
        person->target = Person_BuildingHasRoom(city, person, entrance) != 0 ? entrance->id : person->home;
        return person->target;
    }

    // Takes a child to daycare: a daycare-age child of the family at home (a resident in schedule state 2) heads for
    // their target (or their school, mm_Person_TargetSchool) and follows the person (flag 0x20), who waits for them
    // (flag 0x200). Returns the target, 0x3F80 when nobody fits.
    int16_t Person_TakeToDaycare(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        port::GuestLocal<uint16_t> cursor;
        *cursor = Map_GetRecord(city->map, person->home)->firstPerson;
        while (*cursor != kNoPerson)
        {
            const GuestPtr<MapPerson> member = People_Next(city->map, cursor);
            if (!isResidentClass(member) || member->family != person->family || member->schedState != 2)
                continue;
            uint16_t target = member->target;
            if (target == kNoObject || target == member->home)
                target = Person_TargetSchool(city, member);
            if (target == kNoObject)
                continue;
            member->flags |= person_flag::kHeldByEvent;
            member->follow = person->index;
            person->flags |= person_flag::kWaitsForFollow;
            person->follow = member->index;
            return static_cast<int16_t>(target);
        }
        return static_cast<int16_t>(kNoObject);
    }

    // A person of the character type living at the building, when its claim meter is at level 0, or 0.
    GuestPtr<MapPerson> Person_FindIdleOfType(GuestPtr<CityScene> city, GuestPtr<MapObject> building, uint32_t charType)
    {
        port::GuestLocal<uint16_t> cursor;
        *cursor = building->firstPerson;
        while (const GuestPtr<MapPerson> person = People_Next(city->map, cursor))
        {
            if (person->charType != charType)
                continue;
            if (ClaimMeter_Level(Map_GetRecord(city->map, person->home)->claimMeter) == 0)
                return person;
        }
        return GuestPtr<MapPerson>{0};
    }

    namespace
    {
        // The person tile from the position (x + 64, 64 - z; z converted first, as the originals do).
        uint32_t personTileZFirst(GuestPtr<MapPerson> person)
        {
            const int z = sdk::fptosi(ps2f(64.0f) - ps2f(person->z));
            const int x = sdk::fptosi(ps2f(64.0f) + ps2f(person->x));
            return (static_cast<uint32_t>(x) + (static_cast<uint32_t>(z) << 7)) & 0xFFFFu;
        }
    }

    // Whether the actor (or an actor without a person) is at the target building: inside it, or not inside
    // anything and standing on it.
    int Person_IsAtBuilding(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, GuestPtr<ActorRef> target)
    {
        if (actor->person == kNoPerson)
            return 1;
        const GuestPtr<CityMap> map = city->map;
        const GuestPtr<MapPerson> person = map->people + actor->person;
        if (person->inside != kNoObject && person->inside != target->object)
            return 0;
        const GuestPtr<MapObject> on = Map_FindPersonObjectOnTile(map, person->index, personTileZFirst(person));
        if (!on)
            return 0;
        return on->id == target->object ? 1 : 0;
    }

    // Whether the actor stands on a building of theirs that does not keep its people inside (type flag 0x40),
    // never while flag 4 is set.
    int Person_IsOnOpenTile(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        const GuestPtr<CityMap> map = city->map;
        const GuestPtr<MapPerson> person = map->people + actor->person;
        if ((person->flags & person_flag::kAwayByCar) != 0)
            return 0;
        const GuestPtr<MapObject> on = Map_FindPersonObjectOnTile(map, person->index, personTileZFirst(person));
        if (!on)
            return 0;
        return (typeOf(on)->flags & type_flag::kPeopleInside) != 0 ? 0 : 1;
    }

    // The horizontal distance between two actors.
    ps2f Person_Distance(GuestPtr<CityScene> city, GuestPtr<ActorRef> actorA, GuestPtr<ActorRef> actorB)
    {
        const GuestPtr<MapPerson> a = city->map->people + actorA->person, b = city->map->people + actorB->person;
        const ps2f dx = ps2f(a->x) - ps2f(b->x);
        const ps2f dz = ps2f(a->z) - ps2f(b->z);
        return sdk::sqrtf(dx * dx + dz * dz);
    }

    // The person leaves the building they are in: a building that keeps its people inside (type flag 0x40) has
    // one occupant fewer, unless it is their home or their target. The walk restarts (tiles 0x4000).
    void Person_ExitBuilding(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        if (person->inside == kNoObject)
            return;
        const GuestPtr<MapObject> obj = Map_GetRecord(city->map, person->inside);
        if (obj->id != person->home && obj->id != person->target &&
            (typeOf(obj)->flags & type_flag::kPeopleInside) != 0 && obj->occupants > 0)
            obj->occupants = static_cast<uint8_t>(obj->occupants - 1);
        person->walkTile = kNoTile;
        person->previousTile = kNoTile;
        person->inside = kNoObject;
    }

    // 1 when the person is outside the building's footprint widened by `range`, or stands on another building (of a
    // category other than 0); 0 on the building itself, on nothing or on plain ground.
    int Person_IsNearBuilding(GuestPtr<CityScene> city, GuestPtr<MapPerson> person, GuestPtr<MapObject> obj, int range)
    {
        const int size = typeOf(obj)->size;
        const int x0 = obj->tile % 128 - range, z0 = obj->tile / 128 - range;
        const int x1 = range + (obj->tile % 128 + size), z1 = range + (obj->tile / 128 + size);
        const int z = sdk::fptosi(ps2f(64.0f) - ps2f(person->z));
        const int x = sdk::fptosi(ps2f(64.0f) + ps2f(person->x));
        if (x < x0 || x >= x1 || z < z0 || z >= z1)
            return 1;
        const GuestPtr<MapObject> on = Map_FindPersonObjectOnTile(city->map, person->index, (static_cast<uint32_t>(x) + (static_cast<uint32_t>(z) << 7)) & 0xFFFFu);
        if (!on || typeOf(on)->category == 0)
            return 0;
        return on->id != obj->id ? 1 : 0;
    }

    // A shop for someone at (x, z): tile lists from a random one on (64 tries), a shop (type flag 0x40) with a
    // walkable entrance 5 to 9 tiles away (along x plus along z), taken with a one-in-three chance. 0x3F80 for none.
    uint16_t Person_PickShopNearby(GuestPtr<CityScene> city, GuestPtr<MapPerson>, int x, int z)
    {
        port::GuestLocal<uint32_t> count;
        int list = Random_TimerMix() & 0x3F;
        for (int tries = 0; tries < 0x40; ++tries)
        {
            const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, count);
            if (++list >= 0x40)
                list = 0;
            GuestPtr<uint16_t> item = items;
            for (uint32_t i = 0; static_cast<int32_t>(i) < static_cast<int32_t>(*count); ++i, ++item)
            {
                const GuestPtr<MapObject> shop = Map_GetRecord(city->map, *item);
                if ((typeOf(shop)->flags & type_flag::kPeopleInside) == 0 ||
                    Map_TileIndexWalkable(city->map, shop->entranceTile) == 0)
                    continue;
                const GuestPtr<MapObject> at = Map_GetTileFirstObject(city->map, shop->entranceTile);
                const int distance = std::abs(at->tile % 128 - x) + std::abs(at->tile / 128 - z);
                if (distance >= 10 || distance < 5)
                    continue;
                if ((Random_TimerMix() & 0xFFFF) < 0x5555)
                    return at->id;
            }
        }
        return kNoObject;
    }

    namespace
    {
        // A daycare-age child of the person's family (a resident in schedule state 2) among the people listed at the
        // building.
        GuestPtr<MapPerson> companionAt(GuestPtr<CityScene> city, GuestPtr<MapObject> building, GuestPtr<MapPerson> person,
                                        GuestPtr<uint16_t> cursor)
        {
            *cursor = building->firstPerson;
            while (*cursor != kNoPerson)
            {
                const GuestPtr<MapPerson> member = People_Next(city->map, cursor);
                const GuestPtr<CharClass> cls = globals::charClass(member->charType);
                if ((cls->flags & class_flag::kVehicle) == 0 && member->family == person->family && member->schedState == 2)
                    return member;
            }
            return GuestPtr<MapPerson>{0};
        }
    }

    // Picks a child up from daycare: at the building on tile (x, z), unless it is home, a daycare-age child of the
    // family (schedule state 2) follows the person, who waits (flag 0x200), and home is the target. Otherwise the first
    // daycare with such a child there; 0x3F80 for none.
    uint16_t Person_PickUpFromDaycare(GuestPtr<CityScene> city, GuestPtr<MapPerson> person, int x, int z)
    {
        port::GuestLocal<uint16_t> cursor;
        const GuestPtr<MapObject> here = Map_GetTileObject(city->map, x, z);
        if (person->home != here->id)
        {
            if (const GuestPtr<MapPerson> member = companionAt(city, here, person, cursor))
            {
                member->flags |= person_flag::kHeldByEvent;
                member->follow = person->index;
                person->flags |= person_flag::kWaitsForFollow;
                person->follow = member->index;
                return person->home;
            }
        }
        port::GuestLocal<uint32_t> count;
        const GuestPtr<uint16_t> items = Map_GetTileList(city->map, tile_list::kDaycare, count);
        GuestPtr<uint16_t> item = items;
        for (uint32_t i = 0; static_cast<int32_t>(i) < static_cast<int32_t>(*count); ++i, ++item)
        {
            const GuestPtr<MapObject> shop = Map_GetRecord(city->map, *item);
            if (companionAt(city, shop, person, cursor))
                return shop->id;
        }
        return kNoObject;
    }

    // Where a resident goes next. The activity comes from the person's schedule entry (mm_Schedule_PickEntry): the clock,
    // shifted by a spread of the person (the square root bits of 6 * family + member, mod 3600), picks the hour, and the row is
    // chosen by the holiday month (+2) and bad weather (+1). It is kept in the person (activity) and in *activity (its low 5 bits).
    // How a building is found depends on it: a port or a workplace is kept as the target (its heading count goes up); shops and
    // restaurants are picked from two or three lists by the count of timer 0; going out takes a list from kScheduleDestinations by
    // schedule and a second read of timer 0 (the cult for its recruits; none gives home). When nothing was found the person's
    // target stands if it is on the tile the person is on (and a field resets the activity), otherwise home. The result is the
    // building.
    int16_t Person_ChooseDestination(GuestPtr<CityScene> city, GuestPtr<MapPerson> person, GuestPtr<uint32_t> activity, int exclude)
    {
        const int x = sdk::fptosi(ps2f(64.0f) + person->x);
        const int z = sdk::fptosi(ps2f(64.0f) - person->z);
        uint32_t destination = kNoObject;
        const int32_t timer = static_cast<int32_t>(port::readHardware32(0x10000000u));
        if ((person->flags & person_flag::kWaitsForFollow) != 0)
        {
            person->flags = static_cast<uint16_t>(person->flags & ~person_flag::kWaitsForFollow);
            const GuestPtr<MapPerson> other = city->map->people + person->follow;
            other->flags = static_cast<uint16_t>(other->flags & ~person_flag::kHeldByEvent);
        }
        if (person->schedState == schedule::kNotChosen)
            person->schedState = Schedule_Evaluate(person->family, person->member);
        const GuestPtr<MapObject> homeRecord = Map_GetRecord(city->map, person->home);
        const int party = CityScene_InFarewellParty(city);
        const int entry = Schedule_PickEntry(person->family, person->member, homeRecord->type, person->schedState, party, person->flags & person_flag::kIllToday);
        int32_t shifted = city->clock - static_cast<int32_t>(Math_SqrtBits(person->member + 6 * person->family)) % 3600;
        if (shifted < 0)
            shifted += 86400;
        int row = (city->flags & city_flag::kHolidayMonth) != 0 ? 2 : 0;
        if (city->weatherToday != 0)
            row += 1;
        *activity = port::load<uint8_t>(static_cast<uint32_t>(entry + shifted / 3600 + 24 * row)) & 0x1Fu;
        person->activity = static_cast<uint8_t>(*activity);
        const int16_t skip = static_cast<int16_t>(exclude);
        const auto findIn = [&](int list, int mode, int16_t skipB) {
            return static_cast<uint16_t>(Person_FindBuildingInList(city, list, x, z, mode, static_cast<int16_t>(person->home), skipB));
        };
        // Ports and workplaces: the target stands unless there is none or it is home; a new one has its heading count raised.
        const auto targetFromList = [&](int list) {
            if (person->target == kNoObject || person->target == person->home)
            {
                person->target = static_cast<uint16_t>(findIn(list, 0, kNoObject));
                if (person->target != kNoObject)
                {
                    const GuestPtr<MapObject> goal = Map_GetRecord(city->map, person->target);
                    goal->headingHere = static_cast<uint8_t>(goal->headingHere + 1);
                }
            }
            return static_cast<uint32_t>(person->target);
        };
        switch (static_cast<uint32_t>(*activity))
        {
        case activity::kField:
            destination = Person_TargetField(city, person) & 0xFFFFu;
            break;
        case activity::kPort:
            destination = targetFromList(tile_list::kPorts);
            break;
        case activity::kWork:
            destination = targetFromList(tile_list::kWorkplaces);
            break;
        case activity::kStayAtTarget:
            destination = person->target == kNoObject ? person->home : person->target;
            break;
        case activity::kSchool:
            destination = Person_TargetSchool(city, person);
            break;
        case activity::kAsleep:
        case activity::kHome:
        case activity::kHomeB:
        case activity::kHomeC:
            destination = person->home;
            break;
        case activity::kShopping: // food, household or convenience
            destination = findIn(tile_list::kFoodShops + timer % 3, 1, skip);
            break;
        case activity::kEatingOut:
            destination = findIn(tile_list::kRestaurants + (timer & 1), 1, skip);
            break;
        case activity::kShopNearby:
            destination = Person_PickShopNearby(city, person, x, z);
            break;
        case activity::kGoingOut:
        {
            // The original reads timer 0 again here (0x15EBE0, in a delay slot, so whatever the flag) and indexes the table
            // with that second count, not the one read at the top.
            const int32_t again = static_cast<int32_t>(port::readHardware32(0x10000000u));
            const int list = (person->flags & person_flag::kCultRecruit) != 0
                                 ? tile_list::kCult
                                 : port::load<uint8_t>(globals::kScheduleDestinations + 8u * person->schedState + static_cast<uint32_t>(again & 7));
            destination = list == 0 ? person->home : findIn(list, 1, skip);
            break;
        }
        case activity::kToDaycare:
            destination = static_cast<uint16_t>(Person_TakeToDaycare(city, person));
            break;
        case activity::kFromDaycare:
            destination = Person_PickUpFromDaycare(city, person, x, z);
            break;
        case activity::kOwnBusiness:
            person->target = person->home;
            destination = person->home;
            break;
        case activity::kVisiting:
            destination = Person_TargetVisit(city, person);
            break;
        case activity::kEatingOutB: // a restaurant, or a convenience store in place of the third list (the hospitals)
        {
            int list = tile_list::kRestaurants + timer % 3;
            if (list == tile_list::kHospitals)
                list = tile_list::kConvenienceStores;
            destination = findIn(list, 1, skip);
            break;
        }
        case activity::kHospital:
            destination = findIn(tile_list::kHospitals, 1, skip);
            break;
        default:
            break;
        }
        if (static_cast<uint16_t>(destination) == kNoObject)
        {
            if (person->target == kNoObject)
                destination = person->home;
            else
            {
                const GuestPtr<MapObject> goal = Map_GetRecord(city->map, person->target);
                const GuestPtr<MapObject> here = Map_GetTileFirstObject(city->map, x + (z << 7));
                if (goal->tile != here->tile)
                    destination = person->home;
                else
                {
                    destination = person->target;
                    if ((globals::buildingTypeFlags(goal->type) & type_flag::kField) != 0)
                        person->activity = activity::kField;
                }
            }
        }
        return static_cast<int16_t>(destination);
    }

    namespace
    {
        // The model of a person drawn with a class: part 0 to 3 by the low bits of the person's flags, else (flags 0) part 0 for an
        // odd family and part 3 for an even one.
        uint32_t personPart(GuestPtr<CharClass> cls, GuestPtr<MapPerson> person)
        {
            uint32_t index = static_cast<uint32_t>(person->flags) & person_flag::kLook;
            if (index == 0)
                index = (person->family & 1u) != 0 ? 0u : 3u;
            return cls->parts[index].address;
        }

        // Whether a model still fits the frame's draw budget (two counters, at 0x1BDA28 against 0x708 and at 0x1BDA34 against the
        // limit at 0x1BD980), by its node count.
        bool withinDrawBudget(uint32_t model)
        {
            const int32_t cost = GuestPtr<A3DObject>{model}->model->nodeCount;
            return cost + globals::instanceCount.get() < 0x708 && cost + globals::instanceLimitedCount.get() < globals::instanceLimit.get();
        }

        // Whether the claim meter of the person's home has reached the first threshold of the table at 0x1BDA50 (+2).
        int homeClaimed(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
        {
            return Map_GetRecord(city->map,
                                 person->home)->claimMeter >= port::load<uint16_t>(globals::claimData.get() + 2u) ? 1 : 0;
        }

        float floatAt(uint32_t address) { return std::bit_cast<float>(port::load<uint32_t>(address)); }
    }

    // Draws a person with a pose of the class's model. The model's matrix is turned by the heading in the position block (t1:
    // its x, y and z place the model, the heading is its w, and y is also checked to be 0.5 or less before drawing) while the
    // person's own height eases to the ground under it (0.1 a call, or at once from over 0.2 away). The animation (t2) is 7 for
    // the two first ones while the person is not in flag 0x100; the person's frame (animFrame) steps on by the animation's table
    // (0x1AF080) and restarts at its table's value (0x1AF050: -1 a fifth of the length, -2 the class's start for the person's
    // flags, else the value). People whose friendship reaches 48 turn to the player (but not in animation 5).
    void Person_Draw(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, int colour, int mode, GuestPtr<int32_t> position, int animation)
    {
        port::GuestFrame<0xC0> frame; // the callees' frames land where they did under the original's
        const uint32_t model = personPart(cls, person);
        if (!withinDrawBudget(model))
            return;
        person->flags = static_cast<uint16_t>(person->flags | person_flag::kDrawn);
        const ps2f height = Map_SampleHeight(city->map, person->x, person->z);
        const ps2f y = person->y;
        if (y < height)
        {
            if (!(height - y <= ps2f(0.2f)))
                person->y = height;
            else
            {
                const ps2f up = y + ps2f(0.1f);
                person->y = up;
                if (!(up <= height))
                    person->y = height;
            }
        }
        else if (!(y <= height))
        {
            if (!(y - height <= ps2f(0.2f)))
                person->y = height;
            else
            {
                const ps2f down = y - ps2f(0.1f);
                person->y = down;
                if (down < height)
                    person->y = height;
            }
        }
        if (!(ps2f(floatAt(position.address + 4u)) <= ps2f(0.5f)))
            return;
        const GuestPtr<A3DObject> drawn{model};
        const GuestPtr<Vec4> place = position.as<Vec4>(); // x, y, z and the heading
        sdk::sceVu0RotMatrixY(port::guest(drawn->matrix), globals::kIdentityMatrix, place->w);
        drawn->matrix[3].x = place->x;
        drawn->matrix[3].y = place->y;
        drawn->matrix[3].z = place->z;
        const uint32_t frameAt = port::guest(&person->animFrame);
        if ((person->flags & person_flag::kWalking) == 0)
        {
            if (animation < 2)
                animation = 7;
            else if (animation == 6)
                port::store<uint16_t>(frameAt, 0);
        }
        const int length = sdk::fptosi(A3D_GetAnimLength(GuestPtr<A3DObject>{model}, animation));
        port::store<uint16_t>(frameAt, static_cast<uint16_t>(port::load<uint16_t>(frameAt) +
                                                             port::load<uint16_t>(globals::kAnimFrameSteps + 4u * static_cast<uint32_t>(animation))));
        if (!(static_cast<int32_t>(port::load<uint16_t>(frameAt)) < length))
        {
            const int32_t restart = port::load<int32_t>(globals::kAnimRestarts + 4u * static_cast<uint32_t>(animation));
            if (restart == -1)
                port::store<uint16_t>(frameAt, static_cast<uint16_t>(length / 5));
            else if (restart == -2)
                port::store<uint16_t>(frameAt, (GuestPtr<uint16_t>::of(cls->restartFrames[0]) + (person->flags & person_flag::kLook))[0]); // look 3 reads on
            else
                port::store<uint16_t>(frameAt, static_cast<uint16_t>(restart));
        }
        const int umbrella = animation == 6 ? 0 : animation == 5 ? 1 : 4;
        const int claimed = homeClaimed(city, person);
        const uint32_t activity = Schedule_GetActivity(city, person);
        const int shifted = (activity & 0x80u) != 0 ? 1 : 0;
        const int cult = (person->flags & person_flag::kCultRecruit) != 0 ? 1 : 0;
        A3D_AnimateCharacter(GuestPtr<A3DObject>{model}, animation, fromInt(port::load<uint16_t>(frameAt)));
        A3DObject_UpdateMatrices(GuestPtr<A3DObject>{model});
        if (animation != 5 && Family_GetFriendship(person->family, person->member) >= 0x30)
            Person_TurnToPlayer(cls, city, person);
        Instance_DrawModelEx(GuestPtr<A3DObject>{model}, GuestPtr<Vec4>{static_cast<uint32_t>(colour)}, mode, claimed,
                             static_cast<int>(activity & 0x7Fu), shifted, cult, umbrella);
    }

    // The same with a pose already chosen: the class's part and the schedule byte are those of the person, or (with none) of the
    // family and member given: the member's look (FamilyMember look) when set, else by the family's parity as above. The
    // pose of the talk session for the family and member is fetched into a local (claim state first for a person). The matrix is
    // copied to the model and the animation phase (*phase, not before 0) goes on by 2 a call until it passes the length of the
    // mesh (*mesh), when it restarts and the mesh switches between 2 and 3.
    void Person_DrawAt(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, uint32_t family, uint32_t member,
                      GuestPtr<Vec4> matrix, int colour, GuestPtr<int32_t> mesh, GuestPtr<ps2f> phase)
    {
        port::GuestFrame<0xB0> frame;
        const uint32_t local = frame.ptr().address + 0xACu;
        uint32_t model;
        uint32_t activity;
        if (person)
        {
            model = personPart(cls, person);
            port::store<int32_t>(local, homeClaimed(city, person));
            Talk_LookupPose(city->talk, person->family, person->member, GuestPtr<uint32_t>{local});
            activity = Schedule_GetActivity(city, person);
        }
        else
        {
            const uint32_t part = Family_Get(static_cast<int>(family), 0)->members[member].look;
            const uint32_t index = part != 0 ? part : ((family & 1u) != 0 ? 0u : 3u); // any look, as the original reads it
            model = (GuestPtr<GuestPtr<void>>::of(cls->parts[0]) + static_cast<int32_t>(index))->address;
            activity = Schedule_BusinessActivity(city, family, static_cast<int>(member));
            port::store<int32_t>(local, 0);
            Talk_LookupPose(city->talk, family, member, GuestPtr<uint32_t>{local});
        }
        for (int row = 0; row < 4; ++row)
            GuestPtr<A3DObject>{model}->matrix[row] = matrix[row];
        const ps2f now{floatAt(phase.address)};
        if (!(now < ps2f(0.0f)))
        {
            const ps2f length = A3D_GetAnimLength(GuestPtr<A3DObject>{model}, port::load<int32_t>(mesh.address));
            const ps2f next = ps2f(floatAt(phase.address)) + ps2f(2.0f);
            port::store<uint32_t>(phase.address, std::bit_cast<uint32_t>(next.v));
            if (!(next < length))
            {
                port::store<uint32_t>(phase.address, 0u);
                port::store<int32_t>(mesh.address, port::load<int32_t>(mesh.address) == 2 ? 3 : 2);
            }
        }
        const int shifted = (activity & 0x80u) != 0 ? 1 : 0;
        const int cult = person && (person->flags & person_flag::kCultRecruit) != 0 ? 1 : 0;
        if (!withinDrawBudget(model))
            return;
        A3D_AnimateCharacter(GuestPtr<A3DObject>{model}, port::load<int32_t>(mesh.address), ps2f(floatAt(phase.address)));
        A3DObject_UpdateMatrices(GuestPtr<A3DObject>{model});
        Instance_DrawModelEx(GuestPtr<A3DObject>{model}, GuestPtr<Vec4>{static_cast<uint32_t>(colour)}, 0, port::load<int32_t>(local),
                             static_cast<int>(activity & 0x7Fu), shifted, cult, 4);
    }

    namespace
    {
        // char: one person's update; `timeFlags` says which of the periodic jobs are due: 1 the counters (mm_Person_TickCounters), 2 the
        // check against the building's schedule, 4 a new day and 8 the friendship level. A new day clears the talks of the day from the
        // talk status and, for a person from school age up (schedule state 3 and above) whose home type has flag 0x200, re-rolls flag
        // 0x10, ill today (a byte of the timer's mix above 230, or above 200 in a month with a cold going round, city flag 0x20). A
        // person with flag 4 (gone off in its car) is done. The person's tile comes from its position; then:
        //  - Inside a building: on the building's tile the person leaves it (outside, the cool-down set from the type, no walk target),
        //    unless it follows someone on that tile and is half a unit or more away, in which case it walks. Away from the building's
        //    tile it takes the building's tile as its walk target once its cool-down is over and walks (the waypoint when it has no
        //    target or the target is on its own tile), running (flag 0x80) while a followed person is further than 1.5.
        //  - Outside: following someone, it enters the building at the followed position; else once every 64 frames, by its index, with
        //    no cool-down, it picks a destination. For one on another tile the cool-down is 12, the occupant counts of the buildings
        //    with people inside (type flag 0x40) move over, in rain and snow it opens an umbrella and otherwise one in eight
        //    runs (0x80); with a car (flag 8) and a building tile that is its home or target (at least 9 apart, or a type with people
        //    inside) or neither, the family's car on the tile without a driver (target 6000) takes the person's building and index
        //    and the person is dropped from the tile (flag 4).
        // Flag 0x800 keeps the person within 63 of the middle and files it under the building or tile object it is in. Walking uses
        // Person_Walk with flag 0x1000, else Person_UpdatePose (flag 0x100 is set after either). Flag 0x1000 is cleared at the end.
        // The vectors of a distance in the plane worked out through VU0.
        struct PlaneDistance
        {
            Vec4 target;               // the point (x and z written)
            Vec4 self;                 // the person (x and z written)
            Vec4 result;               // the distance in every lane
        };

        // Person_Update's frame.
        struct PersonUpdateFrame
        {
            uint8_t gap_00[0x90];
            Vec4 playerMatrix[4];      // +0x90 the player's, for a person that follows the player
            PlaneDistance stay;        // +0xD0 whether a follower on its building's tile stays
            PlaneDistance run;         // +0x100 whether a follower runs
            uint8_t gap_130[0xC];
            uint32_t activity;         // +0x13C mm_Person_ChooseDestination's activity
        };
        static_assert(offsetof(PersonUpdateFrame, playerMatrix) == 0x90 && offsetof(PersonUpdateFrame, stay) == 0xD0 &&
                      offsetof(PersonUpdateFrame, run) == 0x100 && offsetof(PersonUpdateFrame, activity) == 0x13C &&
                      sizeof(PersonUpdateFrame) == 0x140);
    }

    void Person_Update(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, uint32_t timeFlags)
    {
        using namespace vu0;
        port::GuestFrameOf<PersonUpdateFrame> frame;
        const GuestPtr<CityMap> map = city->map;
        const GuestPtr<Vec4> playerMatrix = frame.at(&PersonUpdateFrame::playerMatrix);
        const ps2f centre = 64.0f;

        if ((timeFlags & 1u) != 0)
            Person_TickCounters(cls, city, person);
        if ((timeFlags & 2u) != 0)
            Person_CheckBuilding(cls, city, person);
        if ((timeFlags & 4u) != 0)
        {
            TalkStatus_NewDay(GuestPtr<uint8_t>::of(person->status));
            // A new day: people from school age up in homes whose type has flag 0x200 may fall ill (flag 0x10, schedule row
            // 30: a hospital in good weather, home in bad), more often in a month with a cold going round (city flag 0x20).
            const GuestPtr<MapObject> home = Map_GetRecord(map, person->home);
            const GuestPtr<BuildingType> homeType = typeOf(home);
            if ((homeType->flags & type_flag::kPeopleFallIll) != 0 && person->schedState >= 3)
            {
                person->flags = static_cast<uint16_t>(person->flags & ~person_flag::kIllToday);
                const int roll = Random_TimerMix() & 0xFF;
                if (roll > ((city->flags & city_flag::kColdGoingRound) != 0 ? 200 : 230))
                    person->flags = static_cast<uint16_t>(person->flags | person_flag::kIllToday);
            }
        }
        if ((timeFlags & 8u) != 0)
            TalkStatus_NewYear(GuestPtr<uint8_t>::of(person->status));
        if ((person->flags & person_flag::kAwayByCar) != 0)
            return;

        const int tileX = sdk::fptosi(centre + person->x);
        const int tileZ = sdk::fptosi(centre - person->z);
        const int tile = tileX + tileZ * 128;

        // Where the person it follows is: the player (its matrix position kept within 62 of the middle) when it follows no one.
        const auto followedPosition = [&](ps2f &fx, ps2f &fz) {
            if (person->follow == kNoPerson)
            {
                Player_GetMatrix(city->player, playerMatrix);
                const ps2f edge = 62.0f;
                const auto clampToMap = [&](ps2f v) {
                    if (v < -edge)
                        return -edge;
                    return v <= edge ? v : edge;
                };
                fx = clampToMap(playerMatrix[3].x);
                fz = clampToMap(playerMatrix[3].z);
            }
            else
            {
                const MapPerson &followed = map->people[person->follow];
                fx = followed.x;
                fz = followed.z;
            }
        };
        // The distance in the plane from the person to (tx, tz), through VU0 as the original does. Only x and z of the two points
        // are written; their y and w lanes are whatever the frame held.
        const auto distanceTo = [&](ps2f tx, ps2f tz, GuestPtr<PlaneDistance> vectors) {
            const GuestPtr<Vec4> target = vectors.field(&PlaneDistance::target), self = vectors.field(&PlaneDistance::self);
            const GuestPtr<Vec4> result = vectors.field(&PlaneDistance::result);
            self->x = person->x;
            target->x = tx;
            self->z = person->z;
            target->z = tz;
            vf(4) = load(self);
            vf(5) = load(target);
            set(vf(6), sub(vf(5), vf(4)), XYZW);
            set(vf(7), mul(vf(6), vf(6)), XYZ);
            set(vf(8), add(vf(7), lane(vf(7), 2)), X);
            q() = sqrtQ(x(vf(8)));
            set(vf(9), add(vf(0), _mm_set1_ps(q())), XYZW);
            store(result, vf(9));
            return result->x;
        };

        GuestPtr<MapObject> here{};
        if (person->inside != kNoObject)
        {
            const GuestPtr<MapObject> building = Map_GetRecord(map, person->inside);
            here = Map_GetTileFirstObject(map, tile);
            bool walk = false;
            if (building->tile == here->tile)
            {
                if ((person->flags & person_flag::kHeldByEvent) != 0)
                {
                    ps2f fx, fz;
                    followedPosition(fx, fz);
                    const int targetZ = sdk::fptosi(centre - fz);
                    const int targetX = sdk::fptosi(centre + fx);
                    if (Map_GetTileObject(map, targetX, targetZ)->tile == here->tile)
                        walk = !(distanceTo(fx, fz, frame.at(&PersonUpdateFrame::stay)) < ps2f(0.5f));
                }
                if (!walk)
                {
                    if (person->destination != kNoObject)
                        person->cooldown = typeOf(building)->cooldown;
                    person->inside = kNoObject;
                    person->destination = kNoObject;
                    person->walkTile = kNoTile;
                    person->previousTile = kNoTile;
                    person->flags = static_cast<uint16_t>(person->flags & ~person_flag::kWalking);
                }
            }
            else
            {
                if (person->cooldown == 0)
                    person->walkTile = building->tile;
                if (person->walkTile == kNoTile)
                    Path_NextWaypoint(cls, city, person, tile);
                else if (Map_GetTileFirstObject(map, person->walkTile)->tile == here->tile)
                    Path_NextWaypoint(cls, city, person, tile);
                else
                {
                    if ((person->flags & person_flag::kHeldByEvent) != 0)
                    {
                        ps2f fx, fz;
                        followedPosition(fx, fz);
                        if (distanceTo(fx, fz, frame.at(&PersonUpdateFrame::run)) <= ps2f(1.5f))
                            person->flags = static_cast<uint16_t>(person->flags & ~person_flag::kRuns);
                        else
                            person->flags = static_cast<uint16_t>(person->flags | person_flag::kRuns);
                    }
                    walk = true;
                }
            }
            if (walk)
            {
                if ((person->flags & person_flag::kDrawn) != 0)
                    Person_Walk(cls, city, person, here, tile);
                else
                    Person_UpdatePose(cls, city, person, 0, tile);
                person->flags = static_cast<uint16_t>(person->flags | person_flag::kWalking);
            }
        }

        if (person->inside == kNoObject)
        {
            if ((person->flags & person_flag::kHeldByEvent) != 0)
            {
                ps2f fx, fz;
                followedPosition(fx, fz);
                const int targetX = sdk::fptosi(centre + fx);
                const int targetZ = sdk::fptosi(centre - fz);
                person->inside = Map_GetTileObject(map, targetX, targetZ)->id;
            }
            else if ((globals::frameCounter.get() & 0x3F) == (person->index & 0x3F) && person->cooldown == 0)
            {
                here = Map_FindPersonObjectOnTile(map, person->index, static_cast<uint32_t>(tile) & 0xFFFFu);
                if (!here)
                    here = Map_GetTileFirstObject(map, tile);
                person->inside = static_cast<uint16_t>(
                    Person_ChooseDestination(city, person, frame.at(&PersonUpdateFrame::activity), here->id));
                if (person->inside != kNoObject)
                {
                    const GuestPtr<MapObject> destination = Map_GetRecord(map, person->inside);
                    if (destination->tile == here->tile)
                    {
                        if (here->id != person->inside)
                            Map_UnlinkPersonFromTile(map, tile, person->index);
                    }
                    else
                    {
                        person->cooldown = 12;
                        if (here->id != person->home && here->id != person->target)
                        {
                            const GuestPtr<BuildingType> type = typeOf(here);
                            if ((type->flags & type_flag::kPeopleInside) != 0 && here->occupants != 0)
                                --here->occupants;
                        }
                        if (person->inside != person->home && person->inside != person->target)
                        {
                            const GuestPtr<BuildingType> type = typeOf(destination);
                            if ((type->flags & type_flag::kPeopleInside) != 0)
                                ++destination->occupants;
                        }
                        person->flags = static_cast<uint16_t>(person->flags & ~person_flag::kRuns);
                        person->flags = static_cast<uint16_t>(person->flags & ~person_flag::kUmbrella);
                        if (city->weatherToday == weather::kRain || city->weatherToday == weather::kSnow)
                            person->flags = static_cast<uint16_t>(person->flags | person_flag::kUmbrella);
                        else if ((static_cast<int32_t>(Random_Next()) & 7) == 3)
                            person->flags = static_cast<uint16_t>(person->flags | person_flag::kRuns);
                        person->destination = here->id;
                        if ((person->flags & person_flag::kHasCar) != 0)
                        {
                            // A person with a car (flag 8) drives unless the trip from home or the target is short (under
                            // 9 tiles) or ends at a building that does not keep people inside: the family's car on this
                            // tile, without a driver, takes the person (flag 4) off the tile.
                            const GuestPtr<MapObject> homeObject = Map_GetRecord(map, person->home);
                            const GuestPtr<MapObject> targetObject = Map_GetRecord(map, person->target);
                            const GuestPtr<BuildingType> destinationType = typeOf(destination);
                            bool drive = true;
                            if (here->tile == homeObject->tile || here->tile == targetObject->tile)
                            {
                                const ps2f apart = Path_TileDistance(static_cast<int>(cls.address), destination->tile, here->tile);
                                if (apart < ps2f(9.0f) || (destinationType->flags & type_flag::kPeopleInside) == 0)
                                    drive = false;
                            }
                            if (drive)
                            {
                                const GuestPtr<MapPerson> car = Map_FindVehicleOnTile(map, person->home, here->tile);
                                if (car && car->target == kNoPerson)
                                {
                                    car->inside = person->inside;
                                    car->target = person->index;
                                    person->flags = static_cast<uint16_t>(person->flags | person_flag::kAwayByCar);
                                    Map_UnlinkPersonFromTile(map, tile, person->index);
                                    return;
                                }
                            }
                        }
                    }
                }
            }
        }

        if ((person->flags & person_flag::kOffTile) != 0)
        {
            const ps2f edge = 63.0f;
            const auto clampToEdge = [&](ps2f v) {
                if (v < -edge)
                    return -edge;
                return v <= edge ? v : edge;
            };
            person->x = clampToEdge(person->x);
            person->z = clampToEdge(person->z);
            const int fileX = sdk::fptosi(centre + person->x);
            const int fileZ = sdk::fptosi(centre - person->z);
            const GuestPtr<MapObject> onTile = Map_GetTileObject(map, fileX, fileZ);
            if (person->inside != kNoObject)
            {
                const GuestPtr<MapObject> building = Map_GetRecord(map, person->inside);
                MapObj_AddPerson(map, building->tile == onTile->tile ? building->id : onTile->id, person->index);
            }
            else
                MapObj_AddPerson(map, onTile->id, person->index);
        }
        person->flags = static_cast<uint16_t>(person->flags & ~person_flag::kDrawn);
    }

    // A person inside a building (not 0x3F80) is checked against the schedule: nothing happens for a person with flag 0x20 or 4, or
    // with flag 0x200 while the city's clock is below 0xC4E0, or whose activity is the building's one. Otherwise a
    // person with flag 0x200 walks on from the building's tile, and any other leaves the building (outside, walking to nowhere,
    // flag 0x100 and the cool-down cleared).
    void Person_CheckBuilding(GuestPtr<CharClass>, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        if (person->inside == kNoObject)
            return;
        if ((person->flags & person_flag::kHeldByEvent) != 0)
            return;
        if ((person->flags & person_flag::kWaitsForFollow) != 0 && city->clock < clockTime(14))
            return;
        if ((person->flags & person_flag::kAwayByCar) != 0)
            return;
        if (Schedule_GetBuildingActivity(city, person) == person->activity)
            return;
        if ((person->flags & person_flag::kWaitsForFollow) != 0)
            person->walkTile = Map_GetRecord(city->map, person->inside)->tile;
        else
        {
            person->inside = kNoObject;
            person->walkTile = kNoTile;
            person->flags = static_cast<uint16_t>(person->flags & ~person_flag::kWalking);
            person->cooldown = 0;
        }
    }

    GuestPtr<CharClass> Person_dtor(GuestPtr<CharClass> cls, int16_t deleteFlag)
    {
        if (cls)
        {
            cls->vtable = globals::kPersonVtable;
            CharType_dtor(cls, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(cls.address);
        }
        return cls;
    }

    // ---- neighbours on the same or the next tile

    // Whether, on the tile (x, z) or the eight around it, someone with a higher index who is outdoors and
    // that is a vehicle stands within 0.8 of `person`.
    int Char_CheckNeighbourTile(GuestPtr<CharClass>, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, int x, int z)
    {
        port::GuestLocal<uint16_t> cursor;
        port::GuestLocal<Vec4> offset;
        for (uint32_t i = 0; i < 9; ++i)
        {
            const int stepX = port::load<int32_t>(globals::kNeighbourStepX + 4u * i);
            const int stepZ = port::load<int32_t>(globals::kNeighbourStepZ + 4u * i);
            *cursor = Map_GetTileObject(city->map, x + stepX, z + stepZ)->firstPerson;
            for (;;)
            {
                GuestPtr<MapPerson> other;
                do
                    other = People_Next(city->map, cursor);
                while (other && (other->index == person->index || (charClassOf(*other)->flags & class_flag::kVehicle) == 0));
                if (!other)
                    break;
                if (person->index < other->index && other->inside != kNoObject &&
                    groundDistance(*person, *other, offset) <= ps2f(0.8f))
                    return 1;
            }
        }
        return 0;
    }

    // ---- the way through the road blocks

    namespace
    {
        // path: the distance between two tiles on the ground plane, on VU0, through three stack slots of the
        // caller's: only x and z go into `from` and `to`, so their y and w lanes (converted and subtracted too)
        // are whatever the stack held, and callers keep the slots where the original had them.
        ps2f tileDistanceIn(GuestPtr<Vec4> from, GuestPtr<Vec4> to, GuestPtr<Vec4> result, uint32_t tileA, uint32_t tileB)
        {
            using namespace vu0;
            const auto put = [](GuestPtr<Vec4> slot, uint32_t tile) {
                const int t = static_cast<int>(tile & 0xFFFFu);
                port::store<int32_t>(slot.address, t % 128);
                port::store<int32_t>(slot.address + 8u, t / 128);
            };
            put(from, tileA);
            put(to, tileB);
            vf(4) = load(from);
            vf(5) = load(to);
            set(vf(4), itof0(vf(4)), XYZW);
            set(vf(5), itof0(vf(5)), XYZW);
            set(vf(6), sub(vf(5), vf(4)), XYZW);
            set(vf(7), mul(vf(6), vf(6)), X | Z);
            set(vf(8), add(vf(7), lane(vf(7), 2)), X);
            q() = sqrtQ(x(vf(8)));
            set(vf(9), add(vf(0), _mm_set1_ps(q())), XYZW);
            store(result, vf(9));
            return result->x;
        }
    }

    // The distance between two tiles on the ground plane (tileDistanceIn), its slots declared to land
    // where the original's are (result at entry sp - 0x10, to at - 0x20, from at - 0x30).
    ps2f Path_TileDistance(int, uint32_t tileA, uint32_t tileB)
    {
        port::GuestLocal<Vec4> result;
        port::GuestLocal<Vec4> to;
        port::GuestLocal<Vec4> from;
        return tileDistanceIn(from, to, result, tileA, tileB);
    }

    // The link (roadLinks, a road block tile) to take from road block `from` towards road block `target`.
    // Each link of `from` is followed, turning at bends (shapes 3, 6, 9, 0xC), for up to 9 blocks; skipped
    // are the direction of the block edge the person stands within 0.05 of, and paths that reach the person's
    // previous waypoint (previousTile), no road, or a dead end. Reaching one of `target`'s links returns that first link at once;
    // reaching a junction (shapes 7, 0xB, 0xD, 0xE, 0xF) keeps it when the junction lies nearer to one of
    // `target`'s links than any before (within 128 tiles). Returns 0x4000 when nothing qualifies. The tile
    // distance goes through this function's own slots, as in the original: from (link) at entry sp - 0x10, to
    // (junction) at - 0x20, result at - 0x30. They are declared before the first guest call so that fmodf's
    // frame stays below them, as in the original.
    uint16_t Path_PickRoadLink(GuestPtr<CharClass>, GuestPtr<CityScene> city, GuestPtr<MapObject> target, GuestPtr<MapObject> from,
                               GuestPtr<MapPerson> person)
    {
        port::GuestLocal<Vec4> linkSlot;
        port::GuestLocal<Vec4> junctionSlot;
        port::GuestLocal<Vec4> distanceSlot;
        const ps2f blockSize = 2.0f, edge = 0.05f, farEdge = 1.95f;
        const ps2f inX = sdk::fmodf(ps2f(128.0f) + person->x, blockSize);
        const ps2f inZ = sdk::fmodf(ps2f(128.0f) + person->z, blockSize);
        int skip = -1;
        if (inZ < edge)
            skip = 2;
        else if (!(inZ <= farEdge))
            skip = 0;
        else if (inX < edge)
            skip = 3;
        else if (!(inX <= farEdge))
            skip = 1;

        const auto links = [](GuestPtr<MapObject> block) { return block.field(&MapObject::roadLinks); };
        ps2f nearest = 128.0f;
        uint16_t result = kNoTile;
        for (int dir = 0; dir < 4; ++dir)
        {
            if (dir == skip)
                continue;
            uint16_t tile = links(from)[dir];
            int heading = dir;
            for (int step = 1; step < 10; ++step)
            {
                if (tile == kNoTile || tile == person->previousTile)
                    break;
                if (Map_TileIndexWalkable(city->map, tile) == 0)
                    break;
                const GuestPtr<MapObject> block = Map_GetTileFirstObject(city->map, tile);
                for (int i = 0; i < 4; ++i)
                    if (links(target)[i] == tile)
                        return links(from)[dir];
                const int shape = block->variant;
                if (shape == 7 || shape == 0xB || shape == 0xD || shape == 0xE || shape == 0xF)
                {
                    for (int i = 0; i < 4; ++i)
                    {
                        const uint16_t link = links(target)[i];
                        if (link == kNoTile)
                            continue;
                        const ps2f distance = tileDistanceIn(linkSlot, junctionSlot, distanceSlot, link, tile);
                        if (distance < nearest)
                        {
                            result = links(from)[dir];
                            nearest = distance;
                        }
                    }
                    break;
                }
                if (shape == 3)
                    heading = heading == 2 ? 1 : heading == 3 ? 0 : heading;
                else if (shape == 6)
                    heading = heading == 0 ? 1 : heading == 3 ? 2 : heading;
                else if (shape == 9)
                    heading = heading == 1 ? 0 : heading == 2 ? 3 : heading;
                else if (shape == 0xC)
                    heading = heading == 0 ? 3 : heading == 1 ? 2 : heading;
                else
                    break;
                tile = links(block)[heading];
            }
        }
        return result;
    }

    // The next waypoint for `person` at `tile`, towards the building it is bound for (inside). Each person
    // gets one every eighth frame (index % 8 = frame counter % 8); other frames return 0x4000 and change nothing.
    // The waypoint becomes its walkTile and the old one its previousTile, except that on a bend previousTile stays.
    //  - On a road, to a building with people inside (type flag 0x40) and a road entrance: the building itself
    //    from the entrance block; the entrance block when it links to this one; else this block's link that the
    //    entrance block links to as well (the entrance block when the two line up in x or z); else
    //    mm_Path_PickRoadLink's link, or the entrance block when it finds none.
    //  - On a road, to any other building: this block's link (not back to previousTile) nearest the building, when
    //    nearer than this block; else the building.
    //  - Off the road: a building with people inside and a road entrance is left by it; within 8 tiles the
    //    building itself; else the first road within two block steps (by distance, then direction), or the first
    //    tile of another object stepping diagonally towards the building.
    // The original's frame is reserved whole: the tile distances use its slots and those of the callees.
    uint16_t Path_NextWaypoint(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, int tile)
    {
        port::GuestFrame<0xF0> frame;
        if ((person->index & 7) != (globals::frameCounter.get() & 7))
            return kNoTile;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<MapObject> dest = Map_GetRecord(city->map, person->inside);
        const auto links = [](GuestPtr<MapObject> block) { return block.field(&MapObject::roadLinks); };
        const auto linksTo = [&](GuestPtr<MapObject> block, uint16_t to) {
            for (int i = 0; i < 4; ++i)
                if (links(block)[i] == to)
                    return true;
            return false;
        };
        const auto peopleInside = [](GuestPtr<MapObject> obj) { return (globals::buildingTypeFlags(obj->type) & type_flag::kPeopleInside) != 0; };
        const auto advance = [&](uint16_t waypoint) {
            person->previousTile = person->walkTile;
            person->walkTile = waypoint;
            return waypoint;
        };

        GuestPtr<MapObject> here = Map_GetTileFirstObject(city->map, tile);
        if (Map_TileIndexWalkable(city->map, static_cast<uint32_t>(tile)) != 0)
        {
            if (peopleInside(dest) && Map_TileIndexWalkable(city->map, dest->entranceTile) != 0)
            {
                const GuestPtr<MapObject> entrance = Map_GetTileFirstObject(city->map, dest->entranceTile);
                uint16_t waypoint;
                if (entrance->tile == here->tile)
                    waypoint = dest->tile;
                else if (linksTo(entrance, here->tile))
                    waypoint = entrance->tile;
                else
                {
                    uint16_t shared = kNoTile;
                    for (int i = 0; i < 4; ++i)
                        if (links(here)[i] != kNoTile && linksTo(entrance, links(here)[i]))
                        {
                            shared = links(here)[i];
                            break;
                        }
                    if (shared != kNoTile)
                    {
                        const bool inLine = here->tile % 128 == entrance->tile % 128 || here->tile / 128 == entrance->tile / 128;
                        waypoint = inLine ? entrance->tile : shared;
                    }
                    else
                    {
                        const uint16_t pick = Path_PickRoadLink(cls, city, entrance, here, person);
                        waypoint = pick != kNoTile ? pick : entrance->tile;
                    }
                }
                const int shape = here->variant;
                if (shape == 3 || shape == 6 || shape == 9 || shape == 0xC)
                {
                    person->walkTile = waypoint;
                    return waypoint;
                }
                return advance(waypoint);
            }
            const uint16_t back = person->previousTile;
            const uint16_t goal = dest->tile;
            uint16_t waypoint = goal;
            ps2f nearest = Path_TileDistance(static_cast<int>(cls.address), here->tile, goal);
            for (int dir = 0; dir < 4; ++dir)
            {
                const uint16_t link = links(here)[dir];
                if (link == kNoTile || link == back)
                    continue;
                const ps2f distance = Path_TileDistance(static_cast<int>(cls.address), link, goal);
                if (distance < nearest)
                {
                    waypoint = links(here)[dir];
                    nearest = distance;
                }
            }
            return advance(waypoint);
        }

        here = Map_GetTileFirstObject(city->map, tile);
        if (peopleInside(here) && Map_TileIndexWalkable(city->map, here->entranceTile) != 0)
            return advance(here->entranceTile);
        const GuestPtr<Vec4> from{sp + 0xE0u}, to{sp + 0xD0u}, result{sp + 0xC0u};
        if (tileDistanceIn(from, to, result, here->tile, dest->tile) < ps2f(8.0f))
            return advance(dest->tile);
        const int x = here->tile % 128, z = here->tile / 128;
        for (int ring = 0; ring < 3; ++ring)
            for (int dir = 0; dir < 4; ++dir)
            {
                const int tx = x + ring * port::load<int32_t>(globals::kPathStepX + 4u * static_cast<uint32_t>(dir));
                const int tz = z + ring * port::load<int32_t>(globals::kPathStepZ + 4u * static_cast<uint32_t>(dir));
                if (Map_TileWalkable(city->map, tx, tz) == 0)
                    continue;
                const uint16_t road = Map_GetTileObject(city->map, tx, tz)->tile;
                if (road != kNoTile)
                    return advance(road);
                ring = 3; // a road object without a tile: on to the stepping below, as in the original
                break;
            }
        const int goalX = dest->tile % 128, goalZ = dest->tile / 128;
        const int stepX = goalX < x ? -1 : (x < goalX ? 1 : 0);
        const int stepZ = goalZ < z ? -1 : (z < goalZ ? 1 : 0);
        int tx = x, tz = z;
        uint16_t next;
        do
        {
            tx += stepX;
            tz += stepZ;
            next = Map_GetTileObject(city->map, tx, tz)->tile;
        } while (next == here->tile);
        return advance(next);
    }

    // ---- schedules (SCHEDULE.BIN)

    // Loads DATA\BIN\SCHEDULE.BIN whole.
    void Schedule_Load()
    {
        port::GuestLocal<GameFile> file;
        File_ctor(file, 0);
        globals::scheduleData.set(static_cast<uint32_t>(File_LoadWhole(file, GuestPtr<char>{globals::kPathScheduleBin},
                GuestPtr<int32_t>{0u})));
        File_dtor(file, -1);
    }

    // The schedule a family member follows (schedule::). Up to 18 by age: a small child, daycare from 4, primary school from 7,
    // junior high from 13, high school from 16. The head of the family, and everyone in homes whose type has its own schedule,
    // keeps the home type's (a head under 24 in Student Accom goes to university). A spouse (member 1) minds a child under 2 or
    // takes one under 6 to daycare; without one, a wife works or goes shopping, a husband has a job or none, by the family's
    // number. Other adults draw from the same rows; from 60 on it is the seniors'.
    uint8_t Schedule_Evaluate(uint32_t family, int member)
    {
        const GuestPtr<Family> record = Family_Get(static_cast<int>(family), 0);
        const GuestPtr<FamilyMember> self = GuestPtr<FamilyMember>::of(record->members[0]) + member;
        const uint8_t age = self->age;
        int children = 0; // 1: a child under 2, 2: one under 6 (and none under 2)
        const uint32_t count = record->memberCount;
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint8_t years = (GuestPtr<FamilyMember>::of(record->members[0]) + static_cast<int32_t>(i))->age;
            if (years < 2)
                children = 1;
            else if (years < 6 && children == 0)
                children = 2;
        }
        const bool female = (self->flags & member_flag::kFemale) != 0;
        const int type = Family_GetTypeIndex(static_cast<int>(family & 0xFFFFu));
        const uint32_t typeFlags = globals::buildingType(static_cast<uint32_t>(type))->flags;
        const auto spouse = [&]() -> uint8_t {
            if (children == 1)
                return schedule::kBabyAtHome;
            if (children == 2)
                return schedule::kChildInDaycare;
            if (!female)
                return port::load<uint8_t>(globals::kScheduleRowsAdults + ((family + static_cast<uint32_t>(member)) & 1u));
            return port::load<uint8_t>(globals::kScheduleRowsWives +
                                       static_cast<uint32_t>(remainder(static_cast<int32_t>(family + static_cast<uint32_t>(member)), 3)));
        };
        if (age < 4)
            return schedule::kSmallChild;
        if (age < 7)
            return schedule::kDaycare;
        if (age < 13)
            return schedule::kPrimarySchool;
        if (age < 16)
            return schedule::kJuniorHigh;
        if (age < 19)
            return schedule::kHighSchool;
        if (age < 24)
        {
            if ((typeFlags & type_flag::kOwnSchedule) != 0)
                return schedule::kHomeType;
            if (member == 0)
                return type == types::kStudentAccom ? schedule::kUniversity : schedule::kHomeType;
            if (member == 1)
                return spouse();
            return port::load<uint8_t>(globals::kScheduleRowsYoungAdults +
                                       static_cast<uint32_t>(remainder(static_cast<int32_t>(family + static_cast<uint32_t>(member)), 3)));
        }
        if (age < 60)
        {
            if ((typeFlags & type_flag::kOwnSchedule) != 0 || member == 0)
                return schedule::kHomeType;
            if (member == 1)
                return spouse();
            return port::load<uint8_t>(globals::kScheduleRowsAdults +
                                       static_cast<uint32_t>(remainder(static_cast<int32_t>(family + static_cast<uint32_t>(member)), 3)));
        }
        if ((typeFlags & type_flag::kOwnSchedule) != 0 || member == 0)
            return schedule::kHomeType;
        if (member == 1)
            return children == 1 ? schedule::kBabyAtHome : (children == 2 ? schedule::kChildInDaycare : schedule::kSenior);
        return schedule::kSenior;
    }

    namespace
    {
        // The schedule table (0x1BDBAC points at it) has rows of 96 bytes: 24 hours for each of four variants (+2 in a holiday month, +1
        // in bad weather). The column of the hour is the city's clock shifted back by a spread of the family member (the square root
        // bits of 6 * family + member, mod 3600), so people do not all change at the same second.
        uint8_t scheduleByte(GuestPtr<CityScene> city, uint32_t family, int member, uint32_t row)
        {
            int32_t shifted = city->clock - static_cast<int32_t>(Math_SqrtBits(member + 6 * static_cast<int>(family))) % 3600;
            if (shifted < 0)
                shifted += 86400;
            int variant = (city->flags & city_flag::kHolidayMonth) != 0 ? 2 : 0;
            if (city->weatherToday != 0)
                variant += 1;
            return port::load<uint8_t>(globals::scheduleData.get() + 96u * row + static_cast<uint32_t>(shifted / 3600 + 24 * variant));
        }

        // The row of a schedule: its own number, or for kHomeType the type's row, counted on from there.
        uint32_t scheduleRow(uint32_t entry, uint32_t type)
        {
            return entry == schedule::kHomeType ? globals::buildingType(type)->schedule + static_cast<uint32_t>(schedule::kHomeType) : entry;
        }
    }

    // The schedule of a family member at this hour, its upper three bits: when they are set, the activity of the
    // building type of the family, else 0.
    uint8_t Schedule_BusinessActivity(GuestPtr<CityScene> city, uint32_t family, int member)
    {
        const int type = Family_GetTypeIndex(static_cast<int>(family & 0xFFFFu));
        const uint32_t row = scheduleRow(Schedule_Evaluate(family, member), static_cast<uint32_t>(type));
        const uint32_t byte = scheduleByte(city, family, member, row);
        return ((byte >> 5) & 7u) == 0 ? 0 : globals::buildingType(static_cast<uint32_t>(type))->activity;
    }

    // The same lookup's activity: the low five bits of the schedule byte.
    uint8_t Schedule_MemberActivity(GuestPtr<CityScene> city, uint32_t family, int member)
    {
        const int type = Family_GetTypeIndex(static_cast<int>(family & 0xFFFFu));
        const uint32_t row = scheduleRow(Schedule_Evaluate(family, member), static_cast<uint32_t>(type));
        return scheduleByte(city, family, member, row) & 0x1Fu;
    }

    namespace
    {
        // The row a person's schedule uses (worked out first when it was not chosen yet): everyone's during the farewell party,
        // that of the ill, else the schedule's own.
        uint32_t personScheduleRow(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
        {
            if (person->schedState == schedule::kNotChosen)
                person->schedState = Schedule_Evaluate(person->family, person->member);
            const GuestPtr<MapObject> home = Map_GetRecord(city->map, person->home);
            const bool ill = (person->flags & person_flag::kIllToday) != 0;
            if (CityScene_InFarewellParty(city) != 0)
                return schedule::kPartyRow;
            if (ill)
                return schedule::kIllRow;
            return scheduleRow(person->schedState, home->type);
        }
    }

    // What the person's schedule makes of the building it heads for (the target, or home with none): the kind of the
    // building type's activity when the schedule byte's upper part is not 0, else 0.
    uint8_t Schedule_GetActivity(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        const uint32_t row = personScheduleRow(city, person);
        const uint32_t byte = scheduleByte(city, person->family, person->member, row);
        if (((byte >> 5) & 7u) == 0)
            return 0;
        const GuestPtr<MapObject> goal = person->target == kNoObject ? Map_GetRecord(city->map, person->home) : Map_GetRecord(city->map, person->target);
        return typeOf(goal)->activity;
    }

    // The same lookup's activity: the low five bits of the person's schedule byte.
    uint8_t Schedule_GetBuildingActivity(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        const uint32_t row = personScheduleRow(city, person);
        return scheduleByte(city, person->family, person->member, row) & 0x1Fu;
    }

    // A person's schedule row (SCHEDULE.BIN, 0x60 bytes each): 29 during a farewell party, 30 when ill (person flag 0x10),
    // for schedule state 15 the home type's own (15 + its schedule), else the state's row.
    int Schedule_PickEntry(int, int, int homeType, int state, int party, int ill)
    {
        const uint32_t base = globals::scheduleData.get();
        if (party != 0)
            return static_cast<int>(base + 29u * 0x60u);
        if (ill != 0)
            return static_cast<int>(base + 30u * 0x60u);
        if (state == 15)
        {
            const uint32_t own = globals::buildingType(static_cast<uint32_t>(homeType))->schedule;
            return static_cast<int>(base + (own + 15u) * 0x60u);
        }
        return static_cast<int>(base + static_cast<uint32_t>(state) * 0x60u);
    }

    PORT_FN(CharType_ctor);
    PORT_FN(CharType_TickSlots);
    PORT_FN(CharType_ClearSlots);
    PORT_FN(CharType_Draw);
    PORT_FN(CharType_DrawAt);
    PORT_FN(CharType_Slot18);
    PORT_FN(CharType_Update);
    PORT_FN(CharType_LoadAll);
    PORT_FN(CharType_dtor);
    PORT_FN(Person_ctor);
    PORT_FN(Person_TurnToPlayer);
    PORT_FN(Person_FindBuildingInList);
    PORT_FN(Person_TargetSchool);
    PORT_FN(Person_TargetField);
    PORT_FN(Person_TickCounters);
    PORT_FN(Person_UpdatePose);
    PORT_FN(Person_Walk);
    PORT_FN(Person_ProbeTile);
    PORT_FN(Person_BuildingHasRoom);
    PORT_FN(Person_TargetVisit);
    PORT_FN(Person_TakeToDaycare);
    PORT_FN(Person_FindIdleOfType);
    PORT_FN(Person_IsAtBuilding);
    PORT_FN(Person_IsOnOpenTile);
    PORT_FN(Person_Distance);
    PORT_FN(Person_ExitBuilding);
    PORT_FN(Person_IsNearBuilding);
    PORT_FN(Person_PickShopNearby);
    PORT_FN(Person_PickUpFromDaycare);
    PORT_FN(Person_ChooseDestination);
    PORT_FN(Person_Draw);
    PORT_FN(Person_DrawAt);
    PORT_FN(Person_Update);
    PORT_FN(Person_CheckBuilding);
    PORT_FN(Person_dtor);
    PORT_FN(Char_CheckNeighbourTile);
    PORT_FN(Path_TileDistance);
    PORT_FN(Path_PickRoadLink);
    PORT_FN(Path_NextWaypoint);
    PORT_FN(Schedule_Load);
    PORT_FN(Schedule_Evaluate);
    PORT_FN(Schedule_BusinessActivity);
    PORT_FN(Schedule_MemberActivity);
    PORT_FN(Schedule_GetActivity);
    PORT_FN(Schedule_GetBuildingActivity);
    PORT_FN(Schedule_PickEntry);
}
