// Families: the per-family flags kept as bitsets over all family ids, the cache of family records, friendship, and the
// status bytes of the members the player has talked to.

#include "game_functions.h"
#include "game_globals.h"
#include "sdk.h"

namespace mm
{
    // ---- families

    // Families: member bytes, the three bitsets, the member status entries and the three counters.
    void Family_LoadState(GuestPtr<McManager> mc)
    {
        SaveFile_Read(mc, static_cast<int>(globals::kMemberBytes), 60000);
        SaveFile_Read(mc, static_cast<int>(globals::kFamiliesInCity), 0x4E4);
        SaveFile_Read(mc, static_cast<int>(globals::kFamiliesKnown), 0x4E4);
        SaveFile_Read(mc, static_cast<int>(globals::kFamiliesLeft), 0x4E4);
        SaveFile_Read(mc, static_cast<int>(globals::kMemberStatus), 0x400);
        SaveFile_Read(mc, static_cast<int>(globals::familiesInCity.address), 0xC);
    }

    // Friendship meter of a member (bits 0-6 of the member byte), capped at 120.
    uint8_t Family_GetFriendship(int family, int member)
    {
        const uint8_t meter = port::load<uint8_t>(globals::kMemberBytes + static_cast<uint32_t>(family * 6 + member)) & 0x7Fu;
        return meter > 120 ? 120 : meter;
    }

    // Band 0..4 of the friendship meter: 0, below 24, below 48, below 100, 100 and up.
    int Family_GetFriendshipBand(int family, int member)
    {
        const uint8_t meter = Family_GetFriendship(family, member);
        if (meter == 0)
            return 0;
        if (meter < 24)
            return 1;
        if (meter < 48)
            return 2;
        return meter < 100 ? 3 : 4;
    }

    // Building type index of a family id: the first entry of the sorted threshold table above it, 0 if none.
    int Family_GetTypeIndex(int family)
    {
        const uint32_t table = globals::familyTypeTable.get();
        const int32_t count = globals::familyTypeCount.get();
        for (int i = 0; i < count; ++i)
            if ((static_cast<uint32_t>(family) & 0xFFFFu) < port::load<uint16_t>(table + 2u * static_cast<uint32_t>(i)))
                return i;
        return 0;
    }

    // A family living in the city moves away: its bit goes from bitset A to bitset C, the moved-in count drops and
    // the left count rises.
    void Family_MoveAway(uint32_t family)
    {
        const int32_t id = static_cast<int32_t>(family);
        const uint32_t offset = static_cast<uint32_t>(4 * (id / 32));
        const uint32_t bit = 1u << (id & 31);
        const uint32_t inCity = port::load<uint32_t>(globals::kFamiliesInCity + offset);
        if ((inCity & bit) == 0)
            return;
        port::store<uint32_t>(globals::kFamiliesInCity + offset, inCity & ~bit);
        port::store<uint32_t>(globals::kFamiliesLeft + offset, port::load<uint32_t>(globals::kFamiliesLeft + offset) | bit);
        globals::familiesInCity.set(globals::familiesInCity.get() - 1);
        globals::familiesLeftSincePayday.set(globals::familiesLeftSincePayday.get() + 1);
    }

    // A family moves in: its bit in bitset A and both moved-in counters.
    void Family_MoveIn(uint32_t family)
    {
        const int32_t id = static_cast<int32_t>(family);
        const uint32_t word = globals::kFamiliesInCity + static_cast<uint32_t>(4 * (id / 32));
        port::store<uint32_t>(word, port::load<uint32_t>(word) | (1u << (id & 31)));
        globals::familiesInCity.set(globals::familiesInCity.get() + 1);
        globals::familiesJoinedSincePayday.set(globals::familiesJoinedSincePayday.get() + 1);
    }

    // The family's number in the Town's Pages: 19 followed by the low six digits of 97 * family + 6920, with
    // digits 1 to 5 in reverse order (digit k of the source lands at kPlace[k]).
    int Family_MakePhoneNumber(int family)
    {
        static constexpr int kPlace[6] = {1, 100000, 10000, 1000, 100, 10};
        int source = family * 0x61 + 0x1B08;
        int number = 0;
        for (int digit = 0; digit < 6; ++digit, source /= 10)
            number += (source % 10) * kPlace[digit];
        return number + 19000000;
    }

