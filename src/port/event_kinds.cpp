// The handler slots of each event kind (table 0x1AF0D0). Every handler gets the active event (EventData) and the city:
//   Check   whether the event may start
//   Start   marks the buildings taking part (flag 0x200) and the wants held for them. It leaves a result in v0 that the talk
//           script action reads (mm_Event_CallHandlerSlot passes it on): the record it marked last, or the register as found
//   Update  each game minute: the event's phases
//   End     releases what Start marked
//   Text    a text for the talk
//   Answer  a value for the talk (0 unless the argument is 0, where nothing else is said)

#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"

#include <cstddef>

namespace mm
{
    // The stories' casts: an actor's place in the event's list (ActorRef, 0 is EventData::actor). The talk scripts ask for the
    // actors by the same numbers (mm_WordsFn_EventActorIs), as they set and test the phases (EventData::var), so both stay numbers
    // in the records. Who they are is on the disc: the lines in WORDSEVE.BIN (tools/words_dump.py), the names in FAMILY.BIN.
    namespace
    {
        namespace alien_cast // a chili pepper theft
        {
            constexpr int kChild = 0;       // hides the alien and feeds it chili peppers
            constexpr int kSupermarket = 1; // robbed first
            constexpr int kRestaurant = 2;  // the one the child is shown, robbed next
            constexpr int kSchool = 3;      // with the old shed behind it
            constexpr int kPolice = 4;
            constexpr int kAlien = 5;
            constexpr int kCount = 6;
        }
        namespace cave_cast // the children's secret: a hole in the playground
        {
            constexpr int kHikaru = 0, kSayaka = 1, kYamazaki = 2; // the three children
            constexpr int kShibata = 3;                            // a mother, president of the parents' association
            constexpr int kMother = 4;                             // Hikaru's
            constexpr int kProfessor = 5;
            constexpr int kPlayground = 6; // its keeper: the building is what counts
            constexpr int kCaveMan = 7;
            constexpr int kCount = 8;
        }
        namespace cult_cast
        {
            constexpr int kHarapa = 0; // the Zen Monk, who wrote the script the cult abuses: on the player's side
            constexpr int kGuru = 1;   // Dora bieda, the Shadow Monk
            constexpr int kAsuka = 2, kRouran = 3, kUru = 4, kMenphis = 5; // the members, in the order they come
            constexpr int kCount = 6;
        }
        namespace delivery_cast
        {
            constexpr int kShop = 0, kCustomer = 1;
        }
        namespace missing_cast
        {
            constexpr int kParent = 0, kChild = 1, kFirstMember = 2; // of one family
        }
        namespace noodle_cast
        {
            constexpr int kOwner = 1, kSon = 2;                          // of the noodle shop: Ittetsu and Jin Ganko
            constexpr int kAnzu = 3;                                     // Ayukawa, a reporter who grew up with Jin
            constexpr int kMagazine = 4, kNewspaper = 5, kTvStation = 6; // the three reporters
            constexpr int kReporters = kMagazine;                        // the first of them
            constexpr int kOffices = 7;                                  // 7 to 9: where they work, in the same order
            constexpr int kCount = 10;
            constexpr int32_t kOfficesOpen = clockTime(8), kAnzuFallsIll = clockTime(10);
        }
        namespace party_cast
        {
            constexpr int kBoss = 0;
            constexpr int kFriend = 1; // the player's best friend in town
            constexpr int kGuest = 2;  // the one who spoke to the player last
            constexpr int32_t kStarts = clockTime(10), kEndsAtTheLatest = clockTime(19);
        }
        namespace shopping_cast
        {
            constexpr int kCustomer = 0, kSellers = 1; // 1 to 4: the seller of each of the goods
            constexpr int kCount = 5;
        }
        namespace thief_cast
        {
            constexpr int kThief = 0, kOfficer = 1, kPartner = 2, kVictim = 3, kCount = 4;
        }
        namespace together_cast
        {
            constexpr int kResident = 0, kShop = 1;
        }
    }

    // ---- adoption

    // The disc's "Adoption" is recruitment: the boss (the first member of the Boss' Home family) phones the beginner, teaches the
    // roads, the applicants and the talks, and brings in six specialists who can settle the residents' complaints: internal
    // medicine, a police station, a playground, a printing company, a daycare center and a primary school.

    // The families 0 to 9999 with an application are listed as words in applicants, then the specialists are copied from their
    // table (through the original stack, then by memcpy, whose result, the destination, is what the start slot returns).
    uint32_t EvAdoption_Start(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        struct Locals
        {
            uint8_t gap_00[0x50];
            ClaimSpecialist specialists[6]; // +0x50 copied in from their table
            uint8_t gap_68[8];
        };
        static_assert(offsetof(Locals, specialists) == 0x50 && sizeof(Locals) == 0x70);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<EvAdoptionData> adoption = data.as<EvAdoptionData>();
        data->actor.person = kNoPerson;
        data->actor.object = kNoObject;
        data->actor.family = globals::firstFamily(types::kBossHome);
        data->actor.member = 0;
        GuestPtr<int32_t> out = GuestPtr<int32_t>::of(adoption->applicants[0]); // runs on past the ten words like the original
        for (uint32_t family = 0; family < 10000; ++family)
        {
            if (Applicants_Find(city->applicants, family) == 0)
                continue;
            *out = static_cast<int32_t>(family);
            ++out;
        }
        for (int i = 0; i < 6; ++i)
            frame->specialists[i] = GuestPtr<ClaimSpecialist>{globals::kClaimSpecialists}[i];
        return sdk::memcpy(port::guest(adoption->specialists), frame.at(&Locals::specialists).address, 0x18);
    }

