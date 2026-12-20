// City events: the event types (EVENT.BIN), the event manager's talk slots and its waiting queue, the conditions an event
// starts under, the actors, and the dispatch to the handler slots of each kind (table eventHandlers; event_kinds.cpp).

#include "event_data.h"
#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "people.h"
#include "places.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <cstddef>

namespace mm
{
    namespace
    {
        // The queue's buckets: where an event type waits (EventType.level is the one it starts from).
        namespace bucket
        {
            constexpr int kSecondTalk = 0, kFirstTalk = 1; // taken as soon as that talk event is free
            constexpr int kForScripts = 2;                 // a talk script asks for one
            constexpr int kForPeople = 3;                  // brought up in a person's talk
            constexpr int kWaitsDays = 4;
            constexpr int kWaitsForRank = 5;               // until the city has grown enough
            constexpr int kNotInPlay = 6, kNeverAgain = 7;
            constexpr int kCount = 8;
        }

        // An event's object: its class and its Update slot, then the data that is cleared and saved.
        constexpr int kEventHead = 8, kEventBytes = 0x1C, kTalkEventBytes = 0x7C;
    }

    // ---- the event manager

    namespace
    {
        // A new event object of the base class (vtable kTalkEventBaseVtable), its data cleared. Returns the object (0 when the allocation
        // failed, nothing is done then).
        GuestPtr<EventData> newEventObject(uint32_t size, bool derived)
        {
            const GuestPtr<EventData> event = sdk::operator_new(size).as<EventData>();
            if (!event)
                return event;
            event->vtable = globals::kTalkEventBaseVtable;
            event->kind = 0;
            event->days = 0;
            const int dataSize = eventSize(event);
            sdk::memset(eventData(event), 0, dataSize);
            if (derived)
            {
                // The talk event the script works with: the derived class (vtable kTalkEventVtable) with its further bytes cleared.
                event->vtable = globals::kTalkEventVtable;
                sdk::memset(event.as<uint8_t>() + (kEventHead + kEventBytes), 0, kTalkEventBytes - kEventBytes);
            }
            return event;
        }
    }

    // Clears the five event slots, creates the two talk events and the extra event object, and (from stage 0 on) moves the
    // events the stage allows from the queue's bucket kNotInPlay to kWaitsForRank.
    GuestPtr<EventMgr> EventMgr_ctor(GuestPtr<EventMgr> events)
    {
        events->minute = 24 * 60; // none yet
        events->rank = 0;
        const GuestPtr<EventSlot> slots = events.field(&EventMgr::slots);
        for (GuestPtr<EventSlot> slot = slots; slot != slots + 5; ++slot)
        {
            slot->kind = 0;
            slot->stage = 0;
            slot->familyA = 0;
            slot->memberA = 0;
            slot->familyB = 0;
            slot->memberB = 0;
            const GuestPtr<MemberId> joined = slot.field(&EventSlot::joined);
            for (GuestPtr<MemberId> at = joined; at != joined + 5; ++at)
            {
                at->family = 0;
                at->member = 0;
            }
        }
        events->talks[0] = newEventObject(kEventHead + kTalkEventBytes, true);
        events->talks[1] = newEventObject(kEventHead + kEventBytes, false);
        events->talks[2] = newEventObject(kEventHead + kEventBytes, false);
        globals::eventTypesCopy = globals::eventTypes;
        const int32_t stage = globals::stageState->stage;
        if (stage >= 0)
        {
            if (stage == 0)
                EventList_MoveAll(globals::eventQueue, bucket::kNeverAgain, bucket::kNotInPlay);
            // The test for the move: the event table, then a mask with the bit of the stage (7 at most). The original
            // keeps it in eight bytes of its frame.
            port::GuestLocal<uint64_t> context;
            const GuestPtr<EventTest> test = context.ptr().as<EventTest>();
            test->types = globals::eventTypes;
            const int32_t shift = globals::stageState->stage < 8 ? globals::stageState->stage : 7;
            test->mask = static_cast<uint8_t>(1u << (shift & 0x1F));
            EventList_MoveByMask(globals::eventQueue, bucket::kNotInPlay, bucket::kWaitsForRank, test);
        }
        return events;
    }

    int EventMgr_FindType(GuestPtr<EventMgr>, int16_t id)
    {
        const GuestPtr<uint16_t> ids = globals::eventTypeIds.as<uint16_t>(), end = ids + globals::eventTypeCount;
        int position = 0;
        for (GuestPtr<uint16_t> entry = ids; entry < end; ++entry, ++position)
            if (*entry == static_cast<uint16_t>(id))
                return position;
        return position;
    }

    void EventMgr_RequeueFirst(GuestPtr<EventMgr> events)
    {
        const GuestPtr<EventSlot> slots = events.field(&EventMgr::slots);
        EventQueue_InsertByPriority(globals::eventQueue, slots.as<EventQueueEntry>(), bucket::kForScripts, 0);
        sdk::memmove(slots, slots + 1, 4 * sizeof(EventSlot));
        sdk::memset(slots + 4, 0, sizeof(EventSlot));
    }

    // Returns every event to the queue's free level, queues the ones still in the manager's slots, frees the two talk
    // events and the third one's data (talks[2]).
    GuestPtr<EventMgr> EventMgr_dtor(GuestPtr<EventMgr> events, int16_t deleteFlag)
    {
        if (events)
        {
            const GuestPtr<EventQueue> queue = globals::eventQueue;
            for (int level = bucket::kWaitsForRank; level >= 0; --level)
                EventList_MoveAll(queue, level, bucket::kNotInPlay);
            const GuestPtr<EventSlot> slots = events.field(&EventMgr::slots), slotsEnd = slots + 5;
            for (GuestPtr<EventSlot> slot = slots; slot->kind != 0 && slot < slotsEnd; ++slot)
                EventQueue_InsertByPriority(queue, slot.as<EventQueueEntry>(), bucket::kNotInPlay, 0);
            for (int i = 0; i < 2; ++i)
            {
                const GuestPtr<GuestPtr<EventData>> talkAt = ptrTo(events->talks[i]);
                const GuestPtr<EventData> talk = *talkAt;
                if (talk->kind != 0)
                    EventQueue_InsertByPriority(queue, ptrTo(talk->kind).as<EventQueueEntry>(), bucket::kNotInPlay, 0);
                sdk::operator_delete(*talkAt);
            }
            sdk::operator_delete(events->talks[2]);
            if (0 < deleteFlag)
                sdk::operator_delete(events);
        }
        return events;
    }

    // ---- events

    // Static constructor: the event type id table's 256 two-byte elements (__construct_array in the original).
    void StaticInit_EventTypeIds()
    {
        for (uint32_t i = 0; i < 256; ++i)
            Pair_ctor(globals::eventTypeIds + static_cast<int32_t>(i));
    }

    // Talk slots in use: the slots are filled from the front, so the count stops at the first free one.
    int Event_CountActive(GuestPtr<EventMgr> events)
    {
        int count = 0;
        for (const EventSlot &slot : events->slots)
        {
            if (slot.kind == 0)
                break;
            ++count;
        }
        return count;
    }

    // The claims an event gives building types while it runs (EventType.claimList - 1 into CLAIM.BIN's event claim
    // lists): adding copies each claim into its slot, the end of a type's claim list, so the type claims it after its
    // own; removing copies the slot's next 8 bytes (the list's end, as before) back over it. Field by field, as the
    // original copies them.
    void Event_AddClaims(int list)
    {
        const GuestPtr<EventClaimList> claims = globals::eventClaimList(list);
        uint32_t count = claims->count;
        for (GuestPtr<EventClaim> claim = claims.field(&EventClaimList::claims); count != 0; --count, ++claim)
        {
            const GuestPtr<ClaimEntry> slot = globals::claimSlot(claim->slot);
            slot->wish = claim->claim.wish;
            slot->unk_01 = claim->claim.unk_01;
            slot->id = claim->claim.id;
            slot->value = claim->claim.value;
            slot->reach = claim->claim.reach;
        }
    }

    void Event_RemoveClaims(int list)
    {
        const GuestPtr<EventClaimList> claims = globals::eventClaimList(list);
        uint32_t count = claims->count;
        for (GuestPtr<EventClaim> claim = claims.field(&EventClaimList::claims); count != 0; --count, ++claim)
        {
            const GuestPtr<ClaimEntry> slot = globals::claimSlot(claim->slot);
            const GuestPtr<ClaimEntry> next = slot + 1;
            slot->wish = next->wish;
            slot->unk_01 = next->unk_01;
            slot->id = next->id;
            slot->value = next->value;
            slot->reach = next->reach;
        }
    }