    // Forgets every family: the three bitsets, the two family tables, the member bytes and the counters.
    void Family_ResetState()
    {
        for (uint32_t i = 0; i < 0x139; ++i)
        {
            port::store<uint32_t>(globals::kFamiliesKnown + 4u * i, 0);
            port::store<uint32_t>(globals::kFamiliesInCity + 4u * i, 0);
            port::store<uint32_t>(globals::kFamiliesLeft + 4u * i, 0);
        }
        for (uint32_t i = 0; i < 0x100; ++i)
        {
            port::store<uint32_t>(globals::kFamilyTableB + 4u * i, 0);
            port::store<uint32_t>(globals::kFamilyTableA + 4u * i, 0);
        }
        for (uint32_t i = 0; i < 60000; ++i)
            port::store<uint8_t>(globals::kMemberBytes + i, 0);
        globals::familiesInCity.set(0);
        globals::familiesJoinedSincePayday.set(0);
        globals::familiesLeftSincePayday.set(0);
    }

    namespace
    {
        // Bit `family` of a bitset. The original divides with C's signed rules, so a negative id would
        // reach the word before the bitset; ids are never negative in play, but the port keeps that.
        int familyBit(uint32_t bitset, uint32_t family)
        {
            const int32_t id = static_cast<int32_t>(family);
            const uint32_t word = port::load<uint32_t>(bitset + static_cast<uint32_t>(4 * (id / 32)));
            return (word >> ((id % 32) & 31)) & 1u;
        }
    }

    int Family_HasLeft(uint32_t family) { return familyBit(globals::kFamiliesLeft, family); }

    int Family_IsKnown(uint32_t family) { return familyBit(globals::kFamiliesKnown, family); }

    int Family_InCity(uint32_t family) { return familyBit(globals::kFamiliesInCity, family); }

    int Family_AddFriendshipScaled(int family, int member, GuestPtr<int32_t> approval, int points, int sign)
    {
        return Family_AddFriendship(family, member, approval, static_cast<int>(static_cast<uint32_t>(points) * static_cast<uint32_t>(sign)));
    }

    namespace
    {
        uint32_t memberByte(int family, int member) { return globals::kMemberBytes + static_cast<uint32_t>(family * 6 + member); }
    }

    void Family_ClearMemberFlag(int family, int member)
    {
        const uint32_t byte = memberByte(family, member);
        port::store<uint8_t>(byte, port::load<uint8_t>(byte) & 0x7Fu);
    }

    namespace
    {
        // A member agrees with a meter of 100 (capped at 120), or 48 with approval not below 0, or 24 with approval
        // 50 and up.
        int meterAgrees(uint32_t meter, int approval)
        {
            if (meter > 120)
                meter = 120;
            const bool warm = meter >= 100 || (meter >= 48 && approval >= 0);
            return warm || (meter >= 24 && approval >= 50) ? 1 : 0;
        }
    }

    int Family_MeterAgrees(int family, int member, int approval) { return meterAgrees(port::load<uint8_t>(memberByte(family, member)) & 0x7Fu, approval); }

    // The same for friends only (bit 7 of the member byte).
    int Family_FriendAgrees(int family, int member, int approval)
    {
        const uint8_t byte = port::load<uint8_t>(memberByte(family, member));
        if ((byte & 0x80u) == 0)
            return 0;
        return meterAgrees(byte & 0x7Fu, approval);
    }

    // A family may apply when its home type's call level (callFlags, low 7 bits) is reached by the stage, it is not in
    // the city, has not left and has no application, and the person records have room: 231 more, or seven for each
    // active applicant and seven more.
    int Family_CanApply(uint32_t family, GuestPtr<CityScene> city)
    {
        if (family == 0)
            return 0;
        uint32_t type = 0;
        const uint32_t thresholds = globals::familyTypeTable.get();
        for (int i = 0; i < globals::familyTypeCount.get(); ++i)
        {
            if ((family & 0xFFFFu) < port::load<uint16_t>(thresholds + 2u * static_cast<uint32_t>(i)))
            {
                type = static_cast<uint32_t>(i);
                break;
            }
        }
        const int callLevel = GuestPtr<BuildingType>{globals::buildingTypeAddress(type)}->callFlags & 0x7F;
        if (globals::stageState()->stage < callLevel)
            return 0;
        if (Family_InCity(family) != 0 || Family_HasLeft(family) != 0)
            return 0;
        if (Applicants_Find(city->applicants, family) != 0)
            return 0;
        const int32_t people = city->map->peopleInUse;
        if (people + 231 < 6000)
            return 1;
        return static_cast<int32_t>(7u * static_cast<uint32_t>(Applicants_CountActive(city->applicants)) + static_cast<uint32_t>(people) + 7u) < 6000 ? 1 : 0;
    }

