// What several files ask about a person on the map.

#pragma once

#include "game_functions.h"
#include "game_globals.h"
#include "sdk.h"

namespace mm
{
    // The tile a person stands on, from the position (z converted first, as the original does).
    inline uint32_t tileOf(GuestPtr<MapPerson> person)
    {
        const int z = sdk::fptosi(64.0f - person->z);
        const int x = sdk::fptosi(64.0f + person->x);
        return static_cast<uint16_t>(tileOf(x, z));
    }

    // The person of a family and member number on the map. The numbers come from halfwords, which the original hands on zero-extended.
    inline GuestPtr<MapPerson> findPerson(GuestPtr<CityMap> map, uint16_t family, uint16_t member)
    {
        return port::callGuest<GuestPtr<MapPerson>>(addr::Map_FindPersonEntry, map, family, member);
    }

    // The person is in no building and on the way to none.
    inline void putOutside(GuestPtr<MapPerson> person)
    {
        person->inside = kNoObject;
        person->destination = kNoObject;
        person->walkTile = kNoTile;
        person->previousTile = kNoTile;
    }

    // The person leaves the building they are in: one that is neither their home nor their target and counts its people (type flag
    // 0x40) loses one, and their walk tiles are cleared. When they were inside, v0 becomes the building (the actor functions leave it
    // there).
    inline void leaveBuilding(GuestPtr<CityScene> city, GuestPtr<MapPerson> person, int32_t &v0)
    {
        if (person->inside == kNoObject)
            return;
        const GuestPtr<MapObject> building = Map_GetRecord(city->map, person->inside);
        v0 = static_cast<int32_t>(building.address);
        if (building->id != person->home && building->id != person->target && (typeOf(building)->flags & type_flag::kPeopleInside) != 0 &&
            building->occupants > 0)
            --building->occupants;
        person->walkTile = kNoTile;
        person->previousTile = kNoTile;
        person->inside = kNoObject;
    }
}
