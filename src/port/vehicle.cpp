// Vehicles: the character class of the cars (CHARTYPE.BIN kind 2), their speed behind one another and at junctions, and
// moving along the road blocks.

#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

namespace mm
{
    // The vehicle class (CHARTYPE.BIN records of kind 2), a CharType with its own vtable.
    GuestPtr<CharClass> Vehicle_ctor(GuestPtr<CharClass> cls, GuestPtr<CharTypeRecord> record)
    {
        CharType_ctor(cls, record);
        cls->vtable = globals::kVehicleVtable;
        return cls;
    }

    // The vehicle class's draw slot, a vehicle on the terrain, while there is room for another
    // instance (fewer than 1800 queued, fewer than the limit at 0x1BD980 of the limited ones). Marks the person
    // drawn (flag 0x1000) and eases its height towards the ground: 0.1 per frame within 0.2 of it, straight
    // onto it beyond. Only a person at height 0.5 or below is drawn: lit (colour w word 12) before 4:00 and
    // from 17:00 unless target (the driver) holds 6000 (compared as a person id here), as node 7 or 8 of the first model
    // part when its home is of type 0xAF or 0xB1 (the spaceman's and the caveman's), else node (own index % 7), turned by place.w about y
    // and moved to place.xyz.
    void Vehicle_Draw(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, GuestPtr<Vec4> colour,
                    int flags, GuestPtr<Vec4> place)
    {
        if (!(globals::instanceCount.get() + 1 < 0x708))
            return;
        if (!(globals::instanceLimitedCount.get() + 1 < globals::instanceLimit.get()))
            return;
        person->flags |= person_flag::kDrawn;
        port::GuestFrame<0x70> frame; // Map_SampleHeight's stack vectors land where they did in the original
        const ps2f ground = Map_SampleHeight(city->map, person->x, person->z);
        const ps2f y = person->y;
        const ps2f snap = 0.2f, ease = 0.1f;
        if (y < ground)
        {
            const ps2f raised = y + ease;
            if (!(ground - y <= snap) || !(raised <= ground))
                person->y = ground;
            else
                person->y = raised;
        }
        else if (!(y <= ground))
        {
            const ps2f lowered = y - ease;
            if (!(y - ground <= snap) || lowered < ground)
                person->y = ground;
            else
                person->y = lowered;
        }
        if (!(person->y <= ps2f(0.5f)))
            return;
        const int clock = city->clock;
        const bool night = clock >= clockTime(17) || clock < clockTime(4);
        port::store<int32_t>(colour.field(&Vec4::w).address, night && person->target != kNoPerson ? 12 : 0); // colour table entry
        const int homeType = Map_GetRecord(city->map, person->home)->type;
        const int node = homeType == 0xAF ? 7 : homeType == 0xB1 ? 8 : person->index % 7;
        const GuestPtr<A3DObject> model{cls->parts[0].address};
        const GuestPtr<Vec4> matrix = worldMatrix(modelNode(model, node));
        sdk::sceVu0RotMatrixY(matrix.address, globals::kIdentityMatrix, place->w);
        matrix[3].x = place->x;
        matrix[3].y = place->y;
        matrix[3].z = place->z;
        Instance_DrawNodeLimited(GuestPtr<A3DObject>{cls->parts[0].address}, colour, node, flags);
    }

    namespace
    {
        using SpeedUpdate = void (*)(GuestPtr<CharClass>, GuestPtr<CityScene>, GuestPtr<MapPerson>, GuestPtr<MapObject>, int, ps2f, ps2f);