    // The family's cached record (0x1D4 bytes from 0x1D52E0) when its load has finished: the slot of the family in
    // table A, then its pending file request (table at 0x1F2EE0, -1 none) is waited for once; 0 when not cached or
    // still loading.
    int Family_IsCached(int family)
    {
        int slot = -1;
        for (int i = 0; i < 256; ++i)
        {
            if (port::load<int32_t>(globals::kFamilyTableA + 4u * static_cast<uint32_t>(i)) == family)
            {
                slot = i;
                break;
            }
        }
        if (slot == -1)
            return 0;
        const uint32_t request = globals::kFamilyTableC + 4u * static_cast<uint32_t>(slot);
        if (port::load<int32_t>(request) != -1)
        {
            if (FileQueue_IsDone(static_cast<int>(globals::familyFile.get()), port::load<int32_t>(request)) == 0)
                return 0;
            port::store<int32_t>(request, -1);
        }
        return static_cast<int>(globals::kFamilyRecords + 0x1D4u * static_cast<uint32_t>(slot));
    }

    // A new stage: no family lives in the city or has left, and the three counters are cleared.
    void Family_ResetForStage()
    {
        for (uint32_t i = 0; i < 0x139u; ++i)
        {
            port::store<uint32_t>(globals::kFamiliesLeft + 4u * i, 0);
            port::store<uint32_t>(globals::kFamiliesInCity + 4u * i, 0);
        }
        globals::familiesInCity.set(0);
        globals::familiesJoinedSincePayday.set(0);
        globals::familiesLeftSincePayday.set(0);
    }

    void Family_SaveState(GuestPtr<McManager> mc)
    {
        SaveFile_Write(mc, static_cast<int>(globals::kMemberBytes), 0xEA60);
        SaveFile_Write(mc, static_cast<int>(globals::kFamiliesInCity), 0x4E4);
        SaveFile_Write(mc, static_cast<int>(globals::kFamiliesKnown), 0x4E4);
        SaveFile_Write(mc, static_cast<int>(globals::kFamiliesLeft), 0x4E4);
        SaveFile_Write(mc, static_cast<int>(globals::kMemberStatus), 0x400);
        SaveFile_Write(mc, static_cast<int>(globals::familiesInCity.address), 0xC);
    }

    // Marks the family known (its number is in the Town's Pages).
    void Family_SetKnown(uint32_t family)
    {
        const int32_t id = static_cast<int32_t>(family);
        const uint32_t word = globals::kFamiliesKnown + static_cast<uint32_t>(4 * (id / 32));
        port::store<uint32_t>(word, port::load<uint32_t>(word) | (1u << (id & 31)));
    }

    // Adds friendship points to a member's meter byte: the level (bits 3-6, steps of 8) carries a fraction in its low
    // three bits, so points move it in eighths (a negative sum takes one step more than it divides into). A member
    // who is not a friend yet and gains a step becomes one with a chance of the larger of the level and the approval
    // in 120. The level stays within 0..120 (the byte 1..0x7F) and the approval moves by the change of the
    // friendship band (a first band gained counts one less). The result is v0 as it came in, or the random entry
    // when one was drawn.
    int64_t Family_AddFriendship(int family, int member, GuestPtr<int32_t> approval, int points)
    {
        int64_t result = static_cast<int64_t>(port::gpr64(port::g_call.ctx, 2));
        const uint32_t meter = globals::kMemberBytes + static_cast<uint32_t>(member + family * 6);
        const uint8_t byte = port::load<uint8_t>(meter);
        const int sum = (byte & 7) + points;
        uint8_t isFriend = byte & 0x80u;
        int level = byte & 0x78;
        const int steps = sum < 0 ? sum / 8 - 1 : sum / 8;
        const int fraction = sum & 7;
        if (isFriend == 0 && steps > 0)
        {
            const int chance = level < *approval ? static_cast<int>(*approval) : level;
            result = Random_Next();
            if (static_cast<int32_t>(result) % 120 < chance)
                isFriend = 0x80u;
        }
        level += steps * 8;
        if (level < 0)
            level = 0;
        else if (level >= 121)
            level = 120;
        const int before = Family_GetFriendshipBand(family, member);
        int value = level | fraction;
        if (value <= 0)
            value = 1;
        else if (value >= 0x80)
            value = 0x7F;
        port::store<uint8_t>(meter, static_cast<uint8_t>(isFriend | value));
        const int after = Family_GetFriendshipBand(family, member);
        int change = after - before;
        if (change > 0 && before == 0)
            --change;
        *approval = *approval + change;
        return result;
    }