    // After an event's claims are removed (mm_Event_RemoveClaims): the buildings in the 80 tile lists whose chosen claim
    // now has id 0 (the removed one) drop it: meter 0, claim slot kNoClaim (none), flags kClaimMet and kMeterMaxed cleared. Those already
    // at slot kNoClaim are left.
    void Event_DropRemovedClaims(GuestPtr<CityScene> city)
    {
        port::GuestFrame<0x70> frame;
        const GuestPtr<uint32_t> count = frame.local<uint32_t>(0x6C);
        for (int list = 0; list < 80; ++list)
        {
            const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, count);
            const GuestPtr<uint16_t> end = items + *count;
            for (GuestPtr<uint16_t> item = items; item < end; ++item)
            {
                const GuestPtr<MapObject> building = Map_GetRecord(city->map, *item);
                if (building->claimSlot == kNoClaim)
                    continue;
                if (Claim_GetList(typeOf(building)->claimB)[building->claimSlot].id != 0)
                    continue;
                building->claimMeter = 0;
                building->claimSlot = kNoClaim;
                building->flags &= ~object_flag::kClaimMet;
                building->flags &= ~object_flag::kMeterMaxed;
            }
        }
    }

    namespace
    {
        // Event handlers: the table eventHandlers points at one EventHandler per handler id (EventType.handler, 0 = none).
        GuestPtr<EventHandler> eventHandler(uint32_t id)
        {
            return GuestPtr<EventHandler>{globals::eventHandlers[id]};
        }

        // The handler slot `slot` of the event's type; 0 when the type has no handler or the handler lacks the slot.
        uint32_t handlerSlot(GuestPtr<EventData> data, uint32_t EventHandler::*slot)
        {
            const uint32_t id = globals::eventType(data->kind)->handler;
            if (id == 0)
                return 0;
            return (*eventHandler(id)).*slot;
        }

        GuestPtr<EventData> talkEvent(GuestPtr<EventMgr> events, int index)
        {
            return events->talks[index];
        }
    }

    // The talk's event runs its handler's Answer slot (0 when it has none); a is the actor asked about, mode the question.
    int64_t Event_CallAnswer(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, int arg, int mode)
    {
        const GuestPtr<EventData> data = talkEvent(events, mode);
        const uint32_t slot = handlerSlot(data, &EventHandler::answer);
        if (slot == 0)
            return 0;
        return port::callGuest<int64_t>(slot, data, city, actor, arg);
    }

    // The same for the Text slot of the event in slot `index`.
    int64_t Event_CallText(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, int index, int arg)
    {
        const GuestPtr<EventData> data = talkEvent(events, index);
        const uint32_t slot = handlerSlot(data, &EventHandler::text);
        if (slot == 0)
            return 0;
        return port::callGuest<int64_t>(slot, data, city, arg);
    }

    // The talk starts the event's own handler (the Start slot at +4): its claims are added (mm_Event_AddClaims), the
    // event's var becomes 1 and the handler runs. Without a handler the result register stays as it was (after the
    // claims call).
    int64_t Event_CallHandlerSlot(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, int index, int arg)
    {
        const GuestPtr<GuestPtr<EventData>> cell = ptrTo(events->talks[index]);
        const GuestPtr<EventType> row = globals::eventType((*cell)->kind);
        const uint32_t claimList = row->claimList;
        if (claimList != 0)
        {
            port::setGuestV0(claimList);
            Event_AddClaims(claimList - 1);
        }
        (*cell)->var = 1;
        const uint32_t id = row->handler;
        if (id != 0)
        {
            const uint32_t slot = eventHandler(id)->start;
            if (slot != 0)
                return port::callGuest<int64_t>(slot, *cell, city, arg);
        }
        return port::guestV0Wide();
    }

    // The event queue, its object (0x224 bytes), the manager (0xA4 bytes) and the two running events' data go to the
    // memory card, or come back from it.
    void Event_LoadState(GuestPtr<EventMgr> events, GuestPtr<McManager> mc)
    {
        SaveFile_Read(mc, globals::eventTypeIds, 256 * sizeof(EventTypeId));
        SaveFile_Read(mc, globals::eventQueue.get(), sizeof(EventQueue));
        SaveFile_Read(mc, events, offsetof(EventMgr, talks));
        for (uint32_t i = 0; i < 2; ++i)
        {
            const int size = eventSize(events->talks[i]);
            SaveFile_Read(mc, eventData(events->talks[i]), size);
        }
    }

    void Event_SaveState(GuestPtr<EventMgr> events, GuestPtr<McManager> mc)
    {
        SaveFile_Write(mc, globals::eventTypeIds, 256 * sizeof(EventTypeId));
        SaveFile_Write(mc, globals::eventQueue.get(), sizeof(EventQueue));
        SaveFile_Write(mc, events, offsetof(EventMgr, talks));
        for (uint32_t i = 0; i < 2; ++i)
        {
            const int size = eventSize(events->talks[i]);
            SaveFile_Write(mc, eventData(events->talks[i]), size);
        }
    }

    namespace
    {
        // The event `talk` of type `row` has its handler's `slot` called with (event, city, third), if it has one.
        void callHandler(GuestPtr<EventType> row, uint32_t EventHandler::*slot, GuestPtr<EventData> talk, GuestPtr<CityScene> city, uint32_t third)
        {
            const uint32_t id = row->handler;
            if (id == 0)
                return;
            const uint32_t function = (*eventHandler(id)).*slot;
            if (function != 0)
                port::callGuest<void>(function, talk, city, third);
        }

        // The event type's own ending (its handler's End slot), its claims removed, and dropped by the buildings
        // that had chosen them.
        void endEventHandler(GuestPtr<EventType> row, GuestPtr<EventData> talk, GuestPtr<CityScene> city)
        {
            callHandler(row, &EventHandler::end, talk, city, talk->kind); // a2 is the type byte the original had just loaded
            const uint32_t claimList = row->claimList;
            if (claimList != 0)
            {
                Event_RemoveClaims(static_cast<int>(claimList) - 1);
                Event_DropRemovedClaims(city);
            }
        }

        // The finished event leaves the manager: its id goes back to the queue at `level` and its data is cleared.
        void returnEvent(GuestPtr<GuestPtr<EventData>> cell, uint32_t level)
        {
            EventQueue_InsertByPriority(globals::eventQueue, ptrTo((*cell)->kind).as<EventQueueEntry>(),
                                        level, 0);
            const GuestPtr<EventData> talk = *cell;
            sdk::memset(eventData(talk), 0, eventSize(talk));
        }
    }

    // The talk event in slot `index` is cut short: its handler ends it, and it goes back to its bucket of the queue
    // (kForPeople for a type of kWaitsDays) as it was.
    void Event_Abort(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, int index)
    {
        const GuestPtr<GuestPtr<EventData>> cell = ptrTo(events->talks[index]);
        const GuestPtr<EventData> talk = *cell;
        const GuestPtr<EventType> row = globals::eventType(talk->kind);
        endEventHandler(row, talk, city);
        uint32_t level = row->level;
        if (level == bucket::kWaitsDays)
            level = bucket::kForPeople;
        returnEvent(cell, level);
    }

    // The talk event in slot `index` finishes. Its type's wait goes into its days and says where it queues next: above
    // 0 in kWaitsDays, 0 in its own bucket (kForPeople for a type of kWaitsDays), -1 in kNotInPlay, -2 in kNeverAgain; any
    // other value leaves the level register as the caller had it.
    void Event_Finish(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, int index)
    {
        const GuestPtr<GuestPtr<EventData>> cell = ptrTo(events->talks[index]);
        const GuestPtr<EventData> talk = *cell;
        const GuestPtr<EventType> row = globals::eventType(talk->kind);
        endEventHandler(row, talk, city);
        const int8_t next = row->wait;
        (*cell)->days = next;
        uint32_t level = port::guestS1();
        if (next > 0)
            level = bucket::kWaitsDays;
        else if (next == 0)
        {
            level = row->level;
            if (level == bucket::kWaitsDays)
                level = bucket::kForPeople;
        }
        else if (next == -1)
            level = bucket::kNotInPlay;
        else if (next == -2)
            level = bucket::kNeverAgain;
        returnEvent(cell, level);
    }

    namespace
    {
        // The queue's buckets (EventQueue): bucket k runs from entry starts[k] up to the start of k + 1. Each bucket is
        // kept in the order of the types' priorities (EventType.priority), lowest first.
        GuestPtr<EventQueueEntry> entryAt(GuestPtr<EventQueue> queue, int32_t index) { return ptrTo(queue->entries) + index; }

        GuestPtr<EventQueueEntry> bucketBegin(GuestPtr<EventQueue> queue, int bucket) { return entryAt(queue, queue->starts[bucket]); }

        // A queued event's entry (type, wait counter) becomes the running event `talk`: its type, the type's days,
        // var 0, the Update slot of its handler and, for a person, the first actor (person index, home, family,
        // member).
        void fillEvent(GuestPtr<EventData> talk, GuestPtr<EventQueueEntry> entry, GuestPtr<MapPerson> person)
        {
            const uint8_t type = entry->type;
            const GuestPtr<EventType> row = globals::eventType(type);
            talk->kind = type;
            talk->days = row->days;
            talk->var = 0;
            const uint32_t id = row->handler;
            talk->update = id == 0 ? 0 : eventHandler(id)->update;
            if (person)
            {
                talk->actor.person = person->index;
                talk->actor.object = person->home;
                talk->actor.family = person->family;
                talk->actor.member = person->member;
            }
        }
    }

    // With no event running in the first talk slot, the first event waiting in kForPeople whose condition holds for the
    // person starts there; one whose type's level is kForPeople also adds its claims and runs its Start slot. The result is
    // the running event's type.
    uint8_t Event_TryStart(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        if (events->talks[0]->kind == 0)
        {
            const GuestPtr<EventQueue> queue = globals::eventQueue;
            const GuestPtr<EventQueueEntry> end = bucketBegin(queue, bucket::kWaitsDays);
            for (GuestPtr<EventQueueEntry> entry = bucketBegin(queue, bucket::kForPeople); entry < end; ++entry)
            {
                if (Event_CheckCondition(events, city, entry.field(&EventQueueEntry::type), person) == 0)
                    continue;
                fillEvent(events->talks[0], entry, person);
                EventQueue_RemoveAt(queue, bucket::kForPeople, entry);
                const GuestPtr<EventData> talk = events->talks[0];
                const GuestPtr<EventType> row = globals::eventType(talk->kind);
                if (row->level == bucket::kForPeople)
                {
                    const uint32_t claimList = row->claimList;
                    if (claimList != 0)
                        Event_AddClaims(static_cast<int>(claimList) - 1);
                    events->talks[0]->var = 1;
                    callHandler(row, &EventHandler::start, events->talks[0], city, person.address);
                }
                break;
            }
        }
        return events->talks[0]->kind;
    }

    // A talk script starts an event for the person: with fewer than five events running and none of them waiting on the
    // person's character type (the type's charTypes[0]), the first event waiting in kForScripts whose condition holds
    // takes the first running slot (the others move up), with the person as actor A and the actor of the third talk event (talks[2]) as B.
    int Event_StartFromScript(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        const GuestPtr<EventSlot> slots = events.field(&EventMgr::slots), slotsEnd = slots + 5;
        int running = 0;
        for (GuestPtr<EventSlot> slot = slots; slot->kind != 0 && slot < slotsEnd; ++slot)
            ++running;
        if (running >= 5)
            return 0;
        const GuestPtr<EventType> types = globals::eventTypes;
        for (GuestPtr<EventSlot> slot = slots; slot->kind != 0 && slot < slotsEnd; ++slot)
            if (person->charType == types[slot->kind].charTypes[0])
                return 0;
        const GuestPtr<EventQueue> queue = globals::eventQueue;
        GuestPtr<EventQueueEntry> entry = bucketBegin(queue, bucket::kForScripts);
        const GuestPtr<EventQueueEntry> end = bucketBegin(queue, bucket::kForPeople);
        if (entry == end)
            return 0;
        do
        {
            if (Event_CheckCondition(events, city, entry.field(&EventQueueEntry::type), person) != 0)
            {
                sdk::memmove(slots + 1, slots, 4 * sizeof(EventSlot));
                sdk::memset(slots, 0, sizeof(EventSlot));
                entry->wait = 3;
                events->slots[0].kind = entry->type;
                events->slots[0].stage = entry->wait;
                events->slots[0].familyA = person->family;
                events->slots[0].memberA = person->member;
                const GuestPtr<EventData> other = events->talks[2];
                events->slots[0].familyB = other->actor.family;
                events->slots[0].memberB = other->actor.member;
                const GuestPtr<EventData> talk = events->talks[2];
                sdk::memset(eventData(talk), 0, eventSize(talk));
                EventQueue_RemoveAt(queue, bucket::kForScripts, entry);
                return 1;
            }
            ++entry;
        } while (entry != end);
        return 0;
    }

    namespace
    {
        GuestPtr<EventType> eventRecord(GuestPtr<EventType> types, uint8_t type) { return types + type; }

        int8_t priority(GuestPtr<EventType> types, uint8_t type) { return eventRecord(types, type)->priority; }
    }

    // An event id (the position in the event list of the loaded EVENT.BIN) is triggered from outside (a script, a talk):
    // the waiting entries of that id in kWaitsForRank are tried; the first whose condition holds takes the talk slot (1 for
    // id 6, else 0) when that is free or its event has a higher priority value (it is aborted for slot 1, else finished
    // first), runs its Start slot and the call returns 1.
    int Event_Trigger(GuestPtr<EventMgr> events, int16_t id, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        const uint32_t index = static_cast<uint8_t>(id) == 6 ? 1 : 0;
        uint32_t position = 0;
        const GuestPtr<uint16_t> list = globals::eventTypeIds.as<uint16_t>(), listEnd = list + globals::eventTypeCount;
        if (list < listEnd)
        {
            GuestPtr<uint16_t> at = list;
            do
            {
                if (*at == static_cast<uint16_t>(id))
                    break;
                ++at;
                ++position;
            } while (at < listEnd);
        }
        const GuestPtr<EventQueue> queue = globals::eventQueue;
        GuestPtr<EventQueueEntry> entry = bucketBegin(queue, bucket::kWaitsForRank);
        const GuestPtr<EventQueueEntry> end = bucketBegin(queue, bucket::kNotInPlay);
        if (!(entry < end))
            return 0;
        const GuestPtr<GuestPtr<EventData>> cell = ptrTo(events->talks[index]);
        do
        {
            if (entry->type == position && Event_CheckCondition(events, city, entry.field(&EventQueueEntry::type), person) != 0)
            {
                const uint8_t running = (*cell)->kind;
                bool start = true;
                if (running != 0)
                {
                    const GuestPtr<EventType> types = globals::eventTypes;
                    const int8_t newPriority = types[entry->type].priority;
                    const int8_t oldPriority = types[running].priority;
                    if (newPriority < oldPriority)
                    {
                        if (index == 1)
                            Event_Abort(events, city, 1);
                        else
                            Event_Finish(events, city, index);
                        if (entry->type != position)
                            ++entry;
                    }
                    else
                        start = false;
                }
                if (start)
                {
                    fillEvent(*cell, entry, person);
                    EventQueue_RemoveAt(queue, bucket::kWaitsForRank, entry);
                    const GuestPtr<EventType> row = globals::eventType((*cell)->kind);
                    const uint32_t claimList = row->claimList;
                    if (claimList != 0)
                        Event_AddClaims(claimList - 1);
                    (*cell)->var = 1;
                    callHandler(row, &EventHandler::start, *cell, city, person.address);
                    return 1;
                }
            }
            ++entry;
        } while (entry < end);
        return 0;
    }

    // Whether the event type at `type` (a queue entry) may start now, for the person (null for a script-less start).
    // The checks, in order, all on the type's record (EventType):
    //   the start window against the minute counter (not for the levels kFirstTalk and kWaitsForRank), the population, the laptop modules,
    //   and for a person: the character types (one for level kForScripts, else four), the gender, the friendship band, the claim
    //   meter of the home, the home types, and where the person stands (place: 1 in its home, 2 in its
    //   target, 3 away from the building it is between, 4 outside its home at least 8 from its middle), then the
    //   score tiers and the approval tier, and finally the handler's own Check slot (the handler of level kForScripts and of
    //   types of group kGamesOwn pass the actor of the talk event 2 or 1, else the first).
    int64_t Event_CheckCondition(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, GuestPtr<uint8_t> type, GuestPtr<MapPerson> person)
    {
        // The original's frame: the vectors keep their leftover y and w lanes.
        struct Locals
        {
            uint8_t gap_00[0x70];
            Vec4 middle;               // +0x70 the home's middle (x and z written)
            Vec4 self;                 // +0x80 the person (x and z written)
            Vec4 distance;             // +0x90 the distance between them, in every lane
        };
        static_assert(offsetof(Locals, middle) == 0x70 && offsetof(Locals, self) == 0x80 && offsetof(Locals, distance) == 0x90 &&
                      sizeof(Locals) == 0xA0);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<EventType> row = globals::eventType(*type);
        const uint32_t level = row->level;
        if (level != 1 && level != 5)
        {
            const uint32_t start = row->startFrom, end = row->startUntil, now = events->minute;
            if (end < start)
            {
                if (end <= now && now < start)
                    return 0;
            }
            else if (now < start || end <= now)
                return 0;
        }
        if (city->map->population < row->population)
            return 0;
        const uint32_t modules = row->modules;
        if (modules != (row->modules & Laptop_CountActive()))
            return 0;
        if (person)
        {
            if (row->charTypes[0] != 0)
            {
                const uint32_t listed = level == bucket::kForScripts ? 1 : 4;
                bool found = false;
                for (uint32_t i = 0; i < listed && row->charTypes[i] != 0; ++i)
                    if (row->charTypes[i] == person->charType)
                    {
                        found = true;
                        break;
                    }
                if (!found)
                    return 0;
            }
            if (row->gender != 0 && row->gender != (static_cast<int16_t>(person->flags) & person_flag::kLook) + 1)
                return 0;
            if (row->friendship != 0)
            {
                const int band = Family_GetFriendshipBand(person->family, person->member);
                if (row->friendship == 1 && band < 1)
                    return 0;
            }
            const GuestPtr<MapObject> home = Map_GetRecord(city->map, person->home);
            if (row->claimMeter != 0)
            {
                const int meter = ClaimMeter_Level(home->claimMeter);
                if (row->claimMeter == 1 && meter != 0)
                    return 0;
            }
            if (row->homeTypes[0] != 0)
            {
                bool found = false;
                for (uint32_t i = 0; i < 4 && row->homeTypes[i] != 0; ++i)
                    if (row->homeTypes[i] == home->type)
                    {
                        found = true;
                        break;
                    }
                if (!found)
                    return 0;
            }
            if (row->place != 0)
            {
                const GuestPtr<MapObject> here = Map_FindPersonObjectOnTile(city->map, person->index, tileOf(person));
                if (!here)
                    return 0;
                const GuestPtr<BuildingType> hereType = typeOf(here);
                const bool hasEntrance = (hereType->flags & type_flag::kEntrance) != 0;
                const auto entranceAnswer = [&] { return port::callGuest<int64_t>(hereType->vtable->isOpen, hereType, city, here); };
                switch (row->place)
                {
                case 1:
                    if (here->id != person->home)
                        return 0;
                    if (person->home == person->target && hasEntrance && entranceAnswer() != 0)
                        return 0;
                    break;
                case 2:
                    if (here->id != person->target)
                        return 0;
                    if (hasEntrance && entranceAnswer() == 0)
                        return 0;
                    break;
                case 3:
                    if (person->inside == kNoObject || person->destination == kNoObject || here->id == person->inside || here->id == person->destination)
                        return 0;
                    break;
                case 4:
                {
                    if (person->inside != person->home || here->id == person->inside)
                        return 0;
                    using namespace vu0;
                    const ps2f size = fromInt(typeOf(home)->size);
                    const uint32_t tile = home->tile;
                    frame->self.x = person->x;
                    frame->middle.x = worldX(xOf(tile)) + size / 2.0f;
                    frame->self.z = person->z;
                    frame->middle.z = worldZ(zOf(tile)) - size / 2.0f;
                    groundDistance(frame.at(&Locals::distance), frame.at(&Locals::self), frame.at(&Locals::middle));
                    if (frame->distance.x < 8.0f)
                        return 0;
                    break;
                }
                default:
                    return 0;
                }
            }
        }
        if (row->prosperityTier != 0 && row->prosperityTier - 1 != CityScene_ProsperityTier(city))
            return 0;
        if (row->conductTier != 0 && row->conductTier - 1 != CityScene_ConductTier(city))
            return 0;
        if (row->approvalTier != 0 && row->approvalTier - 1 != CityScene_ApprovalTier(city))
            return 0;
        const uint32_t handler = row->handler;
        if (handler == 0)
            return 1;
        const uint32_t which = level == bucket::kForScripts ? 2 : row->group == event_group::kGamesOwn ? 1 : 0;
        const uint32_t check = eventHandler(handler)->check;
        if (check == 0)
            return 1;
        return port::callGuest<int64_t>(check, events->talks[which], city, person);
    }

    namespace
    {
        // The talk event `cell` takes the first waiting entry of bucket `bucket` whose condition holds (no person):
        // the entry leaves the bucket. Returns whether one did.
        bool startFromBucket(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, GuestPtr<GuestPtr<EventData>> cell, int bucket)
        {
            const GuestPtr<EventQueue> queue = globals::eventQueue;
            const GuestPtr<EventQueueEntry> end = bucketBegin(queue, bucket + 1);
            for (GuestPtr<EventQueueEntry> entry = bucketBegin(queue, bucket); entry < end; ++entry)
            {
                if (Event_CheckCondition(events, city, entry.field(&EventQueueEntry::type), null) == 0)
                    continue;
                fillEvent(*cell, entry, null);
                EventQueue_RemoveAt(queue, bucket, entry);
                return true;
            }
            return false;
        }

        // A postponed event leaves its slot: the later ones move up, and the last slot is cleared.
        void dropSlot(GuestPtr<EventMgr> events, GuestPtr<EventSlot> slot)
        {
            const GuestPtr<EventSlot> last = events.field(&EventMgr::slots) + 4;
            if (slot < last)
                sdk::memmove(slot, slot + 1, (last - slot) * sizeof(EventSlot));
            sdk::memset(last, 0, sizeof(EventSlot));
        }

        // A running event that has not begun (var 0) begins when its start time has come: its claims are added and
        // its Start slot runs (with the person slot 0).
        void beginEvent(GuestPtr<EventType> row, GuestPtr<EventData> talk, GuestPtr<CityScene> city)
        {
            const uint32_t claimList = row->claimList;
            if (claimList != 0)
                Event_AddClaims(static_cast<int>(claimList) - 1);
            talk->var = 1;
            callHandler(row, &EventHandler::start, talk, city, 0);
        }
    }

    // The scheduler, called every frame; it does nothing until the city clock's minute changes (minute), so the
    // events' Update slots run once a game minute (every 20 frames by day, every other one before 6:00,
    // mm_CityScene_TickClock) and the counters the event records keep count minutes. When the clock wraps to a new
    // day, the waiting lists are reorganised (the population rank, the due waits) and the running events' counters
    // tick; every minute of the day (at the hour) the first fitting waiting entry takes the second talk slot, and when
    // the first talk slot is free one from the next bucket, or a postponed event from the running list, takes it.
    // Last, each talk event begins when its start time has come, ends when its end time has, or updates.
    void Event_Update(GuestPtr<EventMgr> events, GuestPtr<CityScene> city)
    {
        const GuestPtr<EventQueue> queue = globals::eventQueue;
        const GuestPtr<EventType> types = globals::eventTypes;
        const int32_t minute = city->clock / 60;
        const uint32_t counter = events->minute;
        if (minute == counter)
            return;
        const GuestPtr<GuestPtr<EventData>> cellA = ptrTo(events->talks);
        const GuestPtr<GuestPtr<EventData>> cellB = ptrTo(events->talks[1]);
        const auto talkKind = [&](GuestPtr<GuestPtr<EventData>> cell) { return (*cell)->kind; };
        port::GuestFrame<0x90> frame;
        // The tests handed to the queue's moves, where the original kept them in its frame.
        const GuestPtr<EventTest> outOfRank = frame.local<EventTest>(0x60), inRankLevel = frame.local<EventTest>(0x68);
        const GuestPtr<EventTest> inRank = frame.local<EventTest>(0x78), dueLevel = frame.local<EventTest>(0x80), due = frame.local<EventTest>(0x8C);
        if (!((static_cast<uint32_t>(minute) & 0xFFFF) < counter))
        {
            // The same day: the counter follows the clock; on the hour a second event may start.
            events->minute = minute;
            if (events->minute % 60 == 0 && talkKind(cellB) == 0)
            {
                const uint8_t running = talkKind(cellA);
                if (running == 0 || (types + running)->group != event_group::kFarewellParty)
                    startFromBucket(events, city, cellB, bucket::kSecondTalk);
            }
        }
        else
        {
            events->minute = minute;
            const uint32_t rank = events->rank;
            if (static_cast<int32_t>(rank) < CityScene_PopulationRank(city))
            {
                events->rank = CityScene_PopulationRank(city);
                const auto mask = [&] { return 1u << ((events->rank - 1) & 0x1F); };
                outOfRank->types = types;
                outOfRank->ranks = mask();
                for (int from = 0; from < bucket::kWaitsDays; ++from)
                    EventList_MoveOutOfRank(queue, from, bucket::kNotInPlay, outOfRank);
                EventList_MoveOutOfRank(queue, bucket::kWaitsDays, bucket::kNotInPlay, outOfRank);
                for (int to = 0; to < bucket::kForPeople; ++to)
                {
                    inRankLevel->types = types;
                    inRankLevel->ranks = mask();
                    inRankLevel->rankLevel = to;
                    EventList_MoveInRankLevel(queue, bucket::kWaitsForRank, to, inRankLevel);
                }
                inRank->types = types;
                inRank->ranks = mask();
                EventList_MoveInRank(queue, bucket::kWaitsForRank, bucket::kForPeople, inRank);
            }
            // The entries in kWaitsDays count their wait down.
            for (GuestPtr<EventQueueEntry> entry = bucketBegin(queue, bucket::kWaitsDays); entry != bucketBegin(queue, bucket::kWaitsForRank); ++entry)
                --entry->wait;
            for (int to = 0; to < bucket::kForPeople; ++to)
            {
                dueLevel->types = globals::eventTypes;
                dueLevel->level = to;
                EventList_MoveDueLevel(queue, bucket::kWaitsDays, to, dueLevel);
            }
            due->types = globals::eventTypes;
            EventList_MoveDue(queue, bucket::kWaitsDays, bucket::kForPeople, due);
            // The postponed events (the running list) count down and return to kWaitsDays when they run out.
            const GuestPtr<EventSlot> slotsEnd = events.field(&EventMgr::slots) + 5;
            for (GuestPtr<EventSlot> slot = events.field(&EventMgr::slots); slot->kind != 0 && slot < slotsEnd;)
            {
                const int8_t left = slot->stage - 1;
                slot->stage = left;
                if (left > 0)
                {
                    ++slot;
                    continue;
                }
                slot->stage = globals::eventType(slot->kind)->wait;
                EventQueue_InsertByPriority(queue, slot.as<EventQueueEntry>(), bucket::kWaitsDays, 0);
                dropSlot(events, slot);
            }
            // The second talk event: while it runs its days count down (and finish it at 0); when free, one may start.
            const GuestPtr<EventData> talkB = *cellB;
            bool talkBDone = false;
            if (talkB->kind != 0)
            {
                const int8_t counted = talkB->days;
                if (counted > 0)
                {
                    talkB->days = counted - 1;
                    if (static_cast<int8_t>(counted - 1) <= 0)
                        Event_Finish(events, city, 1);
                }
                talkBDone = true;
            }
            if (!talkBDone)
            {
                const uint8_t running = talkKind(cellA);
                if (running == 0 || (types + running)->group != event_group::kFarewellParty)
                    startFromBucket(events, city, cellB, bucket::kSecondTalk);
            }
            // The first talk event: while it runs the same countdown; when free, one from the next bucket, else a
            // postponed event of the city's news (kNews) takes it (the last in the list first).
            const GuestPtr<EventData> talkA = *cellA;
            if (talkA->kind == 0)
            {
                if (!startFromBucket(events, city, cellA, bucket::kFirstTalk))
                {
                    const GuestPtr<EventData> now = *cellA;
                    if (now->kind == 0)
                    {
                        const GuestPtr<EventSlot> first = events.field(&EventMgr::slots);
                        for (GuestPtr<EventSlot> slot = first + 4; !(slot < first); --slot)
                        {
                            const uint8_t kind = slot->kind;
                            if (kind == 0 || slot->joined[4].family == 0)
                                continue;
                            const GuestPtr<EventType> row = types + kind;
                            if (row->group != event_group::kNews)
                                continue;
                            now->kind = kind;
                            now->days = row->days;
                            now->var = 0;
                            const uint32_t handler = row->handler;
                            now->update = handler == 0 ? 0 : eventHandler(handler)->update;
                            // The slot's persons and joined residents become the actors.
                            GuestPtr<ActorRef> actor = cellA->field(&EventData::actor);
                            for (GuestPtr<MemberId> from = slot.field(&EventSlot::familyA).as<MemberId>(); from < (slot + 1).as<MemberId>(); ++from, ++actor)
                            {
                                actor->family = from->family;
                                actor->member = from->member;
                                actor->person = kNoPerson;
                                actor->object = kNoObject;
                            }
                            dropSlot(events, slot);
                            beginEvent(types + talkKind(cellA), *cellA, city);
                            break;
                        }
                    }
                }
            }
            else
            {
                const int8_t counted = talkA->days;
                if (counted > 0)
                {
                    talkA->days = counted - 1;
                    if (static_cast<int8_t>(counted - 1) <= 0)
                        Event_Finish(events, city, 0);
                }
            }
        }
        // Each talk event: one that has not begun (var 0) begins at its start time; a running one on its last day
        // finishes at its finish time; otherwise its Update slot runs.
        for (uint32_t i = 0; i < 2; ++i)
        {
            const GuestPtr<EventData> talk = events->talks[i];
            if (talk->kind == 0)
                continue;
            const GuestPtr<EventType> row = types + talk->kind;
            const uint32_t now = events->minute;
            if (talk->var == 0)
            {
                if (now >= row->startFrom)
                    beginEvent(row, events->talks[i], city);
            }
            else if (talk->days == 1 && now >= row->finishAt)
                Event_Finish(events, city, i);
            else if (const uint32_t update = talk->update)
                port::callGuest<void>(update, talk, city);
        }
    }

    // After a game is loaded the event lists are matched with the event table of this build: the ids saved with the game
    // (the list at eventTypeIds, one halfword per type record) against the table's. A type that was not in the saved list is
    // put in the waiting queue (by its rank and level) and every stored type number from it on goes up by one; a saved
    // type no longer in the table loses its running event or queue entry and the numbers above it go down. A changed
    // list is stored again; last, the running events get their Update slot back (and the first its claims).
    void Event_InitForCity(GuestPtr<EventMgr> events)
    {
        port::GuestFrame<0x90> frame;
        const GuestPtr<EventQueue> queue = globals::eventQueue;
        const GuestPtr<EventType> types = globals::eventTypes, tableEnd = types + globals::eventTypeCount;
        const auto talkAt = [&](uint32_t i) { return events->talks[i]; };
        const auto queueStart = [&] { return bucketBegin(queue, bucket::kSecondTalk); };
        const auto queueEnd = [&] { return bucketBegin(queue, bucket::kCount); };
        const GuestPtr<EventSlot> slots = events.field(&EventMgr::slots), slotsEnd = slots + 5;
        GuestPtr<uint16_t> saved = globals::eventTypeIds.as<uint16_t>();
        GuestPtr<EventType> record = types;
        int32_t index = 0;
        bool changed = false;
        while (record < tableEnd)
        {
            const uint32_t current = record->id, old = *saved;
            if (old == current)
            {
                ++record;
                ++index;
                ++saved;
                continue;
            }
            if (old > current && current != 0)
            {
                // A type new to the saved game goes into the queue and the numbers from its index up shift.
                const uint32_t rank = events->rank;
                const uint32_t mask = rank == 0 ? 0 : 1u << ((rank - 1) & 0x1F);
                const uint32_t rankMask = record->ranks;
                uint32_t level = 6;
                if ((rankMask & mask & 0xFF) == 0)
                {
                    if ((mask & 0xFFu) < rankMask)
                        level = 5;
                }
                else
                {
                    level = record->level;
                    if (level == bucket::kWaitsDays)
                        level = bucket::kForPeople;
                }
                const GuestPtr<EventQueueEntry> entry = frame.local<EventQueueEntry>(0x8C);
                entry->type = index;
                entry->wait = record->wait;
                EventQueue_InsertByPriority(queue, entry, level, 0);
                for (uint32_t i = 0; i < 2; ++i)
                {
                    const GuestPtr<EventData> talk = talkAt(i);
                    const uint32_t kind = talk->kind;
                    if (kind != 0 && static_cast<int32_t>(kind) >= index)
                        talk->kind = kind + 1;
                }
                for (GuestPtr<EventSlot> slot = slots; slot->kind != 0 && slot < slotsEnd; ++slot)
                    if (slot->kind >= index)
                        ++slot->kind;
                for (GuestPtr<EventQueueEntry> at = queueStart(), end = queueEnd(); at < end; ++at)
                    if (at->type >= index)
                        ++at->type;
                ++record;
                ++index;
                changed = true;
                continue;
            }
            // A saved type that is no longer in the table: its running event, postponed event or queue entry goes.
            const GuestPtr<EventData> talkA = talkAt(0), talkB = talkAt(1);
            if (index == talkA->kind)
                sdk::memset(eventData(talkA), 0, eventSize(talkA));
            else if (index == talkB->kind)
                sdk::memset(eventData(talkB), 0, eventSize(talkB));
            else
            {
                bool removed = false;
                for (GuestPtr<EventSlot> slot = slots; slot->kind != 0 && slot < slotsEnd; ++slot)
                {
                    if (slot->kind != index)
                        continue;
                    dropSlot(events, slot);
                    removed = true;
                    break;
                }
                for (int from = 0; !removed && from < bucket::kCount; ++from)
                {
                    const GuestPtr<EventQueueEntry> end = bucketBegin(queue, from + 1);
                    for (GuestPtr<EventQueueEntry> at = bucketBegin(queue, from); at < end; ++at)
                        if (at->type == index)
                        {
                            EventQueue_RemoveAt(queue, from, at);
                            removed = true;
                            break;
                        }
                }
            }
            for (uint32_t i = 0; i < 2; ++i)
            {
                const GuestPtr<EventData> talk = talkAt(i);
                const uint32_t kind = talk->kind;
                if (kind != 0 && index < static_cast<int32_t>(kind))
                    talk->kind = kind - 1;
            }
            for (GuestPtr<EventSlot> slot = slots; slot->kind != 0 && slot < slotsEnd; ++slot)
                if (index < slot->kind)
                    --slot->kind;
            for (GuestPtr<EventQueueEntry> at = queueStart(), end = queueEnd(); at < end; ++at)
                if (index < at->type)
                    --at->type;
            ++saved;
            changed = true;
        }
        if (changed)
        {
            sdk::memset(globals::eventTypeIds, 0, 0x100);
            GuestPtr<EventTypeId> out{globals::eventTypeIds};
            for (GuestPtr<EventType> at = types, end = types + globals::eventTypeCount; at < end; ++at, ++out)
            {
                out->group = at->group;
                out->number = at->number;
            }
        }
        for (uint32_t i = 0; i < 2; ++i)
        {
            const GuestPtr<EventData> talk = talkAt(i);
            const uint32_t kind = talk->kind;
            if (kind == 0)
                continue;
            const GuestPtr<EventType> row = globals::eventType(kind);
            const uint32_t handler = row->handler;
            talk->update = handler == 0 ? 0 : eventHandler(handler)->update;
            if (i == 0 && talkAt(0)->var != 0 && row->claimList != 0)
                Event_AddClaims(row->claimList - 1);
        }
    }

    // Reads DATA\BIN\EVENT.BIN (0x4C-byte records) into a new array, keeps each type's id, creates the event queue and
    // queues every type after the first in kNotInPlay by its priority, with its wait.
    void Event_LoadTypes()
    {
        port::GuestLocal<GameFile> file;
        File_ctor(file, 0);
        if (File_Open(file, globals::kPathEventBin) >= 0)
        {
            const uint32_t size = File_Seek(file, 0, 2, 0);
            globals::eventTypeCount = size / 76;
            const uint32_t count = globals::eventTypeCount;
            globals::eventTypes = sdk::mw_NewArray(count * static_cast<uint32_t>(sizeof(EventType))).as<EventType>();
            File_Seek(file, 0, 0, 0);
            File_Read(file, globals::eventTypes.get(), globals::eventTypeCount, 76, 0);
            File_Close(file);
            // Each type's id (group, number), into the id table.
            GuestPtr<EventTypeId> out{globals::eventTypeIds};
            const GuestPtr<EventType> end = globals::eventTypes.get() + globals::eventTypeCount;
            for (GuestPtr<EventType> record = globals::eventTypes; record < end; ++record)
            {
                out->group = record->group;
                out->number = record->number;
                ++out;
            }
            const GuestPtr<EventQueue> queue = sdk::operator_new(sizeof(EventQueue)).as<EventQueue>();
            if (queue)
            {
                const GuestPtr<EventQueueEntry> entries = queue.field(&EventQueue::entries);
                for (GuestPtr<EventQueueEntry> at = entries; at != entries + 0x100; ++at)
                {
                    at->type = 0;
                    at->wait = 0;
                }
                sdk::memset(queue, 0, sizeof(EventQueue::starts));
            }
            globals::eventQueue = queue;
            port::GuestLocal<EventQueueEntry> entry;
            entry->type = 0;
            entry->wait = 0;
            const GuestPtr<EventType> stop = globals::eventTypes.get() + globals::eventTypeCount;
            for (GuestPtr<EventType> record = globals::eventTypes.get() + 1; record < stop; ++record)
            {
                ++entry->type;
                entry->wait = record->wait;
                EventQueue_InsertByPriority(globals::eventQueue, entry, bucket::kNotInPlay, 0);
            }
        }
        File_dtor(file, -1);
    }

    // The title text of an event slot: the event type's title, or with a second family in the slot (familyB) the title followed
    // by that member's name, cut to fit 24 characters and ended with two dots when it is cut. Built at eventTextBuffer.
    GuestPtr<char> Event_FormatText(GuestPtr<EventMgr> events, int slot)
    {
        const GuestPtr<EventSlot> entry = ptrTo(events->slots[slot]);
        const uint32_t kind = entry->kind;
        const uint32_t familyB = entry->familyB;
        const GuestPtr<char> title = ptrTo(globals::eventType(kind)->name);
        if (familyB == 0)
            return title;
        const GuestPtr<Family> family = Family_Get(familyB, 0);
        sdk::strcpy(globals::eventTextBuffer, title);
        const GuestPtr<char> name = ptrTo(family->members[entry->memberB].surname);
        const int length = sdk::strlen(globals::eventTextBuffer);
        const int nameLength = sdk::strlen(name);
        if (static_cast<uint32_t>(length + nameLength) < 25)
            sdk::strcpy(globals::eventTextBuffer + length, name);
        else
        {
            sdk::memcpy(globals::eventTextBuffer + length, name, 23 - length);
            const GuestPtr<uint8_t> text = globals::eventTextBuffer.as<uint8_t>();
            text[23] = glyph::kTwoDots;
            text[24] = 0;
        }
        return globals::eventTextBuffer;
    }

    // Whether the family member `familyMember` (family, member) can be added to the event slot `choice`: 4 when the member is
    // already its second person, 0 when the event type lists the character types it takes (charTypes, up to four) and the
    // member's is not among them, 3 when the member is its first person, 1 when the member is already on its list of five,
    // otherwise 2 (the member goes on the list: straight away, or, for a type whose handler has an answer slot, only when that
    // answer says yes; it is asked with the third talk event's data (talks[2]) set to the slot's second person, which is
    // cleared again, and a no ends in 0).
    int Event_FindForFamily(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, int choice, GuestPtr<int16_t> familyMember)
    {
        struct Locals
        {
            uint8_t gap_00[0x88];
            ActorRef asked;            // +0x88 the member asked about, for the handler's answer slot
        };
        static_assert(offsetof(Locals, asked) == 0x88 && sizeof(Locals) == 0x90);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<EventSlot> entry = ptrTo(events->slots[choice]);
        const GuestPtr<MemberId> member = familyMember.as<MemberId>();
        const uint32_t family = member->family, index = member->member;
        if (entry->familyB == family && entry->memberB == index)
            return 4;
        const GuestPtr<EventType> type = globals::eventType(entry->kind);
        if (type->charTypes[0] != 0)
        {
            const GuestPtr<Family> record = Family_Get(family, 0);
            const uint32_t charType = record->members[index].charType;
            bool found = false;
            for (uint32_t i = 0; i < 4; ++i)
            {
                const uint32_t value = type->charTypes[i];
                if (value == 0)
                    break;
                if (value == charType)
                {
                    found = true;
                    break;
                }
            }
            if (!found)
                return 0;
        }
        if (entry->familyA == family && entry->memberA == index)
            return 3;
        int result = 2;
        for (uint32_t k = 0; k < 5; ++k)
        {
            const GuestPtr<MemberId> list = ptrTo(entry->joined[k]);
            if (list->family == 0)
            {
                const uint32_t checkType = type->handler;
                const GuestPtr<EventHandler> handler = checkType != 0 ? eventHandler(checkType) : null;
                if (!handler || handler->answer == 0)
                {
                    list->family = family;
                    list->member = index;
                    return 2;
                }
                const GuestPtr<EventData> probe = events->talks[2];
                probe->actor.person = kNoPerson;
                probe->actor.object = kNoObject;
                probe->actor.family = entry->familyB;
                probe->actor.member = entry->memberB;
                frame->asked = *globals::kNoActor;
                frame->asked.family = family;
                frame->asked.member = index;
                const uint32_t function = eventHandler(type->handler)->answer;
                if (port::callGuest<int64_t>(function, probe, city, frame.at(&Locals::asked), 0) == 0)
                    result = 0;
                else
                {
                    list->family = member->family;
                    list->member = member->member;
                }
                const GuestPtr<EventData> after = events->talks[2];
                const int size = eventSize(after);
                sdk::memset(eventData(after), 0, size);
                return result;
            }
            if (list->family == family && list->member == index)
                return 1;
        }
        return result;
    }

    // ---- the queue

    // Inserts the entry (event type, wait) into bucket `bucket` of the queue, searching from `start` within the
    // bucket for the first entry whose type has no lower priority; the later buckets' starts move up one entry.
    void EventQueue_InsertByPriority(GuestPtr<EventQueue> queue, GuestPtr<EventQueueEntry> entry, int bucket, int start)
    {
        const GuestPtr<EventQueueEntry> entries = ptrTo(queue->entries);
        const auto priority = [](uint8_t type) { return globals::eventType(type)->priority; };
        GuestPtr<EventQueueEntry> slot = entries + (queue->starts[bucket] + start);
        const GuestPtr<EventQueueEntry> end = entries + queue->starts[bucket + 1];
        const int8_t own = priority(entry->type);
        while (slot < end && priority(slot->type) < own)
            ++slot;
        sdk::memmove(slot + 1, slot, (entries + queue->starts[8] - slot) * sizeof(EventQueueEntry));
        slot->type = entry->type;
        slot->wait = entry->wait;
        for (int b = bucket + 1; b < 9; ++b)
            ++queue->starts[b];
    }

    // Removes the entry from the queue: the entries after it move up (the length rounded down to whole entries,
    // counted from the entry) and the starts of buckets `bucket` + 1 to 8 move back one (the last is the count).
    void EventQueue_RemoveAt(GuestPtr<EventQueue> queue, int bucket, GuestPtr<EventQueueEntry> entry)
    {
        const GuestPtr<EventQueueEntry> end = ptrTo(queue->entries) + queue->starts[8];
        sdk::memmove(entry, entry + 1, (end - entry) * sizeof(EventQueueEntry));
        for (int i = bucket + 1; i < 9; ++i)
            --queue->starts[i];
    }

    namespace
    {
        // Moves the entries of bucket `from` that pass the test (on the type's record and the wait counter) to
        // bucket `to`, each after the entries of lower priority there (the search goes on from the last place
        // taken), and shifts the buckets in between.
        template <typename Test>
        void moveEntries(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventType> types, Test test)
        {
            const int32_t first = queue->starts[from];
            const int32_t count = queue->starts[from + 1] - first;
            GuestPtr<EventQueueEntry> source = entryAt(queue, first);
            GuestPtr<EventQueueEntry> place = bucketBegin(queue, to);
            GuestPtr<EventQueueEntry> end = bucketBegin(queue, to + 1);
            const auto findPlace = [&](int8_t prio) {
                while (place < end && priority(types, place->type) < prio)
                    ++place;
            };
            int32_t moved = 0;
            if (from < to)
            {
                for (int32_t i = 0; i < count; ++i)
                {
                    const uint8_t type = source->type;
                    const int8_t wait = source->wait;
                    if (!test(eventRecord(types, type), wait))
                    {
                        ++source;
                        continue;
                    }
                    findPlace(priority(types, type));
                    sdk::memmove(source, source + 1, 2 * ((place - source) - 1));
                    (place - 1)->type = type;
                    (place - 1)->wait = wait;
                    ++moved;
                }
                for (int bucket = from + 1; bucket <= to; ++bucket)
                    queue->starts[bucket] -= moved;
                return;
            }
            for (int32_t i = 0; i < count; ++i, ++source)
            {
                const uint8_t type = source->type;
                const int8_t wait = source->wait;
                if (!test(eventRecord(types, type), wait))
                    continue;
                findPlace(priority(types, type));
                sdk::memmove(place + 1, place, 2 * (source - place));
                place->type = type;
                place->wait = wait;
                ++place;
                ++end;
                ++moved;
            }
            for (int bucket = to + 1; bucket <= from; ++bucket)
                queue->starts[bucket] += moved;
        }
    }

    // Every entry (the event manager's constructor and destructor).
    void EventList_MoveAll(GuestPtr<EventQueue> queue, int from, int to)
    {
        moveEntries(queue, from, to, globals::eventTypes.get(), [](GuestPtr<EventType>, int8_t) { return true; });
    }

    // The rest take the event table and what to compare with from `test`. Entries whose wait ran out.
    void EventList_MoveDue(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventTest> test)
    {
        moveEntries(queue, from, to, test->types, [](GuestPtr<EventType>, int8_t wait) { return wait <= 0; });
    }

    // Entries whose wait ran out and whose type's level is the test's.
    void EventList_MoveDueLevel(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventTest> test)
    {
        const uint32_t level = test->level;
        moveEntries(queue, from, to, test->types,
                    [level](GuestPtr<EventType> record, int8_t wait) { return wait <= 0 && record->level == level; });
    }

    // Entries whose type runs at the test's rank (its ranks share a bit with it).
    void EventList_MoveInRank(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventTest> test)
    {
        const uint32_t rank = test->ranks;
        moveEntries(queue, from, to, test->types,
                    [rank](GuestPtr<EventType> record, int8_t) { return (rank & record->ranks) != 0; });
    }

    // The same rank test, and the type's level equal to the test's.
    void EventList_MoveInRankLevel(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventTest> test)
    {
        const uint32_t rank = test->ranks, level = test->rankLevel;
        moveEntries(queue, from, to, test->types, [rank, level](GuestPtr<EventType> record, int8_t) {
            return (rank & record->ranks) != 0 && record->level == level;
        });
    }

    // Entries whose type does not run at the test's rank.
    void EventList_MoveOutOfRank(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventTest> test)
    {
        const uint32_t rank = test->ranks;
        moveEntries(queue, from, to, test->types,
                    [rank](GuestPtr<EventType> record, int8_t) { return (rank & record->ranks) == 0; });
    }

    // Entries whose type's mask shares a bit with the test's.
    void EventList_MoveByMask(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventTest> test)
    {
        const uint32_t mask = test->mask;
        moveEntries(queue, from, to, test->types,
                    [mask](GuestPtr<EventType> record, int8_t) { return (mask & record->mask) != 0; });
    }

    // The data size of the event handler classes (vtable slot).
    int EventData_DataSize() { return kEventBytes; }

    int TalkEventData_DataSize() { return kTalkEventBytes; }

    // ---- the actors

    // The actor's person stops following anyone.
    void EvActor_StopFollowing(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        if (actor->person == kNoPerson)
            return;
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        if ((person->flags & person_flag::kFollows) == 0)
            return;
        person->flags &= ~person_flag::kFollows;
        person->flags &= ~person_flag::kRuns;
        person->follow = kNoPerson;
    }

    namespace
    {
        // A person who starts following someone takes flag kUmbrella in rain and snow and loses it
        // otherwise.
        void weatherFlag(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
        {
            if (city->weatherToday == weather::kRain || city->weatherToday == weather::kSnow)
                person->flags |= person_flag::kUmbrella;
            else
                person->flags &= ~person_flag::kUmbrella;
        }
    }

    // The actor leaves any building and follows the player from now on (person flag kFollows with nobody in follow). The result is v0 as
    // the original leaves it: the building record when they were inside one, else v0 as it came in.
    int EvActor_FollowPlayer(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        int32_t v0 = port::guestV0();
        if (actor->person == kNoPerson)
            return v0;
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        if ((person->flags & person_flag::kAwayByCar) != 0)
            return v0;
        leaveBuilding(city, person, v0);
        person->flags |= person_flag::kFollows;
        person->follow = kNoPerson;
        weatherFlag(city, person);
        return v0;
    }

    // The same, following the target actor.
    int EvActor_Follow(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, GuestPtr<ActorRef> target)
    {
        int32_t v0 = port::guestV0();
        if (actor->person == kNoPerson || target->person == kNoPerson)
            return v0;
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        if ((person->flags & person_flag::kAwayByCar) != 0)
            return v0;
        leaveBuilding(city, person, v0);
        person->flags |= person_flag::kFollows;
        person->follow = target->person;
        weatherFlag(city, person);
        return v0;
    }

    // The actor leaves any building and stands still (flags kRuns and kWalking cleared).
    void EvActor_Stand(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        if ((person->flags & person_flag::kAwayByCar) != 0)
            return;
        int32_t v0 = 0;
        leaveBuilding(city, person, v0);
        person->flags &= ~(person_flag::kRuns | person_flag::kWalking);
    }

    // The actor phones the player (mm_PhoneCall_Post), unless their person stands on no building of theirs (then 0).
    // Actors without a person always call.
    int EvActor_Phone(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        if (actor->person != kNoPerson)
        {
            const GuestPtr<CityMap> map = city->map;
            const GuestPtr<MapPerson> person = map->people + actor->person;
            if (!Map_FindPersonObjectOnTile(map, person->index, tileOf(person)))
                return 0;
        }
        return PhoneCall_Post(city->phoneCalls, actor->person, actor->family, actor->member, 0);
    }

    // Whether there is a shop (type flag kPeopleInside) with a walkable entrance, other than the person's home, that the
    // person is not within 5 tiles of (the shop at the entrance tile, its footprint widened by 5).
    int EvActor_FindShop(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        port::GuestFrame<0xC0> frame;
        const GuestPtr<uint32_t> count = frame.local<uint32_t>(0xBC);
        for (int list = 0; list < 80; ++list)
        {
            const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, count);
            const GuestPtr<uint16_t> end = items + *count;
            for (GuestPtr<uint16_t> item = items; item < end; ++item)
            {
                const GuestPtr<MapObject> shop = Map_GetRecord(city->map, *item);
                if ((typeOf(shop)->flags & type_flag::kPeopleInside) == 0 || Map_TileIndexWalkable(city->map, shop->entranceTile) == 0 || shop->id == person->home)
                    continue;
                const GuestPtr<MapObject> at = Map_GetTileFirstObject(city->map, shop->entranceTile);
                const int size = typeOf(at)->size;
                const int x0 = xOf(at->tile), z0 = zOf(at->tile);
                const int z = rowAt(person->z);
                const int x = columnAt(person->x);
                if (!(x >= x0 - 5 && x < x0 + size + 5 && z >= z0 - 5 && z < z0 + size + 5))
                    return 1;
            }
        }
        return 0;
    }

    namespace
    {
        // Whether the actor may go into building `to`: always into the event's own building, the person's target or
        // a building that does not count its people (without type flag kPeopleInside); otherwise as one more occupant when it must
        // arrive or there is room (the type's capacity).
        bool mayEnter(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, GuestPtr<MapPerson> person, uint16_t to, int arrive)
        {
            if (to == actor->object || to == person->target)
                return true;
            const GuestPtr<MapObject> building = Map_GetRecord(city->map, to);
            const GuestPtr<BuildingType> type = typeOf(building);
            if ((type->flags & type_flag::kPeopleInside) == 0)
                return true;
            if (arrive == 0 && building->occupants >= type->capacity)
                return false;
            ++building->occupants;
            return true;
        }
    }

    // Moves the actor (or, for a person with flag kAwayByCar, the vehicle heading for them) into the target building. From
    // another building it leaves that one first; from outside it must stand on a building, which becomes its
    // destination. Returns 1 when it is in (or was already), 0 when it cannot go in yet.
    int EvActor_MoveTo(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, GuestPtr<ActorRef> target, int arrive)
    {
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        GuestPtr<MapPerson> mover = person;
        if ((person->flags & person_flag::kAwayByCar) != 0)
            mover = Map_FindVehicleOfDriver(city->map, static_cast<int16_t>(actor->person));
        if (!mover)
            return 0;
        const uint16_t to = target->object;
        if (mover->inside == to)
        {
            person->flags &= ~person_flag::kRuns;
            return 1;
        }
        if (mover->inside != kNoObject)
        {
            if (!mayEnter(city, actor, person, to, arrive))
                return 0;
            int32_t unused = 0;
            leaveBuilding(city, mover, unused);
        }
        else
        {
            const GuestPtr<MapObject> on = Map_FindPersonObjectOnTile(city->map, mover->index, tileOf(mover));
            if (!on)
                return 0;
            if (on->id == to)
                return 1;
            if (!mayEnter(city, actor, person, to, arrive))
                return 0;
            mover->destination = on->id;
        }
        mover->inside = target->object;
        person->flags &= ~person_flag::kRuns;
        mover->cooldown = 12;
        return 1;
    }

    // The actor walks about town, from shop to shop. In the first minute of the day the person takes the weather flag. Outside or at
    // home, the person goes into a shop away from them: tile lists from a random one on (64 tries), the first shop (type flag kPeopleInside)
    // with a walkable entrance, not their home, that they are not within 5 tiles of; none found leaves them outside.
    void EvActor_Wander(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        port::GuestFrame<0xD0> frame;
        const GuestPtr<uint32_t> count = frame.local<uint32_t>(0xCC);
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        if (city->clock / 60 == 0)
            weatherFlag(city, person);
        if (person->inside != kNoObject && person->inside != person->home)
            return;
        int list = Random_TimerMix() & 0x3F;
        for (int tries = 0; tries < 64; ++tries)
        {
            const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, count);
            if (++list >= 64)
                list = 0;
            GuestPtr<uint16_t> item = items;
            for (uint32_t i = 0; i < *count; ++i, ++item)
            {
                const GuestPtr<MapObject> shop = Map_GetRecord(city->map, *item);
                if ((typeOf(shop)->flags & type_flag::kPeopleInside) == 0 || Map_TileIndexWalkable(city->map, shop->entranceTile) == 0 || shop->id == person->home)
                    continue;
                const GuestPtr<MapObject> at = Map_GetTileFirstObject(city->map, shop->entranceTile);
                const int size = typeOf(at)->size;
                const int x0 = xOf(at->tile), z0 = zOf(at->tile);
                const int z = rowAt(person->z);
                const int x = columnAt(person->x);
                if (x >= x0 - 5 && x < x0 + size + 5 && z >= z0 - 5 && z < z0 + size + 5)
                    continue;
                person->inside = at->id;
                person->cooldown = 12;
                return;
            }
        }
        person->inside = kNoObject;
    }

    // The actor speaks to the player; 1 when the talk started, 0 while something else holds the pad. An actor without a person (kNoPerson)
    // is on the phone (talk_origin::kPhoneCall), any other talks where they are, at the building under them (kEventActor; none, no
    // talk).
    int EvActor_StartTalk(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        if (globals::padFocusOwner != 0)
            return 0;
        if (actor->person == kNoPerson)
            return CityScene_StartTalk(city, 1, actor->family, actor->member, talk_origin::kPhoneCall);
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        const GuestPtr<MapObject> object = Map_FindPersonObjectOnTile(city->map, person->index, tileOf(person));
        if (!object)
            return 0;
        return CityScene_StartTalk(city, 0, object->id, person->index, talk_origin::kEventActor);
    }

    // The same inside a building with others there: the talk starts at the building of the second ActorRef, and the first is the one
    // who speaks.
    int EvActor_StartTalkAtBuilding(GuestPtr<CityScene> city, GuestPtr<ActorRef> speaker, GuestPtr<ActorRef> at)
    {
        if (globals::padFocusOwner != 0)
            return 0;
        if (CityScene_StartTalk(city, 0, at->object, kNoPerson, talk_origin::kCursor) == 0)
            return 0;
        CityScene_TalkSelectPerson(city, speaker->family, speaker->member);
        return 1;
    }

    // ---- the party popup

    void PartyPopup_Draw(GuestPtr<PartyPopup> popup, int pass)
    {
        if (pass == 2)
            Frame_Draw(popup->frame);
    }

    // Shows notice kLastDay and closes on Cross (0x40).
    void PartyPopup_Update(GuestPtr<PartyPopup>, GuestPtr<CityScene> city)
    {
        Notice_Show(city->notice, notice_text::kLastDay);
        if ((Pad_Pressed(pad_focus::kAfterTalk) & pad::kCross) != 0)
            CityScene_PopMode(city);
    }

    // The vtable steps down to the derived class's destructor state and back to the base class's; the GS is waited for
    // before the frame it may still draw is deleted.
    GuestPtr<PartyPopup> PartyPopup_dtor(GuestPtr<PartyPopup> popup, int16_t deleteFlag)
    {
        if (popup)
        {
            popup->vtable = globals::kPartyPopupVtable;
            sdk::sceGsSyncPath(0, 0);
            if (popup->frame)
            {
                Frame_DeletingDtor(popup->frame, 1);
                popup->frame = null;
            }
            popup->vtable = globals::kPartyPopupBaseVtable;
            if (0 < deleteFlag)
                sdk::operator_delete(popup);
        }
        return popup;
    }

    PORT_FN(EventMgr_ctor);
    PORT_FN(EventMgr_FindType);
    PORT_FN(EventMgr_RequeueFirst);
    PORT_FN(EventMgr_dtor);
    PORT_FN(StaticInit_EventTypeIds);
    PORT_FN(Event_CountActive);
    PORT_FN(Event_AddClaims);
    PORT_FN(Event_RemoveClaims);
    PORT_FN(Event_DropRemovedClaims);
    PORT_FN(Event_CallAnswer);
    PORT_FN(Event_CallText);
    PORT_FN(Event_CallHandlerSlot);
    PORT_FN(Event_LoadState);
    PORT_FN(Event_SaveState);
    PORT_FN(Event_Abort);
    PORT_FN(Event_Finish);
    PORT_FN(Event_TryStart);
    PORT_FN(Event_StartFromScript);
    PORT_FN(Event_Trigger);
    PORT_FN(Event_CheckCondition);
    PORT_FN(Event_Update);
    PORT_FN(Event_InitForCity);
    PORT_FN(Event_LoadTypes);
    PORT_FN(Event_FormatText);
    PORT_FN(Event_FindForFamily);
    PORT_FN(EventQueue_InsertByPriority);
    PORT_FN(EventQueue_RemoveAt);
    PORT_FN(EventList_MoveAll);
    PORT_FN(EventList_MoveDue);
    PORT_FN(EventList_MoveDueLevel);
    PORT_FN(EventList_MoveInRank);
    PORT_FN(EventList_MoveInRankLevel);
    PORT_FN(EventList_MoveOutOfRank);
    PORT_FN(EventList_MoveByMask);
    PORT_FN(EventData_DataSize);
    PORT_FN(TalkEventData_DataSize);
    PORT_FN(EvActor_StopFollowing);
    PORT_FN(EvActor_FollowPlayer);
    PORT_FN(EvActor_Follow);
    PORT_FN(EvActor_Stand);
    PORT_FN(EvActor_Phone);
    PORT_FN(EvActor_FindShop);
    PORT_FN(EvActor_MoveTo);
    PORT_FN(EvActor_Wander);
    PORT_FN(EvActor_StartTalk);
    PORT_FN(EvActor_StartTalkAtBuilding);
    PORT_FN(PartyPopup_Draw);
    PORT_FN(PartyPopup_Update);
    PORT_FN(PartyPopup_dtor);
}