        // A vehicle's step from tile `tile` (object `obj`). When it steers (mode A: on one frame in
        // four, by its index), it aims at the middle of its waypoint's object (walkTile), straight along an axis
        // when that is within 0.01, and its speed is updated for its offset within its two-tile block: off
        // road with the tiles-around test; on road for the way it heads (within pi/4), aiming pi/8 off that
        // way to get back into its lane (0.2 to 0.3 from the block's middle line, to the same side of its
        // heading whichever way it goes, so opposite ways keep apart). It turns by at most `turnStep` a frame
        // (taking the aim outright when that is nearer, or when the gap is at least 2 pi less a step). Every
        // frame it moves a 10000th of its speed along its heading, and leaves the tile's list when the move
        // takes it to another tile (unless flagged 0x800). The original's frame is reserved whole.
        void moveVehicle(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> vehicle, GuestPtr<MapObject> obj,
                         int tile, bool everyFourthFrame, ps2f turnStep, ps2f snapLimit, SpeedUpdate updateSpeed)
        {
            using namespace vu0;
            port::GuestFrame<0xF0> frame;
            const uint32_t sp = frame.ptr().address;
            const GuestPtr<Vec4> turn{sp + 0x70u}, goal{sp + 0xB0u}, here{sp + 0xC0u}, way{sp + 0xD0u}, step{sp + 0xE0u};
            const ps2f pi = 3.1415927f, twoPi = 6.2831855f, halfPi = 1.5707964f;
            const ps2f quarterPi = 0.7853982f, threeQuartersPi = 2.3561945f;
            const ps2f eighthPi = 0.3926991f, threeEighthsPi = 1.1780972f;
            const ps2f fiveEighthsPi = 1.9634955f, sevenEighthsPi = 2.7488937f;
            if (!everyFourthFrame || (vehicle->index & 3u) == (static_cast<uint32_t>(globals::frameCounter.get()) & 3u))
            {
                const GuestPtr<MapObject> target = Map_GetTileFirstObject(city->map, vehicle->walkTile);
                const ps2f size = fromInt(typeOf(target)->size);
                const ps2f centre = 64.0f;
                goal->w = 1.0f;
                goal->z = (fromInt(128 - vehicle->walkTile / 128) - centre) - size / ps2f(2.0f);
                goal->y = 0.0f;
                here->w = 1.0f;
                goal->x = (fromInt(vehicle->walkTile % 128) - centre) + size / ps2f(2.0f);
                here->z = vehicle->z;
                here->y = 0.0f;
                here->x = vehicle->x;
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

                const ps2f one = 1.0f, two = 2.0f, offset = 128.0f;
                const ps2f dx = sdk::fmodf(offset + vehicle->x, two) - one;
                const ps2f dz = sdk::fmodf(offset + vehicle->z, two) - one;
                if (Map_TileIndexWalkable(city->map, obj->tile) == 0)
                    updateSpeed(cls, city, vehicle, obj, 4, dx, dz);
                else
                {
                    // Below `low` steer one way, up to `high` straight on, past it the other way.
                    const auto lane = [](ps2f along, ps2f low, ps2f high, ps2f below, ps2f straight, ps2f above) {
                        if (along < low)
                            return below;
                        return along <= high ? straight : above;
                    };
                    int dir;
                    if (!(aim < -quarterPi) && aim < quarterPi)
                    {
                        dir = 2;
                        aim = lane(dx, 0.2f, 0.3f, -eighthPi, 0.0f, eighthPi);
                    }
                    else if (!(aim < -quarterPi) && aim < threeQuartersPi)
                    {
                        dir = 3;
                        aim = lane(dz, -0.3f, -0.2f, fiveEighthsPi, halfPi, threeEighthsPi);
                    }
                    else if (!(aim < -threeQuartersPi) && aim < threeQuartersPi)
                    {
                        dir = 1;
                        aim = lane(dz, 0.2f, 0.3f, -fiveEighthsPi, -halfPi, -threeEighthsPi);
                    }
                    else
                    {
                        dir = 0;
                        aim = lane(dx, -0.3f, -0.2f, -sevenEighthsPi, -pi, sevenEighthsPi);
                    }
                    updateSpeed(cls, city, vehicle, obj, dir, dx, dz);
                }

                const ps2f gap = (pi + aim) - (pi + vehicle->heading);
                if ((!(gap < -turnStep) && gap < turnStep) || gap <= -snapLimit || !(gap < snapLimit))
                    vehicle->heading = aim;
                else if (gap < -pi || (!(gap < ps2f(0.0f)) && gap < pi))
                {
                    const ps2f h = vehicle->heading + turnStep;
                    vehicle->heading = h;
                    if (!(h < pi))
                        vehicle->heading = h - twoPi;
                }
                else
                {
                    const ps2f h = vehicle->heading - turnStep;
                    vehicle->heading = h;
                    if (h < -pi)
                        vehicle->heading = h + twoPi;
                }
            }

            sdk::sceVu0RotMatrixY(turn.address, globals::kIdentityMatrix, vehicle->heading);
            step->w = 1.0f;
            step->z = fromInt(-static_cast<int32_t>(vehicle->speed)) / ps2f(10000.0f);
            step->y = 0.0f;
            step->x = 0.0f;
            Math_MulMatVecVu0(step, turn, step);
            vehicle->x = vehicle->x + step->x;
            vehicle->z = vehicle->z + step->z;
            if ((vehicle->flags & person_flag::kOffTile) != 0)
                return;
            const int tileX = sdk::fptosi(ps2f(64.0f) + vehicle->x);
            const int tileZ = sdk::fptosi(ps2f(64.0f) - vehicle->z);
            if (static_cast<uint32_t>(tile) != static_cast<uint32_t>(tileX) + (static_cast<uint32_t>(tileZ) << 7))
                Map_UnlinkPersonFromTile(city->map, tile, vehicle->index);
        }
    }