    // Every family (ids below 10000) becomes known, with member 0 a friend at 64 points (0xC0).
    void Family_BefriendAll()
    {
        for (int family = 0; family < 10000; ++family)
        {
            const uint32_t word = globals::kFamiliesKnown + 4u * static_cast<uint32_t>(family / 32);
            port::store<uint32_t>(word, port::load<uint32_t>(word) | (1u << (family & 31)));
            port::store<uint8_t>(globals::kMemberBytes + 6u * static_cast<uint32_t>(family), 0xC0);
        }
    }

    // Opens FAMILY.BIN (asynchronous reads, 0x8000 buffer) and loads DATA\BIN\EACHSTR.BIN whole; its size is kept in halfwords.
    void Family_Init()
    {
        Family_ResetState();
        const uint32_t memory = sdk::operator_new(8u);
        uint32_t file = memory;
        if (memory != 0u)
            file = File_ctor(GuestPtr<GameFile>{memory}, 0x8000).address;
        globals::familyFile.set(file);
        File_Open(GuestPtr<GameFile>{globals::familyFile.get()}, GuestPtr<char>{globals::kPathFamilyBin});
        FileQueue_WaitAll(0);
        port::GuestLocal<GameFile> local;
        port::GuestLocal<int32_t> size;
        File_ctor(local, 0);
        globals::familyTypeTable.set(static_cast<uint32_t>(File_LoadWhole(local, GuestPtr<char>{globals::kPathEachStrBin}, size)));
        int32_t length = *size;
        if (length < 0)
            length += 1;
        globals::familyTypeCount.set(length >> 1);
        File_dtor(local, -1);
    }

    namespace
    {
        // The cache slot holding `family`, or -1.
        int32_t findFamilySlot(int family)
        {
            for (int32_t slot = 0; slot < 0x100; ++slot)
                if (port::load<int32_t>(globals::kFamilyTableA + 4u * static_cast<uint32_t>(slot)) == family)
                    return slot;
            return -1;
        }

        // The slot to reuse: the one used longest ago (the first, at a tie), starting from the current frame.
        int32_t oldestFamilySlot()
        {
            uint32_t oldest = static_cast<uint32_t>(globals::frameCounter.get());
            int32_t best = 0;
            for (int32_t slot = 0; slot < 0x100; ++slot)
            {
                const uint32_t usedAt = port::load<uint32_t>(globals::kFamilyTableB + 4u * static_cast<uint32_t>(slot));
                if (!(oldest <= usedAt))
                {
                    oldest = usedAt;
                    best = slot;
                }
            }
            return best;
        }

        uint32_t familyRecord(int32_t slot) { return globals::kFamilyRecords + 0x1D4u * static_cast<uint32_t>(slot); }

        uint32_t familyLoadedFlag(int32_t slot) { return familyRecord(slot) + 0x20u; }

        uint32_t slotWord(uint32_t table, int32_t slot) { return table + 4u * static_cast<uint32_t>(slot); }

        // A slot that was claimed but whose record never loaded is emptied.
        void emptyFamilySlot(int32_t slot)
        {
            port::store<uint32_t>(slotWord(globals::kFamilyTableB, slot), 0u);
            port::store<uint32_t>(slotWord(globals::kFamilyTableA, slot), 0u);
            port::store<int32_t>(slotWord(globals::kFamilyTableC, slot), -1);
        }
    }

    // The family record in the cache, waiting for it if it is still being read; otherwise reads it into the least recently
    // used slot and waits (flags is the wait functions' quiet argument).
    GuestPtr<Family> Family_Get(int family, int flags)
    {
        int32_t slot = findFamilySlot(family);
        if (slot != -1)
        {
            const uint32_t request = slotWord(globals::kFamilyTableC, slot);
            if (port::load<int32_t>(request) != -1)
            {
                FileQueue_WaitFor(static_cast<int>(globals::familyFile.get()), port::load<int32_t>(request), flags);
                port::store<int32_t>(request, -1);
            }
            if (port::load<int16_t>(familyLoadedFlag(slot)) != 0)
                return GuestPtr<Family>{familyRecord(slot)};
            emptyFamilySlot(slot);
        }
        slot = oldestFamilySlot();
        port::store<int16_t>(familyLoadedFlag(slot), 0);
        const GuestPtr<GameFile> file{globals::familyFile.get()};
        File_Seek(file, family * 0x1D4, 0, 0);
        const uint32_t record = familyRecord(slot);
        File_Read(file, static_cast<int>(record), 1, 0x1D4, 0);
        port::store<int32_t>(slotWord(globals::kFamilyTableA, slot), family);
        port::store<int32_t>(slotWord(globals::kFamilyTableB, slot), globals::frameCounter.get());
        port::store<int32_t>(slotWord(globals::kFamilyTableC, slot), -1);
        FileQueue_WaitAll(flags);
        return GuestPtr<Family>{record};
    }