    // The boss' lessons (jump table 0x1BA780). He phones about each (phases 1, 4, 7, 10, 13 and 15: the call waits 60 minutes, plus
    // those until 6:00 or 360 more from 23:00) and, unanswered, again up to six times (2, 5, 8, 11, 14, 16; callCount), then goes on.
    // In between, every tenth minute, the next lesson waits for its moment: 3 for the first leveled land or road, 6 for the first
    // residents, 9 for the first friend. 12 waits for 101 residents, two counted for each applicant (then the specialists, phase
    // 15), or, with room on the list, for a complaint one of the specialists could settle, seen ten times and once pressing (claim
    // meter level 2 and up): that one is introduced (pick, phase 13). When the list has no room for all of them, 17 and 20 note the
    // month and 18 and 21 have him phone again from noon of a later one; the sixth unanswered call of 22 ends the event.
    void EvAdoption_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvAdoptionData> adoption = data.as<EvAdoptionData>();
        const GuestPtr<ActorRef> boss = GuestPtr<ActorRef>::of(data->actor);
        const auto phones = [&] {
            if (EvActor_Phone(city, boss) == 0)
                return false;
            ++data->var;
            adoption->minutes = 60;
            return true;
        };
        const auto advance = [&] {
            adoption->callCount = 0;
            ++data->var;
        };
        const auto tenth = [&] { return ++adoption->minutes >= 10; };
        switch (data->var)
        {
        case 1:
        case 4:
        case 7:
        case 10:
        case 13:
        case 15: // a lesson: the boss phones
            if (phones())
            {
                const int32_t clock = city->clock;
                if (clock < clockTime(6))
                    adoption->minutes += 360 - clock / 60;
                else if (clock >= clockTime(23) + 1)
                    adoption->minutes += 360;
            }
            break;
        case 2:
        case 5:
        case 8:
        case 11:
        case 14:
        case 16:
        case 19:
        case 22: // nobody answered: again, or on to what comes next
            if (--adoption->minutes > 0)
                break;
            if (++adoption->callCount < 6)
                --data->var;
            else if (data->var == 22)
                Event_Finish(city->events, city, 0);
            else
                ++data->var;
            break;
        case 3: // until there is a road, or land leveled for one
        {
            if (!tenth())
                break;
            const GuestPtr<MapObject> first = Map_GetRecord(city->map, 0);
            for (GuestPtr<MapObject> record = first; record != first + kObjectSlots; ++record)
            {
                if (record->type == types::kLeveledLand || record->type == types::kRoad)
                {
                    advance();
                    break;
                }
            }
            adoption->minutes = 0;
            break;
        }
        case 6: // until somebody lives in town
            if (!tenth())
                break;
            if (city->map->population != 0)
                advance();
            adoption->minutes = 0;
            break;
        case 9: // until the player has a friend
        {
            if (!tenth())
                break;
            const GuestPtr<MapPerson> people = city->map->people;
            for (GuestPtr<MapPerson> person = people; person != people + kPersonSlots; ++person)
            {
                if (person->charType == 0)
                    continue;
                const GuestPtr<CharClass> cls = globals::charClass(person->charType);
                if ((cls->flags & class_flag::kVehicle) != 0 || Family_GetFriendship(person->family, person->member) == 0)
                    continue;
                advance();
                break;
            }
            adoption->minutes = 0;
            break;
        }
        case 12: // until the town needs the specialists, or one of them
        {
            if (!tenth())
                break;
            const int applicants = city->applicants->count;
            if (city->map->population + 2 * applicants >= 101)
            {
                adoption->callCount = 0;
                data->var = 15;
                adoption->minutes = 0;
                break;
            }
            if (applicants >= 32)
            {
                adoption->minutes = 0;
                break;
            }
            port::GuestLocal<uint32_t> count;
            const GuestPtr<ClaimSpecialist> specialists = GuestPtr<ClaimSpecialist>::of(adoption->specialists[0]);
            for (int list = 0; list < 0x50; ++list)
            {
                const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, count);
                const GuestPtr<uint16_t> end = items + static_cast<int32_t>(*count);
                for (GuestPtr<uint16_t> item = items; item < end; ++item)
                {
                    const GuestPtr<MapObject> building = Map_GetRecord(city->map, *item);
                    if (building->claimSlot == kNoClaim || ClaimMeter_Level(building->claimMeter) == 0)
                        continue;
                    const GuestPtr<ClaimEntry> claim = Claim_GetList(typeOf(building)->claimB) + building->claimSlot;
                    if (claim->wish != 0)
                        continue;
                    for (GuestPtr<ClaimSpecialist> specialist = specialists; specialist->claim != 0; ++specialist)
                    {
                        if (specialist->claim != claim->id)
                            continue;
                        uint8_t seen = specialist->seen;
                        if ((seen & 0x80u) == 0 && ClaimMeter_Level(building->claimMeter) >= 2)
                            seen |= 0x80u;
                        seen = static_cast<uint8_t>((seen & 0x80u) | ((seen + 1u) & 0x7Fu));
                        specialist->seen = seen;
                        if ((seen & 0x7Fu) >= 10 && (seen & 0x80u) != 0)
                        {
                            adoption->pick = static_cast<int32_t>(specialist.address - specialists.address) / 4;
                            advance();
                            return;
                        }
                    }
                }
            }
            for (GuestPtr<ClaimSpecialist> specialist = specialists; specialist->claim != 0; ++specialist)
                specialist->seen = 0;
            adoption->minutes = 0;
            break;
        }
        case 17:
        case 20: // no room on the applicant list
            adoption->month = city->monthCount;
            advance();
            break;
        case 18:
        case 21: // a day later
            if (adoption->month < city->monthCount && city->clock >= clockTime(12))
                phones();
            break;
        default:
            break;
        }
    }

    // Text 0: the complaint the introduced specialist settles (pick), in one of its wordings; 0 for other indexes.
    int EvAdoption_Text(GuestPtr<EventData> data, GuestPtr<CityScene>, int index)
    {
        const GuestPtr<EvAdoptionData> adoption = data.as<EvAdoptionData>();
        if (index != 0)
            return 0;
        const uint32_t pick = static_cast<uint32_t>(adoption->pick);
        return Claim_PickVariant((GuestPtr<ClaimSpecialist>::of(adoption->specialists[0]) + static_cast<int32_t>(pick))->claim);
    }

    // The talk's questions and actions. A specialist's family is the first of its building type (globals::firstFamily) that the city
    // lets apply.
    //   0: how far the town is: 1 without a road, 0 with one but no building a family could move into, else 2
    //   1: 1 when the asked actor's family had applied when the event began (applicants)
    //   2: 1 while the list has lost one (specialists[5] is 0): somebody was introduced before
    //   3: the picked specialist applies and leaves the list
    //   4: 1 when none are left
    //   5: 0 when the applicant list has room for all that are left, else 1
    //   6: all that are left apply
    int EvAdoption_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, int mode)
    {
        const GuestPtr<EvAdoptionData> adoption = data.as<EvAdoptionData>();
        // The first family at or after the entry's table family that the city lets apply.
        const auto familyFor = [&](GuestPtr<ClaimSpecialist> specialist) {
            uint32_t family = globals::firstFamily(specialist->familyType);
            while (Family_CanApply(family & 0xFFFFu, city) == 0)
                family = (family + 1u) & 0xFFFFu;
            return family & 0xFFFFu;
        };
        switch (static_cast<uint32_t>(mode))
        {
        case 0:
        {
            bool road = false, housing = false;
            const GuestPtr<MapObject> first = Map_GetRecord(city->map, 0);
            for (GuestPtr<MapObject> object = first; object < first + kObjectSlots; ++object)
            {
                const uint32_t type = object->type;
                if (!road && type == types::kRoad)
                {
                    road = true;
                    if (housing)
                        break;
                }
                if (housing)
                    continue;
                if ((globals::buildingTypeFlags(type) & type_flag::kFamilyMovesIn) != 0)
                {
                    housing = true;
                    if (road)
                        break;
                }
            }
            return !road ? 1 : !housing ? 0 : 2;
        }
        case 1:
            for (GuestPtr<int32_t> entry = GuestPtr<int32_t>::of(adoption->applicants[0]); *entry != 0; ++entry)
                if (*entry == actor->family)
                    return 1;
            return 0;
        case 2:
            return adoption->specialists[5].claim == 0 ? 1 : 0;
        case 3:
        {
            const GuestPtr<ClaimSpecialist> specialists = GuestPtr<ClaimSpecialist>::of(adoption->specialists[0]);
            const int32_t index = adoption->pick;
            const GuestPtr<ClaimSpecialist> specialist = specialists + index;
            CityScene_AddApplicantFamily(city, familyFor(specialist), 1);
            sdk::memmove(specialist.address, (specialist + 1).address, (6 - index) * 4); // the later ones move up
            return 0;
        }
        case 4:
            return adoption->specialists[0].familyType == 0 ? 1 : 0;
        case 5:
        {
            int32_t room = 0x20 - city->applicants->count;
            for (GuestPtr<ClaimSpecialist> specialist = GuestPtr<ClaimSpecialist>::of(adoption->specialists[1]); room >= 0; ++specialist, --room)
                if (specialist->claim == 0)
                    return 0;
            return 1;
        }
        case 6:
            for (GuestPtr<ClaimSpecialist> specialist = GuestPtr<ClaimSpecialist>::of(adoption->specialists[0]); specialist->claim != 0; ++specialist)
                CityScene_AddApplicantFamily(city, familyFor(specialist), 1);
            return 0;
        default:
            return 0;
        }
    }

    // ---- advertise

    // The person's home is their own shop, of category 7 or 9 (not type 0x100), and unless it is newly built (flag 0x100:
    // then any month), (family + member) % 12 is this month.
    int EvAdvertise_Check(GuestPtr<EventData>, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        const GuestPtr<MapObject> home = Map_GetRecord(city->map, person->home);
        if ((home->flags & object_flag::kNewlyBuilt) == 0 && city->monthCount % 12 != (person->family + person->member) % 12)
            return 0;
        const uint8_t category = typeOf(home)->category;
        if (category != 9 && category != 7)
            return 0;
        return home->type != types::kNoodleShop ? 1 : 0;
    }

    namespace
    {
        // Marks the object record and hands it back: the start slots leave it in v0, which the talk script reads.
        GuestPtr<MapObject> markBuilding(GuestPtr<CityScene> city, uint16_t object)
        {
            const GuestPtr<MapObject> record = Map_GetRecord(city->map, object);
            record->flags |= object_flag::kInEvent;
            return record;
        }
    }

    GuestPtr<MapObject> EvAdvertise_Start(GuestPtr<EventData> data, GuestPtr<CityScene> city) { return markBuilding(city, data->actor.object); }

    namespace
    {
        // Whether a claim section C (four-byte entries, the id in the low half, ending at 0) lists the id.
        bool supplies(GuestPtr<ClaimSupply> supply, uint16_t id)
        {
            for (; supply->id != 0; ++supply)
                if (supply->id == id)
                    return true;
            return false;
        }
    }

    // Whether an active entry (first byte 0) of building A's claim section B (eight-byte entries, ending at id 0)
    // names an id, or a group of ids (0x8000 and up, listed in section D), that building B's section C lists.
    // The original lists a single id on the stack with the zero word at 0x1BDD58 as its end.
    int EvAdvertise_ClaimsMatch(GuestPtr<CityScene> city, GuestPtr<ActorRef> actorA, GuestPtr<ActorRef> actorB)
    {
        const GuestPtr<MapObject> objB = Map_GetRecord(city->map, actorB->object);
        const GuestPtr<ClaimSupply> suppliesB = Claim_GetSupplies(typeOf(objB)->claimC);
        const GuestPtr<MapObject> objA = Map_GetRecord(city->map, actorA->object);
        for (GuestPtr<ClaimEntry> entry = Claim_GetList(typeOf(objA)->claimB);
             entry->id != 0; ++entry)
        {
            if (entry->wish != 0)
                continue;
            const uint16_t id = entry->id;
            if (id < 0x8000)
            {
                if (supplies(suppliesB, id))
                    return 1;
                continue;
            }
            for (GuestPtr<uint16_t> group = Claim_GetGroup(id); *group != 0; ++group)
                if (supplies(suppliesB, *group))
                    return 1;
        }
        return 0;
    }

    // The owner of a new shop asks the player to promote it around town: each resident told goes there (mm_EvAdvertise_Answer). The
    // phases (var): 1 runs until the event type's time (finishAt); then the owner phones that it is enough (2, or 4 once fifteen have
    // come), the call waits 60 minutes and comes again (3, 5); 6 ends the event after 240 minutes.
    void EvAdvertise_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvAdvertiseData> ad = data.as<EvAdvertiseData>();
        const uint8_t phase = data->var;
        switch (phase)
        {
        case 1:
            if (city->clock / 60 >= globals::eventTypeCopy(data->kind)->finishAt)
                data->var = static_cast<uint8_t>(phase + 1);
            break;
        case 2:
        case 4:
            if (EvActor_Phone(city, GuestPtr<ActorRef>::of(data->actor)) == 0)
                break;
            ad->callMinutes = 60;
            ++data->var;
            break;
        case 3:
        case 5:
            if (--ad->callMinutes <= 0)
                --data->var;
            break;
        case 6:
        {
            const int32_t minutes = ad->endMinutes + 1;
            ad->endMinutes = minutes;
            if (minutes >= 240)
                Event_Finish(city->events, city, 0);
            break;
        }
        default:
            break;
        }
    }

    namespace
    {
        void unmarkBuilding(GuestPtr<CityScene> city, uint16_t object) { Map_GetRecord(city->map, object)->flags &= ~object_flag::kInEvent; }

        // Drops the wants the event held (by its type's id), holds 0 to count - 1.
        void releaseWantHolds(GuestPtr<EventData> data, GuestPtr<CityScene> city, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                const int id = static_cast<int16_t>(globals::eventTypeCopy(data->kind)->id);
                port::callGuest<void>(addr::Wants_RemoveEventHold, city->wants, id, i);
            }
        }
    }

    void EvAdvertise_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        releaseWantHolds(data, city, 1);
        unmarkBuilding(city, data->actor.object);
    }

    namespace
    {
        // The person's tile from the position (z converted first, as the originals do).
        uint32_t tileOf(GuestPtr<MapPerson> person)
        {
            const int z = sdk::fptosi(ps2f(64.0f) - ps2f(person->z));
            const int x = sdk::fptosi(ps2f(64.0f) + ps2f(person->x));
            return (static_cast<uint32_t>(x) + (static_cast<uint32_t>(z) << 7)) & 0xFFFFu;
        }
    }

    // The advertisement keeps the families told (visitors, fifteen (family, member) pairs, a zero family ends them) and
    // their count (visitorCount). Argument 0: whether the actor was told. 1: for an actor told, where they are (4 on the
    // shop, 3 inside it, else 5); else 0 once the list runs out, or at the first free place 2 (1 when the
    // shop is full, 15 occupants) if the actor's building claims what the shop offers; 6 with
    // the list full (the phase becomes 4). 2: adds the actor (once), sends them to the shop and counts it
    // (phase 4 at fifteen). 3: 2 from ten told, 1 from five. 4: the actor's family gains three friendship points
    // per resident told.
    int EvAdvertise_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, int mode)
    {
        const GuestPtr<EvAdvertiseData> ad = data.as<EvAdvertiseData>();
        const GuestPtr<MemberId> first = GuestPtr<MemberId>::of(ad->visitors[0]), end = first + 15;
        const auto told = [&](GuestPtr<MemberId> entry) { return entry->family == actor->family && entry->member == actor->member; };
        const auto count = [&] { return ad->visitorCount; };
        switch (mode)
        {
        case 0:
            for (GuestPtr<MemberId> entry = first; entry->family != 0 && entry.address < end.address; ++entry)
                if (told(entry))
                    return 1;
            return 0;
        case 1:
            if (count() >= 15)
            {
                data->var = 4;
                return 6;
            }
            for (GuestPtr<MemberId> entry = first; entry.address < end.address; ++entry)
            {
                if (entry->family == 0)
                {
                    if (EvAdvertise_ClaimsMatch(city, actor, GuestPtr<ActorRef>::of(data->actor)) == 0)
                        continue;
                    return Map_GetRecord(city->map, data->actor.object)->occupants < 15 ? 2 : 1;
                }
                if (!told(entry))
                    continue;
                const GuestPtr<MapPerson> person = city->map->people + actor->person;
                const GuestPtr<MapObject> on = Map_FindPersonObjectOnTile(city->map, person->index, tileOf(person));
                if (on && on->id == data->actor.object)
                    return 4;
                return person->inside == data->actor.object ? 3 : 5;
            }
            return 0;
        case 2:
            if (data->var == 4 || count() >= 15)
                return 0;
            for (GuestPtr<MemberId> entry = first; entry.address < end.address; ++entry)
            {
                if (entry->family == 0)
                {
                    entry->family = actor->family;
                    entry->member = actor->member;
                    break;
                }
                if (told(entry))
                    return 0;
            }
            EvActor_MoveTo(city, actor, GuestPtr<ActorRef>::of(data->actor), 1);
            ad->visitorCount = count() + 1;
            if (count() >= 15)
                data->var = 4;
            return 0;
        case 3:
            if (count() >= 10)
                return 2;
            return count() >= 5 ? 1 : 0;
        case 4:
            Family_AddFriendship(actor->family, actor->member, GuestPtr<int32_t>::of(city->approval), 3 * count());
            return 0;
        default:
            return 0;
        }
    }

    // ---- affair

    namespace
    {
        // Whether two blocks overlap, and whether a block holds tile (x, z); x1 and z1 lie one past the block, as
        // mm_Building_GetFootprint gives them.
        bool overlap(const TileRect &a, const TileRect &b) { return a.x0 < b.x1 && b.x0 < a.x1 && a.z0 < b.z1 && b.z0 < a.z1; }

        // A resident for a romance event near the person's home (its footprint widened by 5): in the tile lists
        // of the zero-ended table, a building other than that home whose family lives in the city, without a
        // maxed meter and with its claim meter at level 0, overlapping that area, with a resident of that family
        // who passes the test (list id, person). That resident becomes the event's actor family and member.
        // findSuitor's frame (that of each caller).
        struct SuitorFrame
        {
            TileRect area;             // +0x00 the person's home widened by 5
            TileRect footprint;        // +0x10 a building's
            uint32_t count;            // +0x20 the tile list's length
            uint16_t cursor;           // +0x24 the people cursor
            uint8_t gap_26[0xA];
        };
        static_assert(offsetof(SuitorFrame, footprint) == 0x10 && offsetof(SuitorFrame, count) == 0x20 &&
                      offsetof(SuitorFrame, cursor) == 0x24 && sizeof(SuitorFrame) == 0x30);

        template <typename Suits>
        int findSuitor(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, GuestPtr<int32_t> lists,
                       Suits suits)
        {
            port::GuestFrameOf<SuitorFrame> frame;
            const GuestPtr<uint32_t> count = frame.at(&SuitorFrame::count);
            const GuestPtr<uint16_t> cursor = frame.at(&SuitorFrame::cursor);
            Building_GetFootprint(Map_GetRecord(city->map, person->home), 5, frame.at(&SuitorFrame::area));
            for (GuestPtr<int32_t> list = lists; *list != 0; ++list)
            {
                const int32_t id = *list;
                const GuestPtr<uint16_t> items = Map_GetTileList(city->map, id, count);
                const GuestPtr<uint16_t> end = items + static_cast<int32_t>(*count);
                for (GuestPtr<uint16_t> item = items; item < end; ++item)
                {
                    if (*item == person->home)
                        continue;
                    const GuestPtr<MapObject> building = Map_GetRecord(city->map, *item);
                    if (Family_InCity(building->family) == 0 || (building->flags & object_flag::kMeterMaxed) != 0 || ClaimMeter_Level(building->claimMeter) != 0)
                        continue;
                    Building_GetFootprint(building, 0, frame.at(&SuitorFrame::footprint));
                    if (!overlap(frame->area, frame->footprint))
                        continue;
                    *cursor = building->firstPerson;
                    while (const GuestPtr<MapPerson> resident = People_Next(city->map, cursor))
                    {
                        const GuestPtr<CharClass> cls = globals::charClass(resident->charType);
                        if ((cls->flags & class_flag::kVehicle) != 0 || resident->family != building->family || !suits(id, resident))
                            continue;
                        data->actor.family = resident->family;
                        data->actor.member = resident->member;
                        return 1;
                    }
                }
            }
            return 0;
        }
    }

    // Member 1 of character type 0x10 to 0x13, in the tile lists of globals::kAffairLists.
    int EvAffair_Check(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        return findSuitor(data, city, person, globals::kAffairLists, [](int32_t, GuestPtr<MapPerson> resident) {
            return resident->member == 1 && resident->charType >= 0x10 && resident->charType < 0x14;
        });
    }

    // ---- alien

    namespace
    {
        // Actor `index` of an event that lists several (8 bytes each from EventData::actor).
        GuestPtr<ActorRef> actorAt(GuestPtr<EventData> data, int index)
        {
            return data.field(&EventData::actor) + index;
        }

        void setActorFromPerson(GuestPtr<ActorRef> actor, GuestPtr<MapPerson> person)
        {
            actor->person = person->index;
            actor->object = person->home;
            actor->family = person->family;
            actor->member = person->member;
        }
    }

    // The alien story: somebody steals all the chili peppers of the supermarket, then breaks into a restaurant, and the police catch
    // children. One of them had asked the player for the way to a restaurant that uses chili peppers, and in the end leads them to the
    // shed behind the school, where the one the peppers are for is hiding: an alien, who then wants to live in town.
    // 
    // It needs a Supermarket (tile list 0xB), one of the restaurants with chili peppers (globals::kChiliRestaurantTypes, lists 0x12,
    // then 0x13), a Primary School and a Police Station anywhere on the map, and a child (character types 3 to 6) whose home is none
    // of them, has its claim meter at level 0 and is in no other event. The families' first members stand for the buildings, which are
    // marked (0x200); the alien is the first Spaceman's Home family, with no person or building yet.
    int EvAlien_Check(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        struct Locals
        {
            TileRect whole;            // +0x00 the whole map
            uint8_t gap_10[0x20];
        };
        static_assert(sizeof(Locals) == 0x30);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<TileRect> whole = frame.at(&Locals::whole);
        *whole = TileRect{0, 0, 128, 128};
        uint32_t found[4]; // the buildings of actors 1 to 4
        constexpr int supermarket = alien_cast::kSupermarket - 1, restaurant = alien_cast::kRestaurant - 1;
        constexpr int school = alien_cast::kSchool - 1, police = alien_cast::kPolice - 1;
        for (uint32_t k = 0; k < 4; ++k)
            found[k] = globals::kAlienBuildingsStart[static_cast<int32_t>(k)];
        if (!(found[police] = EvAlien_FindBuilding(city, tile_list::kPoliceStations, types::kPoliceStation104, whole).address))
            return 0;
        if (!(found[school] = EvAlien_FindBuilding(city, tile_list::kPrimarySchools, types::kPrimarySchool, whole).address))
            return 0;
        if (!(found[supermarket] = EvAlien_FindBuilding(city, tile_list::kFoodShops, types::kSupermarket, whole).address))
            return 0;
        for (GuestPtr<uint16_t> type = globals::kChiliRestaurantTypes; found[restaurant] == 0 && *type != 0; ++type)
        {
            found[restaurant] = EvAlien_FindBuilding(city, tile_list::kRestaurants, *type, whole).address;
            if (found[restaurant] == 0)
                found[restaurant] = EvAlien_FindBuilding(city, tile_list::kRestaurantsB, *type, whole).address;
        }
        if (found[restaurant] == 0)
            return 0;
        uint16_t chosen[4] = {kNoPerson, kNoObject, 0, 0}; // the child
        const GuestPtr<MapPerson> people = city->map->people;
        for (GuestPtr<MapPerson> person = people; person != people + kPersonSlots; ++person)
        {
            if (person->charType < 3 || person->charType >= 7)
                continue;
            const GuestPtr<MapObject> home = Map_GetRecord(city->map, person->home);
            if (ClaimMeter_Level(home->claimMeter) != 0 || (home->flags & (object_flag::kMeterMaxed | object_flag::kInEvent)) != 0)
                continue;
            if (home.address == found[0] || home.address == found[1] || home.address == found[2] || home.address == found[3])
                continue;
            chosen[0] = person->index;
            chosen[1] = person->home;
            chosen[2] = person->family;
            chosen[3] = person->member;
            home->flags |= object_flag::kInEvent;
            break;
        }
        if (chosen[0] == kNoPerson)
            return 0;
        data->actor.person = chosen[0];
        data->actor.object = chosen[1];
        data->actor.family = chosen[2];
        data->actor.member = chosen[3];
        for (uint32_t k = 0; k < 4; ++k)
        {
            const GuestPtr<MapObject> building{found[k]};
            setActorFromPerson(actorAt(data, alien_cast::kSupermarket + static_cast<int>(k)), Map_FindPersonEntry(city->map, static_cast<int16_t>(building->family), 0));
            building->flags |= object_flag::kInEvent;
        }
        const GuestPtr<ActorRef> alien = actorAt(data, alien_cast::kAlien);
        alien->person = kNoPerson;
        alien->object = kNoObject;
        alien->family = globals::firstFamily(types::kSpacemansHome);
        alien->member = 0;
        return 1;
    }

    namespace
    {
        // Whether the building's footprint overlaps the rectangle (x0, z0, x1, z1; the ends excluded).
        bool overlapsRect(GuestPtr<MapObject> building, GuestPtr<TileRect> rect)
        {
            const int size = typeOf(building)->size;
            const int x = xOf(building->tile), z = zOf(building->tile);
            return rect->x0 < x + size && x < rect->x1 && rect->z0 < z + size && z < rect->z1;
        }

        // A building that can take part: its family lives in the city and it has no claim met and no maxed meter.
        bool available(GuestPtr<MapObject> building)
        {
            return Family_InCity(building->family) != 0 &&
                   (building->flags & (object_flag::kMeterMaxed | object_flag::kInEvent)) == 0;
        }
    }

    // The first available building of `type` in tile list `list` that overlaps the rectangle.
    GuestPtr<MapObject> EvAlien_FindBuilding(GuestPtr<CityScene> city, int list, uint32_t type, GuestPtr<TileRect> rect)
    {
        port::GuestFrame<0x80> frame;
        const GuestPtr<uint32_t> count{frame.ptr().address + 0x7Cu};
        const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, count);
        const GuestPtr<uint16_t> end = items + static_cast<int32_t>(*count);
        for (GuestPtr<uint16_t> item = items; item < end; ++item)
        {
            const GuestPtr<MapObject> building = Map_GetRecord(city->map, *item);
            if (building->type == type && available(building) && overlapsRect(building, rect))
                return building;
        }
        return GuestPtr<MapObject>{0};
    }

    namespace
    {
        bool holds(const TileRect &r, int x, int z) { return x >= r.x0 && x < r.x1 && z >= r.z0 && z < r.z1; }
    }

    // The restaurant with chili peppers the tile (x, z) belongs to: of the types in globals::kChiliRestaurants (each with its tile
    // list, ended by list 0), the first building whose family lives in the city, without a maxed meter, whose footprint widened by 1
    // holds the point.
    GuestPtr<MapObject> EvAlien_FindRestaurantAt(GuestPtr<CityScene> city, int x, int z)
    {
        struct Locals
        {
            uint8_t gap_00[0xA0];
            TileRect footprint;        // +0xA0 a building's footprint widened by 1
            uint8_t gap_B0[0xC];
            uint32_t count;            // +0xBC the tile list's length
        };
        static_assert(offsetof(Locals, footprint) == 0xA0 && offsetof(Locals, count) == 0xBC && sizeof(Locals) == 0xC0);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<uint32_t> count = frame.at(&Locals::count);
        for (GuestPtr<ChiliRestaurant> place = globals::kChiliRestaurants; place->list != 0; ++place)
        {
            const GuestPtr<uint16_t> items = Map_GetTileList(city->map, place->list, count);
            const GuestPtr<uint16_t> end = items + static_cast<int32_t>(*count);
            for (GuestPtr<uint16_t> item = items; item < end; ++item)
            {
                const GuestPtr<MapObject> building = Map_GetRecord(city->map, *item);
                if (building->type != place->type || Family_InCity(building->family) == 0 || (building->flags & object_flag::kMeterMaxed) != 0)
                    continue;
                Building_GetFootprint(building, 1, frame.at(&Locals::footprint));
                if (holds(frame->footprint, x, z))
                    return building;
            }
        }
        return GuestPtr<MapObject>{0};
    }

    // The phases (EvAlienData; the phase in var, the missing ones are the talks'). A call waits 60 minutes and comes again.
    void EvAlien_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvAlienData> ev = data.as<EvAlienData>();
        const auto actor = [&](int i) { return GuestPtr<ActorRef>::of(ev->actors[i]); };
        const GuestPtr<ActorRef> child = actor(alien_cast::kChild);
        const auto advance = [&] { data->var = static_cast<uint8_t>(data->var + 1); };
        switch (data->var)
        {
        case 1: // a crash in the night
            Sound_PlaySe(se::kAlien, 0, 0x3C, 0.0f, 0.0f);
            advance();
            ev->month = city->monthCount + 1;
            break;
        case 2: // the second day after it
            if (ev->month < city->monthCount)
                data->var = 3;
            break;
        case 3: // the supermarket: somebody stole all the chili peppers
            if (city->clock >= clockTime(10) && EvActor_Phone(city, actor(alien_cast::kSupermarket)) != 0)
            {
                advance();
                ev->minutes = 60;
            }
            break;
        case 4:
        case 10:
        case 12: // the call waits
            ev->minutes = ev->minutes - 1;
            if (ev->minutes <= 0)
                data->var = static_cast<uint8_t>(data->var - 1);
            break;
        case 7: // the child follows the player: is this a restaurant with chili peppers? Whichever it is takes part from now on
        {
            if (Person_IsOnOpenTile(city, child) == 0 || !(Player_DistanceToPerson(city, child) <= ps2f(1.0f)))
                break;
            const GuestPtr<MapPerson> person = city->map->people + child->person;
            const int z = sdk::fptosi(ps2f(64.0f) - person->z);
            const int x = sdk::fptosi(ps2f(64.0f) + person->x);
            const GuestPtr<MapObject> target = EvAlien_FindRestaurantAt(city, x, z);
            if (!target || EvActor_StartTalk(city, child) == 0)
                break;
            advance();
            ev->month = city->monthCount + 1;
            ev->time = clockTime(10);
            const GuestPtr<ActorRef> restaurant = actor(alien_cast::kRestaurant);
            if (restaurant->object == target->id)
                break;
            const GuestPtr<MapObject> old = Map_GetRecord(city->map, restaurant->object);
            old->flags = static_cast<uint16_t>(old->flags & ~object_flag::kInEvent);
            restaurant->object = target->id;
            restaurant->family = target->family;
            restaurant->member = 0;
            restaurant->person = Map_FindPersonEntry(city->map, static_cast<int16_t>(restaurant->family), restaurant->member)->index;
            target->flags = static_cast<uint16_t>(target->flags | object_flag::kInEvent);
            break;
        }
        case 9: // the restaurant, from 10:00 the next day: broken into
            if (city->monthCount < ev->month || city->clock < ev->time)
                break;
            if (EvActor_Phone(city, actor(alien_cast::kRestaurant)) != 0)
            {
                advance();
                ev->minutes = 60;
                ev->month = city->monthCount + 1;
                ev->time = clockTime(12);
            }
            break;
        case 11: // the police, from noon the next day: the chili thieves are caught
            if (city->monthCount < ev->month || city->clock < ev->time)
                break;
            if (EvActor_Phone(city, actor(alien_cast::kPolice)) != 0)
            {
                advance();
                ev->minutes = 60;
            }
            break;
        case 22: // the child, following with the chili peppers, at the school
        {
            if (!(Player_DistanceToPerson(city, child) <= ps2f(1.0f)))
                break;
            struct Locals
            {
                uint8_t gap_00[0x50];
                TileRect goal;         // +0x50 the school widened by 1
            };
            static_assert(offsetof(Locals, goal) == 0x50 && sizeof(Locals) == 0x60);
            port::GuestFrameOf<Locals> frame;
            Building_GetFootprint(Map_GetRecord(city->map, ev->actors[alien_cast::kSchool].object), 1, frame.at(&Locals::goal));
            const GuestPtr<MapPerson> person = city->map->people + child->person;
            const int z = sdk::fptosi(ps2f(64.0f) - person->z);
            const int x = sdk::fptosi(ps2f(64.0f) + person->x);
            if (holds(frame->goal, x, z) && EvActor_StartTalk(city, child) != 0)
                advance();
            break;
        }
        case 24: // the alien in the shed
            if (EvActor_StartTalk(city, actor(alien_cast::kAlien)) != 0)
            {
                advance();
                ev->minutes = 0;
            }
            break;
        case 26: // the end, half a day later
            ev->minutes = ev->minutes + 1;
            if (ev->minutes >= 720)
                Event_Finish(city->events, city, 0);
            break;
        default:
            break;
        }
    }

    namespace
    {
        void unmarkActorBuildings(GuestPtr<CityScene> city, GuestPtr<EventData> data, int count)
        {
            for (int i = 0; i < count; ++i)
                if (actorAt(data, i)->object != kNoObject)
                    unmarkBuilding(city, actorAt(data, i)->object);
        }
    }

    void EvAlien_End(GuestPtr<EventData> data, GuestPtr<CityScene> city) { unmarkActorBuildings(city, data, alien_cast::kCount); }

    // Mode 0: the alien (the first Spaceman's Home family) applies to live in town. The result is 0.
    int EvAlien_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, int mode)
    {
        (void)data;
        (void)actor;
        if (mode == 0)
            CityScene_AddApplicantFamily(city, globals::firstFamily(types::kSpacemansHome), 1);
        return 0;
    }

    // ---- bodyguard

    int EvBodyguard_Check(GuestPtr<EventData>, GuestPtr<CityScene>) { return 1; }

    // How near the player is to the actor's home, for what the escorted says on the way: 4 within 2 tiles, 3 within 6, else 1 nearer
    // than last time, 2 farther, 0 the same; the distance is kept (distance).
    int EvBodyguard_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef>, int mode)
    {
        if (mode != 0)
            return 0;
        const GuestPtr<EvEscortData> escort = data.as<EvEscortData>();
        const int distance = Player_DistanceToBuilding(city, GuestPtr<ActorRef>::of(data->actor));
        int state;
        if (distance < 2)
            state = 4;
        else if (distance < 6)
            state = 3;
        else if (distance < escort->distance)
            state = 1;
        else if (escort->distance < distance)
            state = 2;
        else
            state = 0;
        escort->distance = distance;
        return state;
    }

    // ---- boyfriend

    // Character types 0x10 to 0x13 (from list 1 only members 2 and up), in the tile lists of globals::kBoyfriendLists.
    int EvBoyfriend_Check(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        return findSuitor(data, city, person, globals::kBoyfriendLists, [](int32_t list, GuestPtr<MapPerson> resident) {
            return !(list == 1 && resident->member < 2) && resident->charType >= 0x10 && resident->charType < 0x14;
        });
    }

    // ---- bug damage

    // 150 objects of type 10 on the map.
    int EvBugDamage_Check(GuestPtr<EventData>, GuestPtr<CityScene> city)
    {
        const GuestPtr<MapObject> first = Map_GetRecord(city->map, 0);
        int count = 0;
        for (GuestPtr<MapObject> object = first; object != first + kObjectSlots; ++object)
        {
            if (object->type != types::kRubbleHeap)
                continue;
            if (++count >= 150)
                return 1;
        }
        return 0;
    }

    // ---- cave man

    // The cave man story: Hikaru Ijuin takes tomatoes and sausages from the fridge, and his mother asks the player to find out why. The
    // children drop them into a hole, out of which came a red stone; it goes round between Hikaru, Sayaka Morimoto and Hiroya Yamazaki
    // and has to be explained (Mama Shibata, the president of the parents' association, knows a professor) before Hikaru shows the
    // player the hole in the playground, and who lives in it.
    // 
    // It starts at a built Playground (tile list 0x15) in no other event, without a maxed meter, with its claim meter at level 0, and
    // whose family's first member has a person record; the professor is the third member of the first University family, the cave man
    // the first Caveman's Home family. The children's families, all of Staff Accom, move in as it begins (mm_EvCaveMan_Answer).
    int EvCaveMan_Check(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        port::GuestFrame<0x70> frame;
        const GuestPtr<uint32_t> count{frame.ptr().address + 0x6Cu};
        const GuestPtr<uint16_t> items = Map_GetTileList(city->map, tile_list::kParks, count);
        const GuestPtr<uint16_t> end = items + static_cast<int32_t>(*count);
        for (GuestPtr<uint16_t> item = items; item < end; ++item)
        {
            const GuestPtr<MapObject> playground = Map_GetRecord(city->map, *item);
            if (playground->type != types::kPlayground || (playground->flags & object_flag::kBuilt) == 0 ||
                (playground->flags & (object_flag::kMeterMaxed | object_flag::kInEvent)) != 0 || ClaimMeter_Level(playground->claimMeter) != 0)
                continue;
            const GuestPtr<MapPerson> person = port::callGuest<GuestPtr<MapPerson>>(addr::Map_FindPersonEntry, city->map,
                                                                                        static_cast<int>(playground->family), 0);
            if (!person)
                continue;
            for (int i = 0; i < cave_cast::kCount; ++i)
            {
                actorAt(data, i)->person = kNoPerson;
                actorAt(data, i)->object = kNoObject;
            }
            actorAt(data, cave_cast::kPlayground)->person = person->index;
            actorAt(data, cave_cast::kPlayground)->object = playground->id;
            actorAt(data, cave_cast::kPlayground)->family = playground->family;
            actorAt(data, cave_cast::kPlayground)->member = 0;
            playground->flags |= object_flag::kInEvent;
            actorAt(data, cave_cast::kProfessor)->family = globals::firstFamily(types::kUniversity);
            actorAt(data, cave_cast::kProfessor)->member = 2;
            actorAt(data, cave_cast::kCaveMan)->family = globals::firstFamily(types::kCavemansHome);
            return 1;
        }
        return 0;
    }

    // The start slots below leave a result in v0 that the talk script action reads (Event_CallHandlerSlot passes
    // it on): the record they marked last, or the register as found.
    int64_t EvCaveMan_Start(GuestPtr<EventData>, GuestPtr<CityScene>) { return port::guestV0Wide(); }

    // The phases (var; the missing ones are the talks'). A call waits 60 minutes and comes again.
    void EvCaveMan_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvCaveManData> ev = data.as<EvCaveManData>();
        const GuestPtr<ActorRef> hikaru = actorAt(data, cave_cast::kHikaru), shibata = actorAt(data, cave_cast::kShibata);
        const GuestPtr<ActorRef> mother = actorAt(data, cave_cast::kMother), playground = actorAt(data, cave_cast::kPlayground);
        const auto advance = [&](int step) { data->var = static_cast<uint8_t>(data->var + step); };
        // A day after the noted one, between 10:00 and 17:00.
        const auto timeToCall = [&] { return ev->month < city->monthCount && city->clock >= clockTime(10) && city->clock < clockTime(17); };
        const auto person = [&](GuestPtr<ActorRef> actor) { return city->map->people + actor->person; };
        switch (data->var)
        {
        case 2: // until the four families have their homes
        {
            const GuestPtr<MapObject> begin = Map_GetRecord(city->map, 0);
            int found = 0;
            for (GuestPtr<MapObject> record = begin; record.address < begin.address + kObjectTableBytes; ++record)
            {
                if (record->type != types::kStaffAccom)
                    continue;
                const uint32_t flags = record->flags;
                if ((flags & object_flag::kInEvent) == 0)
                {
                    record->flags = static_cast<uint16_t>(flags | object_flag::kInEvent);
                    // The actor of the building's family (the families are numbered on from the hikaru actor's).
                    actorAt(data, record->family - data->actor.family)->object = record->id;
                }
                ++found;
                if (found >= 4)
                    advance(1);
            }
            break;
        }
        case 3: // and have moved in
        {
            const uint32_t index = static_cast<uint32_t>(ev->counter);
            const GuestPtr<ActorRef> actor = actorAt(data, static_cast<int>(index));
            const GuestPtr<MapPerson> entry = Map_FindPersonEntry(city->map, static_cast<int16_t>(actor->family), actor->member);
            if (!entry)
                break;
            actor->person = entry->index;
            if (ev->counter == 0)
            {
                ev->actors[cave_cast::kMother].object = actor->object;
                ev->actors[cave_cast::kMother].person = Map_FindPersonEntry(city->map, static_cast<int16_t>(ev->actors[cave_cast::kMother].family), ev->actors[cave_cast::kMother].member)->index;
            }
            ev->counter = ev->counter + 1;
            if (ev->counter >= 4)
            {
                ev->counter = 0;
                advance(1);
                ev->month = city->monthCount;
            }
            break;
        }
        case 4: // Hikaru's mother phones, a day later
            if (timeToCall() && Person_IsAtBuilding(city, mother, mother) != 0 && EvActor_Phone(city, mother) != 0)
            {
                ev->minutes = 60;
                advance(1);
            }
            break;
        case 5: // the call waits; she keeps Hikaru at home
            EvActor_MoveTo(city, mother, mother, 0);
            EvActor_MoveTo(city, hikaru, mother, 0);
            ev->minutes = ev->minutes - 1;
            if (ev->minutes <= 0)
                advance(-1);
            break;
        case 6:
        case 7:
        case 8:
        case 9: // what does he do with the food? The player asks around
            EvActor_MoveTo(city, hikaru, hikaru, 0);
            EvActor_MoveTo(city, mother, mother, 0);
            ev->month = city->monthCount;
            break;
        case 10: // Mama Shibata phones, a day after that
            if (timeToCall() && Person_IsAtBuilding(city, mother, mother) != 0 && EvActor_Phone(city, shibata) != 0)
            {
                ev->minutes = 60;
                advance(1);
            }
            break;
        case 11: // the call waits
            EvActor_MoveTo(city, shibata, shibata, 0);
            ev->minutes = ev->minutes - 1;
            if (ev->minutes <= 0)
                advance(-1);
            break;
        case 18: // until the professor lives in town
        {
            const GuestPtr<ActorRef> professor = actorAt(data, cave_cast::kProfessor);
            if (professor->object == kNoObject)
            {
                const GuestPtr<MapObject> home = Map_FindFamilyHome(city->map, professor->family);
                if (!home)
                    break;
                professor->object = home->id;
                home->flags = static_cast<uint16_t>(home->flags | object_flag::kInEvent);
                break;
            }
            const GuestPtr<MapPerson> entry = Map_FindPersonEntry(city->map, static_cast<int16_t>(professor->family), professor->member);
            if (!entry)
                break;
            professor->person = entry->index;
            advance(1);
            break;
        }
        case 20:
        case 21: // the stone goes back, from child to child
            EvActor_MoveTo(city, hikaru, hikaru, 0);
            EvActor_MoveTo(city, mother, mother, 0);
            break;
        case 24: // caught: Hikaru runs to the playground, the player after him
        {
            EvActor_MoveTo(city, hikaru, playground, 1);
            const GuestPtr<MapPerson> p = person(hikaru);
            p->flags = static_cast<uint16_t>(p->flags | person_flag::kRuns);
            advance(1);
            break;
        }
        case 25: // the player must keep up: ten minutes in all three tiles or more behind, and he waits
        {
            EvActor_MoveTo(city, hikaru, playground, 1);
            const GuestPtr<MapPerson> p = person(hikaru);
            p->activity = activity::kGoingOut;
            p->flags = static_cast<uint16_t>(p->flags | person_flag::kRuns);
            if (Person_IsOnOpenTile(city, hikaru) != 0)
            {
                if (Player_DistanceToPerson(city, hikaru) < ps2f(3.0f))
                    break;
                ev->minutes = ev->minutes + 1;
                if (ev->minutes < 10 || EvActor_StartTalk(city, hikaru) == 0)
                    break;
                EvActor_Stand(city, hikaru);
                advance(1);
            }
            else if (Person_IsAtBuilding(city, hikaru, playground) != 0 && EvActor_StartTalk(city, hikaru) != 0)
            {
                Talk_SetViewLit(city->talk);
                data->var = 27;
            }
            break;
        }
        case 26: // until the player is there
            EvActor_Stand(city, hikaru);
            if (Player_DistanceToPerson(city, hikaru) <= ps2f(1.0f) && EvActor_StartTalk(city, hikaru) != 0)
            {
                ev->minutes = 0;
                advance(-1);
            }
            break;
        case 28: // out of the hole
            if (EvActor_StartTalk(city, actorAt(data, cave_cast::kCaveMan)) != 0)
            {
                advance(1);
                ev->minutes = 0;
            }
            break;
        case 30: // the end, half a day later; the count tells the talk that the cave man lives in town
            ev->minutes = ev->minutes + 1;
            if (ev->minutes >= 720)
            {
                Event_Finish(city->events, city, 0);
                break;
            }
            if (ev->counter != 0)
                break;
            if (Map_FindPersonEntry(city->map, static_cast<int16_t>(actorAt(data, cave_cast::kCaveMan)->family), actorAt(data, cave_cast::kCaveMan)->member))
                ev->counter = ev->counter + 1;
            break;
        default:
            break;
        }
    }

    void EvCaveMan_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        releaseWantHolds(data, city, 4);
        unmarkActorBuildings(city, data, cave_cast::kCount);
    }

    // The talk's questions and actions (jump table 0x1BA060; modes above 8 give 0). Modes 0 to 3 bring in the families of Hikaru, Sayaka,
    // Yamazaki (their third members) and Mama Shibata (a second member), one after the other: Staff Accom family `mode`, with the new
    // applicant's sound; the hikaru one's second member is Hikaru's mother. The counter tells how many have come, and after the fourth the
    // event goes on. 4 and 8 give the counter. 5 brings in the professor's family, 7 the cave man's. 6 asks whether Hikaru and his
    // mother are both at home and awake.
    int EvCaveMan_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, int mode)
    {
        (void)actor;
        const GuestPtr<EvCaveManData> ev = data.as<EvCaveManData>();
        const auto addFamily = [&](uint32_t family) {
            CityScene_AddApplicantFamily(city, family, 1);
            Sound_PlaySe(se::kNewApplicant, 0, 0x3C, 0.0f, 0.0f);
        };
        switch (static_cast<uint32_t>(mode))
        {
        case 0:
        case 1:
        case 2:
        case 3:
        {
            const uint32_t family = (static_cast<uint32_t>(mode) + globals::firstFamily(types::kStaffAccom)) & 0xFFFFu;
            addFamily(family);
            const GuestPtr<ActorRef> entry = actorAt(data, mode);
            entry->family = static_cast<uint16_t>(family);
            if (mode < 3)
            {
                entry->member = 2;
                ev->counter = mode + 1;
                if (mode == 0)
                {
                    ev->actors[cave_cast::kMother].family = static_cast<uint16_t>(family);
                    ev->actors[cave_cast::kMother].member = 1;
                }
            }
            else
            {
                entry->member = 1;
                data->var = static_cast<uint8_t>(data->var + 1);
                ev->counter = 0;
            }
            return 0;
        }
        case 4:
        case 8:
            return ev->counter;
        case 5:
            addFamily(ev->actors[cave_cast::kProfessor].family);
            return 0;
        case 6:
        {
            const GuestPtr<ActorRef> hikaru = actorAt(data, cave_cast::kHikaru), mother = actorAt(data, cave_cast::kMother);
            if (Person_IsAtBuilding(city, hikaru, mother) == 0 || Person_IsAtBuilding(city, mother, mother) == 0)
                return 0;
            const GuestPtr<MapPerson> people = city->map->people;
            if ((people + hikaru->person)->activity == activity::kAsleep)
                return 0;
            return (people + mother->person)->activity != activity::kAsleep ? 1 : 0;
        }
        case 7:
            addFamily(globals::firstFamily(types::kCavemansHome));
            return 0;
        default:
            return 0;
        }
    }

    // ---- crazy cult

    // The cult: a resident who has joined it introduces Asuka, Asuka brings Rouran, and once everyone in town has joined, Rouran brings
    // Uru, Menphis and the guru, Dora bieda. Harapa, the Zen Monk whose script the cult abuses, then moves in and teaches it to the
    // player, who beats the five of them at it one after the other (docs/GAME_NOTES.md).
    // 
    // None has a person or building yet; the members' families are the first four of the Crazy Cult (their member numbers stay).
    int64_t EvCrazyCult_Start(GuestPtr<EventData> data, GuestPtr<CityScene>)
    {
        const int64_t found = port::guestV0Wide();
        actorAt(data, cult_cast::kHarapa)->family = globals::firstFamily(types::kZenMonksHome);
        actorAt(data, cult_cast::kGuru)->family = globals::firstFamily(types::kShadowMonksHome);
        for (int i = 0; i < 4; ++i)
            actorAt(data, cult_cast::kAsuka + i)->family = static_cast<uint16_t>(globals::firstFamily(types::kCrazyCult) + i);
        for (int i = 0; i < cult_cast::kCount; ++i)
        {
            actorAt(data, i)->person = kNoPerson;
            actorAt(data, i)->object = kNoObject;
        }
        return found;
    }

    namespace
    {
        // mm_Map_FindPersonEntry with the halfwords as the original loads them (zero-extended).
        GuestPtr<MapPerson> findPerson(GuestPtr<CityScene> city, uint16_t family, uint16_t member)
        {
            return port::callGuest<GuestPtr<MapPerson>>(addr::Map_FindPersonEntry, city->map, static_cast<int>(family), static_cast<int>(member));
        }

        // One of them phones, from the day (waitMonth) and the time (waitTime) on: the call waits 60 minutes, and the time moves
        // six hours on for the call after a refusal. Unanswered, it comes again (the time back, a phase back).
        void cultPhones(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
        {
            const GuestPtr<EvCultData> cult = data.as<EvCultData>();
            if (city->monthCount < cult->waitMonth || city->clock < cult->waitTime)
                return;
            if (EvActor_Phone(city, actor) == 0)
                return;
            ++data->var;
            cult->callMinutes = 60;
            cult->waitTime = cult->waitTime + clockTime(6);
        }

        void cultCallWaits(GuestPtr<EventData> data)
        {
            const GuestPtr<EvCultData> cult = data.as<EvCultData>();
            const int32_t minutes = cult->callMinutes - 1;
            cult->callMinutes = minutes;
            if (minutes > 0)
                return;
            cult->waitTime = cult->waitTime - clockTime(6);
            --data->var;
        }
    }

    // Phases 4 to 9: Asuka phones to bring in a friend (again six hours later if he was put off), then Rouran moves in, whose calls
    // start at 7:00 the next day.
    void EvCrazyCult_AsukaCalls(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvCultData> cult = data.as<EvCultData>();
        switch (data->var)
        {
        case 4:
        case 6:
            cultPhones(data, city, actorAt(data, cult_cast::kAsuka));
            break;
        case 5:
        case 7:
            cultCallWaits(data);
            break;
        case 8: // until Rouran has a home
            if (const GuestPtr<MapObject> home = Map_FindFamilyHome(city->map, cult->actors[cult_cast::kRouran].family))
            {
                cult->actors[cult_cast::kRouran].object = home->id;
                home->flags |= object_flag::kInEvent;
                data->var = 9;
            }
            break;
        case 9: // and has moved in
            if (const GuestPtr<MapPerson> person = findPerson(city, cult->actors[cult_cast::kRouran].family, cult->actors[cult_cast::kRouran].member))
            {
                cult->actors[cult_cast::kRouran].person = person->index;
                data->var = 10;
                cult->waitMonth = city->monthCount + 1;
                cult->waitTime = clockTime(7);
            }
            break;
        default:
            break;
        }
    }

    // Phases 18 to 21: Harapa phones to move in, then does.
    void EvCrazyCult_HarapaCalls(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        switch (data->var)
        {
        case 18:
            cultPhones(data, city, actorAt(data, cult_cast::kHarapa));
            break;
        case 19:
            cultCallWaits(data);
            break;
        case 20:
            if (const GuestPtr<MapObject> home = Map_FindFamilyHome(city->map, data->actor.family))
            {
                data->actor.object = home->id;
                home->flags |= object_flag::kInEvent;
                data->var = 21;
            }
            break;
        case 21:
            if (const GuestPtr<MapPerson> person = findPerson(city, data->actor.family, data->actor.member))
            {
                data->actor.person = person->index;
                data->var = 22;
            }
            break;
        default:
            break;
        }
    }

    namespace
    {
        // Uru, Menphis and the guru, from a zero-ended table of their numbers (globals::kCultTrioForHomes and kCultTrioForPeople).
        template <typename Each>
        bool eachOfTrio(GuestPtr<EventData> data, GuestPtr<int32_t> table, Each each)
        {
            for (GuestPtr<int32_t> k = table; *k != 0; ++k)
                if (!each(actorAt(data, *k)))
                    return false;
            return true;
        }
    }

    // Phases 10 to 16: once everyone in town has joined (allJoined), Rouran phones to bring in the last three (again six hours later if
    // put off); 15 waits for their homes, 16 for them to move in.
    void EvCrazyCult_RouranCalls(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvCultData> cult = data.as<EvCultData>();
        switch (data->var)
        {
        case 10:
            if (cult->allJoined != 0)
                data->var = 11;
            break;
        case 11:
        case 13:
            cultPhones(data, city, actorAt(data, cult_cast::kRouran));
            break;
        case 12:
        case 14:
            cultCallWaits(data);
            break;
        case 15:
            data->var = 16;
            eachOfTrio(data, globals::kCultTrioForHomes, [&](GuestPtr<ActorRef> actor) {
                if (actor->object != kNoObject)
                    return true;
                const GuestPtr<MapObject> home = Map_FindFamilyHome(city->map, actor->family);
                if (!home)
                {
                    data->var = 15;
                    return false;
                }
                actor->object = home->id;
                home->flags |= object_flag::kInEvent;
                return true;
            });
            break;
        case 16:
            data->var = 17;
            eachOfTrio(data, globals::kCultTrioForPeople, [&](GuestPtr<ActorRef> actor) {
                if (actor->person != kNoPerson)
                    return true;
                const GuestPtr<MapPerson> person = Map_FindPersonEntry(city->map, static_cast<int16_t>(actor->family), actor->member);
                if (!person)
                {
                    data->var = 16;
                    return false;
                }
                actor->person = person->index;
                return true;
            });
            break;
        default:
            break;
        }
    }

    namespace
    {
        // One more resident joins (person flag 0x400), in the order of the people table; false when everyone has.
        bool recruitNextResident(GuestPtr<CityScene> city)
        {
            const GuestPtr<MapPerson> people = city->map->people;
            for (GuestPtr<MapPerson> person = people; person != people + kPersonSlots; ++person)
            {
                if (person->charType == 0)
                    continue;
                const GuestPtr<CharClass> cls = globals::charClass(person->charType);
                if ((cls->flags & class_flag::kVehicle) != 0 || (person->flags & person_flag::kCultRecruit) != 0)
                    continue;
                person->flags |= person_flag::kCultRecruit;
                return true;
            }
            return false;
        }
    }

    // The phases (var; 1, 17 and 22 to 27 are the talks'). Until the last three have moved in, a resident joins every 30 minutes
    // (spreadMinutes). 2 and 3 wait for Asuka to move in; 4 to 9, 10 to 16 and 18 to 21 are Asuka's, Rouran's and Harapa's calls; in 17
    // the player meets the last three (mm_EvCrazyCult_Answer). 22 is Harapa's lesson, 23 to 27 the contests: Asuka, Uru, Rouran, Menphis,
    // the guru. After the last one Harapa phones again, from 7:00 the next day, and that talk ends the event.
    void EvCrazyCult_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvCultData> cult = data.as<EvCultData>();
        const int var = data->var;
        const auto due = [&] {
            const int32_t minutes = cult->spreadMinutes - 1;
            cult->spreadMinutes = minutes;
            return minutes <= 0;
        };
        if (var < 10)
        {
            if (due())
            {
                recruitNextResident(city);
                cult->spreadMinutes = 30;
            }
            if (var >= 4)
            {
                EvCrazyCult_AsukaCalls(data, city);
                return;
            }
            const GuestPtr<ActorRef> asuka = actorAt(data, cult_cast::kAsuka);
            if (data->var == 3)
            {
                if (const GuestPtr<MapPerson> person = Map_FindPersonEntry(city->map, static_cast<int16_t>(asuka->family), asuka->member))
                {
                    asuka->person = person->index;
                    data->var = 4;
                    cult->waitMonth = city->monthCount + 1;
                    cult->waitTime = clockTime(7);
                }
            }
            else if (data->var == 2)
            {
                if (const GuestPtr<MapObject> home = Map_FindFamilyHome(city->map, asuka->family))
                {
                    asuka->object = home->id;
                    home->flags |= object_flag::kInEvent;
                    data->var = 3;
                }
            }
            return;
        }
        if (var < 17)
        {
            if (due())
            {
                cult->allJoined = recruitNextResident(city) ? 0 : 1;
                cult->spreadMinutes = 30;
            }
            EvCrazyCult_RouranCalls(data, city);
            return;
        }
        if (var < 22)
        {
            EvCrazyCult_HarapaCalls(data, city);
            return;
        }
        switch (var)
        {
        case 27: // the last contest: Harapa phones the day after it
            cult->waitMonth = city->monthCount + 1;
            cult->waitTime = clockTime(7);
            break;
        case 28: // he does
            if (city->monthCount < cult->waitMonth || city->clock < cult->waitTime)
                break;
            if (EvActor_Phone(city, GuestPtr<ActorRef>::of(data->actor)) == 0)
                break;
            ++data->var;
            cult->callMinutes = 60;
            break;
        case 29: // the call waits
        {
            const int32_t minutes = cult->callMinutes - 1;
            cult->callMinutes = minutes;
            if (minutes <= 0)
                --data->var;
            break;
        }
        default:
            break;
        }
    }

    // Everyone leaves the cult, and the six buildings are released.
    void EvCrazyCult_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<MapPerson> people = city->map->people;
        for (GuestPtr<MapPerson> person = people; person != people + kPersonSlots; ++person)
        {
            if (person->charType == 0)
                continue;
            const GuestPtr<CharClass> cls = globals::charClass(person->charType);
            if ((cls->flags & class_flag::kVehicle) == 0)
                person->flags &= ~person_flag::kCultRecruit;
        }
        unmarkActorBuildings(city, data, cult_cast::kCount);
    }

    // The talk's questions and actions: 0 Asuka applies, 1 Rouran, 3 the last three at once, 4 Harapa; 2 asks whether three more
    // applicants fit. 5: whether the player has met the asked one of the last three before (0 the first time, then 1; a bit each in
    // metBits); with all three met the event goes on to Harapa's call, from 7:00.
    int EvCrazyCult_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, int mode)
    {
        const GuestPtr<EvCultData> cult = data.as<EvCultData>();
        // The family of an actor applies to move in.
        const auto apply = [&](int index) { CityScene_AddApplicantFamily(city, cult->actors[index].family, 1); };
        switch (static_cast<uint32_t>(mode))
        {
        case 0:
            apply(cult_cast::kAsuka);
            return 0;
        case 1:
            apply(cult_cast::kRouran);
            return 0;
        case 2:
            return 0x20 - city->applicants->count >= 3 ? 1 : 0;
        case 3:
            apply(cult_cast::kUru);
            apply(cult_cast::kMenphis);
            apply(cult_cast::kGuru);
            return 0;
        case 4:
            apply(cult_cast::kHarapa);
            return 0;
        case 5:
            for (uint32_t k = 0;; ++k)
            {
                const int32_t number = globals::kCultTrioForAnswer[static_cast<int32_t>(k)];
                if (number == 0)
                    return 0;
                if (actor->family != (GuestPtr<ActorRef>::of(cult->actors[0]) + number)->family)
                    continue;
                const int32_t bit = 1 << k;
                const int32_t bits = cult->metBits;
                if ((bits & bit) != 0)
                    return 1;
                cult->metBits = bits | bit;
                if (cult->metBits >= 7)
                {
                    data->var = 18;
                    cult->waitTime = clockTime(7);
                }
                return 0;
            }
        default:
            return 0;
        }
    }

    // ---- delivery man

    // In rain and snow a Noodle Bar, Sushi Bar, Pizza Bar or Chinese Noodle Bar asks the player to deliver an order and bring the money
    // back. The person asked about works there (their target); the customer is looked for from a random entry of the tile lists (the
    // five of globals::kDeliveryHolidayLists in holiday months, else the two of kDeliveryWorkdayLists) and a random item on: a building
    // outside the shop's footprint widened by 10 but inside it widened by 30, whose family's first member is there. entry takes the
    // shop's catalogue (DeliveryCatalogue, by building type) and month the month, which picks the dish.
    int EvDeliveryMan_Check(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        const GuestPtr<EvDeliveryData> delivery = data.as<EvDeliveryData>();
        if (person->target == kNoObject)
            return 0;
        if (city->weatherToday != weather::kRain && city->weatherToday != weather::kSnow)
            return 0;
        struct Locals
        {
            TileRect near;             // +0x00 the shop widened by 10
            TileRect wide;             // +0x10 and by 30
            TileRect footprint;        // +0x20 a building's
            uint32_t count;            // +0x30 the tile list's length
            uint8_t gap_34[0xC];
        };
        static_assert(offsetof(Locals, wide) == 0x10 && offsetof(Locals, footprint) == 0x20 && offsetof(Locals, count) == 0x30 &&
                      sizeof(Locals) == 0x40);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<uint32_t> count = frame.at(&Locals::count);
        const bool holiday = (city->flags & city_flag::kHolidayMonth) != 0;
        const GuestPtr<int32_t> table = holiday ? globals::kDeliveryHolidayLists : globals::kDeliveryWorkdayLists;
        const int lists = holiday ? 5 : 2;
        const GuestPtr<MapObject> shop = Map_GetRecord(city->map, person->target);
        const uint16_t shopType = shop->type;
        Building_GetFootprint(shop, 10, frame.at(&Locals::near));
        frame->wide.x0 = frame->near.x0 - 20;
        frame->wide.z0 = frame->near.z0 - 20;
        frame->wide.x1 = frame->near.x1 + 20;
        frame->wide.z1 = frame->near.z1 + 20;
        GuestPtr<int32_t> list = table + static_cast<int32_t>(Random_Next()) % lists;
        for (int tries = 0; tries < lists; ++tries, ++list)
        {
            if (!(list < table + lists))
                list = table;
            const GuestPtr<uint16_t> items = Map_GetTileList(city->map, *list, count);
            if (*count == 0)
                continue;
            GuestPtr<uint16_t> item = items + static_cast<int32_t>(Random_Next()) % static_cast<int32_t>(*count);
            for (int i = 0; i < static_cast<int32_t>(*count); ++i, ++item)
            {
                if (!(item < items + static_cast<int32_t>(*count)))
                    item = items;
                const GuestPtr<MapObject> building = Map_GetRecord(city->map, *item);
                Building_GetFootprint(building, 0, frame.at(&Locals::footprint));
                if (overlap(frame->near, frame->footprint))
                    continue;
                Building_GetFootprint(building, 0, frame.at(&Locals::footprint));
                if (!overlap(frame->wide, frame->footprint))
                    continue;
                const GuestPtr<MapPerson> member = Map_FindPersonEntry(city->map, static_cast<int16_t>(building->family), 0);
                if (Map_FindPersonObjectOnTile(city->map, member->index, tileOf(member)).address != building.address)
                    continue;
                int entry = -1;
                for (int32_t e = 0; e < 4; ++e)
                    if (globals::deliveryCatalogue(e)->buildingType == shopType)
                    {
                        entry = e;
                        break;
                    }
                if (entry < 0)
                    return 0;
                delivery->entry = entry;
                delivery->month = city->monthCount % 12;
                const GuestPtr<ActorRef> customer = actorAt(data, delivery_cast::kCustomer);
                customer->object = building->id;
                customer->family = building->family;
                customer->member = 0;
                customer->person = member->index;
                return 1;
            }
        }
        return 0;
    }

    // Marks the shop and the customer's building.
    GuestPtr<MapObject> EvDeliveryMan_Start(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvDeliveryData> delivery = data.as<EvDeliveryData>();
        markBuilding(city, actorAt(data, delivery_cast::kShop)->object);
        const GuestPtr<MapObject> customer = markBuilding(city, actorAt(data, delivery_cast::kCustomer)->object);
        delivery->outcome = 2;
        return customer;
    }

    // The phases (jump table 0x1BA6C0; the talk at the customer's door moves 1 to 4). A call waits 60 minutes and comes again.
    void EvDeliveryMan_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvDeliveryData> delivery = data.as<EvDeliveryData>();
        const auto tick = [](int32_t &minutes) { return ++minutes; };
        switch (data->var)
        {
        case 1: // the customer waits at home for two hours
            EvActor_MoveTo(city, actorAt(data, delivery_cast::kCustomer), actorAt(data, delivery_cast::kCustomer), 0);
            if (tick(delivery->deliveryMinutes) < 120)
                break;
            delivery->outcome = 0;
            ++data->var;
            break;
        case 2:
        case 5: // too late: the shop phones
            if (EvActor_Phone(city, GuestPtr<ActorRef>::of(data->actor)) == 0) // the shop
                break;
            delivery->callMinutes = 60;
            ++data->var;
            break;
        case 3:
        case 6: // the call waits
        {
            const int32_t minutes = delivery->callMinutes - 1;
            delivery->callMinutes = minutes;
            if (minutes <= 0)
                --data->var;
            break;
        }
        case 4: // delivered: an hour to bring the money back
            if (tick(delivery->moneyMinutes) < 60)
                break;
            delivery->outcome = 1;
            ++data->var;
            break;
        case 7: // the end
            if (tick(delivery->endMinutes) >= 240)
                Event_Finish(city->events, city, 0);
            break;
        default:
            break;
        }
    }

    void EvDeliveryMan_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        releaseWantHolds(data, city, 2);
        unmarkBuilding(city, actorAt(data, delivery_cast::kShop)->object);
        unmarkBuilding(city, actorAt(data, delivery_cast::kCustomer)->object);
    }

    // Text 0: the catalogue item's name; 1: its price as money; 0 for others.
    GuestPtr<char> EvDeliveryMan_Text(GuestPtr<EventData> data, GuestPtr<CityScene>, int index)
    {
        const GuestPtr<EvDeliveryData> delivery = data.as<EvDeliveryData>();
        const GuestPtr<DeliveryItem> item = globals::deliveryItem(delivery->entry, delivery->month);
        if (index == 0)
            return item.as<char>(); // the name, at +0
        if (index != 1)
            return GuestPtr<char>{0};
        Text_FormatMoney(GuestPtr<char>{globals::kEventMoneyTextA}, item->price, 15, 1);
        return GuestPtr<char>{globals::kEventMoneyTextA};
    }

    namespace
    {
        // The money changes by `delta` and, when that leaves it negative, becomes 0 (or the largest value when the
        // delta was positive: the sum wrapped).
        void changeMoney(int32_t delta)
        {
            const GuestPtr<StageState> stage = globals::stageState();
            const int32_t sum = static_cast<int32_t>(static_cast<uint32_t>(stage->money) + static_cast<uint32_t>(delta));
            stage->money = sum;
            if (sum < 0)
                stage->money = delta > 0 ? 0x7FFFFFFF : 0;
        }
    }

    // The talk's questions and actions: 0 the catalogue (entry), 1 and 2 whether the player is within 1 tile of the customer's building and
    // of the shop, 3 and 4 add the price of the dish to the money (the customer pays) and take it (the shop is given it), 5 the outcome.
    int EvDeliveryMan_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef>, int mode)
    {
        const GuestPtr<EvDeliveryData> delivery = data.as<EvDeliveryData>();
        const auto price = [&] {
            return static_cast<int32_t>(globals::deliveryItem(delivery->entry, delivery->month)->price);
        };
        switch (static_cast<uint32_t>(mode))
        {
        case 0:
            return delivery->entry;
        case 1:
            return Player_DistanceToBuilding(city, actorAt(data, delivery_cast::kCustomer)) < 2 ? 1 : 0;
        case 2:
            return Player_DistanceToBuilding(city, actorAt(data, delivery_cast::kShop)) < 2 ? 1 : 0;
        case 3:
            changeMoney(price());
            return 0;
        case 4:
            changeMoney(-price());
            return 0;
        case 5:
            return delivery->outcome;
        default:
            return 0;
        }
    }

    // ---- escort

    // The resident asks to be walked home (afraid of the dark, or having forgotten the way) and follows the player from now on; their
    // home is marked, and the player's distance from it kept (distance).
    int EvEscort_Start(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        markBuilding(city, data->actor.object);
        const GuestPtr<ActorRef> actor = GuestPtr<ActorRef>::of(data->actor);
        EvActor_FollowPlayer(city, actor);
        const int distance = Player_DistanceToBuilding(city, actor);
        data.as<EvEscortData>()->distance = distance;
        return distance;
    }

    // The phases (var; minutes counts to ten and round again). 1: before 22:00 the resident is home once the player is within one tile
    // of it and of them (phase 4); until then, every tenth minute, they call after a player more than three tiles ahead. From 22:00 (from
    // 22:10 wherever they are) they complain (phase 2). 2: before 23:00 the same arrival gives phase 5; from 23:00 (23:10) they give up and
    // run home alone (phase 3).
    void EvEscort_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvEscortData> escort = data.as<EvEscortData>();
        const GuestPtr<ActorRef> actor = GuestPtr<ActorRef>::of(data->actor);
        bool arrived = false;
        escort->minutes = escort->minutes + 1;
        if (escort->minutes >= 10)
            escort->minutes = 0;
        const int32_t minutes = city->clock / 60;
        const auto atHome = [&] {
            return Player_DistanceToBuilding(city, actor) < 2 && Player_DistanceToPerson(city, actor) <= ps2f(1.0f) && EvActor_StartTalk(city, actor) != 0;
        };
        if (data->var == 1)
        {
            if (minutes < 22 * 60)
            {
                if (atHome())
                {
                    arrived = true;
                    data->var = 4;
                }
                else if (escort->minutes == 0 && Person_IsOnOpenTile(city, actor) != 0 &&
                         !(Player_DistanceToPerson(city, actor) <= ps2f(3.0f)))
                    EvActor_StartTalk(city, actor);
            }
            else if (Person_IsOnOpenTile(city, actor) != 0 || minutes >= 22 * 60 + 10)
            {
                if (EvActor_StartTalk(city, actor) != 0)
                    data->var = 2;
            }
        }
        else if (data->var == 2)
        {
            if (minutes < 23 * 60)
            {
                if (atHome())
                {
                    arrived = true;
                    data->var = 5;
                }
            }
            else if ((Person_IsOnOpenTile(city, actor) != 0 || minutes >= 23 * 60 + 10) && EvActor_StartTalk(city, actor) != 0)
            {
                EvActor_StopFollowing(city, actor);
                EvActor_MoveTo(city, actor, actor, 0);
                const GuestPtr<MapPerson> person = city->map->people + actor->person;
                person->flags = static_cast<uint16_t>(person->flags | person_flag::kRuns);
                data->var = 3;
            }
        }
        if (arrived)
        {
            EvActor_StopFollowing(city, actor);
            EvActor_MoveTo(city, actor, actor, 0);
        }
    }

    void EvEscort_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        releaseWantHolds(data, city, 1);
        EvActor_StopFollowing(city, GuestPtr<ActorRef>::of(data->actor));
        unmarkBuilding(city, data->actor.object);
    }

    // ---- farewell party

    // The farewell party is the player's own: the town is a success and the next one waits. The phone calls are cleared. The guests are the
    // residents (character types 1 to 0x1D) with friendship band 3 and up, living in a building other than types 0xB9 and 0x105 (the
    // thief's and the officers') with its claim meter at level 0 (guests counts them); of those in schedule state 6 and up the best
    // friend (the first on a tie) is the one who phones, and their home is marked. The party goes on until 13:00 plus an hour per 50
    // guests (partyTime, seconds, 19:00 at the latest).
    GuestPtr<MapObject> EvFarewellParty_Start(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvPartyData> party = data.as<EvPartyData>();
        PhoneCall_Next(city->phoneCalls, city);
        data->actor.person = kNoPerson;
        data->actor.object = kNoObject;
        data->actor.family = globals::firstFamily(types::kBossHome);
        data->actor.member = 0;
        GuestPtr<MapPerson> best{0};
        const GuestPtr<MapPerson> people = city->map->people;
        for (GuestPtr<MapPerson> person = people; person != people + kPersonSlots; ++person)
        {
            if (person->charType == 0 || person->charType >= 0x1E)
                continue;
            if (Family_GetFriendshipBand(person->family, person->member) < 3)
                continue;
            const GuestPtr<MapObject> home = Map_GetRecord(city->map, person->home);
            if (home->type == types::kStudioAppartmentB9 || home->type == types::kPoliceStation105 || ClaimMeter_Level(home->claimMeter) != 0)
                continue;
            party->guests = party->guests + 1;
            if (person->schedState < schedule::kUniversity)
                continue;
            if (!best)
            {
                best = person;
                continue;
            }
            const int mine = Family_GetFriendship(person->family, person->member);
            if (Family_GetFriendship(best->family, best->member) < mine)
                best = person;
        }
        setActorFromPerson(actorAt(data, party_cast::kFriend), best);
        const GuestPtr<MapObject> record = markBuilding(city, actorAt(data, party_cast::kFriend)->object);
        party->partyTime = (party->guests / 50 + 13) * kSecondsPerHour;
        if (party_cast::kEndsAtTheLatest < party->partyTime)
            party->partyTime = party_cast::kEndsAtTheLatest;
        party->actors[party_cast::kGuest].person = 0xFFFF; // nobody yet
        return record;
    }

    // The phases (jump table 0x1BA6E0; phase in var). 1 and 2: the best friend phones between 6:00 and 23:00 (the call waits 60 minutes
    // and comes again). 3 stages the party by stageStep: 0 fades out (and sets the two voice levels at 0x1BDD14/18 to 100), 1 (when the
    // fade is done) moves the clock to 10:00 (a day on when it was later), brings the people home, pushes the party mode (12), makes the
    // party's overlay (an 8-byte object with a frame of 0xC0 bytes, the city's overlay) and starts the party sound, 2 fades back in with
    // the music on, 3 (done) closes the overlay. 4 is the party, until its time: on the road, each good friend (band 4 or more) who comes
    // within a tile of the player says goodbye, unless they were the last to. 5 and 6: after it the friend, or after the last mission
    // (stage 4) the boss, talks to the player at night or phones by day, again after 60 minutes. 7 stages the end by endStep and finishes the event. The
    // pending approval is limited so the approval stays within 100 on every call.
    void EvFarewellParty_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        struct Locals
        {
            uint8_t gap_00[0x40];
            Vec4 playerMatrix[4];      // +0x40
            uint8_t gap_80[0xE];
            uint16_t cursor;           // +0x8E the people cursor
        };
        static_assert(offsetof(Locals, playerMatrix) == 0x40 && offsetof(Locals, cursor) == 0x8E && sizeof(Locals) == 0x90);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<EvPartyData> party = data.as<EvPartyData>();
        const auto setVoices = [&]() {
            globals::bgmFadeCounter.set(static_cast<int8_t>(100));
            globals::seFadeCounter.set(static_cast<int8_t>(100));
        };
        switch (data->var)
        {
        case 1:
            if (city->clock >= clockTime(6) && city->clock < clockTime(23) && EvActor_Phone(city, actorAt(data, party_cast::kFriend)) != 0)
            {
                data->var = 2;
                party->callMinutes = 60;
            }
            break;
        case 2:
            party->callMinutes = party->callMinutes - 1;
            if (party->callMinutes <= 0)
                data->var = static_cast<uint8_t>(data->var - 1);
            break;
        case 3:
            switch (party->stageStep)
            {
            case 0:
                CityScene_StartFade(city, 1);
                party->stageStep = party->stageStep + 1;
                setVoices();
                break;
            case 1:
            {
                if (CityScene_GetFade(city) != 0)
                    break;
                if (party_cast::kStarts < city->clock)
                    city->monthCount = city->monthCount + 1;
                city->clock = party_cast::kStarts;
                Map_ReturnPeopleHome(city->map);
                CityScene_PushMode(city, city_mode::kFarewellParty);
                uint32_t overlay = sdk::operator_new(8u);
                if (overlay != 0u)
                {
                    port::store<uint32_t>(overlay, globals::kPartyPopupBaseVtable);
                    port::store<uint32_t>(overlay, globals::kPartyPopupVtable);
                    uint32_t window = sdk::operator_new(0xC0u);
                    if (window != 0u)
                        window = Frame_ctor(GuestPtr<Frame>{window}, 0x14, 0x21C, 0xC0, 0x18, 0xC, 0xFFFFFFFFu).address;
                    port::store<uint32_t>(overlay + 4u, window);
                }
                city->overlay = GuestPtr<void>{overlay};
                city->flags = city->flags | city_flag::kFarewellParty;
                party->stageStep = party->stageStep + 1;
                Bgm_SetPlaying(0, 1);
                Se_SetEnabled(1, 1);
                globals::ambienceEnabled.set(0);
                break;
            }
            case 2:
                CityScene_StartFade(city, 2);
                party->stageStep = party->stageStep + 1;
                Bgm_SetActive(1);
                break;
            case 3:
            {
                if (CityScene_GetFade(city) != 0)
                    break;
                Pad_ReleaseFocus(4);
                const uint32_t overlay = city->overlay.address;
                if (overlay != 0u)
                {
                    port::callGuest<int64_t>(port::load<uint32_t>(port::load<uint32_t>(overlay) + 8u), overlay, 1);
                    city->overlay = GuestPtr<void>{0u};
                }
                data->var = 4;
                globals::ambienceEnabled.set(1);
                break;
            }
            default:
                break;
            }
            break;
        case 4:
        {
            if (!(city->clock < party->partyTime))
            {
                data->var = 5;
                break;
            }
            Player_GetMatrix(city->player, frame.at(&Locals::playerMatrix));
            const int z = sdk::fptosi(ps2f(64.0f) - frame->playerMatrix[3].z);
            const int x = sdk::fptosi(ps2f(64.0f) + frame->playerMatrix[3].x);
            const GuestPtr<MapObject> under = Map_GetTileObject(city->map, x, z);
            if (under->type != types::kRoad)
                break;
            frame->cursor = under->firstPerson;
            const GuestPtr<ActorRef> guest = actorAt(data, party_cast::kGuest);
            while (const GuestPtr<MapPerson> candidate = People_Next(city->map, frame.at(&Locals::cursor)))
            {
                const GuestPtr<CharClass> cls = globals::charClass(candidate->charType);
                if ((cls->flags & class_flag::kVehicle) != 0 || Family_GetFriendshipBand(candidate->family, candidate->member) < 4)
                    continue;
                if (!(Player_DistanceToPoint(city, GuestPtr<ps2f>{candidate.address}) <= ps2f(1.0f)) || guest->person == candidate->index)
                    continue;
                guest->person = candidate->index;
                guest->object = candidate->home;
                guest->family = candidate->family;
                guest->member = candidate->member;
                if (EvActor_StartTalk(city, guest) != 0)
                    break;
            }
            break;
        }
        case 5:
        {
            const uint32_t which = globals::stageState()->stage == 4 ? party_cast::kBoss : party_cast::kFriend;
            const GuestPtr<ActorRef> caller = actorAt(data, static_cast<int>(which));
            const bool night = city->clock >= clockTime(22) || city->clock < clockTime(6);
            if ((night ? EvActor_StartTalk(city, caller) : EvActor_Phone(city, caller)) != 0)
            {
                data->var = 6;
                party->callMinutes = 60;
            }
            break;
        }
        case 6:
            party->callMinutes = party->callMinutes - 1;
            if (party->callMinutes <= 0)
                data->var = 5;
            break;
        case 7:
            if (party->endStep == 0)
            {
                CityScene_StartFade(city, 1);
                city->hudVisible[2] = 0;
                party->endStep = party->endStep + 1;
                setVoices();
            }
            else if (party->endStep == 1)
            {
                if (CityScene_GetFade(city) != 0)
                    break;
                Pad_ReleaseFocus(4);
                CityScene_PushMode(city, city_mode::kFarewellParty);
                city->flags = city->flags | city_flag::kSceneEnds;
                city->flags = city->flags & ~city_flag::kFarewellParty;
                Se_SetEnabled(1, 1);
                Bgm_SetPlaying(0, 1);
                globals::ambienceEnabled.set(0);
                Event_Finish(city->events, city, 0);
            }
            break;
        default:
            break;
        }
        if (city->approval + city->pendingApproval >= 101)
            city->pendingApproval = 100 - city->approval;
    }

    // The end: the city's overlay (the party object) is destroyed (vtable +8, flag 1) and the friend's home loses its event mark.
    void EvFarewellParty_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvPartyData> record = data.as<EvPartyData>();
        const uint32_t party = city->overlay.address;
        if (party != 0)
        {
            port::callGuest<void>(port::load<uint32_t>(port::load<uint32_t>(party) + 8u), party, 1);
            city->overlay = GuestPtr<void>{0u};
        }
        Map_GetRecord(city->map, record->actors[party_cast::kFriend].object)->flags &= ~object_flag::kInEvent;
    }

    // Whether the party (guests) has a quarter of the population.
    int EvFarewellParty_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef>, int mode)
    {
        const GuestPtr<EvPartyData> party = data.as<EvPartyData>();
        if (mode != 0)
            return 0;
        return party->guests >= city->map->population / 4 ? 1 : 0;
    }

    // ---- first payday

    int EvFirstPayday_Check(GuestPtr<EventData>, GuestPtr<CityScene> city) { return city->monthCount >= 5 ? 1 : 0; }

    // ---- forcibly retreat

    int EvForciblyRetreat_Check(GuestPtr<EventData>, GuestPtr<CityScene> city) { return city->map->population >= 11 ? 1 : 0; }

    // ---- forgetful granny

    // The person heads somewhere that is neither their home nor their target.
    int EvForgetfulGranny_Check(GuestPtr<EventData>, GuestPtr<CityScene>, GuestPtr<MapPerson> person)
    {
        const uint16_t destination = person->destination;
        if (destination == person->home)
            return 0;
        return destination != person->target ? 1 : 0;
    }

    // ---- girlfriend

    // Character types 0xB to 0xE (from list 1 only members 2 and up), in the tile lists of globals::kGirlfriendLists.
    int EvGirlfriend_Check(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        return findSuitor(data, city, person, globals::kGirlfriendLists, [](int32_t list, GuestPtr<MapPerson> resident) {
            return !(list == 1 && resident->member < 2) && resident->charType >= 0xB && resident->charType < 0xF;
        });
    }

    // ---- hunger

    // Hunger fires when the player's stamina is out; quota-80 once the population reaches 80% of the
    // stage's quota (0x1C554C).
    int EvHunger_Check(GuestPtr<EventData>, GuestPtr<CityScene> city) { return Stamina_HungerLevel(city->stamina) == 0; }

    // ---- missing children

    // A parent is on the phone and a small child walks off. It may start in a holiday month, when the person's family has a member of
    // character type 1 or 2 (the child) and there is a shop the child can have gone to. The family's first member, who looks for the child
    // inside, takes part by talk only.
    int EvMissingChildren_Check(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        if ((city->flags & city_flag::kHolidayMonth) == 0)
            return 0;
        const GuestPtr<Family> family = Family_Get(person->family, 0);
        const uint32_t count = family->memberCount;
        int32_t child = -1;
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t charType = family->members[i].charType;
            if (charType == 1 || charType == 2)
            {
                child = static_cast<int32_t>(i);
                break;
            }
        }
        if (child < 0)
            return 0;
        if (EvActor_FindShop(city, person) == 0)
            return 0;
        const GuestPtr<ActorRef> lost = actorAt(data, missing_cast::kChild), firstMember = actorAt(data, missing_cast::kFirstMember);
        lost->object = person->home;
        lost->family = person->family;
        lost->member = static_cast<uint16_t>(child);
        lost->person = Map_FindPersonEntry(city->map, static_cast<int16_t>(lost->family), lost->member)->index;
        firstMember->object = person->home;
        firstMember->family = person->family;
        firstMember->member = 0;
        firstMember->person = Map_FindPersonEntry(city->map, static_cast<int16_t>(firstMember->family), firstMember->member)->index;
        return 1;
    }

    GuestPtr<MapObject> EvMissingChildren_Start(GuestPtr<EventData> data, GuestPtr<CityScene> city) { return markBuilding(city, data->actor.object); }

    // The phases (jump table 0x1BA800; phase in var, the missing ones are the talks').
    void EvMissingChildren_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvMissingChildrenData> ev = data.as<EvMissingChildrenData>();
        const GuestPtr<ActorRef> parent = actorAt(data, missing_cast::kParent), child = actorAt(data, missing_cast::kChild);
        const auto advance = [&](int step) { data->var = static_cast<uint8_t>(data->var + step); };
        const auto person = [&](GuestPtr<ActorRef> actor) { return city->map->people + actor->person; };
        switch (data->var)
        {
        case 1: // from 13:00 to 15:00, with the child off to the shops, the parent phones; too late, and nothing happened
            EvActor_MoveTo(city, parent, parent, 0);
            EvActor_Wander(city, child);
            if (city->clock < clockTime(13))
                break;
            if (city->clock < clockTime(15) && EvActor_FindShop(city, person(parent)) != 0)
            {
                if (EvActor_Phone(city, parent) != 0)
                {
                    advance(1);
                    ev->counter = 60;
                }
                break;
            }
            Event_Finish(city->events, city, 0);
            break;
        case 2: // the call waits, then comes again
            EvActor_MoveTo(city, parent, parent, 0);
            EvActor_Wander(city, child);
            ev->counter = ev->counter - 1;
            if (ev->counter <= 0)
                advance(-1);
            break;
        case 3: // the search: until 18:00 the child wanders
            EvActor_MoveTo(city, parent, parent, 0);
            if (city->clock >= clockTime(18))
                advance(1);
            else
                EvActor_Wander(city, child);
            break;
        case 4: // then goes home
            EvActor_MoveTo(city, parent, parent, 0);
            if (Person_IsAtBuilding(city, child, child) != 0)
                advance(1);
            break;
        case 5: // found by itself: the parent phones
            EvActor_MoveTo(city, parent, parent, 0);
            if (EvActor_Phone(city, parent) != 0)
            {
                ev->counter = 60;
                advance(1);
            }
            break;
        case 6: // the call waits
            EvActor_MoveTo(city, parent, parent, 0);
            ev->counter = ev->counter - 1;
            if (ev->counter <= 0)
                advance(-1);
            break;
        case 7: // found: the child follows the player, crying after one more than three tiles ahead; from 20:00 the parent comes for it
            if (city->clock >= clockTime(20))
            {
                EvActor_Follow(city, parent, child);
                data->var = 12;
                break;
            }
            EvActor_MoveTo(city, parent, parent, 0);
            if (Player_DistanceToPerson(city, child) <= ps2f(3.0f))
            {
                if (Player_DistanceToBuilding(city, child) < 4)
                {
                    EvActor_StopFollowing(city, child);
                    EvActor_Follow(city, parent, child);
                    ev->outcome = 2;
                    advance(1);
                }
                ev->counter = 0;
                break;
            }
            ev->counter = ev->counter + 1;
            if (ev->counter < 10 || Person_IsOnOpenTile(city, child) == 0)
                break;
            EvActor_StartTalk(city, child);
            ev->counter = 0;
            break;
        case 8: // near home (outcome 2) the parent comes out; the child goes to them
        {
            EvActor_Stand(city, child);
            if (!(Person_Distance(city, parent, child) <= ps2f(1.0f)))
            {
                ev->counter = 0;
                break;
            }
            if (Person_IsOnOpenTile(city, parent) == 0)
            {
                ev->counter = ev->counter + 1;
                if (ev->counter < 5)
                    break;
            }
            if (EvActor_StartTalk(city, parent) == 0)
                break;
            EvActor_StopFollowing(city, parent);
            const GuestPtr<MapPerson> parentPerson = person(parent);
            parentPerson->flags = static_cast<uint16_t>(parentPerson->flags | person_flag::kLeads);
            parentPerson->follow = child->person;
            EvActor_MoveTo(city, parent, parent, 0);
            EvActor_Follow(city, child, parent);
            advance(1);
            break;
        }
        case 10: // the child says thank you
            EvActor_Stand(city, child);
            if (EvActor_StartTalk(city, child) != 0)
                advance(1);
            break;
        case 12: // the parent meets the two on the way (outcome 1)
            ev->counter = ev->counter + 1;
            if (ev->counter < 10)
                break;
            if (Player_DistanceToPerson(city, child) <= ps2f(1.0f) && Player_DistanceToPerson(city, parent) <= ps2f(1.0f) &&
                EvActor_StartTalk(city, parent) != 0)
            {
                EvActor_StopFollowing(city, parent);
                const GuestPtr<MapPerson> parentPerson = person(parent);
                parentPerson->flags = static_cast<uint16_t>(parentPerson->flags | person_flag::kLeads);
                parentPerson->follow = child->person;
                EvActor_Follow(city, child, parent);
                advance(1);
                ev->outcome = 1;
            }
            ev->counter = 0;
            break;
        case 14: // the child says thank you
            if (EvActor_StartTalk(city, child) != 0)
            {
                person(parent)->inside = parent->object;
                advance(1);
            }
            break;
        case 16: // the end
            ev->minutes = ev->minutes + 1;
            if (ev->minutes >= 180)
                Event_Finish(city->events, city, 0);
            break;
        default:
            break;
        }
    }

    // The parent stops following unless they lead the child home (flag 0x200), the child stops following the player (it goes on after the
    // parent); their home is released.
    void EvMissingChildren_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        releaseWantHolds(data, city, 1);
        if ((city->map->people[actorAt(data, missing_cast::kParent)->person].flags & person_flag::kLeads) == 0)
            EvActor_StopFollowing(city, actorAt(data, missing_cast::kParent));
        if (city->map->people[actorAt(data, missing_cast::kChild)->person].follow == kNoPerson)
            EvActor_StopFollowing(city, actorAt(data, missing_cast::kChild));
        unmarkBuilding(city, actorAt(data, missing_cast::kChild)->object);
    }

    // Argument 0: the outcome. Argument 1: whether the actor's building and the event's (widened by 5) overlap.
    int EvMissingChildren_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, int mode)
    {
        if (mode == 0)
            return data.as<EvMissingChildrenData>()->outcome;
        if (mode != 1)
            return 0;
        struct Locals
        {
            uint8_t gap_00[0x40];
            TileRect event;            // +0x40 the event's building widened by 5
            TileRect actor;            // +0x50 the actor's
        };
        static_assert(offsetof(Locals, event) == 0x40 && offsetof(Locals, actor) == 0x50 && sizeof(Locals) == 0x60);
        port::GuestFrameOf<Locals> frame;
        Building_GetFootprint(Map_GetRecord(city->map, data->actor.object), 5, frame.at(&Locals::event));
        Building_GetFootprint(Map_GetRecord(city->map, actor->object), 0, frame.at(&Locals::actor));
        return overlap(frame->event, frame->actor) ? 1 : 0;
    }

    // ---- mission cleared

    // Mission cleared: the population has reached the quota and the mission progress its target.
    int EvMissionCleared_Check(GuestPtr<EventData>, GuestPtr<CityScene> city)
    {
        if (city->map->population < globals::stageState()->quota)
            return 0;
        return !(CityScene_MissionProgress(city) < globals::stageState()->missionTarget);
    }

    // ---- msg

    // The message comes from the boss (the first member of the Boss' Home family), with no person or building.
    int64_t EvMsg_Start(GuestPtr<EventData> data, GuestPtr<CityScene>)
    {
        const int64_t found = port::guestV0Wide();
        data->actor.person = kNoPerson;
        data->actor.object = kNoObject;
        data->actor.family = globals::firstFamily(types::kBossHome);
        data->actor.member = 0;
        return found;
    }

    namespace
    {
        // The boss' phone messages (var): 1 phones; the call waits 60 minutes (callMinutes), plus those left until 6:00 when it
        // comes before then, or 360 more from 23:00; phase 2 counts that down and returns true when it runs out (the call taken
        // down).
        bool messagePhase(GuestPtr<EventData> data, GuestPtr<CityScene> city)
        {
            const GuestPtr<EvMessageData> message = data.as<EvMessageData>();
            if (data->var == 2)
            {
                if (--message->callMinutes > 0)
                    return false;
                message->callPosted = 0;
                return true;
            }
            if (data->var != 1 || EvActor_Phone(city, GuestPtr<ActorRef>::of(data->actor)) == 0)
                return false;
            ++data->var;
            message->callPosted = 1;
            message->callMinutes = 60;
            const int32_t clock = city->clock;
            if (clock < clockTime(6))
                message->callMinutes += 360 - clock / 60;
            else if (clock >= clockTime(23) + 1)
                message->callMinutes += 360;
            return false;
        }
    }

    // The message goes back to waiting when its call runs out.
    void EvMsg_UpdateFinal(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        if (messagePhase(data, city))
            --data->var;
    }

    // The message is repeated: back to waiting for the first four calls, finished after the fifth (callCount).
    void EvMsg_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        if (!messagePhase(data, city))
            return;
        if (++data.as<EvMessageData>()->callCount < 5)
            --data->var;
        else
            Event_Finish(city->events, city, 1);
    }

    // Withdraws the message's phone call if it posted one.
    void EvMsg_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        if (data.as<EvMessageData>()->callPosted == 0)
            return;
        PhoneCall_Remove(city->phoneCalls, city, data->actor.family, data->actor.member);
    }

    // Argument 0 pays the first payday: after a good month (as mm_EvPayday_Update reckons it) the salary rises by 2500
    // with a happy sound (0x16, returning 1), else sound 0x11; the money gains the salary (both saturating) and the
    // counts are reset. 1 adds laptop entry 9 with sound 0x15, 2 entry 0xC. 3: whether any resident (character types
    // 1 to 0x1D) in schedule state 6 and up with friendship band 3 and up works at a building with its claim meter at
    // level 0. 4 queues event 3 and ends this one.
    int EvMsg_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef>, int mode)
    {
        switch (mode)
        {
        case 0:
        {
            int result = 0;
            const GuestPtr<StageState> stage = globals::stageState();
            const uint32_t score = static_cast<uint32_t>(city->paydayScore) + 2u * static_cast<uint32_t>(globals::familiesJoinedSincePayday.get()) -
                                   4u * static_cast<uint32_t>(globals::familiesLeftSincePayday.get());
            if (static_cast<int32_t>(score) < 100)
                Sound_PlaySe(se::kPoorPayday, 0, 0x3C, 0.0f, 0.0f);
            else
            {
                stage->salary = static_cast<int32_t>(static_cast<uint32_t>(stage->salary) + 2500u);
                if (stage->salary < 0)
                    stage->salary = 0x7FFFFFFF;
                Sound_PlaySe(se::kGoodPayday, 0, 0x3C, 0.0f, 0.0f);
                result = 1;
            }
            const int32_t salary = stage->salary;
            stage->money = static_cast<int32_t>(static_cast<uint32_t>(stage->money) + static_cast<uint32_t>(salary));
            if (stage->money < 0)
                stage->money = salary > 0 ? 0x7FFFFFFF : 0;
            city->paydayScore = 0;
            globals::familiesLeftSincePayday.set(0);
            globals::familiesJoinedSincePayday.set(0);
            return result;
        }
        case 1:
            Laptop_AddEntry(city->laptop, 9);
            Sound_PlaySe(se::kNewNote, 0, 0x3C, 0.0f, 0.0f);
            return 0;
        case 2:
            Laptop_AddEntry(city->laptop, 0xC);
            return 0;
        case 3:
        {
            const GuestPtr<MapPerson> people = city->map->people;
            for (GuestPtr<MapPerson> person = people; person != people + kPersonSlots; ++person)
            {
                if (person->charType == 0 || person->charType >= 0x1E || person->schedState < 6)
                    continue;
                if (Family_GetFriendshipBand(person->family, person->member) < 3)
                    continue;
                if (ClaimMeter_Level(Map_GetRecord(city->map, person->home)->claimMeter) == 0)
                    return 1;
            }
            return 0;
        }
        case 4:
            Event_Trigger(city->events, 3, city, GuestPtr<MapPerson>{0});
            Event_Finish(city->events, city, 1);
            return 0;
        default:
            return 0;
        }
    }

    // ---- no offer

    int EvNoOffer_Check(GuestPtr<EventData>, GuestPtr<CityScene> city) { return city->applicants->count == 0 ? 1 : 0; }

    // ---- no retreat

    // The event ends (finished) when its call runs out.
    void EvNoRetreat_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        if (messagePhase(data, city))
            Event_Finish(city->events, city, 1);
    }

    // ---- noodles

    // The noodle shop story: a famous noodle shop moves into town, and its owner, Ittetsu Ganko, gives no interviews. The reporters of a
    // magazine, a newspaper and a TV station each have the player take them there, for nothing. His son Jin, who wants to advertise, leaves
    // after a quarrel. Anzu Ayukawa, the last reporter, grew up with Jin; she finds him, works in the shop in his place until she falls ill,
    // and Jin comes back to it, and marries her.
    // 
    // It needs reporters: over every map object with its claim meter at level 0, the first idle worker of character type 23 at a Publishing
    // Firm, 24 at a Newspaper Company and 12 at a T.V. Station, until all three are found; one is enough. The event's ten actors lose their
    // person and building, then the reporters found and their offices are entered (those not found keep the original's starting values,
    // globals::kReportersStart and kReporterOfficesStart).
    int EvNoodles_Check(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        static constexpr uint16_t kOfficeTypes[3] = {types::kPublishingFirm, types::kNewspaperCompany, types::kTvStation};
        static constexpr uint32_t kReporterTypes[3] = {23, 24, 12};
        uint32_t reporters[3];
        uint16_t offices[3];
        for (uint32_t k = 0; k < 3; ++k)
        {
            reporters[k] = globals::kReportersStart[static_cast<int32_t>(k)];
            offices[k] = globals::kReporterOfficesStart[static_cast<int32_t>(k)];
        }
        int found = 0;
        // From record 1, kObjectSlots records: the last is one past the table, as in the original.
        const GuestPtr<MapObject> first = Map_GetRecord(city->map, 1);
        for (GuestPtr<MapObject> obj = first; !(reporters[0] && reporters[1] && reporters[2]) && obj != first + kObjectSlots; ++obj)
        {
            if (obj->type == types::kNone || ClaimMeter_Level(obj->claimMeter) != 0)
                continue;
            for (uint32_t k = 0; k < 3; ++k)
            {
                if (obj->type != kOfficeTypes[k])
                    continue;
                if (reporters[k] == 0)
                {
                    reporters[k] = Person_FindIdleOfType(city, obj, kReporterTypes[k]).address;
                    if (reporters[k] != 0)
                    {
                        offices[k] = obj->id;
                        found = 1;
                    }
                }
                break;
            }
        }
        if (!found)
            return 0;
        const GuestPtr<EvNoodlesData> noodles = data.as<EvNoodlesData>();
        for (GuestPtr<ActorRef> actor = GuestPtr<ActorRef>::of(noodles->actors[0]); actor.address < GuestPtr<ActorRef>::of(noodles->actors[noodle_cast::kCount - 1]).address + 8u; ++actor)
        {
            actor->person = kNoPerson;
            actor->object = kNoObject;
        }
        for (uint32_t k = 0; k < 3; ++k)
        {
            if (reporters[k] == 0)
                continue;
            const GuestPtr<MapPerson> reporter{reporters[k]};
            const GuestPtr<ActorRef> actor = GuestPtr<ActorRef>::of(noodles->actors[noodle_cast::kReporters]) + static_cast<int32_t>(k);
            actor->person = reporter->index;
            actor->object = reporter->home;
            actor->family = reporter->family;
            actor->member = reporter->member;
        }
        for (uint32_t k = 0; k < 3; ++k)
            (GuestPtr<ActorRef>::of(noodles->actors[noodle_cast::kOffices]) + static_cast<int32_t>(k))->object = offices[k];
        return 1;
    }

    namespace
    {
        // The buildings of `count` actors from `first`, those that have one. Returns the last record marked, or the
        // register as it was on entry when none was (so call it first in a start slot).
        int64_t markActorBuildings(GuestPtr<CityScene> city, GuestPtr<EventData> data, int first, int count)
        {
            int64_t result = port::guestV0Wide();
            for (int i = first; i < first + count; ++i)
                if (actorAt(data, i)->object != kNoObject)
                    result = markBuilding(city, actorAt(data, i)->object).address;
            return result;
        }
    }

    int64_t EvNoodles_Start(GuestPtr<EventData> data, GuestPtr<CityScene> city) { return markActorBuildings(city, data, noodle_cast::kReporters, 6); }

    namespace
    {
        // The person leaves the building they are in: one that is neither their home nor their target and
        // counts its people (type flag 0x40) loses one, and their walk tiles reset (0x4000). When they were inside,
        // v0 becomes the building record (the actor functions leave it there).
        void leaveBuilding(GuestPtr<CityScene> city, GuestPtr<MapPerson> person, int32_t &v0)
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

    // The phases (var, set and tested by the talk scripts too: the phases that only keep people in place, or are missing, are the talks').
    // The three visits of the reporters take nine phases each and share their code: 4 to 12 the magazine's, 13 to 21 the newspaper's, 22
    // to 30 the TV station's. The timer (timer) counts minutes, month and time are a day and a time of day to wait for. A call waits 60
    // minutes and comes again.
    void EvNoodles_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvNoodlesData> noodles = data.as<EvNoodlesData>();
        const GuestPtr<CityMap> map = city->map;
        const auto actor = [&](int index) { return actorAt(data, index); };
        const auto office = [&](GuestPtr<ActorRef> who) { return who + (noodle_cast::kOffices - noodle_cast::kReporters); };
        const auto advance = [&](int step = 1) { data->var = static_cast<uint8_t>(data->var + step); };
        const auto record = [&](GuestPtr<ActorRef> who) { return map->people + who->person; };
        const auto address = [](GuestPtr<ActorRef> who) { return static_cast<int>(who.address); };
        // The reporter whose visit it is, by the phase the newspaper's has in the same place.
        const auto reporterBy = [&](int middle) {
            return actor(data->var < middle ? noodle_cast::kMagazine : (data->var > middle ? noodle_cast::kTvStation : noodle_cast::kNewspaper));
        };
        const GuestPtr<ActorRef> owner = actor(noodle_cast::kOwner), son = actor(noodle_cast::kSon), anzu = actor(noodle_cast::kAnzu);
        // Speaks to the player, when out in the open.
        const auto speaks = [&](GuestPtr<ActorRef> who) {
            return Person_IsOnOpenTile(city, who) != 0 && EvActor_StartTalk(city, who) != 0;
        };
        // Anzu opens an umbrella in rain and snow and folds it otherwise. (The original tests the clock's minutes for 0 where a
        // remainder was surely meant, so this only happens in the first minute after midnight.)
        const auto umbrella = [&] {
            if (city->clock / 60 != 0)
                return;
            const GuestPtr<MapPerson> who = record(anzu);
            const bool wet = city->weatherToday == weather::kRain || city->weatherToday == weather::kSnow;
            if (wet && (who->flags & person_flag::kUmbrella) == 0)
                who->flags = static_cast<uint16_t>(who->flags | person_flag::kUmbrella);
            else if (!wet && (who->flags & person_flag::kUmbrella) != 0)
                who->flags = static_cast<uint16_t>(who->flags & ~person_flag::kUmbrella);
        };
        // One person less is heading for the building.
        const auto leaveBuilding = [&](uint32_t building) {
            const GuestPtr<MapObject> old = Map_GetRecord(map, static_cast<int>(building));
            if (old->headingHere != 0)
                --old->headingHere;
        };

        switch (data->var)
        {
        case 1: // the shop opens: until the owner has a home, then lives in it; his son stays in the shop
        {
            if (owner->object == kNoObject)
            {
                const GuestPtr<MapObject> home = Map_FindFamilyHome(map, owner->family);
                if (!home)
                    break;
                owner->object = home->id;
                son->object = home->id;
                home->flags = static_cast<uint16_t>(home->flags | object_flag::kInEvent);
                break;
            }
            noodles->timer = noodles->timer - 1;
            if (noodles->timer >= 1)
                break;
            const GuestPtr<MapPerson> entry = Map_FindPersonEntry(map, static_cast<int16_t>(owner->family), owner->member);
            if (!entry)
            {
                noodles->timer = 60;
                break;
            }
            owner->person = entry->index;
            const GuestPtr<MapPerson> sonPerson = Map_FindPersonEntry(map, static_cast<int16_t>(son->family), son->member);
            son->person = sonPerson->index;
            if (sonPerson->target != kNoObject)
                leaveBuilding(sonPerson->target);
            sonPerson->target = son->object;
            ++Map_GetRecord(map, son->object)->headingHere;
            data->var = 2;
            break;
        }
        case 3: // the first reporter there is
            if (actor(noodle_cast::kMagazine)->person == kNoPerson)
                data->var = actor(noodle_cast::kNewspaper)->person == kNoPerson ? 22 : 13;
            else
                data->var = 4;
            noodles->month = city->monthCount;
            break;
        case 4:
        case 13:
        case 22: // from 8:00 the next day at the office, and from 10:00 the reporter phones: where is the player?
            if (noodles->month < city->monthCount && city->clock > noodle_cast::kOfficesOpen - 1)
            {
                const GuestPtr<ActorRef> who = reporterBy(13);
                EvActor_MoveTo(city, who, office(who), 0);
                if (city->clock >= clockTime(10) && Person_IsAtBuilding(city, who, office(who)) != 0 && EvActor_Phone(city, who) != 0)
                {
                    advance();
                    noodles->timer = 60;
                }
            }
            break;
        case 5:
        case 14:
        case 23: // the call waits
        {
            const GuestPtr<ActorRef> who = reporterBy(14);
            EvActor_MoveTo(city, who, office(who), 0);
            noodles->timer = noodles->timer - 1;
            if (noodles->timer < 1)
                advance(-1);
            break;
        }
        case 6:
        case 15:
        case 24: // the reporter sets out
            EvActor_FollowPlayer(city, reporterBy(15));
            advance();
            break;
        case 7:
        case 16:
        case 25: // reaches the player
        {
            const GuestPtr<ActorRef> who = reporterBy(16);
            if (Person_IsOnOpenTile(city, who) != 0 && Player_DistanceToPerson(city, who) <= ps2f(1.0f) && EvActor_StartTalk(city, who) != 0)
                advance();
            break;
        }
        case 9:
        case 18:
        case 27: // follows the player to the shop, calling after one three tiles ahead or more
        {
            const GuestPtr<ActorRef> who = reporterBy(18);
            if (Person_IsOnOpenTile(city, who) == 0)
                break;
            const ps2f away = Player_DistanceToPerson(city, who);
            if (!(away < ps2f(3.0f)))
            {
                noodles->timer = noodles->timer + 1;
                if (noodles->timer >= 10 && EvActor_StartTalk(city, who) != 0)
                    noodles->timer = 0;
            }
            else if (away <= ps2f(1.0f) && Player_DistanceToBuilding(city, owner) < 2 && EvActor_StartTalk(city, who) != 0)
            {
                EvActor_StopFollowing(city, who);
                EvActor_MoveTo(city, who, owner, 1);
                advance();
            }
            break;
        }
        case 10:
        case 19:
        case 28: // inside, the owner too: no interview
        {
            const GuestPtr<ActorRef> who = reporterBy(19);
            EvActor_MoveTo(city, who, owner, 1);
            EvActor_MoveTo(city, owner, owner, 0);
            if (Person_IsAtBuilding(city, who, owner) != 0 && Person_IsAtBuilding(city, owner, owner) != 0 &&
                EvActor_StartTalkAtBuilding(city, address(who), address(owner)) != 0)
            {
                record(who)->activity = activity::kWork;
                record(owner)->activity = activity::kWork;
                advance();
            }
            break;
        }
        case 12: // back to the office, with a word to the player; then the next one, or on with the family
        {
            const GuestPtr<MapObject> building = Map_GetRecord(map, owner->object);
            const GuestPtr<ActorRef> who = actor(noodle_cast::kMagazine);
            EvActor_MoveTo(city, who, office(who), 0);
            if (speaks(who) || Person_IsNearBuilding(city, record(who), building, 6) != 0)
            {
                if (actor(noodle_cast::kNewspaper)->person != kNoPerson)
                {
                    noodles->month = city->monthCount;
                    data->var = 13;
                }
                else if (actor(noodle_cast::kTvStation)->person != kNoPerson)
                {
                    noodles->month = city->monthCount;
                    data->var = 22;
                }
                else
                    data->var = 31;
            }
            break;
        }
        case 21: // the same
        {
            const GuestPtr<MapObject> building = Map_GetRecord(map, owner->object);
            const GuestPtr<ActorRef> who = actor(noodle_cast::kNewspaper);
            EvActor_MoveTo(city, who, office(who), 0);
            if (speaks(who) || Person_IsNearBuilding(city, record(who), building, 6) != 0)
            {
                if (actor(noodle_cast::kTvStation)->person != kNoPerson)
                {
                    noodles->month = city->monthCount;
                    data->var = 22;
                }
                else
                    data->var = 31;
            }
            break;
        }
        case 30: // the same; the shop is full
        {
            EvActor_MoveTo(city, son, son, 0);
            const GuestPtr<MapObject> building = Map_GetRecord(map, owner->object);
            building->occupants = 20;
            const GuestPtr<ActorRef> who = actor(noodle_cast::kTvStation);
            EvActor_MoveTo(city, who, office(who), 0);
            if (speaks(who) || Person_IsNearBuilding(city, record(who), building, 6) != 0)
                advance();
            break;
        }
        case 31: // in the shop, father and son: the quarrel
            EvActor_MoveTo(city, son, son, 0);
            EvActor_MoveTo(city, son, son, 0);
            EvActor_MoveTo(city, owner, owner, 0);
            if (Person_IsAtBuilding(city, son, son) != 0 && Person_IsAtBuilding(city, owner, owner) != 0 &&
                EvActor_StartTalkAtBuilding(city, address(son), address(son)) != 0)
            {
                record(son)->activity = activity::kWork;
                record(owner)->activity = activity::kWork;
                advance();
            }
            break;
        case 36: // Jin has left
            EvActor_Wander(city, son);
            noodles->timer = 10;
            advance();
            break;
        case 37: // and wanders about town from now on. Anzu phones: she wants an interview too
            EvActor_Wander(city, son);
            noodles->timer = noodles->timer - 1;
            if (noodles->timer < 1 && EvActor_Phone(city, anzu) != 0)
            {
                advance();
                noodles->timer = 60;
            }
            break;
        case 38:
        case 42: // the call waits
            EvActor_Wander(city, son);
            noodles->timer = noodles->timer - 1;
            if (noodles->timer < 1)
                advance(-1);
            break;
        case 39: // until Anzu has a home (she asks every morning at 7:00)
        {
            EvActor_Wander(city, son);
            const GuestPtr<MapObject> home = Map_FindFamilyHome(map, anzu->family);
            if (home)
            {
                anzu->object = home->id;
                home->flags = static_cast<uint16_t>(home->flags | object_flag::kInEvent);
                advance();
            }
            else if (city->clock / 60 == 7 * 60)
                EvActor_Phone(city, anzu);
            break;
        }
        case 40: // and has moved in
        {
            EvActor_Wander(city, son);
            noodles->timer = noodles->timer - 1;
            if (noodles->timer >= 1)
                break;
            const GuestPtr<MapPerson> entry = Map_FindPersonEntry(map, static_cast<int16_t>(anzu->family), anzu->member);
            if (entry)
            {
                anzu->person = entry->index;
                advance();
            }
            break;
        }
        case 41: // she phones from 10:00 to 13:00: come to my place
            EvActor_Wander(city, son);
            EvActor_MoveTo(city, anzu, anzu, 0);
            if (city->clock >= clockTime(10) && city->clock < clockTime(13) && EvActor_Phone(city, anzu) != 0)
            {
                advance();
                noodles->timer = 60;
            }
            break;
        case 43: // until the player is there
            EvActor_Wander(city, son);
            EvActor_MoveTo(city, anzu, anzu, 0);
            if (Player_DistanceToBuilding(city, anzu) < 2)
                advance();
            break;
        case 44: // she greets the player
            EvActor_Wander(city, son);
            if (EvActor_StartTalk(city, anzu) != 0)
                advance();
            break;
        case 46: // she follows the player to the shop
            EvActor_Wander(city, son);
            if (Person_IsOnOpenTile(city, anzu) != 0)
            {
                if (Player_DistanceToBuilding(city, son) < 2 && Player_DistanceToPerson(city, anzu) <= ps2f(1.0f))
                {
                    if (EvActor_StartTalk(city, anzu) != 0)
                        advance();
                }
                else
                {
                    noodles->timer = noodles->timer + 1;
                    if (noodles->timer >= 10)
                    {
                        if (!(Player_DistanceToPerson(city, anzu) < ps2f(3.0f)))
                            EvActor_StartTalk(city, anzu);
                        noodles->timer = 0;
                    }
                }
            }
            umbrella();
            break;
        case 47: // in the shop, with the owner: the interview, and who she is
            EvActor_Wander(city, son);
            EvActor_MoveTo(city, anzu, owner, 1);
            EvActor_MoveTo(city, owner, owner, 0);
            if (Person_IsAtBuilding(city, anzu, owner) != 0 && Person_IsAtBuilding(city, owner, owner) != 0 &&
                EvActor_StartTalkAtBuilding(city, address(owner), address(owner)) != 0)
            {
                record(anzu)->activity = activity::kWork;
                record(owner)->activity = activity::kWork;
                advance();
            }
            break;
        case 48:
        case 49:
        case 50:
        case 51:
        case 52:
        case 53:
        case 54:
        case 55:
        case 56: // the talk
            EvActor_Wander(city, son);
            break;
        case 57: // she follows the player, looking for Jin; when they see him she runs to him
            EvActor_Wander(city, son);
            if (Person_Distance(city, son, anzu) <= ps2f(3.0f) && Person_IsOnOpenTile(city, son) != 0 && Person_IsOnOpenTile(city, anzu) != 0 &&
                EvActor_StartTalk(city, anzu) != 0)
            {
                EvActor_Follow(city, anzu, son);
                const GuestPtr<MapPerson> who = record(anzu);
                who->flags = static_cast<uint16_t>(who->flags | person_flag::kRuns);
                EvActor_Stand(city, son);
                advance();
                noodles->timer = 0;
            }
            else
            {
                noodles->timer = noodles->timer + 1;
                if (noodles->timer >= 10)
                {
                    if (!(Player_DistanceToPerson(city, anzu) < ps2f(3.0f)) && Person_IsOnOpenTile(city, anzu) != 0)
                        EvActor_StartTalk(city, anzu);
                    noodles->timer = 0;
                }
            }
            umbrella();
            break;
        case 58: // Jin stands there: they need a moment, and the player close by
            EvActor_Stand(city, son);
            if (Person_Distance(city, son, anzu) <= ps2f(1.0f))
            {
                noodles->timer = noodles->timer + 1;
                if (noodles->timer >= 4 && Player_DistanceToPerson(city, son) <= ps2f(1.0f) && EvActor_StartTalk(city, son) != 0)
                    advance();
            }
            else
                noodles->timer = 0;
            break;
        case 59:
        case 61:
        case 63:
        case 65: // the two talk: Anzu
            EvActor_Stand(city, son);
            if (EvActor_StartTalk(city, anzu) != 0)
                advance();
            break;
        case 60:
        case 62:
        case 64: // and Jin, in turns
            EvActor_Stand(city, son);
            if (EvActor_StartTalk(city, son) != 0)
                advance();
            break;
        case 66: // Jin goes along to the shop
            EvActor_Stand(city, son);
            if (EvActor_StartTalk(city, son) != 0)
            {
                EvActor_MoveTo(city, son, son, 0);
                advance();
            }
            break;
        case 67: // all in the shop: the second quarrel. Jin leaves again, Anzu works there from now on
            EvActor_MoveTo(city, son, owner, 0);
            EvActor_MoveTo(city, owner, owner, 0);
            if (Person_IsAtBuilding(city, anzu, owner) != 0 && Person_IsAtBuilding(city, son, owner) != 0 && Person_IsAtBuilding(city, owner, owner) != 0 &&
                EvActor_StartTalkAtBuilding(city, address(owner), address(owner)) != 0)
            {
                EvActor_Follow(city, anzu, owner);
                const GuestPtr<MapPerson> who = record(anzu);
                who->activity = activity::kWork;
                if (who->target != kNoObject)
                    leaveBuilding(who->target);
                who->target = owner->object;
                who->schedState = schedule::kWorker;
                record(son)->activity = activity::kWork;
                record(owner)->activity = activity::kWork;
                advance();
                noodles->month = city->monthCount + 1;
                noodles->time = noodle_cast::kAnzuFallsIll;
            }
            break;
        case 78: // from 10:00 the next day Anzu is ill at home, and Jin goes to her
            EvActor_Wander(city, son);
            if (noodles->month <= city->monthCount && noodles->time <= city->clock)
            {
                EvActor_StopFollowing(city, anzu);
                EvActor_MoveTo(city, anzu, anzu, 0);
                EvActor_MoveTo(city, son, anzu, 1);
                advance();
            }
            break;
        case 79: // he phones from there
            if (Person_IsAtBuilding(city, anzu, anzu) != 0 && Person_IsAtBuilding(city, son, anzu) != 0)
            {
                if (EvActor_Phone(city, son) != 0)
                {
                    advance();
                    noodles->timer = 60;
                }
            }
            else
            {
                EvActor_MoveTo(city, anzu, anzu, 0);
                EvActor_MoveTo(city, son, anzu, 1);
            }
            break;
        case 80: // the call waits
            EvActor_MoveTo(city, anzu, anzu, 0);
            EvActor_MoveTo(city, son, anzu, 1);
            noodles->timer = noodles->timer - 1;
            if (noodles->timer < 1)
                advance(-1);
            break;
        case 81: // at her place: he will make up with his father, and marry her
            EvActor_MoveTo(city, anzu, anzu, 0);
            EvActor_MoveTo(city, son, anzu, 1);
            if (Player_DistanceToBuilding(city, anzu) < 2 && Person_IsAtBuilding(city, anzu, anzu) != 0 && Person_IsAtBuilding(city, son, anzu) != 0 &&
                EvActor_StartTalkAtBuilding(city, address(son), address(anzu)) != 0)
            {
                record(anzu)->activity = activity::kHome;
                record(son)->activity = activity::kGoingOut;
                advance();
            }
            break;
        case 87: // she follows him to the shop
            EvActor_Follow(city, anzu, son);
            EvActor_MoveTo(city, son, son, 0);
            advance();
            break;
        case 88: // all in the shop: they make up
            EvActor_MoveTo(city, son, son, 0);
            EvActor_MoveTo(city, owner, owner, 0);
            if (Person_IsAtBuilding(city, anzu, owner) != 0 && Person_IsAtBuilding(city, son, owner) != 0 && Person_IsAtBuilding(city, owner, owner) != 0 &&
                EvActor_StartTalkAtBuilding(city, address(owner), address(owner)) != 0)
            {
                const GuestPtr<MapPerson> ownerPerson = record(owner);
                const uint32_t px = port::load<uint32_t>(ownerPerson.address), pz = port::load<uint32_t>(ownerPerson.address + 8u);
                ownerPerson->activity = activity::kWork;
                const GuestPtr<MapPerson> sonPerson = record(son);
                sonPerson->activity = activity::kWork;
                EvActor_Follow(city, son, owner);
                port::store<uint32_t>(sonPerson.address, px);
                port::store<uint32_t>(sonPerson.address + 8u, pz);
                const GuestPtr<MapPerson> anzuPerson = record(anzu);
                anzuPerson->activity = activity::kWork;
                port::store<uint32_t>(anzuPerson.address, px);
                port::store<uint32_t>(anzuPerson.address + 8u, pz);
                const GuestPtr<MapObject> building = Map_GetRecord(map, owner->object);
                ++building->headingHere;
                building->occupants = 0;
                advance();
                noodles->timer = 1440;
            }
            break;
        case 97: // the end, a day later
            noodles->timer = noodles->timer - 1;
            if (noodles->timer < 1)
                Event_Finish(city->events, city, 0);
            break;
        default:
            break;
        }
        // Every night at 2:00 the famous shop is full again.
        if (data->var >= 32 && data->var < 88 && city->clock / 60 == 2 * 60)
            Map_GetRecord(map, owner->object)->occupants = 20;
    }

    // Those with a person stop following (Jin and Anzu go on together when the story came to its end, phase 97), and the reporters'
    // buildings are released.
    void EvNoodles_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        for (int i = noodle_cast::kSon; i < noodle_cast::kCount; ++i)
        {
            const GuestPtr<ActorRef> actor = actorAt(data, i);
            if (actor->object == kNoObject)
                continue;
            const GuestPtr<MapObject> building = Map_GetRecord(city->map, actor->object);
            if (actor->person != kNoPerson && data->var != 97)
                EvActor_StopFollowing(city, actor);
            if (i >= noodle_cast::kReporters)
                building->flags &= ~object_flag::kInEvent;
        }
    }

    // Mode 0 (the story starts): the noodle shop's family applies, its first two members the owner and his son; Anzu is the first member of
    // the first family of type 0xB8 (a Studio Appartment). None has a person or building yet, and there are 60 minutes to wait. Mode 1:
    // Anzu applies. The result is 0.
    int EvNoodles_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, int mode)
    {
        (void)actor;
        const GuestPtr<EvNoodlesData> noodles = data.as<EvNoodlesData>();
        if (mode == 1)
        {
            CityScene_AddApplicantFamily(city, noodles->actors[noodle_cast::kAnzu].family, 1);
            return 0;
        }
        if (mode != 0)
            return 0;
        const uint16_t shop = globals::firstFamily(types::kNoodleShop);
        CityScene_AddApplicantFamily(city, shop, 1);
        noodles->actors[noodle_cast::kOwner].family = shop;
        noodles->actors[noodle_cast::kOwner].member = 0;
        noodles->actors[noodle_cast::kOwner].person = kNoPerson;
        noodles->actors[noodle_cast::kOwner].object = kNoObject;
        noodles->actors[noodle_cast::kSon].family = shop;
        noodles->actors[noodle_cast::kSon].member = 1;
        noodles->actors[noodle_cast::kSon].person = kNoPerson;
        noodles->actors[noodle_cast::kSon].object = kNoObject;
        noodles->actors[noodle_cast::kAnzu].family = globals::firstFamily(types::kStudioAppartmentB8);
        noodles->actors[noodle_cast::kAnzu].member = 0;
        noodles->actors[noodle_cast::kAnzu].person = kNoPerson;
        noodles->actors[noodle_cast::kAnzu].object = kNoObject;
        noodles->timer = 60;
        return 0;
    }

    // ---- payday

    // Paydays fall in months 5 and 11 of each year (one month per in-game day); in stage 0 not before month 11.
    int EvPayday_Check(GuestPtr<EventData>, GuestPtr<CityScene> city)
    {
        if (globals::stageState()->stage == 0 && city->monthCount < 11)
            return 0;
        const int month = city->monthCount % 12;
        return month == 5 || month == 11;
    }

    // Payday: phases 1 and 2 as the messages (four repeats, then phase 3); phase 3 pays. After a good month (the
    // payday score plus twice the families that moved in less four times those that left, 100 or more) the salary
    // rises by 1250; the money gains the salary (both saturate); the counts are reset and the event finishes.
    void EvPayday_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        if (data->var == 3)
        {
            data.as<EvMessageData>()->callPosted = 0;
            const GuestPtr<StageState> stage = globals::stageState();
            const uint32_t score = static_cast<uint32_t>(city->paydayScore) + 2u * static_cast<uint32_t>(globals::familiesJoinedSincePayday.get()) -
                                   4u * static_cast<uint32_t>(globals::familiesLeftSincePayday.get());
            if (static_cast<int32_t>(score) >= 100)
            {
                stage->salary = static_cast<int32_t>(static_cast<uint32_t>(stage->salary) + 1250u);
                if (stage->salary < 0)
                    stage->salary = 0x7FFFFFFF;
            }
            const int32_t salary = stage->salary;
            stage->money = static_cast<int32_t>(static_cast<uint32_t>(stage->money) + static_cast<uint32_t>(salary));
            if (stage->money < 0)
                stage->money = salary > 0 ? 0x7FFFFFFF : 0;
            city->paydayScore = 0;
            globals::familiesLeftSincePayday.set(0);
            globals::familiesJoinedSincePayday.set(0);
            Event_Finish(city->events, city, 1);
            return;
        }
        if (!messagePhase(data, city))
            return;
        if (++data.as<EvMessageData>()->callCount < 5)
            --data->var;
        else
            ++data->var;
    }

    // The Text slot shared by types 29 and 30 (payday): formats a number into the event text buffer and returns it: the
    // families that moved in / left, the payday score, the score with the families counted (two for each moved in, four
    // for each left). Other values give an empty text.
    GuestPtr<char> EvPayday_Text(GuestPtr<EventData>, GuestPtr<CityScene> city, uint32_t value)
    {
        const GuestPtr<char> out{globals::kEventText};
        switch (value)
        {
        case 0:
            Text_FormatThousands(out, 2);
            break;
        case 1:
            Text_FormatThousands(out, 4);
            break;
        case 2:
            Text_FormatThousands(out, 1);
            break;
        case 3:
            Text_FormatThousands(out, globals::familiesJoinedSincePayday.get());
            break;
        case 4:
            Text_FormatThousands(out, globals::familiesLeftSincePayday.get());
            break;
        case 5:
            Text_FormatThousands(out, city->paydayScore);
            break;
        case 6:
            Text_FormatThousands(out, static_cast<int>(static_cast<uint32_t>(city->paydayScore) +
                                                       2u * static_cast<uint32_t>(globals::familiesJoinedSincePayday.get()) -
                                                       4u * static_cast<uint32_t>(globals::familiesLeftSincePayday.get())));
            break;
        default:
            port::store<uint8_t>(globals::kEventText, 0);
            break;
        }
        return out;
    }

    // ---- popularity

    int EvPopularity_Check(GuestPtr<EventData>, GuestPtr<CityScene> city)
    {
        if (city->monthCount <= 0)
            return 0;
        return city->map->population >= 11 ? 1 : 0;
    }

    // ---- quota80

    int EvQuota80_Check(GuestPtr<EventData>, GuestPtr<CityScene> city)
    {
        const ps2f target = ps2f(0.8f) * fromInt(globals::stageState()->quota);
        return !(fromInt(city->map->population) < target);
    }

    // ---- relationship

    // Argument 0: whether the actor's home (widened by 10) and the event's home overlap, or else whether the actor's
    // person and the event's head for the same building.
    int EvRelationship_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, int mode)
    {
        if (mode != 0)
            return 0;
        struct Locals
        {
            uint8_t gap_00[0x70];
            TileRect actorHome;        // +0x70 the actor's home widened by 10
            TileRect eventHome;        // +0x80 the event's
        };
        static_assert(offsetof(Locals, actorHome) == 0x70 && offsetof(Locals, eventHome) == 0x80 && sizeof(Locals) == 0x90);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<MapObject> homeA = Map_FindFamilyHome(city->map, actor->family);
        if (homeA)
        {
            const GuestPtr<MapObject> homeB = Map_FindFamilyHome(city->map, data->actor.family);
            if (homeB)
            {
                Building_GetFootprint(homeA, 10, frame.at(&Locals::actorHome));
                Building_GetFootprint(homeB, 0, frame.at(&Locals::eventHome));
                if (overlap(frame->actorHome, frame->eventHome))
                    return 1;
            }
        }
        const GuestPtr<MapPerson> first = findPerson(city, actor->family, actor->member);
        if (!first || first->target == kNoObject)
            return 0;
        const GuestPtr<MapPerson> second = findPerson(city, data->actor.family, data->actor.member);
        if (!second)
            return 0;
        return second->target == first->target ? 1 : 0;
    }

    // ---- retreat

    // Some family has moved away (ids 0 to 9999).
    int EvRetreat_Check(GuestPtr<EventData>, GuestPtr<CityScene>)
    {
        for (uint32_t family = 0; family < 10000; ++family)
            if (Family_HasLeft(family) != 0)
                return 1;
        return 0;
    }

    // ---- riddle

    int EvRiddle_Check(GuestPtr<EventData>, GuestPtr<CityScene> city)
    {
        if (city->monthCount < 2)
            return 0;
        return city->map->population >= 21 ? 1 : 0;
    }

    // ---- shopping

    namespace
    {
        // The running event's size (vtable +8) of its handler class, for clearing it.
        int eventSize(uint32_t talk) { return port::callGuest<int>(port::load<uint32_t>(port::load<uint32_t>(talk) + 8u), talk); }
    }

    // A resident at home (a building of category 5) asks the player to do the shopping. The list (ShoppingList, 0x28 bytes each in the
    // table at 0x1BDAB4, taken in turn: counter 0x1BDD5C) has up to four goods (its number is stored in shop and the goods counted in
    // goodsCount). The buildings around the home (a square 30 tiles wider on every side) that sell goods, are built and neither flag 0x240
    // are searched, in the order of the map's 80 tile lists, for one that sells a wanted item this season: its family's first member becomes
    // the item's seller, its price goes to prices[item] and the total to bill. When every item has a seller the total is rounded up to the
    // next thousand and the event starts (1); when the whole map has been searched without that the event data is cleared (0).
    int EvShopping_Check(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        const GuestPtr<EvShoppingData> shopping = data.as<EvShoppingData>();
        struct Locals
        {
            uint8_t gap_000[0x110];
            TileRect footprint;        // +0x110 a shop's footprint
            uint16_t wanted[4];        // +0x120 the goods still without a seller (0 once found)
            uint32_t count;            // +0x128 the tile list's length
            int32_t offset;            // +0x12C the goods record offset: the pass, advanced by mm_Goods_GetRecordOffset
        };
        static_assert(offsetof(Locals, footprint) == 0x110 && offsetof(Locals, wanted) == 0x120 &&
                      offsetof(Locals, count) == 0x128 && offsetof(Locals, offset) == 0x12C && sizeof(Locals) == 0x130);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<MapObject> home = Map_GetRecord(city->map, person->home);
        const GuestPtr<BuildingType> homeType = typeOf(home);
        if (homeType->category != category::kHome) // homes
            return 0;
        data->actor.person = person->index;
        data->actor.object = person->home;
        data->actor.family = person->family;
        data->actor.member = person->member;
        const int32_t serial = globals::shoppingSerial.get();
        shopping->shop = serial;
        const GuestPtr<ShoppingList> list = globals::shoppingList(serial);
        globals::shoppingSerial.set(serial + 1);
        if (!(serial + 1 < globals::goodsTextCount.get()))
            globals::shoppingSerial.set(0);
        sdk::memcpy(frame.at(&Locals::wanted).address, GuestPtr<uint16_t>::of(list->goods[0]).address, 8);
        int remaining = 0;
        while (remaining < 4 && frame->wanted[remaining] != 0)
            ++remaining;
        shopping->goodsCount = remaining;
        // The area shops are searched in: the home's tile, its size and 30 tiles more on every side.
        const int32_t tile = home->tile, homeSize = homeType->size;
        const TileRect area{(tile & 0x7F) - 30, (tile >> 7) - 30, (tile & 0x7F) + homeSize + 30, (tile >> 7) + homeSize + 30};
        for (int list = 0; list < 0x50; ++list)
        {
            const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, frame.at(&Locals::count));
            const GuestPtr<uint16_t> end = items + static_cast<int32_t>(frame->count);
            for (GuestPtr<uint16_t> at = items; at < end; ++at)
            {
                const GuestPtr<MapObject> obj = Map_GetRecord(city->map, *at);
                if (globals::goodsGroup(obj->type)->variants == 0) // sells nothing
                    continue;
                if ((obj->flags & object_flag::kBuilt) == 0 || (obj->flags & (object_flag::kMeterMaxed | object_flag::kInEvent)) != 0)
                    continue;
                Building_GetFootprint(obj, 0, frame.at(&Locals::footprint));
                if (!overlap(area, frame->footprint))
                    continue;
                if (!Map_FindPersonEntry(city->map, static_cast<int16_t>(obj->family), 0))
                    continue;
                for (int pass = 0; pass < 4; ++pass)
                {
                    frame->offset = pass;
                    const int32_t month = remainder(city->monthCount, 12);
                    const int goods = Goods_GetRecordOffset(obj->type, obj->family, (month < 0 ? month + 3 : month) >> 2,
                                                            frame.at(&Locals::offset));
                    for (int k = 0; k < 4; ++k)
                    {
                        const uint32_t wanted = frame->wanted[k];
                        if (wanted == 0 || wanted != port::load<uint16_t>(static_cast<uint32_t>(goods)))
                            continue;
                        frame->wanted[k] = 0;
                        const GuestPtr<ActorRef> slot = GuestPtr<ActorRef>::of(shopping->actors[0]) + (k + shopping_cast::kSellers);
                        slot->object = obj->id;
                        slot->family = obj->family;
                        slot->member = 0;
                        const GuestPtr<MapPerson> seller = Map_FindPersonEntry(city->map, static_cast<int16_t>(slot->family), slot->member);
                        slot->person = seller->index;
                        shopping->prices[k] = Goods_GetPrice(goods);
                        --remaining;
                        shopping->bill = static_cast<int32_t>(static_cast<uint32_t>(shopping->bill) + static_cast<uint32_t>(Goods_GetPrice(goods)));
                        if (remaining <= 0)
                        {
                            const uint32_t thousands = static_cast<uint32_t>(shopping->bill / 1000) + 1u;
                            shopping->bill = static_cast<int32_t>(thousands * 1000u);
                            return 1;
                        }
                    }
                }
            }
        }
        sdk::memset(data.address + 8u, 0, eventSize(data.address));
        return 0;
    }

    int64_t EvShopping_Start(GuestPtr<EventData> data, GuestPtr<CityScene> city) { return markActorBuildings(city, data, shopping_cast::kCustomer, shopping_cast::kCount); }

    // The resident stays at home for the shopping. By phase (jump table 0x1BA8A0): 1 is the time to shop, until four hours before the event
    // type's time (finishAt, minutes); then they phone to ask for it: 2 until two hours before it, 5 until it has passed, 8 for the last
    // time. A call waits 60 minutes and comes again (3, 6, 9); 10 and 11 end the event after 240 minutes.
    void EvShopping_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvShoppingData> shopping = data.as<EvShoppingData>();
        const GuestPtr<ActorRef> customer = GuestPtr<ActorRef>::of(data->actor);
        EvActor_MoveTo(city, customer, customer, 0);
        const auto time = [&] { return static_cast<int>(globals::eventTypeCopy(data->kind)->finishAt); };
        const auto phone = [&] {
            if (EvActor_Phone(city, customer) == 0)
                return;
            ++data->var;
            shopping->callMinutes = 60;
        };
        const int minutes = city->clock / 60;
        switch (data->var)
        {
        case 1:
            if (time() - 240 < minutes)
                ++data->var;
            break;
        case 2:
            if (time() - 120 < minutes)
                data->var = 5;
            else
                phone();
            break;
        case 3:
        case 6:
        case 9:
        {
            const int32_t minutes = shopping->callMinutes - 1;
            shopping->callMinutes = minutes;
            if (minutes <= 0)
                --data->var;
            break;
        }
        case 5:
            if (time() < minutes)
                data->var = 8;
            else
                phone();
            break;
        case 8:
            phone();
            break;
        case 10:
        case 11:
        {
            const int32_t minutes = shopping->endMinutes + 1;
            shopping->endMinutes = minutes;
            if (minutes >= 241)
                Event_Finish(city->events, city, 0);
            break;
        }
        default:
            break;
        }
    }

    void EvShopping_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        releaseWantHolds(data, city, 1);
        unmarkActorBuildings(city, data, shopping_cast::kCount);
    }

    // Texts 0 to 3: the goods of the shop (shop); 4: the texts table itself; above: the bill as money.
    GuestPtr<char> EvShopping_Text(GuestPtr<EventData> data, GuestPtr<CityScene>, int index)
    {
        const GuestPtr<EvShoppingData> shopping = data.as<EvShoppingData>();
        if (index < 4)
        {
            const GuestPtr<ShoppingList> list = globals::shoppingList(shopping->shop);
            return GuestPtr<char>{globals::goodsSectionC.get() + list->goods[index]};
        }
        if (index == 4)
            return GuestPtr<char>{globals::shoppingTexts.get()};
        Text_FormatMoney(GuestPtr<char>{globals::kEventMoneyTextB}, static_cast<int>(static_cast<uint32_t>(shopping->bill)), 7, 1);
        return GuestPtr<char>{globals::kEventMoneyTextB};
    }

    // The talk's questions and actions, on the goods of the list (ShoppingList). Modes: 0 the count (goodsCount) less one; 1 how many of
    // the goods the bag lacks; 2 to 5 whether the bag lacks good 0 to 3; 6 gives the player the money for the goods (the bill), 7 takes it
    // back, 8 takes it back with the refund; 9 hands over the goods found in the bag, their prices counted in refund.
    int EvShopping_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef>, int mode)
    {
        const GuestPtr<EvShoppingData> shopping = data.as<EvShoppingData>();
        const GuestPtr<uint16_t> goods = GuestPtr<uint16_t>::of(globals::shoppingList(shopping->shop)->goods[0]);
        const auto bag = [&] { return city->bag; };
        switch (static_cast<uint32_t>(mode))
        {
        case 0:
            return shopping->goodsCount - 1;
        case 1:
        {
            int missing = 0;
            for (GuestPtr<uint16_t> entry = goods; *entry != 0 && entry < goods + 4; ++entry)
                if (Bag_FindItem(bag(), *entry) == 0)
                    ++missing;
            return missing;
        }
        case 2:
        case 3:
        case 4:
        case 5:
            return Bag_FindItem(bag(), goods[static_cast<int32_t>(mode - 2)]) != 0 ? 0 : 1;
        case 6:
            changeMoney(shopping->bill);
            return 0;
        case 7:
            changeMoney(static_cast<int32_t>(0u - static_cast<uint32_t>(shopping->bill)));
            return 0;
        case 8:
            changeMoney(static_cast<int32_t>(0u - (static_cast<uint32_t>(shopping->bill) + static_cast<uint32_t>(shopping->refund))));
            return 0;
        case 9:
            for (GuestPtr<uint16_t> entry = goods; entry < goods + 4; ++entry)
            {
                const int found = Bag_FindItem(bag(), *entry);
                if (found == 0)
                    continue;
                const GuestPtr<BagSlot> slot{static_cast<uint32_t>(found)};
                const GuestPtr<GoodsRecord> record = globals::goodsAt(slot->group, slot->index);
                shopping->refund = static_cast<int32_t>(static_cast<uint32_t>(shopping->refund) + static_cast<uint32_t>(Goods_GetPrice(static_cast<int>(record.address))));
                Bag_RemoveSlot(bag(), slot);
            }
            return 0;
        default:
            return 0;
        }
    }

    // ---- shopping together

    // A resident (character types 7 to 29) on the way to a shop (category 6 to 10) that is neither their home nor their target and has no
    // maxed meter, still outside its footprint widened by 5, asks the player for the way: the shop becomes actor 1 (its family's first
    // member).
    int EvShoppingTogether_Check(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        struct Locals
        {
            uint8_t gap_00[0x50];
            TileRect shop;             // +0x50 the shop's footprint widened by 5
        };
        static_assert(offsetof(Locals, shop) == 0x50 && sizeof(Locals) == 0x60);
        port::GuestFrameOf<Locals> frame;
        if (person->charType < 7 || person->charType >= 30 || person->inside == kNoObject)
            return 0;
        const GuestPtr<MapObject> shop = Map_GetRecord(city->map, person->inside);
        const uint8_t category = typeOf(shop)->category;
        if (category < 6 || category >= 11 || shop->id == person->home || shop->id == person->target || (shop->flags & object_flag::kMeterMaxed) != 0)
            return 0;
        Building_GetFootprint(shop, 5, frame.at(&Locals::shop));
        const int z = sdk::fptosi(ps2f(64.0f) - ps2f(person->z));
        const int x = sdk::fptosi(ps2f(64.0f) + ps2f(person->x));
        if (holds(frame->shop, x, z))
            return 0;
        actorAt(data, together_cast::kShop)->object = shop->id;
        actorAt(data, together_cast::kShop)->family = shop->family;
        actorAt(data, together_cast::kShop)->member = 0;
        findPerson(city, actorAt(data, together_cast::kShop)->family, actorAt(data, together_cast::kShop)->member);
        return 1;
    }

    // Marks both actors' buildings and sets the countdown to 180.
    GuestPtr<MapObject> EvShoppingTogether_Start(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        markBuilding(city, actorAt(data, together_cast::kResident)->object);
        const GuestPtr<MapObject> shop = markBuilding(city, actorAt(data, together_cast::kShop)->object);
        data.as<EvShoppingTogetherData>()->countdown = 180;
        return shop;
    }

    // The resident follows the player, who has 180 minutes (countdown; the phase in var). 1: near the shop with the player they say thank
    // you (in the open, or after ten minutes wherever they are; outcome 0, or 1 with 120 minutes or less left; phase 5), else they call
    // after a player three tiles ahead or more every tenth minute; with 60 left they ask whether it is far (phase 2). 3: the same for what
    // is left (outcome 2), then they have had enough and run there alone (outcome 3, phase 4). 6 ends the event after 180 minutes.
    void EvShoppingTogether_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvShoppingTogetherData> ev = data.as<EvShoppingTogetherData>();
        const GuestPtr<ActorRef> resident = GuestPtr<ActorRef>::of(ev->actors[together_cast::kResident]), shop = GuestPtr<ActorRef>::of(ev->actors[together_cast::kShop]);
        // The player is three tiles ahead or more: every tenth minute the resident calls after them.
        const auto farOff = [&] {
            if (Player_DistanceToPerson(city, resident) < ps2f(3.0f))
            {
                ev->offTileCalls = 0;
                ev->farCalls = 0;
                return;
            }
            ev->farCalls = ev->farCalls + 1;
            if (ev->farCalls >= 10 && Person_IsOnOpenTile(city, resident) != 0 && EvActor_StartTalk(city, resident) != 0)
                ev->farCalls = 0;
            ev->offTileCalls = 0;
        };
        const auto arrived = [&] {
            return Player_DistanceToBuilding(city, shop) < 2 && Player_DistanceToPerson(city, resident) <= ps2f(1.0f);
        };
        // There: the resident thanks the player.
        const auto thank = [&](int32_t outcome) {
            if (Person_IsOnOpenTile(city, resident) == 0)
            {
                ev->offTileCalls = ev->offTileCalls + 1;
                if (ev->offTileCalls < 10)
                {
                    ev->farCalls = 0;
                    return;
                }
            }
            if (EvActor_StartTalk(city, resident) == 0)
            {
                ev->farCalls = 0;
                return;
            }
            ev->outcome = outcome >= 0 ? outcome : (ev->countdown < 121 ? 1 : 0);
            data->var = 5;
            ev->farCalls = 0;
        };
        switch (data->var)
        {
        case 1:
            ev->countdown = ev->countdown - 1;
            if (ev->countdown < 61)
            {
                if (Person_IsOnOpenTile(city, resident) != 0 && EvActor_StartTalk(city, resident) != 0)
                    data->var = static_cast<uint8_t>(data->var + 1);
            }
            else if (arrived())
                thank(-1);
            else
                farOff();
            break;
        case 3:
            ev->countdown = ev->countdown - 1;
            if (ev->countdown > 0)
            {
                if (arrived())
                    thank(2);
                else
                    farOff();
            }
            else if (Person_IsOnOpenTile(city, resident) != 0 && EvActor_StartTalk(city, resident) != 0)
            {
                EvActor_StopFollowing(city, resident);
                EvActor_MoveTo(city, resident, shop, 1);
                const GuestPtr<MapPerson> person = city->map->people + resident->person;
                person->flags = static_cast<uint16_t>(person->flags | person_flag::kRuns);
                ev->outcome = 3;
                data->var = static_cast<uint8_t>(data->var + 1);
            }
            break;
        case 6:
            ev->minutes = ev->minutes + 1;
            if (ev->minutes >= 180)
                Event_Finish(city->events, city, 0);
            break;
        default:
            break;
        }
    }

    void EvShoppingTogether_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        releaseWantHolds(data, city, 1);
        EvActor_StopFollowing(city, actorAt(data, together_cast::kResident));
        unmarkBuilding(city, actorAt(data, together_cast::kResident)->object);
        unmarkBuilding(city, actorAt(data, together_cast::kShop)->object);
    }

    int EvShoppingTogether_Answer(GuestPtr<EventData> data, GuestPtr<CityScene>, GuestPtr<ActorRef>, int mode)
    {
        return mode == 0 ? data.as<EvShoppingTogetherData>()->outcome : 0;
    }

    // ---- thief

    namespace
    {
        // An actor for a building's family: the building, its family and the member, then the member's person record.
        void setActorFromHome(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, GuestPtr<MapObject> home, uint16_t member)
        {
            actor->object = home->id;
            actor->family = home->family;
            actor->member = member;
            actor->person = findPerson(city, actor->family, actor->member)->index;
        }
    }

    // The thief lives in a studio flat (the first family of type 0xB9) and strikes once the first family of the Police Station
    // (type 0x105) is in the city too, both with a home, and there is a building to rob (mm_EvThief_FindBuilding: a home, else
    // an office). Actor 0 is the thief, actors 1 and 2 the station's first two members, the officer and the partner, and actor 3
    // the family robbed; the buildings are marked.
    int EvThief_Check(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const uint16_t thiefFamily = globals::firstFamily(types::kStudioAppartmentB9);
        if (Family_InCity(thiefFamily) == 0)
            return 0;
        const GuestPtr<MapObject> thiefHome = Map_FindFamilyHome(city->map, thiefFamily);
        if (!thiefHome)
            return 0;
        const uint16_t policeFamily = globals::firstFamily(types::kPoliceStation105);
        if (Family_InCity(policeFamily) == 0)
            return 0;
        const GuestPtr<MapObject> policeStation = Map_FindFamilyHome(city->map, policeFamily);
        if (!policeStation)
            return 0;
        const GuestPtr<TileRect> rect{globals::kWholeMapRect};
        GuestPtr<MapObject> victim = EvThief_FindBuilding(city, 5, rect);
        if (!victim)
            victim = EvThief_FindBuilding(city, 1, rect);
        if (!victim)
            return 0;
        setActorFromHome(city, actorAt(data, thief_cast::kThief), thiefHome, 0);
        thiefHome->flags |= object_flag::kInEvent;
        setActorFromHome(city, actorAt(data, thief_cast::kOfficer), policeStation, 0);
        policeStation->flags |= object_flag::kInEvent;
        setActorFromHome(city, actorAt(data, thief_cast::kPartner), policeStation, 1);
        setActorFromHome(city, actorAt(data, thief_cast::kVictim), victim, 0);
        victim->flags |= object_flag::kInEvent;
        return 1;
    }

    // The first available building of `category` in any of the 80 tile lists that overlaps the rectangle.
    GuestPtr<MapObject> EvThief_FindBuilding(GuestPtr<CityScene> city, uint32_t category, GuestPtr<TileRect> rect)
    {
        port::GuestFrame<0x90> frame;
        const GuestPtr<uint32_t> count{frame.ptr().address + 0x8Cu};
        for (int list = 0; list < 80; ++list)
        {
            const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, count);
            const GuestPtr<uint16_t> end = items + static_cast<int32_t>(*count);
            for (GuestPtr<uint16_t> item = items; item < end; ++item)
            {
                const GuestPtr<MapObject> building = Map_GetRecord(city->map, *item);
                if (typeOf(building)->category == category && available(building) && overlapsRect(building, rect))
                    return building;
            }
        }
        return GuestPtr<MapObject>{0};
    }

    // The thief event's phases (jump table 0x1BA8E0; EvThiefData). The phase is var, which the talk scripts set and test by
    // number too: the phases not here, or that only keep people in place, wait for a talk. 1 waits for the day, then looks for
    // a building to rob (a home, else an office, not the thief's own) every 60 minutes and marks it; from 10:00 the victim
    // calls (phase 2), and by 17:00, unanswered, the robbery is done: the mark goes, the claim meter is full, and the next
    // strike is a day on. 2 and 11 wait 60 minutes for the player and go back to calling. 3 is the player's watch on the thief:
    // who speaks to a player three tiles off or more every tenth minute, and within a tile from 180 minutes on. 5 has the thief call in
    // the daytime; 6 to 8 keep them in place; after 180 minutes (9) the officer calls (10). 13 brings the officer to the
    // thief's flat between 20:00 and 21:00, and 14 is the arrest: the sound, the thief asleep from then on, the officer back to
    // the station. 18 and 19 bring the partner from the player to the flat, 22 back home; 23 waits for both officers at the
    // station and the partner's call, 25 to 27 for the talks, and 29 ends the event after 720 minutes.
    void EvThief_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvThiefData> ev = data.as<EvThiefData>();
        const auto actor = [&](int i) { return GuestPtr<ActorRef>::of(ev->actors[i]); };
        const GuestPtr<ActorRef> thief = actor(thief_cast::kThief), officer = actor(thief_cast::kOfficer);
        const GuestPtr<ActorRef> partner = actor(thief_cast::kPartner), victim = actor(thief_cast::kVictim);
        const auto advance = [&](int step) { data->var = static_cast<uint8_t>(data->var + step); };
        const auto stay = [&](GuestPtr<ActorRef> actor) { EvActor_MoveTo(city, actor, actor, 0); };
        switch (data->var)
        {
        case 1:
        {
            stay(thief);
            if (city->monthCount < ev->nextMonth)
                break;
            if (victim->object != kNoObject)
            {
                if (city->clock < clockTime(17))
                {
                    if (city->clock >= clockTime(10) && EvActor_Phone(city, victim) != 0)
                    {
                        advance(1);
                        ev->callMinutes = 60;
                    }
                    break;
                }
                const GuestPtr<MapObject> given = Map_GetRecord(city->map, victim->object);
                given->flags = static_cast<uint16_t>(given->flags & ~object_flag::kInEvent);
                given->claimTimer = 1;
                given->flags = static_cast<uint16_t>(given->flags | object_flag::kMeterMaxed);
                victim->person = kNoPerson;
                victim->object = kNoObject;
                ev->strikes = ev->strikes + 1;
                ev->nextMonth = city->monthCount + 1;
                break;
            }
            ev->timer = ev->timer - 1;
            if (ev->timer > 0)
                break;
            GuestPtr<MapObject> found = EvThief_FindBuilding(city, 5, GuestPtr<TileRect>{globals::kWholeMapRect});
            if (!found)
                found = EvThief_FindBuilding(city, 1, GuestPtr<TileRect>{globals::kWholeMapRect});
            if (!found || found->id == thief->object)
            {
                ev->timer = 60;
                break;
            }
            victim->person = Map_FindPersonEntry(city->map, static_cast<int16_t>(found->family), 0)->index;
            victim->object = found->id;
            victim->family = found->family;
            victim->member = 0;
            found->flags = static_cast<uint16_t>(found->flags | object_flag::kInEvent);
            break;
        }
        case 2:
        case 11:
            stay(thief);
            ev->callMinutes = ev->callMinutes - 1;
            if (ev->callMinutes <= 0)
                advance(-1);
            break;
        case 3:
            ev->minutes = ev->minutes + 1;
            if (ev->minutes >= 180)
            {
                if (Player_DistanceToPerson(city, thief) <= ps2f(1.0f) && EvActor_StartTalk(city, thief) != 0)
                {
                    advance(1);
                    ev->nextMonth = city->monthCount + 1;
                    ev->minutes = 0;
                }
                break;
            }
            if (ev->minutes % 10 != 0 || Player_DistanceToPerson(city, thief) < ps2f(3.0f))
                break;
            EvActor_StartTalk(city, thief);
            break;
        case 5:
            stay(thief);
            if (city->monthCount >= ev->nextMonth && city->clock >= clockTime(10) && city->clock < clockTime(17) && EvActor_Phone(city, thief) != 0)
            {
                advance(1);
                ev->callMinutes = 60;
            }
            break;
        case 6:
            ev->callMinutes = ev->callMinutes - 1;
            if (ev->callMinutes <= 0)
                advance(-1);
            stay(thief);
            break;
        case 7:
        case 8:
            stay(thief);
            break;
        case 9:
            ev->timer = 180;
            advance(1);
            stay(thief);
            break;
        case 10:
            stay(thief);
            ev->timer = ev->timer - 1;
            if (ev->timer > 0)
                break;
            if (EvActor_Phone(city, officer) != 0)
            {
                advance(1);
                ev->callMinutes = 60;
            }
            break;
        case 12:
            stay(thief);
            stay(officer);
            break;
        case 13:
            stay(thief);
            if (city->clock < clockTime(20) || city->clock >= clockTime(21))
                break;
            if (EvActor_MoveTo(city, officer, thief, 1) != 0)
                advance(1);
            break;
        case 14:
        {
            EvActor_MoveTo(city, officer, thief, 1);
            stay(thief);
            if (Person_IsAtBuilding(city, officer, thief) == 0)
                break;
            Sound_PlaySe(se::kThiefCaught, 0, 0x3C, 0.0f, 0.0f);
            const GuestPtr<MapPerson> arrested = city->map->people + thief->person;
            arrested->schedState = schedule::kAsleep;
            arrested->activity = activity::kAsleep;
            EvActor_MoveTo(city, officer, officer, 1);
            advance(1);
            break;
        }
        case 18:
            ev->timer = ev->timer + 1;
            if (ev->timer >= 10)
            {
                if (Player_DistanceToBuilding(city, thief) < 2 && Player_DistanceToPerson(city, partner) <= ps2f(1.0f) &&
                    EvActor_StartTalk(city, partner) != 0)
                {
                    EvActor_MoveTo(city, partner, thief, 1);
                    advance(1);
                    ev->timer = 0;
                    break;
                }
                if (!(Player_DistanceToPerson(city, partner) < ps2f(3.0f)))
                    EvActor_StartTalk(city, partner);
                ev->timer = 0;
            }
            break;
        case 19:
            if (Person_IsAtBuilding(city, partner, thief) != 0)
            {
                if (EvActor_StartTalkAtBuilding(city, static_cast<int>(partner.address), static_cast<int>(thief.address)) != 0)
                {
                    advance(1);
                    break;
                }
            }
            EvActor_MoveTo(city, partner, thief, 1);
            break;
        case 22:
            if (EvActor_MoveTo(city, partner, partner, 0) != 0)
                advance(1);
            break;
        case 23:
            if (Person_IsAtBuilding(city, officer, officer) != 0 && Person_IsAtBuilding(city, partner, officer) != 0)
            {
                if (EvActor_Phone(city, partner) != 0)
                {
                    advance(1);
                    ev->callMinutes = 60;
                }
                break;
            }
            stay(officer);
            stay(partner);
            break;
        case 24:
            ev->callMinutes = ev->callMinutes - 1;
            if (ev->callMinutes <= 0)
                advance(-1);
            stay(officer);
            stay(partner);
            break;
        case 25:
        case 26:
        case 27:
            stay(officer);
            stay(partner);
            break;
        case 28:
            advance(1);
            ev->timer = 720;
            break;
        case 29:
            ev->timer = ev->timer - 1;
            if (ev->timer <= 0)
                Event_Finish(city->events, city, 0);
            break;
        default:
            break;
        }
    }

    // The four buildings are released; the thief's flat and the police station are left with their claim meter maxed (flag 0x40, claim
    // timer 1): both families are gone.
    void EvThief_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        for (int i = 0; i < thief_cast::kCount; ++i)
        {
            const uint16_t object = actorAt(data, i)->object;
            if (object == kNoObject)
                continue;
            const GuestPtr<MapObject> building = Map_GetRecord(city->map, object);
            building->flags &= ~object_flag::kInEvent;
            if (i < thief_cast::kPartner)
            {
                building->claimTimer = 1;
                building->flags |= object_flag::kMeterMaxed;
            }
        }
    }

    // Argument 0: the thief struck at the actor's building (its claim meter maxed, the fourth actor cleared, the
    // count (strikes) raised) and the next month (nextMonth) noted; 0. Argument 1: by the count, 0 none, 1 up to 3, 2 at 4,
    // 3 at 5, 4 from 6.
    int EvThief_Answer(GuestPtr<EventData> data, GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, int mode)
    {
        if (mode == 1)
        {
            const int32_t count = data.as<EvThiefData>()->strikes;
            if (count >= 6)
                return 4;
            if (count == 5)
                return 3;
            if (count == 4)
                return 2;
            return count > 0 ? 1 : 0;
        }
        if (mode != 0)
            return 0;
        if (actor->object != kNoObject)
        {
            const GuestPtr<MapObject> building = Map_GetRecord(city->map, actor->object);
            building->flags &= ~object_flag::kInEvent;
            building->claimTimer = 1;
            building->flags |= object_flag::kMeterMaxed;
            actorAt(data, thief_cast::kVictim)->person = kNoPerson;
            actorAt(data, thief_cast::kVictim)->object = kNoObject;
            data.as<EvThiefData>()->strikes = data.as<EvThiefData>()->strikes + 1;
        }
        data.as<EvThiefData>()->nextMonth = city->monthCount + 1;
        return 0;
    }

    // ---- three unsatisfied

    // Three different kinds of claim unmet at once on buildings of type flag 8 (claim slot 0x18 =
    // none), counting the claim kinds in the claim section entries.
    int EvThreeUnsatisfied_Check(GuestPtr<EventData>, GuestPtr<CityScene> city)
    {
        int8_t first = 0, second = 0;
        for (int list = 0; list < 0x50; ++list)
        {
            port::GuestLocal<uint32_t> count;
            GuestPtr<uint16_t> item = Map_GetTileList(city->map, list, count);
            const GuestPtr<uint16_t> end = item + static_cast<int>(*count);
            for (; item.address < end.address; item = item + 1)
            {
                const GuestPtr<MapObject> obj = Map_GetRecord(city->map, *item);
                const GuestPtr<BuildingType> btype = typeOf(obj);
                if ((btype->flags & type_flag::kFamilyMovesIn) == 0 || obj->claimSlot == kNoClaim || ClaimMeter_Level(obj->claimMeter) == 0)
                    continue;
                const int8_t kind = static_cast<int8_t>(Claim_GetList(btype->claimB)[obj->claimSlot].wish);
                if (first == 0)
                    first = kind;
                else if (kind != first)
                {
                    if (second == 0)
                        second = kind;
                    else if (kind != second)
                        return 1;
                }
            }
        }
        return 0;
    }

    // ---- useless middle aged

    int EvUselessMiddleAged_Check(GuestPtr<EventData>, GuestPtr<CityScene>) { return globals::stageState()->money >= 100 ? 1 : 0; }

    // Marks the building and remembers the month it started in.
    GuestPtr<MapObject> EvUselessMiddleAged_Start(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<MapObject> record = markBuilding(city, data->actor.object);
        data.as<EvMiddleAgedData>()->month = city->monthCount;
        return record;
    }

    // The man bets the $100 he borrowed. Phase 1 (var): from 9:00 of a later day he phones about how it went; phase 2: the call waits 60
    // minutes and comes again.
    void EvUselessMiddleAged_Update(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        const GuestPtr<EvMiddleAgedData> man = data.as<EvMiddleAgedData>();
        if (data->var == 2)
        {
            if (--man->minutes <= 0)
                --data->var;
            return;
        }
        if (data->var != 1 || city->monthCount == man->month || city->clock < clockTime(9))
            return;
        if (EvActor_Phone(city, GuestPtr<ActorRef>::of(data->actor)) == 0)
            return;
        man->minutes = 60;
        ++data->var;
    }

    void EvUselessMiddleAged_End(GuestPtr<EventData> data, GuestPtr<CityScene> city)
    {
        releaseWantHolds(data, city, 1);
        unmarkBuilding(city, data->actor.object);
    }

    // The talk's questions and actions: modes 0 to 3 store the mode in answer, 4 reads it back; 5 lends the $100, 6 gets half of it
    // back, 7 double.
    uint32_t EvUselessMiddleAged_Answer(GuestPtr<EventData> data, GuestPtr<CityScene>, GuestPtr<ActorRef>, int mode)
    {
        if (static_cast<uint32_t>(mode) >= 8)
            return 0;
        switch (mode)
        {
        case 4:
            return static_cast<uint32_t>(data.as<EvMiddleAgedData>()->answer);
        case 5:
            changeMoney(-100);
            return 0;
        case 6:
            changeMoney(50);
            return 0;
        case 7:
            changeMoney(200);
            return 0;
        default:
            data.as<EvMiddleAgedData>()->answer = mode;
            return 0;
        }
    }

    // ---- woman

    int EvWoman_Check(GuestPtr<EventData>, GuestPtr<CityScene> city)
    {
        if (city->monthCount < 3)
            return 0;
        return city->map->population >= 31 ? 1 : 0;
    }

    PORT_FN(EvAdoption_Start);
    PORT_FN(EvAdoption_Update);
    PORT_FN(EvAdoption_Text);
    PORT_FN(EvAdoption_Answer);
    PORT_FN(EvAdvertise_Check);
    PORT_FN(EvAdvertise_Start);
    PORT_FN(EvAdvertise_ClaimsMatch);
    PORT_FN(EvAdvertise_Update);
    PORT_FN(EvAdvertise_End);
    PORT_FN(EvAdvertise_Answer);
    PORT_FN(EvAffair_Check);
    PORT_FN(EvAlien_Check);
    PORT_FN(EvAlien_FindBuilding);
    PORT_FN(EvAlien_FindRestaurantAt);
    PORT_FN(EvAlien_Update);
    PORT_FN(EvAlien_End);
    PORT_FN(EvAlien_Answer);
    PORT_FN(EvBodyguard_Check);
    PORT_FN(EvBodyguard_Answer);
    PORT_FN(EvBoyfriend_Check);
    PORT_FN(EvBugDamage_Check);
    PORT_FN(EvCaveMan_Check);
    PORT_FN(EvCaveMan_Start);
    PORT_FN(EvCaveMan_Update);
    PORT_FN(EvCaveMan_End);
    PORT_FN(EvCaveMan_Answer);
    PORT_FN(EvCrazyCult_Start);
    PORT_FN(EvCrazyCult_AsukaCalls);
    PORT_FN(EvCrazyCult_HarapaCalls);
    PORT_FN(EvCrazyCult_RouranCalls);
    PORT_FN(EvCrazyCult_Update);
    PORT_FN(EvCrazyCult_End);
    PORT_FN(EvCrazyCult_Answer);
    PORT_FN(EvDeliveryMan_Check);
    PORT_FN(EvDeliveryMan_Start);
    PORT_FN(EvDeliveryMan_Update);
    PORT_FN(EvDeliveryMan_End);
    PORT_FN(EvDeliveryMan_Text);
    PORT_FN(EvDeliveryMan_Answer);
    PORT_FN(EvEscort_Start);
    PORT_FN(EvEscort_Update);
    PORT_FN(EvEscort_End);
    PORT_FN(EvFarewellParty_Start);
    PORT_FN(EvFarewellParty_Update);
    PORT_FN(EvFarewellParty_End);
    PORT_FN(EvFarewellParty_Answer);
    PORT_FN(EvFirstPayday_Check);
    PORT_FN(EvForciblyRetreat_Check);
    PORT_FN(EvForgetfulGranny_Check);
    PORT_FN(EvGirlfriend_Check);
    PORT_FN(EvHunger_Check);
    PORT_FN(EvMissingChildren_Check);
    PORT_FN(EvMissingChildren_Start);
    PORT_FN(EvMissingChildren_Update);
    PORT_FN(EvMissingChildren_End);
    PORT_FN(EvMissingChildren_Answer);
    PORT_FN(EvMissionCleared_Check);
    PORT_FN(EvMsg_Start);
    PORT_FN(EvMsg_UpdateFinal);
    PORT_FN(EvMsg_Update);
    PORT_FN(EvMsg_End);
    PORT_FN(EvMsg_Answer);
    PORT_FN(EvNoOffer_Check);
    PORT_FN(EvNoRetreat_Update);
    PORT_FN(EvNoodles_Check);
    PORT_FN(EvNoodles_Start);
    PORT_FN(EvNoodles_Update);
    PORT_FN(EvNoodles_End);
    PORT_FN(EvNoodles_Answer);
    PORT_FN(EvPayday_Check);
    PORT_FN(EvPayday_Update);
    PORT_FN(EvPayday_Text);
    PORT_FN(EvPopularity_Check);
    PORT_FN(EvQuota80_Check);
    PORT_FN(EvRelationship_Answer);
    PORT_FN(EvRetreat_Check);
    PORT_FN(EvRiddle_Check);
    PORT_FN(EvShopping_Check);
    PORT_FN(EvShopping_Start);
    PORT_FN(EvShopping_Update);
    PORT_FN(EvShopping_End);
    PORT_FN(EvShopping_Text);
    PORT_FN(EvShopping_Answer);
    PORT_FN(EvShoppingTogether_Check);
    PORT_FN(EvShoppingTogether_Start);
    PORT_FN(EvShoppingTogether_Update);
    PORT_FN(EvShoppingTogether_End);
    PORT_FN(EvShoppingTogether_Answer);
    PORT_FN(EvThief_Check);
    PORT_FN(EvThief_FindBuilding);
    PORT_FN(EvThief_Update);
    PORT_FN(EvThief_End);
    PORT_FN(EvThief_Answer);
    PORT_FN(EvThreeUnsatisfied_Check);
    PORT_FN(EvUselessMiddleAged_Check);
    PORT_FN(EvUselessMiddleAged_Start);
    PORT_FN(EvUselessMiddleAged_Update);
    PORT_FN(EvUselessMiddleAged_End);
    PORT_FN(EvUselessMiddleAged_Answer);
    PORT_FN(EvWoman_Check);
}