    // char (vehicles): movement modes A and B. A steers on one frame in four and turns up to 0.16, B steers
    // every frame and turns up to 0.04 (with their own speed rules).
    void Vehicle_MoveUndrawn(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> vehicle, GuestPtr<MapObject> obj, int tile)
    {
        moveVehicle(cls, city, vehicle, obj, tile, true, 0.16f, 6.1231856f, Vehicle_UpdateSpeedUndrawn);
    }

    void Vehicle_MoveDrawn(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> vehicle, GuestPtr<MapObject> obj, int tile)
    {
        moveVehicle(cls, city, vehicle, obj, tile, false, 0.04f, 6.2431855f, Vehicle_UpdateSpeedDrawn);
    }

    namespace
    {
        // How hard a vehicle brakes, slows, follows and speeds up (movement modes A and B).
        struct SpeedRules
        {
            int brake;  // nearer than 1.2 to a vehicle ahead, or close to a junction against the lights
            int slow;   // further from a vehicle ahead on its block, or early on a junction's approach
            int follow; // speed divisor behind a vehicle on the next block
            int gain;   // on straight road, or with the tiles around clear
        };

        // A vehicle's speed (speed) for its step from block `obj` in direction `dir` (0..3: tile z down, x up,
        // z up, x down; world z runs against tile z), `dx` and `dz` its offset within its two-tile block
        // (-1..1). Other vehicles (class_flag::kVehicle) count when heading within 3pi/8 of the same way: the first
        // ahead of it on its block brakes it (to as low as 0) when nearer than 1.2, else slows it (to 150);
        // failing that, when the next block is road, the first anywhere on it brakes it the same or slows it
        // by its speed over `follow` (direction 3: only within 3). Else the next block decides: straight road
        // (shape 5 along z, 10 along x) here, there and on the block after speeds it up; a junction (shapes 7,
        // 11, 13, 14 and 15) against the lights (traffic phase 0 lets z through, 2 lets x) brakes it within a
        // quarter block of the junction, else slows it by 50 past its block's middle or by `slow`. Anything
        // else costs 5. Direction 4: a vehicle close by on the tiles around slows it by 15 (to 1), else it
        // speeds up to at most 300. The speed stays within that floor (otherwise 300) and 800.
        void updateVehicleSpeed(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> vehicle, GuestPtr<MapObject> obj,
                                int dir, ps2f dx, ps2f dz, const SpeedRules &rules)
        {
            port::GuestFrame<0xD0> frame; // the people cursor sits at the original's sp + 0xCE
            const GuestPtr<uint16_t> cursor{frame.ptr().address + 0xCEu};
            const int speed = vehicle->speed;
            const int x = obj->tile % 128, z = obj->tile / 128;
            int change = -5, floor = 300, ceiling = 800;
            const auto brake = [&](ps2f gap, int slow) {
                if (gap < ps2f(1.2f))
                {
                    change = rules.brake;
                    floor = 0;
                }
                else
                {
                    change = slow;
                    floor = 150;
                }
            };

            const auto lookAhead = [&] {
                static constexpr int kStepX[4] = {0, 1, 0, -1}, kStepZ[4] = {-1, 0, 1, 0};
                const bool alongZ = dir == 0 || dir == 2;
                const GuestPtr<MapObject> nextBlock = Map_GetTileObject(city->map, x + 2 * kStepX[dir], z + 2 * kStepZ[dir]);
                const GuestPtr<MapObject> blockAfter = Map_GetTileObject(city->map, x + 4 * kStepX[dir], z + 4 * kStepZ[dir]);
                // Headings within 3pi/8 of the way (as the original compares them, NaN included) and the gap ahead.
                const ps2f fiveEighthsPi = 1.9634955f, threeEighthsPi = 1.1780972f;
                const ps2f eighthPi = 0.3926991f, sevenEighthsPi = 2.7488937f;
                const auto sameWay = [&](ps2f h) {
                    switch (dir)
                    {
                    case 0: return h < -fiveEighthsPi || !(h < fiveEighthsPi);
                    case 1: return !(h < -sevenEighthsPi) && h < -eighthPi;
                    case 2: return !(h < -threeEighthsPi) && h < threeEighthsPi;
                    default: return !(h < eighthPi) && h < sevenEighthsPi;
                    }
                };
                const auto gapTo = [&](const MapPerson &other) -> ps2f {
                    switch (dir)
                    {
                    case 0: return other.z - vehicle->z;
                    case 1: return other.x - vehicle->x;
                    case 2: return vehicle->z - other.z;
                    default: return vehicle->x - other.x;
                    }
                };
                const auto inFront = [&](const MapPerson &other) {
                    switch (dir)
                    {
                    case 0: return !(other.z <= vehicle->z);
                    case 1: return !(other.x <= vehicle->x);
                    case 2: return other.z < vehicle->z;
                    default: return other.x < vehicle->x;
                    }
                };
                const auto nextVehicle = [&] {
                    GuestPtr<MapPerson> other;
                    do
                        other = People_Next(city->map, cursor);
                    while (other && (other->index == vehicle->index || (charClassOf(*other)->flags & class_flag::kVehicle) == 0));
                    return other;
                };

                *cursor = obj->firstPerson;
                while (const GuestPtr<MapPerson> other = nextVehicle())
                    if (sameWay(other->heading) && inFront(*other))
                    {
                        brake(gapTo(*other), rules.slow);
                        return;
                    }
                if (Map_TileIndexWalkable(city->map, nextBlock->tile) == 0)
                    return;
                *cursor = nextBlock->firstPerson;
                while (const GuestPtr<MapPerson> other = nextVehicle())
                    if (sameWay(other->heading))
                    {
                        const ps2f gap = gapTo(*other);
                        if (dir != 3 || gap < ps2f(3.0f))
                            brake(gap, -(speed / rules.follow));
                        return;
                    }

                const uint16_t straight = alongZ ? 5 : 10;
                const uint16_t shape = nextBlock->variant;
                if (shape == straight)
                {
                    if (obj->variant == straight && Map_TileIndexWalkable(city->map, blockAfter->tile) != 0 && blockAfter->variant == straight)
                        change = rules.gain;
                    return;
                }
                const bool junction = shape == 7 || shape == 11 || shape == 13 || shape == 14 || shape == 15;
                if (!junction || city->trafficPhase == (alongZ ? 0 : 2))
                    return;
                const ps2f along = alongZ ? dz : dx;
                const bool rising = dir == 0 || dir == 1;
                const bool close = rising ? !(along <= ps2f(0.5f)) : along < ps2f(-0.5f);
                const bool pastMiddle = rising ? !(along <= ps2f(0.0f)) : along < ps2f(0.0f);
                if (close)
                {
                    change = rules.brake;
                    floor = 0;
                }
                else
                {
                    change = pastMiddle ? -50 : rules.slow;
                    floor = 150;
                }
            };
            if (dir == 4)
            {
                if (Char_CheckNeighbourTile(cls, city, vehicle, x, z) != 0)
                {
                    change = -15;
                    floor = 1;
                }
                else
                {
                    change = rules.gain;
                    ceiling = 300;
                }
            }
            else if (dir >= 0 && dir < 4)
                lookAhead();

            const int next = speed + change;
            if (next < floor)
                vehicle->speed = static_cast<uint16_t>(floor);
            else
                vehicle->speed = static_cast<uint16_t>(ceiling < next ? ceiling : next);
        }
    }