    // Starts reading a family record without waiting: returns the record's address once it is there, else 0 (the read is
    // started, or skipped when flags is 1 and the file queue already holds more than 0x20 requests).
    int Family_Prefetch(int family, int flags)
    {
        int32_t slot = findFamilySlot(family);
        if (slot != -1)
        {
            const uint32_t request = slotWord(globals::kFamilyTableC, slot);
            if (port::load<int32_t>(request) != -1)
            {
                if (FileQueue_IsDone(static_cast<int>(globals::familyFile.get()), port::load<int32_t>(request)) == 0)
                    return 0;
                port::store<int32_t>(request, -1);
                return static_cast<int>(familyRecord(slot));
            }
            if (port::load<int16_t>(familyLoadedFlag(slot)) != 0)
                return static_cast<int>(familyRecord(slot));
            emptyFamilySlot(slot);
        }
        if (flags != 1 || globals::fileQueueCount.get() < 0x21)
        {
            slot = oldestFamilySlot();
            port::store<int16_t>(familyLoadedFlag(slot), 0);
            const GuestPtr<GameFile> file{globals::familyFile.get()};
            File_Seek(file, family * 0x1D4, 0, static_cast<uint16_t>(flags));
            const int requestId = File_Read(file, static_cast<int>(familyRecord(slot)), 1, 0x1D4, static_cast<uint16_t>(flags));
            port::store<int32_t>(slotWord(globals::kFamilyTableC, slot), requestId);
            port::store<int32_t>(slotWord(globals::kFamilyTableA, slot), family);
            port::store<int32_t>(slotWord(globals::kFamilyTableB, slot), globals::frameCounter.get());
        }
        return 0;
    }

    // The first of the member's acquaintances (of up to 16, ended by 0) that may apply to the city (Family_CanApply); 0 when
    // there is none. Returns the family id.
    uint32_t Family_PickIntroduction(int family, int member, GuestPtr<CityScene> city)
    {
        const GuestPtr<Family> record = Family_Get(family, 0);
        const uint32_t acquaintances = (record.field(&Family::members) + member).field(&FamilyMember::acquaintances).address;
        for (uint32_t i = 0; i < 16u; ++i)
        {
            const uint32_t id = port::load<uint16_t>(acquaintances + 2u * i);
            if (id == 0)
                return 0;
            if (Family_CanApply(id, city) != 0)
                return id;
        }
        return 0;
    }

    namespace
    {
        // The next free person record (one whose charType is 0) from the map's cursor (freePerson), which
        // moves on past the used ones and wraps at 6000. After 6001 used records in a row the answer is record 0, in use or not.
        uint32_t nextFreePerson(uint32_t map)
        {
            int steps = 0;
            for (;;)
            {
                const uint32_t cursor = GuestPtr<CityMap>{map}->freePerson;
                if (GuestPtr<CityMap>{map}->people[cursor].charType == 0)
                    return cursor;
                ++steps;
                GuestPtr<CityMap>{map}->freePerson = cursor + 1u;
                if (steps >= 0x1771)
                    return 0;
                if (static_cast<int32_t>(GuestPtr<CityMap>{map}->freePerson) >= 0x1770)
                    GuestPtr<CityMap>{map}->freePerson = 0u;
            }
        }
    }

    // Puts the members of `family` on the map at the tile of building `object`: a person record for each, at the middle of the
    // tile (x from the low 7 bits of the tile, z from the high bits counted from the far edge), walking nowhere, with the
    // family and member numbers, a schedule state, the person's flags (the member's look byte, 8 added for members with
    // member flag 4), activity 0x13 and an introduction; each counts in the placement score of its character class. When some
    // member drives (member flag 4) and the building's schedule is not 9 or 0xB, the family's car (character type 0x34, a
    // vehicle) is made at the same spot. The family is then flagged (mm_Family_MoveIn).
    void Family_AssignHome(GuestPtr<CityMap> map, GuestPtr<CityScene> city, int family, int object)
    {
        const GuestPtr<Family> record = Family_Get(family, 0);
        const GuestPtr<MapObject> house = map->objects + object;
        const uint32_t tile = house->tile;
        const ps2f x = ps2f(0.5f) + (fromInt(static_cast<int32_t>(tile & 0x7Fu)) - ps2f(64.0f));
        const ps2f z = (fromInt(0x80 - static_cast<int32_t>(tile >> 7)) - ps2f(64.0f)) - ps2f(0.5f);
        bool extra = false;
        const auto place = [&](uint32_t index) {
            const GuestPtr<MapPerson> person = map->people + static_cast<int32_t>(index);
            person->x = x;
            person->y = 0.0f;
            person->z = z;
            person->heading = 0.0f;
            return person;
        };
        for (int i = 0; i < record->memberCount; ++i)
        {
            const GuestPtr<FamilyMember> member = GuestPtr<FamilyMember>::of(record->members[0]) + i;
            const uint32_t index = nextFreePerson(map.address);
            const GuestPtr<MapPerson> person = place(index);
            person->charType = static_cast<uint8_t>(member->charType);
            person->nextHere = kNoPerson;
            person->index = static_cast<uint16_t>(index);
            person->home = static_cast<uint16_t>(object);
            person->inside = kNoObject;
            person->destination = kNoObject;
            person->walkTile = kNoTile;
            person->previousTile = kNoTile;
            person->animFrame = 0;
            person->cooldown = 0;
            person->target = kNoObject;
            person->follow = 0;
            person->family = static_cast<uint16_t>(family);
            person->member = static_cast<uint8_t>(i);
            person->schedState = Schedule_Evaluate(person->family, person->member);
            person->flags = member->look;
            person->activity = 0x13;
            person->introduces = static_cast<uint16_t>(Family_PickIntroduction(person->family, person->member, city));
            if ((member->flags & member_flag::kDrives) != 0)
            {
                extra = true;
                person->flags = static_cast<uint16_t>(person->flags | person_flag::kHasCar);
            }
            person->flags = static_cast<uint16_t>(person->flags | person_flag::kOffTile);
            const uint32_t traits = globals::charClass(person->charType)->traits;
            CityScene_RecordPlacementScore(city, static_cast<int>((traits & 0x7000u) >> 12), static_cast<int>((traits & 0xE00u) >> 9));
            map->population = map->population + 1;
            map->peopleInUse = map->peopleInUse + 1;
        }
        const uint32_t schedule = typeOf(house)->schedule;
        if (schedule == 9 || schedule == 0xB)
            extra = false;
        if (extra)
        {
            const uint32_t index = nextFreePerson(map.address);
            const GuestPtr<MapPerson> person = place(index);
            person->charType = 0x34;
            person->nextHere = kNoPerson;
            person->index = static_cast<uint16_t>(index);
            person->flags = 0;
            person->home = static_cast<uint16_t>(object);
            person->inside = kNoObject;
            person->walkTile = kNoTile;
            person->previousTile = kNoTile;
            person->animFrame = 0;
            person->target = kNoPerson;
            person->family = kNoPerson;
            person->introduces = 0;
            person->flags = static_cast<uint16_t>(person->flags | person_flag::kOffTile);
            map->peopleInUse = map->peopleInUse + 1;
        }
        Family_MoveIn(static_cast<uint32_t>(family));
    }

    // ---- a status byte: how long ago and how often the player talked to someone

    // family status bytes (one per acquaintance): bits 0-1, bits 2-3 and a level in the high nibble.
    int TalkStatus_ctor(int status)
    {
        port::store<uint8_t>(static_cast<uint32_t>(status) + 3u, 0xE0); // level 14, low bits clear
        return status;
    }

    // Level +1 while below 12; from level 2 on, bits 0-1 are cleared.
    void TalkStatus_Tick(GuestPtr<uint8_t> status)
    {
        const uint8_t level = *status >> 4;
        if (level >= 12)
            return;
        const uint8_t next = (level + 1) & 0xF;
        *status = static_cast<uint8_t>((*status & 0x0F) | (next << 4));
        if (next >= 2)
            *status &= 0xFC;
    }

    uint8_t TalkStatus_RecentTalks(GuestPtr<uint8_t> status) { return *status & 3u; }

    uint32_t TalkStatus_TalksToday(GuestPtr<uint8_t> status) { return (*status >> 2) & 3u; }

    namespace
    {
        uint32_t statusLevel(uint8_t status) { return (status >> 4) & 0xFu; }
    }

    int TalkStatus_LongApart(GuestPtr<uint8_t> status) { return statusLevel(*status) >= 14 ? 1 : 0; }

    // Advances the low fields (each up to 2; the middle pair only from level 2), then the level starts over.
    void TalkStatus_RecordTalk(GuestPtr<uint8_t> status)
    {
        if (statusLevel(*status) >= 2)
        {
            const uint32_t mid = (*status >> 2) & 3u;
            if (mid < 2)
                *status = static_cast<uint8_t>((*status & 0xF3u) | (((mid + 1u) & 3u) << 2));
        }
        const uint32_t low = *status & 3u;
        if (low < 2)
            *status = static_cast<uint8_t>((*status & 0xFCu) | ((low + 1u) & 3u));
        *status = static_cast<uint8_t>(*status & 0x0Fu);
    }