    // char (vehicles): the speed of movement modes A and B, which differ only in their rules.
    void Vehicle_UpdateSpeedUndrawn(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> vehicle, GuestPtr<MapObject> obj,
                            int dir, ps2f dx, ps2f dz)
    {
        updateVehicleSpeed(cls, city, vehicle, obj, dir, dx, dz, {-180, -60, 40, 40});
    }

    void Vehicle_UpdateSpeedDrawn(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> vehicle, GuestPtr<MapObject> obj,
                            int dir, ps2f dx, ps2f dz)
    {
        updateVehicleSpeed(cls, city, vehicle, obj, dir, dx, dz, {-80, -20, 20, 10});
    }

    // One update of a vehicle (a person record of the vehicle classes, its driver the person in target, 6000 for none). With the
    // time flag 2 a vehicle in a building whose driver's activity has changed heads for the exit (walk tile = the building's tile).
    // Inside a building: on the building's own tile the driver gets out (the vehicle outside, both given the "nowhere" tiles, the
    // driver put where the vehicle is, no driver left); on another tile the vehicle follows the path (mm_Path_NextWaypoint at the
    // walk tile 0x4000 or on the tile of the first object at it) or moves by the kind of its class (flag 0x1000: B, else A), the
    // driver carried along. Outside: a counter (awayTime, 3 a call) runs to 0xFD20, when the vehicle is taken off its tile and put
    // back on its home's. With flag 0x800 the vehicle is then linked to the object under it (or its building); flag 0x1000 is cleared.
    void Vehicle_Update(GuestPtr<CharClass> cls, GuestPtr<CityScene> city, GuestPtr<MapPerson> vehicle, uint32_t timeFlags)
    {
        if ((timeFlags & 2u) != 0 && vehicle->inside != kNoObject && vehicle->target != kNoPerson)
        {
            const GuestPtr<MapPerson> driver = city->map->people + vehicle->target;
            if (Schedule_GetBuildingActivity(city, driver) != driver->activity)
                vehicle->walkTile = Map_GetRecord(city->map, vehicle->inside)->tile;
        }
        const int x = sdk::fptosi(ps2f(64.0f) + vehicle->x);
        const int z = sdk::fptosi(ps2f(64.0f) - vehicle->z);
        const int tile = x + (z << 7);
        const auto carryDriver = [&]() {
            const GuestPtr<MapPerson> driver = city->map->people + vehicle->target;
            driver->x = vehicle->x;
            driver->y = vehicle->y;
            driver->z = vehicle->z;
        };
        if (vehicle->inside != kNoObject)
        {
            vehicle->awayTime = 0;
            const GuestPtr<MapObject> building = Map_GetRecord(city->map, vehicle->inside);
            const GuestPtr<MapObject> here = Map_GetTileFirstObject(city->map, tile);
            if (building->tile == here->tile)
            {
                vehicle->inside = kNoObject;
                vehicle->destination = kNoObject;
                vehicle->walkTile = kNoTile;
                vehicle->previousTile = kNoTile;
                vehicle->speed = 0;
                const GuestPtr<MapPerson> driver = city->map->people + vehicle->target;
                driver->flags = static_cast<uint16_t>(driver->flags & ~person_flag::kAwayByCar);
                driver->inside = kNoObject;
                driver->destination = kNoObject;
                driver->walkTile = kNoTile;
                driver->previousTile = kNoTile;
                carryDriver();
                vehicle->target = kNoPerson;
            }
            else if (vehicle->walkTile == kNoTile || Map_GetTileFirstObject(city->map, vehicle->walkTile)->tile == here->tile)
                Path_NextWaypoint(cls, city, vehicle, tile);
            else
            {
                if ((vehicle->flags & person_flag::kDrawn) != 0)
                    Vehicle_MoveDrawn(cls, city, vehicle, here, tile);
                else
                    Vehicle_MoveUndrawn(cls, city, vehicle, here, tile);
                carryDriver();
            }
        }
        else
        {
            vehicle->awayTime = static_cast<uint16_t>(vehicle->awayTime + 3u);
            if (static_cast<int32_t>(vehicle->awayTime) >= 0xFD20)
            {
                Map_UnlinkPersonFromTile(city->map, tile, vehicle->index);
                vehicle->awayTime = 0;
                const uint32_t home = Map_GetRecord(city->map, vehicle->home)->tile;
                vehicle->x = ps2f(0.5f) + (fromInt(static_cast<int32_t>(home & 0x7Fu)) - ps2f(64.0f));
                vehicle->z = (fromInt(0x80 - static_cast<int32_t>(home >> 7)) - ps2f(64.0f)) - ps2f(0.5f);
                vehicle->walkTile = kNoTile;
                vehicle->previousTile = kNoTile;
            }
        }
        if ((vehicle->flags & person_flag::kOffTile) != 0)
        {
            const int cx = sdk::fptosi(ps2f(64.0f) + vehicle->x);
            const int cz = sdk::fptosi(ps2f(64.0f) - vehicle->z);
            const GuestPtr<MapObject> under = Map_GetTileObject(city->map, cx, cz);
            if (vehicle->inside != kNoObject)
            {
                const GuestPtr<MapObject> building = Map_GetRecord(city->map, vehicle->inside);
                MapObj_AddPerson(city->map, building->tile == under->tile ? building->id : under->id, vehicle->index);
            }
            else
                MapObj_AddPerson(city->map, under->id, vehicle->index);
        }
        vehicle->flags = static_cast<uint16_t>(vehicle->flags & ~person_flag::kDrawn);
    }

    // The character classes: their own vtable, then CharType_dtor's base state.
    GuestPtr<CharClass> Vehicle_dtor(GuestPtr<CharClass> cls, int16_t deleteFlag)
    {
        if (cls)
        {
            cls->vtable = globals::kVehicleVtable;
            CharType_dtor(cls, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(cls.address);
        }
        return cls;
    }

    PORT_FN(Vehicle_ctor);
    PORT_FN(Vehicle_Draw);
    PORT_FN(Vehicle_MoveUndrawn);
    PORT_FN(Vehicle_MoveDrawn);
    PORT_FN(Vehicle_UpdateSpeedUndrawn);
    PORT_FN(Vehicle_UpdateSpeedDrawn);
    PORT_FN(Vehicle_Update);
    PORT_FN(Vehicle_dtor);
}