    void TalkStatus_NewDay(GuestPtr<uint8_t> status)
    {
        if (((*status >> 2) & 3u) != 0)
            *status = static_cast<uint8_t>(*status & 0xF3u);
    }

    // Levels 12 and 13 go one up (14 is the top).
    void TalkStatus_NewYear(GuestPtr<uint8_t> status)
    {
        const uint32_t level = statusLevel(*status);
        if (level < 12 || level >= 14)
            return;
        *status = static_cast<uint8_t>((*status & 0x0Fu) | (((level + 1u) & 0xFu) << 4));
    }

    // From level 12 the member gains `amount` friendship points.
    void TalkStatus_AddFriendshipAfterBreak(int family, int member, GuestPtr<uint8_t> status, int amount, GuestPtr<uint32_t> approval)
    {
        if (statusLevel(*status) >= 12)
            Family_AddFriendship(family, member, GuestPtr<int32_t>{approval.address}, amount);
    }

    // ---- the 256 member status entries

    // Ages the 256 member status entries in use, from the city clock (seconds) and month count: every
    // 600 s the level rises (TalkStatus_Tick), each midnight bits 2-3 clear, and at midnight of every
    // 12th month levels 12 and 13 rise once more.
    void MemberStatus_Tick(int clock, int month)
    {
        for (uint32_t i = 0; i < 256; ++i)
        {
            const uint32_t entry = globals::kMemberStatus + 4u * i;
            if (port::load<int16_t>(entry) == 0)
                continue;
            const GuestPtr<uint8_t> status{entry + 3u};
            if (clock % 600 == 0)
                TalkStatus_Tick(status);
            if (clock % kSecondsPerDay == 0 && ((*status & 0xFu) >> 2) != 0)
                *status &= 0xF3;
            if (clock == 0 && month % 12 == 0)
            {
                const uint8_t level = *status >> 4;
                if (level > 11 && level < 14)
                    *status = static_cast<uint8_t>((*status & 0x0F) | (((level + 1) & 0xF) << 4));
            }
        }
    }

    // Static constructor: the 256 member status bytes (4 bytes apart; __construct_array in the original).
    void StaticInit_MemberStatus()
    {
        for (uint32_t i = 0; i < 0x100; ++i)
            TalkStatus_ctor(static_cast<int>(globals::kMemberStatus + 4u * i));
    }

    uint8_t MemberStatus_RecentTalks(int family, int member) { return *MemberStatus_Lookup(family, member) & 3u; }

    uint32_t MemberStatus_TalksToday(int family, int member) { return (*MemberStatus_Lookup(family, member) >> 2) & 3u; }

    namespace
    {
        uint8_t statusHigh(uint8_t status) { return static_cast<uint8_t>((status >> 4) & 0xFu); }
    }

    int MemberStatus_LongApart(int family, int member) { return statusHigh(*MemberStatus_Lookup(family, member)) >= 14 ? 1 : 0; }

    // Advances the low fields (each up to 2; the middle pair only once the level is 2 or more), then the level
    // (high nibble) starts over.
    void MemberStatus_RecordTalk(int family, int member)
    {
        const GuestPtr<uint8_t> status = MemberStatus_Lookup(family, member);
        if (statusHigh(*status) >= 2)
        {
            const uint32_t mid = (*status >> 2) & 3u;
            if (mid < 2)
                *status = static_cast<uint8_t>((*status & 0xF3u) | (((mid + 1u) & 3u) << 2));
        }
        const uint32_t low = *status & 3u;
        if (low < 2)
            *status = static_cast<uint8_t>((*status & 0xFCu) | ((low + 1u) & 3u));
        *status = static_cast<uint8_t>(*status & 0x0Fu);
    }

    // From level 12 the member gains friendship points (mm_Family_AddFriendship); below it the result is the status
    // byte address (what the original leaves in v0).
    int MemberStatus_AddFriendshipAfterBreak(int family, int member, int points, int approval)
    {
        const GuestPtr<uint8_t> status = MemberStatus_Lookup(family, member);
        if (statusHigh(*status) < 12)
            return static_cast<int>(status.address);
        port::setGuestV0(static_cast<int32_t>(status.address)); // Family_AddFriendship leaves v0 as it finds it
        return Family_AddFriendship(family, member, GuestPtr<int32_t>{static_cast<uint32_t>(approval)}, points);
    }

    // The status byte of a family member in the table at 0x1F32F0 (256 entries: family, member, status). A member
    // without an entry takes the first free one (family 0). With the table full, the entry of the highest level
    // (ties: the lower middle field, then the lower low field; the first on a full tie) is reused with its status
    // reset to level 14 and both fields 0; its family and member stay as they were.
    GuestPtr<uint8_t> MemberStatus_Lookup(int family, int member)
    {
        const auto entry = [](uint32_t i) { return globals::kMemberStatus + 4u * i; };
        for (uint32_t i = 0; i < 256; ++i)
            if (static_cast<int>(port::load<uint16_t>(entry(i))) == family && static_cast<int>(port::load<uint8_t>(entry(i) + 2u)) == member)
                return GuestPtr<uint8_t>{entry(i) + 3u};
        for (uint32_t i = 0; i < 256; ++i)
        {
            if (port::load<uint16_t>(entry(i)) != 0)
                continue;
            port::store<uint16_t>(entry(i), static_cast<uint16_t>(family));
            port::store<uint8_t>(entry(i) + 2u, static_cast<uint8_t>(member));
            return GuestPtr<uint8_t>{entry(i) + 3u};
        }
        uint32_t worst = 0;
        for (uint32_t i = 1; i < 256; ++i)
        {
            const uint8_t mine = port::load<uint8_t>(entry(i) + 3u), theirs = port::load<uint8_t>(entry(worst) + 3u);
            if ((theirs >> 4) < (mine >> 4))
                worst = i;
            else if ((theirs >> 4) == (mine >> 4))
            {
                if (((mine >> 2) & 3u) < ((theirs >> 2) & 3u))
                    worst = i;
                else if (((mine >> 2) & 3u) == ((theirs >> 2) & 3u) && (mine & 3u) < (theirs & 3u))
                    worst = i;
            }
        }
        const uint32_t status = entry(worst) + 3u;
        port::store<uint8_t>(status, 0xE0);
        return GuestPtr<uint8_t>{status};
    }

    // Counts the member bytes (all 60000, friend flag included) by band: 2 to 24, 25 to 48, 49 to 100, 101 and up.
    void MemberMeters_Reset(GuestPtr<int32_t> meters)
    {
        for (int i = 0; i < 4; ++i)
            meters[i] = 0;
        for (uint32_t i = 0; i < 60000u; ++i)
        {
            const uint8_t value = port::load<uint8_t>(globals::kMemberBytes + i);
            if (value >= 101)
                ++meters[3];
            else if (value >= 49)
                ++meters[2];
            else if (value >= 25)
                ++meters[1];
            else if (value >= 2)
                ++meters[0];
        }
    }

    PORT_FN(Family_LoadState);
    PORT_FN(Family_GetFriendship);
    PORT_FN(Family_GetFriendshipBand);
    PORT_FN(Family_GetTypeIndex);
    PORT_FN(Family_MoveAway);
    PORT_FN(Family_MoveIn);
    PORT_FN(Family_MakePhoneNumber);
    PORT_FN(Family_ResetState);
    PORT_FN(Family_HasLeft);
    PORT_FN(Family_IsKnown);
    PORT_FN(Family_InCity);
    PORT_FN(Family_AddFriendshipScaled);
    PORT_FN(Family_ClearMemberFlag);
    PORT_FN(Family_MeterAgrees);
    PORT_FN(Family_FriendAgrees);
    PORT_FN(Family_CanApply);
    PORT_FN(Family_IsCached);
    PORT_FN(Family_ResetForStage);
    PORT_FN(Family_SaveState);
    PORT_FN(Family_SetKnown);
    PORT_FN(Family_AddFriendship);
    PORT_FN(Family_BefriendAll);
    PORT_FN(Family_Init);
    PORT_FN(Family_Get);
    PORT_FN(Family_Prefetch);
    PORT_FN(Family_PickIntroduction);
    PORT_FN(Family_AssignHome);
    PORT_FN(TalkStatus_ctor);
    PORT_FN(TalkStatus_Tick);
    PORT_FN(TalkStatus_RecentTalks);
    PORT_FN(TalkStatus_TalksToday);
    PORT_FN(TalkStatus_LongApart);
    PORT_FN(TalkStatus_RecordTalk);
    PORT_FN(TalkStatus_NewDay);
    PORT_FN(TalkStatus_NewYear);
    PORT_FN(TalkStatus_AddFriendshipAfterBreak);
    PORT_FN(MemberStatus_Tick);
    PORT_FN(StaticInit_MemberStatus);
    PORT_FN(MemberStatus_RecentTalks);
    PORT_FN(MemberStatus_TalksToday);
    PORT_FN(MemberStatus_LongApart);
    PORT_FN(MemberStatus_RecordTalk);
    PORT_FN(MemberStatus_AddFriendshipAfterBreak);
    PORT_FN(MemberStatus_Lookup);
    PORT_FN(MemberMeters_Reset);
}
