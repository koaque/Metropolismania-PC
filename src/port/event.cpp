// City events: the event types (EVENT.BIN), the event manager's talk slots and its waiting queue, the conditions an event
// starts under, the actors, and the dispatch to the handler slots of each kind (table 0x1AF0D0; event_kinds.cpp).

#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <cstddef>

namespace mm
{
    // ---- the event manager

    namespace
    {
        // A new event object of the base class (vtable 0x1BD908), its data from +8 cleared to the size its class reports.
        // Returns the object (0 when the allocation failed, nothing is done then).
        uint32_t newEventObject(uint32_t size, bool derived)
        {
            const uint32_t object = sdk::operator_new(size);
            if (object == 0u)
                return 0u;
            port::store<uint32_t>(object, globals::kTalkEventBaseVtable);
            port::store<uint8_t>(object + 8u, 0);
            port::store<uint8_t>(object + 9u, 0);
            const uint32_t dataSize = port::callGuest<uint32_t>(port::load<uint32_t>(port::load<uint32_t>(object) + 8u), object);
            sdk::memset(object + 8u, 0, static_cast<int>(dataSize));
            if (derived)
            {
                // The talk event the script works with: the derived class (vtable 0x1BD8F8) with 0x60 more bytes cleared.
                port::store<uint32_t>(object, globals::kTalkEventVtable);
                sdk::memset(object + 0x24u, 0, 0x60);
            }
            return object;
        }
    }

    // Clears the five event slots, creates the two talk events and the extra event object, and (from stage 0 on) moves the
    // events the stage allows from the queue's level 6 to level 5.
    GuestPtr<EventMgr> EventMgr_ctor(GuestPtr<EventMgr> events)
    {
        const uint32_t manager = events.address;
        port::store<uint16_t>(manager, 0x5A0);
        port::store<uint8_t>(manager + 2u, 0);
        for (uint32_t slot = manager + 4u; slot != manager + 0xA4u; slot += 0x20u)
        {
            port::store<uint8_t>(slot, 0);
            port::store<uint8_t>(slot + 1u, 0);
            for (const uint32_t half : {4u, 6u, 8u, 0xAu})
                port::store<uint16_t>(slot + half, 0);
            for (uint32_t at = slot + 0xCu; at != slot + 0x20u; at += 4u)
            {
                port::store<uint16_t>(at, 0);
                port::store<uint16_t>(at + 2u, 0);
            }
        }
        events->talks[0] = GuestPtr<EventData>{newEventObject(0x84u, true)};
        events->talks[1] = GuestPtr<EventData>{newEventObject(0x24u, false)};
        events->talks[2] = GuestPtr<EventData>{newEventObject(0x24u, false)};
        globals::eventTypesCopy.set(globals::eventTypes.get());
        const int32_t stage = globals::stageState()->stage;
        if (stage >= 0)
        {
            if (stage == 0)
                EventList_MoveAll(globals::eventQueue(), 7, 6);
            // The test for the move: the event table, then a mask with the bit of the stage (7 at most). The original
            // keeps it in eight bytes of its frame.
            port::GuestLocal<uint64_t> context;
            const GuestPtr<EventTest> test{context.ptr().address};
            test->types = GuestPtr<EventType>{globals::eventTypes.get()};
            const int32_t shift = globals::stageState()->stage < 8 ? globals::stageState()->stage : 7;
            test->mask = static_cast<uint8_t>(1u << (shift & 0x1F));
            EventList_MoveByMask(globals::eventQueue(), 6, 5, test);
        }
        return events;
    }

    int EventMgr_FindType(GuestPtr<EventMgr>, int16_t id)
    {
        const GuestPtr<uint16_t> ids{globals::kEventTypeIds}, end = ids + globals::eventTypeCount.get();
        int position = 0;
        for (GuestPtr<uint16_t> entry = ids; entry < end; ++entry, ++position)
            if (*entry == static_cast<uint16_t>(id))
                return position;
        return position;
    }

    void EventMgr_RequeueFirst(GuestPtr<EventMgr> events)
    {
        const uint32_t slots = events.field(&EventMgr::slots).address;
        EventQueue_InsertByPriority(globals::eventQueue(), GuestPtr<EventQueueEntry>{slots}, 2, 0);
        sdk::memmove(slots, slots + 0x20u, 0x80);
        sdk::memset(slots + 0x80u, 0, 0x20);
    }

    // Returns every event to the queue's free level, queues the ones still in the manager's slots, frees the two talk
    // events and the third one's data (talks[2]).
    GuestPtr<EventMgr> EventMgr_dtor(GuestPtr<EventMgr> events, int16_t deleteFlag)
    {
        if (events)
        {
            const GuestPtr<EventQueue> queue = globals::eventQueue();
            for (int level = 5; level >= 0; --level)
                EventList_MoveAll(queue, level, 6);
            const uint32_t slotsEnd = events.address + 4u + 0xA0u;
            for (uint32_t slot = events.address + 4u; port::load<uint8_t>(slot) != 0 && slot < slotsEnd; slot += 0x20u)
                EventQueue_InsertByPriority(queue, GuestPtr<EventQueueEntry>{slot}, 6, 0);
            for (int i = 0; i < 2; ++i)
            {
                const uint32_t talkAt = port::guest(&events->talks[i]);
                const GuestPtr<EventData> talk{port::load<uint32_t>(talkAt)};
                if (talk->kind != 0)
                    EventQueue_InsertByPriority(queue, GuestPtr<uint8_t>::of(talk->kind).as<EventQueueEntry>(), 6, 0);
                sdk::operator_delete(port::load<uint32_t>(talkAt));
            }
            sdk::operator_delete(events->talks[2].address);
            if (0 < deleteFlag)
                sdk::operator_delete(events.address);
        }
        return events;
    }

    // ---- events

    // Static constructor: the event type id table's 256 two-byte elements (__construct_array in the original).
    void StaticInit_EventTypeIds()
    {
        for (uint32_t i = 0; i < 0x100; ++i)
            Pair_ctor(static_cast<int>(globals::kEventTypeIds + 2u * i));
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
    // now has id 0 (the removed one) drop it: meter 0, claim slot 0x18 (none), flags 8 and 0x40 cleared. Those already
    // at slot 0x18 are left.
    void Event_DropRemovedClaims(GuestPtr<CityScene> city)
    {
        port::GuestFrame<0x70> frame;
        const GuestPtr<uint32_t> count{frame.ptr().address + 0x6Cu};
        for (int list = 0; list < 80; ++list)
        {
            const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, count);
            const GuestPtr<uint16_t> end = items + static_cast<int32_t>(*count);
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
        // Event handlers: the table 0x1AF0D0 points at one EventHandler per handler id (EventType.handler, 0 = none).
        GuestPtr<EventHandler> eventHandler(uint32_t id)
        {
            return GuestPtr<EventHandler>{port::load<uint32_t>(globals::kEventHandlers + 4u * id)};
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
        const uint32_t cell = port::guest(&events->talks[index]);
        const GuestPtr<EventType> row = globals::eventType(GuestPtr<EventData>{port::load<uint32_t>(cell)}->kind);
        const uint32_t claimList = row->claimList;
        if (claimList != 0)
        {
            port::setGuestV0(static_cast<int32_t>(claimList));
            Event_AddClaims(static_cast<int>(claimList) - 1);
        }
        GuestPtr<EventData>{port::load<uint32_t>(cell)}->var = 1;
        const uint32_t id = row->handler;
        if (id != 0)
        {
            const uint32_t slot = eventHandler(id)->start;
            if (slot != 0)
                return port::callGuest<int64_t>(slot, GuestPtr<EventData>{port::load<uint32_t>(cell)}, city, arg);
        }
        return port::guestV0Wide();
    }

    namespace
    {
        // The running event's size (vtable +8) of its handler class, for clearing it.
        int eventSize(uint32_t talk) { return port::callGuest<int>(port::load<uint32_t>(port::load<uint32_t>(talk) + 8u), talk); }
    }

    // The event queue, its object (0x224 bytes), the manager (0xA4 bytes) and the two running events' data go to the
    // memory card, or come back from it.
    void Event_LoadState(GuestPtr<EventMgr> events, GuestPtr<McManager> mc)
    {
        SaveFile_Read(mc, static_cast<int>(globals::kEventTypeIds), 0x200);
        SaveFile_Read(mc, static_cast<int>(globals::eventQueueObject.get()), 0x224);
        SaveFile_Read(mc, static_cast<int>(events.address), 0xA4);
        for (uint32_t i = 0; i < 2; ++i)
        {
            const uint32_t talk = events->talks[i].address;
            const int size = eventSize(talk);
            SaveFile_Read(mc, static_cast<int>(events->talks[i].address + 8u), size);
        }
    }

    void Event_SaveState(GuestPtr<EventMgr> events, GuestPtr<McManager> mc)
    {
        SaveFile_Write(mc, static_cast<int>(globals::kEventTypeIds), 0x200);
        SaveFile_Write(mc, static_cast<int>(globals::eventQueueObject.get()), 0x224);
        SaveFile_Write(mc, static_cast<int>(events.address), 0xA4);
        for (uint32_t i = 0; i < 2; ++i)
        {
            const uint32_t talk = events->talks[i].address;
            const int size = eventSize(talk);
            SaveFile_Write(mc, static_cast<int>(events->talks[i].address + 8u), size);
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
        void returnEvent(uint32_t cell, uint32_t level)
        {
            EventQueue_InsertByPriority(globals::eventQueue(), GuestPtr<uint8_t>::of(GuestPtr<EventData>{port::load<uint32_t>(cell)}->kind).as<EventQueueEntry>(),
                                        static_cast<int>(level), 0);
            const uint32_t talk = port::load<uint32_t>(cell);
            sdk::memset(talk + 8u, 0, eventSize(talk));
        }
    }

    // The talk event in slot `index` is cut short: its handler ends it, and it goes back to the waiting queue (level 3
    // for a type with level 4) as it was.
    void Event_Abort(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, int index)
    {
        const uint32_t cell = port::guest(&events->talks[index]);
        const GuestPtr<EventData> talk{port::load<uint32_t>(cell)};
        const GuestPtr<EventType> row = globals::eventType(talk->kind);
        endEventHandler(row, talk, city);
        uint32_t level = row->level;
        if (level == 4)
            level = 3;
        returnEvent(cell, level);
    }

    // The talk event in slot `index` finishes. Its type's wait goes into its days and says where it queues next: above
    // 0 level 4, 0 its own level (3 for a type with level 4), -1 level 6, -2 level 7, any other value leaves the level
    // register as the caller had it.
    void Event_Finish(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, int index)
    {
        const uint32_t cell = port::guest(&events->talks[index]);
        const GuestPtr<EventData> talk{port::load<uint32_t>(cell)};
        const GuestPtr<EventType> row = globals::eventType(talk->kind);
        endEventHandler(row, talk, city);
        const int8_t next = row->wait;
        GuestPtr<EventData>{port::load<uint32_t>(cell)}->days = next;
        uint32_t level = static_cast<uint32_t>(port::guestS1());
        if (next > 0)
            level = 4;
        else if (next == 0)
        {
            level = row->level;
            if (level == 4)
                level = 3;
        }
        else if (next == -1)
            level = 6;
        else if (next == -2)
            level = 7;
        returnEvent(cell, level);
    }

    namespace
    {
        // The queue's buckets (EventQueue): bucket k runs from entry starts[k] up to the start of k + 1. Each bucket is
        // kept in the order of the types' priorities (EventType.priority), lowest first. The code walks the entries by
        // address, as the original does.
        uint32_t entryAt(GuestPtr<EventQueue> queue, int32_t index) { return (GuestPtr<EventQueueEntry>::of(queue->entries[0]) + index).address; }

        uint32_t bucketBegin(GuestPtr<EventQueue> queue, int bucket) { return entryAt(queue, queue->starts[bucket]); }

        // A queued event's entry (type, wait counter) becomes the running event `talk`: its type, the type's days,
        // var 0, the Update slot of its handler and, for a person, the first actor (person index, home, family,
        // member).
        void fillEvent(GuestPtr<EventData> talk, uint32_t entry, GuestPtr<MapPerson> person)
        {
            const uint8_t type = port::load<uint8_t>(entry);
            const GuestPtr<EventType> row = globals::eventType(type);
            talk->kind = type;
            talk->days = row->days;
            talk->var = 0;
            const uint32_t id = row->handler;
            talk->update = id == 0 ? 0u : eventHandler(id)->update;
            if (person)
            {
                talk->actor.person = person->index;
                talk->actor.object = person->home;
                talk->actor.family = person->family;
                talk->actor.member = person->member;
            }
        }
    }

    // With no event running in the first talk slot, the first event waiting at level 3 whose condition holds for the
    // person starts there; one that starts at level 3 also adds its claims and runs its Start slot. The result is
    // the running event's type.
    uint8_t Event_TryStart(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        if (events->talks[0]->kind == 0)
        {
            const GuestPtr<EventQueue> queue = globals::eventQueue();
            const uint32_t end = bucketBegin(queue, 4);
            for (uint32_t entry = bucketBegin(queue, 3); entry < end; entry += 2u)
            {
                if (Event_CheckCondition(events, city, GuestPtr<uint8_t>{entry}, person) == 0)
                    continue;
                fillEvent(events->talks[0], entry, person);
                EventQueue_RemoveAt(queue, 3, GuestPtr<EventQueueEntry>{entry});
                const GuestPtr<EventData> talk{events->talks[0].address};
                const GuestPtr<EventType> row = globals::eventType(talk->kind);
                if (row->level == 3)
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

    namespace
    {
        GuestPtr<EventQueueEntry> queueEntry(uint32_t address) { return GuestPtr<EventQueueEntry>{address}; }
    }

    // A talk script starts an event for the person: with fewer than five events running and none of them waiting on the
    // person's character type (the type's charTypes[0]), the first event waiting at level 2 whose condition holds
    // takes the first running slot (the others move up), with the person as actor A and the actor of the third talk event (talks[2]) as B.
    int Event_StartFromScript(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        const GuestPtr<EventSlot> slots = events.field(&EventMgr::slots), slotsEnd = slots + 5;
        int running = 0;
        for (GuestPtr<EventSlot> slot = slots; slot->kind != 0 && slot < slotsEnd; ++slot)
            ++running;
        if (running >= 5)
            return 0;
        const uint32_t types = globals::eventTypes.get();
        for (GuestPtr<EventSlot> slot = slots; slot->kind != 0 && slot < slotsEnd; ++slot)
            if (person->charType == (GuestPtr<EventType>{types} + slot->kind)->charTypes[0])
                return 0;
        const GuestPtr<EventQueue> queue = globals::eventQueue();
        uint32_t entry = bucketBegin(queue, 2);
        const uint32_t end = bucketBegin(queue, 3);
        if (entry == end)
            return 0;
        do
        {
            if (Event_CheckCondition(events, city, GuestPtr<uint8_t>{entry}, person) != 0)
            {
                sdk::memmove((slots + 1).address, slots.address, 0x80);
                sdk::memset(slots.address, 0, 0x20);
                queueEntry(entry)->wait = 3;
                events->slots[0].kind = queueEntry(entry)->type;
                events->slots[0].stage = queueEntry(entry)->wait;
                events->slots[0].familyA = person->family;
                events->slots[0].memberA = person->member;
                const GuestPtr<EventData> other = events->talks[2];
                events->slots[0].familyB = other->actor.family;
                events->slots[0].memberB = other->actor.member;
                const uint32_t talk = events->talks[2].address;
                sdk::memset(talk + 8u, 0, eventSize(talk));
                EventQueue_RemoveAt(queue, 2, GuestPtr<EventQueueEntry>{entry});
                return 1;
            }
            entry += 2u;
        } while (entry != end);
        return 0;
    }

    namespace
    {
        GuestPtr<EventType> eventRecord(uint32_t types, uint8_t type) { return GuestPtr<EventType>{types} + type; }

        int8_t priority(uint32_t types, uint8_t type) { return eventRecord(types, type)->priority; }
    }

    // An event id (the position in the event list of the loaded EVENT.BIN) is triggered from outside (a script, a talk):
    // the waiting entries of that id in bucket 5 are tried; the first whose condition holds takes the talk slot (1 for
    // id 6, else 0) when that is free or its event has a higher priority value (it is aborted for slot 1, else finished
    // first), runs its Start slot and the call returns 1.
    int Event_Trigger(GuestPtr<EventMgr> events, int16_t id, GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        const uint32_t index = static_cast<uint8_t>(id) == 6 ? 1u : 0u;
        uint32_t position = 0;
        const GuestPtr<uint16_t> list{globals::kEventTypeIds}, listEnd = list + globals::eventTypeCount.get();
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
        const GuestPtr<EventQueue> queue = globals::eventQueue();
        uint32_t entry = bucketBegin(queue, 5);
        const uint32_t end = bucketBegin(queue, 6);
        if (!(entry < end))
            return 0;
        const uint32_t cell = port::guest(&events->talks[index]);
        do
        {
            if (port::load<uint8_t>(entry) == position && Event_CheckCondition(events, city, GuestPtr<uint8_t>{entry}, person) != 0)
            {
                const uint8_t running = GuestPtr<EventData>{port::load<uint32_t>(cell)}->kind;
                bool start = true;
                if (running != 0)
                {
                    const uint32_t types = globals::eventTypes.get();
                    const int8_t newPriority = (GuestPtr<EventType>{types} + port::load<uint8_t>(entry))->priority;
                    const int8_t oldPriority = (GuestPtr<EventType>{types} + running)->priority;
                    if (newPriority < oldPriority)
                    {
                        if (index == 1)
                            Event_Abort(events, city, 1);
                        else
                            Event_Finish(events, city, static_cast<int>(index));
                        if (port::load<uint8_t>(entry) != position)
                            entry += 2u;
                    }
                    else
                        start = false;
                }
                if (start)
                {
                    fillEvent(GuestPtr<EventData>{port::load<uint32_t>(cell)}, entry, person);
                    EventQueue_RemoveAt(queue, 5, GuestPtr<EventQueueEntry>{entry});
                    const GuestPtr<EventType> row = globals::eventType(GuestPtr<EventData>{port::load<uint32_t>(cell)}->kind);
                    const uint32_t claimList = row->claimList;
                    if (claimList != 0)
                        Event_AddClaims(static_cast<int>(claimList) - 1);
                    GuestPtr<EventData>{port::load<uint32_t>(cell)}->var = 1;
                    callHandler(row, &EventHandler::start, GuestPtr<EventData>{port::load<uint32_t>(cell)}, city, person.address);
                    return 1;
                }
            }
            entry += 2u;
        } while (entry < end);
        return 0;
    }

    // Whether the event type at `type` (a queue entry) may start now, for the person (null for a script-less start).
    // The checks, in order, all on the type's record (EventType):
    //   the start window against the minute counter (not for the levels 1 and 5), the population, the laptop modules,
    //   and for a person: the character types (one for level 2, else four), the gender, the friendship band, the claim
    //   meter of the home, the home types, and where the person stands (place: 1 in its home, 2 in its
    //   target, 3 away from the building it is between, 4 outside its home at least 8 from its middle), then the
    //   score tiers and the approval tier, and finally the handler's own Check slot (the handler of level 2 and of
    //   types of group 6 pass the actor of the talk event 2 or 1, else the first).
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
        if (city->map->population < static_cast<int32_t>(row->population))
            return 0;
        const uint32_t modules = row->modules;
        if (modules != (row->modules & Laptop_CountActive()))
            return 0;
        if (person)
        {
            if (row->charTypes[0] != 0)
            {
                const uint32_t listed = level == 2 ? 1u : 4u;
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
            if (row->gender != 0 && static_cast<int32_t>(row->gender) != (static_cast<int16_t>(person->flags) & person_flag::kLook) + 1)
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
                const int tileX = sdk::fptosi(ps2f(64.0f) + ps2f(person->x));
                const int tileZ = sdk::fptosi(ps2f(64.0f) - ps2f(person->z));
                const GuestPtr<MapObject> here = Map_FindPersonObjectOnTile(city->map, person->index, static_cast<uint32_t>(tileX + (tileZ << 7)) & 0xFFFFu);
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
                    frame->middle.x = (fromInt(static_cast<int32_t>(tile & 0x7F)) - ps2f(64.0f)) + size / ps2f(2.0f);
                    frame->self.z = person->z;
                    frame->middle.z = (fromInt(0x80 - static_cast<int32_t>(tile >> 7)) - ps2f(64.0f)) - size / ps2f(2.0f);
                    vf(4) = load(frame.at(&Locals::self));
                    vf(5) = load(frame.at(&Locals::middle));
                    set(vf(6), sub(vf(5), vf(4)), XYZW);
                    set(vf(7), mul(vf(6), vf(6)), XYZ);
                    set(vf(8), add(vf(7), lane(vf(7), 2)), X);
                    q() = sqrtQ(x(vf(8)));
                    set(vf(9), add(vf(0), _mm_set1_ps(q())), XYZW);
                    store(frame.at(&Locals::distance), vf(9));
                    if (frame->distance.x < ps2f(8.0f))
                        return 0;
                    break;
                }
                default:
                    return 0;
                }
            }
        }
        if (row->prosperityTier != 0 && static_cast<int>(row->prosperityTier) - 1 != CityScene_ProsperityTier(city))
            return 0;
        if (row->conductTier != 0 && static_cast<int>(row->conductTier) - 1 != CityScene_ConductTier(city))
            return 0;
        if (row->approvalTier != 0 && static_cast<int>(row->approvalTier) - 1 != CityScene_ApprovalTier(city))
            return 0;
        const uint32_t handler = row->handler;
        if (handler == 0)
            return 1;
        const uint32_t which = level == 2 ? 2u : row->group == 6 ? 1u : 0u;
        const uint32_t check = eventHandler(handler)->check;
        if (check == 0)
            return 1;
        return port::callGuest<int64_t>(check, events->talks[which], city, person);
    }

    namespace
    {
        // The talk event `cell` takes the first waiting entry of bucket `bucket` whose condition holds (no person):
        // the entry leaves the bucket. Returns whether one did.
        bool startFromBucket(GuestPtr<EventMgr> events, GuestPtr<CityScene> city, uint32_t cell, int bucket)
        {
            const GuestPtr<EventQueue> queue = globals::eventQueue();
            const uint32_t end = bucketBegin(queue, bucket + 1);
            for (uint32_t entry = bucketBegin(queue, bucket); entry < end; entry += 2u)
            {
                if (Event_CheckCondition(events, city, GuestPtr<uint8_t>{entry}, GuestPtr<MapPerson>{0}) == 0)
                    continue;
                fillEvent(GuestPtr<EventData>{port::load<uint32_t>(cell)}, entry, GuestPtr<MapPerson>{0});
                EventQueue_RemoveAt(queue, bucket, GuestPtr<EventQueueEntry>{entry});
                return true;
            }
            return false;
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
        const GuestPtr<EventQueue> queue = globals::eventQueue();
        const uint32_t types = globals::eventTypes.get();
        const int32_t minute = city->clock / 60;
        const uint32_t counter = events->minute;
        if (static_cast<uint32_t>(minute) == counter)
            return;
        const uint32_t cellA = port::guest(&events->talks[0]), cellB = port::guest(&events->talks[1]);
        const auto talkKind = [&](uint32_t cell) { return GuestPtr<EventData>{port::load<uint32_t>(cell)}->kind; };
        port::GuestFrame<0x90> frame;
        const uint32_t ctx = frame.ptr().address;
        // The tests handed to the queue's moves, where the original kept them in its frame.
        const GuestPtr<EventTest> outOfRank{ctx + 0x60u}, inRankLevel{ctx + 0x68u}, inRank{ctx + 0x78u}, dueLevel{ctx + 0x80u},
            due{ctx + 0x8Cu};
        if (!((static_cast<uint32_t>(minute) & 0xFFFFu) < counter))
        {
            // The same day: the counter follows the clock; on the hour a second event may start.
            events->minute = static_cast<uint16_t>(minute);
            if (events->minute % 60 == 0 && talkKind(cellB) == 0)
            {
                const uint8_t running = talkKind(cellA);
                if (running == 0 || (GuestPtr<EventType>{types} + running)->group != 3)
                    startFromBucket(events, city, cellB, 0);
            }
        }
        else
        {
            events->minute = static_cast<uint16_t>(minute);
            const uint32_t rank = events->rank;
            if (static_cast<int32_t>(rank) < CityScene_PopulationRank(city))
            {
                events->rank = static_cast<uint8_t>(CityScene_PopulationRank(city));
                const auto mask = [&] { return static_cast<int32_t>(1u << ((events->rank - 1u) & 0x1Fu)); };
                outOfRank->types = GuestPtr<EventType>{types};
                outOfRank->ranks = mask();
                for (int bucket = 0; bucket < 4; ++bucket)
                    EventList_MoveOutOfRank(queue, bucket, 6, outOfRank);
                EventList_MoveOutOfRank(queue, 4, 6, outOfRank);
                for (int to = 0; to < 3; ++to)
                {
                    inRankLevel->types = GuestPtr<EventType>{types};
                    inRankLevel->ranks = mask();
                    inRankLevel->rankLevel = to;
                    EventList_MoveInRankLevel(queue, 5, to, inRankLevel);
                }
                inRank->types = GuestPtr<EventType>{types};
                inRank->ranks = mask();
                EventList_MoveInRank(queue, 5, 3, inRank);
            }
            // The entries waiting in bucket 4 count their wait down.
            for (uint32_t entry = bucketBegin(queue, 4); entry != bucketBegin(queue, 5); entry += 2u)
                queueEntry(entry)->wait = static_cast<int8_t>(queueEntry(entry)->wait - 1);
            for (int to = 0; to < 3; ++to)
            {
                dueLevel->types = GuestPtr<EventType>{globals::eventTypes.get()};
                dueLevel->level = to;
                EventList_MoveDueLevel(queue, 4, to, dueLevel);
            }
            due->types = GuestPtr<EventType>{globals::eventTypes.get()};
            EventList_MoveDue(queue, 4, 3, due);
            // The postponed events (the running list) count down and return to bucket 4 when they run out.
            const uint32_t slotsEnd = events.address + 4u + 0xA0u;
            for (uint32_t slot = events.address + 4u; port::load<uint8_t>(slot) != 0 && slot < slotsEnd;)
            {
                const GuestPtr<EventSlot> postponed{slot};
                const int8_t left = static_cast<int8_t>(postponed->stage - 1);
                postponed->stage = left;
                if (left > 0)
                {
                    slot += 0x20u;
                    continue;
                }
                postponed->stage = globals::eventType(postponed->kind)->wait;
                EventQueue_InsertByPriority(queue, GuestPtr<EventQueueEntry>{slot}, 4, 0);
                const uint32_t last = (events.field(&EventMgr::slots) + 4).address;
                if (slot < last)
                    sdk::memmove(slot, slot + 0x20u, (static_cast<int32_t>(last - slot) >> 5) << 5);
                sdk::memset(last, 0, 0x20);
            }
            // The second talk event: while it runs its days count down (and finish it at 0); when free, one may start.
            const GuestPtr<EventData> talkB{port::load<uint32_t>(cellB)};
            bool talkBDone = false;
            if (talkB->kind != 0)
            {
                const int8_t counted = talkB->days;
                if (counted > 0)
                {
                    talkB->days = static_cast<int8_t>(counted - 1);
                    if (!(static_cast<int8_t>(counted - 1) > 0))
                        Event_Finish(events, city, 1);
                }
                talkBDone = true;
            }
            if (!talkBDone)
            {
                const uint8_t running = talkKind(cellA);
                if (running == 0 || (GuestPtr<EventType>{types} + running)->group != 3)
                    startFromBucket(events, city, cellB, 0);
            }
            // The first talk event: while it runs the same countdown; when free, one from the next bucket, else a
            // postponed event with a timer of type level 4 takes it (the last in the list first).
            const GuestPtr<EventData> talkA{port::load<uint32_t>(cellA)};
            if (talkA->kind == 0)
            {
                if (!startFromBucket(events, city, cellA, 1))
                {
                    const GuestPtr<EventData> now{port::load<uint32_t>(cellA)};
                    if (now->kind == 0)
                    {
                        const uint32_t first = events.field(&EventMgr::slots).address;
                        for (uint32_t slot = (events.field(&EventMgr::slots) + 4).address; slot >= first; slot -= 0x20u)
                        {
                            const uint8_t kind = port::load<uint8_t>(slot);
                            if (kind == 0 || GuestPtr<EventSlot>{slot}->joined[4].family == 0)
                                continue;
                            const GuestPtr<EventType> row = GuestPtr<EventType>{types} + kind;
                            if (row->group != 4)
                                continue;
                            now->kind = kind;
                            now->days = row->days;
                            now->var = 0;
                            const uint32_t handler = row->handler;
                            now->update = handler == 0 ? 0u : eventHandler(handler)->update;
                            // The slot's persons and joined residents become the actors.
                            GuestPtr<ActorRef> actor{port::load<uint32_t>(cellA) + 0xCu};
                            for (GuestPtr<MemberId> from{slot + 4u}; from.address < slot + 0x20u; ++from, ++actor)
                            {
                                actor->family = from->family;
                                actor->member = from->member;
                                actor->person = kNoPerson;
                                actor->object = kNoObject;
                            }
                            const uint32_t last = (events.field(&EventMgr::slots) + 4).address;
                            if (slot < last)
                                sdk::memmove(slot, slot + 0x20u, (static_cast<int32_t>(last - slot) >> 5) << 5);
                            sdk::memset(last, 0, 0x20);
                            beginEvent(GuestPtr<EventType>{types} + talkKind(cellA), GuestPtr<EventData>{port::load<uint32_t>(cellA)}, city);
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
                    talkA->days = static_cast<int8_t>(counted - 1);
                    if (!(static_cast<int8_t>(counted - 1) > 0))
                        Event_Finish(events, city, 0);
                }
            }
        }
        // Each talk event: one that has not begun (var 0) begins at its start time; a running one on its last day
        // finishes at its finish time; otherwise its Update slot runs.
        for (uint32_t i = 0; i < 2; ++i)
        {
            const GuestPtr<EventData> talk{events->talks[i].address};
            if (talk->kind == 0)
                continue;
            const GuestPtr<EventType> row = GuestPtr<EventType>{types} + talk->kind;
            const uint32_t now = events->minute;
            if (talk->var == 0)
            {
                if (!(now < row->startFrom))
                    beginEvent(row, events->talks[i], city);
            }
            else if (talk->days == 1 && !(now < row->finishAt))
                Event_Finish(events, city, static_cast<int>(i));
            else if (const uint32_t update = talk->update)
                port::callGuest<void>(update, talk, city);
        }
    }

    // After a game is loaded the event lists are matched with the event table of this build: the ids saved with the game
    // (the list at 0x1C5790, one halfword per type record) against the table's. A type that was not in the saved list is
    // put in the waiting queue (by its rank and level) and every stored type number from it on goes up by one; a saved
    // type no longer in the table loses its running event or queue entry and the numbers above it go down. A changed
    // list is stored again; last, the running events get their Update slot back (and the first its claims).
    void Event_InitForCity(GuestPtr<EventMgr> events)
    {
        port::GuestFrame<0x90> frame;
        const GuestPtr<EventQueue> queue = globals::eventQueue();
        const uint32_t types = globals::eventTypes.get();
        const uint32_t tableEnd = types + 0x4Cu * static_cast<uint32_t>(globals::eventTypeCount.get());
        const auto talkAt = [&](uint32_t i) { return events->talks[i].address; };
        const auto queueStart = [&] { return bucketBegin(queue, 0); };
        const auto queueEnd = [&] { return bucketBegin(queue, 8); };
        const uint32_t slotsEnd = events.address + 4u + 0xA0u;
        uint32_t saved = globals::kEventTypeIds;
        GuestPtr<EventType> record{types};
        int32_t index = 0;
        bool changed = false;
        while (record.address < tableEnd)
        {
            const uint32_t current = record->id, old = port::load<uint16_t>(saved);
            if (old == current)
            {
                ++record;
                ++index;
                saved += 2u;
                continue;
            }
            if (old > current && current != 0)
            {
                // A type new to the saved game goes into the queue and the numbers from its index up shift.
                const uint32_t rank = events->rank;
                const uint32_t mask = rank == 0 ? 0u : 1u << ((rank - 1u) & 0x1Fu);
                const uint32_t rankMask = record->ranks;
                uint32_t level = 6;
                if ((rankMask & mask & 0xFFu) == 0)
                {
                    if ((mask & 0xFFu) < rankMask)
                        level = 5;
                }
                else
                {
                    level = record->level;
                    if (level == 4)
                        level = 3;
                }
                const GuestPtr<EventQueueEntry> entry{frame.ptr().address + 0x8Cu};
                entry->type = static_cast<uint8_t>(index);
                entry->wait = record->wait;
                EventQueue_InsertByPriority(queue, entry, static_cast<int>(level), 0);
                for (uint32_t i = 0; i < 2; ++i)
                {
                    const uint32_t talk = talkAt(i);
                    const uint32_t kind = GuestPtr<EventData>{talk}->kind;
                    if (kind != 0 && static_cast<int32_t>(kind) >= index)
                        GuestPtr<EventData>{talk}->kind = static_cast<uint8_t>(kind + 1);
                }
                for (uint32_t slot = events.address + 4u; port::load<uint8_t>(slot) != 0 && slot < slotsEnd; slot += 0x20u)
                    if (static_cast<int32_t>(port::load<uint8_t>(slot)) >= index)
                        port::store<uint8_t>(slot, static_cast<uint8_t>(port::load<uint8_t>(slot) + 1));
                for (uint32_t at = queueStart(), end = queueEnd(); at < end; at += 2u)
                    if (static_cast<int32_t>(port::load<uint8_t>(at)) >= index)
                        port::store<uint8_t>(at, static_cast<uint8_t>(port::load<uint8_t>(at) + 1));
                ++record;
                ++index;
                changed = true;
                continue;
            }
            // A saved type that is no longer in the table: its running event, postponed event or queue entry goes.
            const GuestPtr<EventData> talkA{talkAt(0)}, talkB{talkAt(1)};
            if (index == talkA->kind)
                sdk::memset(talkA.address + 8u, 0, eventSize(talkA.address));
            else if (index == talkB->kind)
                sdk::memset(talkB.address + 8u, 0, eventSize(talkB.address));
            else
            {
                bool removed = false;
                for (uint32_t slot = events.address + 4u; port::load<uint8_t>(slot) != 0 && slot < slotsEnd; slot += 0x20u)
                {
                    if (static_cast<int32_t>(port::load<uint8_t>(slot)) != index)
                        continue;
                    const uint32_t last = (events.field(&EventMgr::slots) + 4).address;
                    if (slot < last)
                        sdk::memmove(slot, slot + 0x20u, (static_cast<int32_t>(last - slot) >> 5) << 5);
                    sdk::memset(last, 0, 0x20);
                    removed = true;
                    break;
                }
                for (int bucket = 0; !removed && bucket < 8; ++bucket)
                {
                    const uint32_t end = bucketBegin(queue, bucket + 1);
                    for (uint32_t at = bucketBegin(queue, bucket); at < end; at += 2u)
                        if (static_cast<int32_t>(port::load<uint8_t>(at)) == index)
                        {
                            EventQueue_RemoveAt(queue, bucket, GuestPtr<EventQueueEntry>{at});
                            removed = true;
                            break;
                        }
                }
            }
            for (uint32_t i = 0; i < 2; ++i)
            {
                const uint32_t talk = talkAt(i);
                const uint32_t kind = GuestPtr<EventData>{talk}->kind;
                if (kind != 0 && index < static_cast<int32_t>(kind))
                    GuestPtr<EventData>{talk}->kind = static_cast<uint8_t>(kind - 1);
            }
            for (uint32_t slot = events.address + 4u; port::load<uint8_t>(slot) != 0 && slot < slotsEnd; slot += 0x20u)
                if (index < static_cast<int32_t>(port::load<uint8_t>(slot)))
                    port::store<uint8_t>(slot, static_cast<uint8_t>(port::load<uint8_t>(slot) - 1));
            for (uint32_t at = queueStart(), end = queueEnd(); at < end; at += 2u)
                if (index < static_cast<int32_t>(port::load<uint8_t>(at)))
                    port::store<uint8_t>(at, static_cast<uint8_t>(port::load<uint8_t>(at) - 1));
            saved += 2u;
            changed = true;
        }
        if (changed)
        {
            sdk::memset(globals::kEventTypeIds, 0, 0x100);
            uint32_t out = globals::kEventTypeIds;
            for (uint32_t at = types, end = types + 0x4Cu * static_cast<uint32_t>(globals::eventTypeCount.get()); at < end; at += 0x4Cu, out += 2u)
            {
                port::store<uint8_t>(out, GuestPtr<EventType>{at}->group);
                port::store<uint8_t>(out + 1u, GuestPtr<EventType>{at}->number);
            }
        }
        for (uint32_t i = 0; i < 2; ++i)
        {
            const uint32_t talk = talkAt(i);
            const uint32_t kind = GuestPtr<EventData>{talk}->kind;
            if (kind == 0)
                continue;
            const GuestPtr<EventType> row = globals::eventType(kind);
            const uint32_t handler = row->handler;
            GuestPtr<EventData>{talk}->update = handler == 0 ? 0u : eventHandler(handler)->update;
            if (i == 0 && GuestPtr<EventData>{talkAt(0)}->var != 0 && row->claimList != 0)
                Event_AddClaims(static_cast<int>(row->claimList) - 1);
        }
    }

    // Reads DATA\BIN\EVENT.BIN (0x4C-byte records) into a new array, keeps each type's id, creates the event queue and
    // queues every type after the first in bucket 6 by its priority, with its wait.
    void Event_LoadTypes()
    {
        port::GuestLocal<GameFile> file;
        File_ctor(file, 0);
        if (File_Open(file, GuestPtr<char>{globals::kPathEventBin}) >= 0)
        {
            const uint32_t size = static_cast<uint32_t>(File_Seek(file, 0, 2, 0));
            globals::eventTypeCount.set(static_cast<int32_t>(size / 0x4Cu));
            const uint32_t count = static_cast<uint32_t>(globals::eventTypeCount.get());
            globals::eventTypes.set(sdk::mw_NewArray(count * 0x4Cu));
            File_Seek(file, 0, 0, 0);
            File_Read(file, static_cast<int>(globals::eventTypes.get()), static_cast<int>(globals::eventTypeCount.get()), 0x4C, 0);
            File_Close(file);
            // Each type's id (group, number), into the id table.
            uint32_t out = globals::kEventTypeIds;
            const uint32_t end = globals::eventTypes.get() + static_cast<uint32_t>(globals::eventTypeCount.get()) * 0x4Cu;
            for (uint32_t record = globals::eventTypes.get(); record < end; record += 0x4Cu)
            {
                port::store<uint8_t>(out, GuestPtr<EventType>{record}->group);
                port::store<uint8_t>(out + 1u, GuestPtr<EventType>{record}->number);
                out += 2u;
            }
            uint32_t queue = sdk::operator_new(0x224u);
            if (queue != 0u)
            {
                for (uint32_t at = queue + 0x24u; at != queue + 0x224u; at += 2u)
                {
                    port::store<uint8_t>(at, 0);
                    port::store<uint8_t>(at + 1u, 0);
                }
                sdk::memset(queue, 0, 0x24);
            }
            globals::eventQueueObject.set(queue);
            port::GuestLocal<EventQueueEntry> entry;
            entry->type = 0;
            entry->wait = 0;
            const uint32_t stop = globals::eventTypes.get() + static_cast<uint32_t>(globals::eventTypeCount.get()) * 0x4Cu;
            for (uint32_t record = globals::eventTypes.get() + 0x4Cu; record < stop; record += 0x4Cu)
            {
                entry->type = static_cast<uint8_t>(entry->type + 1);
                entry->wait = GuestPtr<EventType>{record}->wait;
                EventQueue_InsertByPriority(globals::eventQueue(), entry, 6, 0);
            }
        }
        File_dtor(file, -1);
    }

    // The title text of an event slot: the event type's title, or with a second family in the slot (familyB) the title followed
    // by that member's name, cut to fit 24 characters and ended with a 0xC4 byte when it is cut. Built at 0x1C5990.
    GuestPtr<char> Event_FormatText(GuestPtr<EventMgr> events, int slot)
    {
        const GuestPtr<EventSlot> entry = GuestPtr<EventSlot>::of(events->slots[slot]);
        const uint32_t kind = entry->kind;
        const uint32_t familyB = entry->familyB;
        const uint32_t title = GuestPtr<char>::of(globals::eventType(kind)->name[0]).address;
        if (familyB == 0)
            return GuestPtr<char>{title};
        const GuestPtr<Family> family = Family_Get(static_cast<int>(familyB), 0);
        sdk::strcpy(globals::kEventTextBuffer, title);
        const uint32_t name = GuestPtr<char>::of(family->members[entry->memberB].surname[0]).address;
        const int length = sdk::strlen(globals::kEventTextBuffer);
        const int nameLength = sdk::strlen(name);
        if (static_cast<uint32_t>(length + nameLength) < 0x19u)
            sdk::strcpy(globals::kEventTextBuffer + static_cast<uint32_t>(length), name);
        else
        {
            sdk::memcpy(globals::kEventTextBuffer + static_cast<uint32_t>(length), name, 0x17 - length);
            port::store<uint8_t>(globals::kEventTextBuffer + 0x17u, 0xC4);
            port::store<uint8_t>(globals::kEventTextBuffer + 0x18u, 0);
        }
        return GuestPtr<char>{globals::kEventTextBuffer};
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
        const GuestPtr<EventSlot> entry = GuestPtr<EventSlot>::of(events->slots[choice]);
        const uint32_t member = familyMember.address;
        const uint32_t family = port::load<uint16_t>(member), index = port::load<uint16_t>(member + 2u);
        if (entry->familyB == family && entry->memberB == index)
            return 4;
        const GuestPtr<EventType> type = globals::eventType(entry->kind);
        if (type->charTypes[0] != 0)
        {
            const GuestPtr<Family> record = Family_Get(static_cast<int>(family), 0);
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
            const GuestPtr<MemberId> list = GuestPtr<MemberId>::of(entry->joined[k]);
            if (list->family == 0)
            {
                const uint32_t checkType = type->handler;
                const uint32_t descriptor = checkType != 0 ? eventHandler(checkType).address : 0u;
                const uint32_t check = descriptor != 0 ? GuestPtr<EventHandler>{descriptor}->answer : 0u;
                if (check == 0)
                {
                    list->family = static_cast<uint16_t>(family);
                    list->member = static_cast<uint16_t>(index);
                    return 2;
                }
                const GuestPtr<EventData> probe = events->talks[2];
                probe->actor.person = kNoPerson;
                probe->actor.object = kNoObject;
                probe->actor.family = entry->familyB;
                probe->actor.member = entry->memberB;
                frame->asked = *GuestPtr<ActorRef>{globals::kNoActor};
                frame->asked.family = static_cast<uint16_t>(family);
                frame->asked.member = static_cast<uint16_t>(index);
                const uint32_t function = eventHandler(type->handler)->answer;
                if (port::callGuest<int64_t>(function, probe, city, frame.at(&Locals::asked), 0) == 0)
                    result = 0;
                else
                {
                    list->family = port::load<uint16_t>(member);
                    list->member = port::load<uint16_t>(member + 2u);
                }
                const uint32_t after = events->talks[2].address;
                const int size = eventSize(after);
                sdk::memset(after + 8u, 0, size);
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
        const GuestPtr<EventQueueEntry> entries = GuestPtr<EventQueueEntry>::of(queue->entries[0]);
        const auto priority = [](uint8_t type) { return globals::eventType(type)->priority; };
        uint32_t slot = (entries + (queue->starts[bucket] + start)).address;
        const uint32_t end = (entries + queue->starts[bucket + 1]).address;
        const int8_t own = priority(entry->type);
        while (slot < end && priority(GuestPtr<EventQueueEntry>{slot}->type) < own)
            slot += 2u;
        const int bytes = static_cast<int32_t>((entries + queue->starts[8]).address - slot) / 2 * 2;
        sdk::memmove(slot + 2u, slot, bytes);
        GuestPtr<EventQueueEntry>{slot}->type = entry->type;
        GuestPtr<EventQueueEntry>{slot}->wait = entry->wait;
        for (int b = bucket + 1; b < 9; ++b)
            ++queue->starts[b];
    }

    // Removes the entry from the queue: the entries after it move up (the length rounded down to whole entries,
    // counted from the entry) and the starts of buckets `bucket` + 1 to 8 move back one (the last is the count).
    void EventQueue_RemoveAt(GuestPtr<EventQueue> queue, int bucket, GuestPtr<EventQueueEntry> entry)
    {
        const uint32_t end = (GuestPtr<EventQueueEntry>::of(queue->entries[0]) + queue->starts[8]).address;
        const int32_t bytes = static_cast<int32_t>(end - entry.address);
        sdk::memmove(entry.address, entry.address + 2u, (bytes / 2) * 2);
        for (int i = bucket + 1; i < 9; ++i)
            queue->starts[i] = queue->starts[i] - 1;
    }

    namespace
    {
        // Moves the entries of bucket `from` that pass the test (on the type's record and the wait counter) to
        // bucket `to`, each after the entries of lower priority there (the search goes on from the last place
        // taken), and shifts the buckets in between.
        template <typename Test>
        void moveEntries(GuestPtr<EventQueue> queue, int from, int to, uint32_t types, Test test)
        {
            const int32_t first = queue->starts[from];
            const int32_t count = queue->starts[from + 1] - first;
            uint32_t source = entryAt(queue, first);
            uint32_t place = bucketBegin(queue, to);
            uint32_t end = bucketBegin(queue, to + 1);
            const auto findPlace = [&](int8_t prio) {
                while (place < end && priority(types, queueEntry(place)->type) < prio)
                    place += 2u;
            };
            const auto entries = [](uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b) / 2; };
            int32_t moved = 0;
            if (from < to)
            {
                for (int32_t i = 0; i < count; ++i)
                {
                    const uint8_t type = queueEntry(source)->type;
                    const int8_t wait = queueEntry(source)->wait;
                    if (!test(eventRecord(types, type), wait))
                    {
                        source += 2u;
                        continue;
                    }
                    findPlace(priority(types, type));
                    sdk::memmove(source, source + 2u, 2 * (entries(place, source) - 1));
                    queueEntry(place - 2u)->type = type;
                    queueEntry(place - 2u)->wait = wait;
                    ++moved;
                }
                for (int bucket = from + 1; bucket <= to; ++bucket)
                    queue->starts[bucket] = queue->starts[bucket] - moved;
                return;
            }
            for (int32_t i = 0; i < count; ++i, source += 2u)
            {
                const uint8_t type = queueEntry(source)->type;
                const int8_t wait = queueEntry(source)->wait;
                if (!test(eventRecord(types, type), wait))
                    continue;
                findPlace(priority(types, type));
                sdk::memmove(place + 2u, place, 2 * entries(source, place));
                queueEntry(place)->type = type;
                queueEntry(place)->wait = wait;
                place += 2u;
                end += 2u;
                ++moved;
            }
            for (int bucket = to + 1; bucket <= from; ++bucket)
                queue->starts[bucket] = queue->starts[bucket] + moved;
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
        moveEntries(queue, from, to, test->types.address, [](GuestPtr<EventType>, int8_t wait) { return wait <= 0; });
    }

    // Entries whose wait ran out and whose type's level is the test's.
    void EventList_MoveDueLevel(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventTest> test)
    {
        const uint32_t level = static_cast<uint32_t>(test->level);
        moveEntries(queue, from, to, test->types.address,
                    [level](GuestPtr<EventType> record, int8_t wait) { return wait <= 0 && record->level == level; });
    }

    // Entries whose type runs at the test's rank (its ranks share a bit with it).
    void EventList_MoveInRank(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventTest> test)
    {
        const uint32_t rank = static_cast<uint32_t>(test->ranks);
        moveEntries(queue, from, to, test->types.address,
                    [rank](GuestPtr<EventType> record, int8_t) { return (rank & record->ranks) != 0; });
    }

    // The same rank test, and the type's level equal to the test's.
    void EventList_MoveInRankLevel(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventTest> test)
    {
        const uint32_t rank = static_cast<uint32_t>(test->ranks), level = static_cast<uint32_t>(test->rankLevel);
        moveEntries(queue, from, to, test->types.address, [rank, level](GuestPtr<EventType> record, int8_t) {
            return (rank & record->ranks) != 0 && record->level == level;
        });
    }

    // Entries whose type does not run at the test's rank.
    void EventList_MoveOutOfRank(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventTest> test)
    {
        const uint32_t rank = static_cast<uint32_t>(test->ranks);
        moveEntries(queue, from, to, test->types.address,
                    [rank](GuestPtr<EventType> record, int8_t) { return (rank & record->ranks) == 0; });
    }

    // Entries whose type's mask shares a bit with the test's.
    void EventList_MoveByMask(GuestPtr<EventQueue> queue, int from, int to, GuestPtr<EventTest> test)
    {
        const uint32_t mask = test->mask;
        moveEntries(queue, from, to, test->types.address,
                    [mask](GuestPtr<EventType> record, int8_t) { return (mask & record->mask) != 0; });
    }

    // The data size of the event handler classes (vtable slot).
    int EventData_DataSize() { return 0x1C; }

    int TalkEventData_DataSize() { return 0x7C; }

    // ---- the actors

    // The actor's person stops following anyone.
    void EvActor_StopFollowing(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        if (actor->person == kNoPerson)
            return;
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        if ((person->flags & person_flag::kHeldByEvent) == 0)
            return;
        person->flags &= ~person_flag::kHeldByEvent;
        person->flags &= ~person_flag::kRuns;
        person->follow = kNoPerson;
    }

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

        // A person who starts following someone takes flag 0x40 in rain and snow (weather 2 and 3) and loses it
        // otherwise.
        void weatherFlag(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
        {
            if (city->weatherToday == weather::kRain || city->weatherToday == weather::kSnow)
                person->flags |= person_flag::kUmbrella;
            else
                person->flags &= ~person_flag::kUmbrella;
        }
    }

    // The actor's person leaves any building and waits (flag 0x20, following nobody). The result is v0 as the
    // original leaves it: the building record when they were inside one, else v0 as it came in.
    int EvActor_Detach(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        int32_t v0 = port::guestV0();
        if (actor->person == kNoPerson)
            return v0;
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        if ((person->flags & person_flag::kAwayByCar) != 0)
            return v0;
        leaveBuilding(city, person, v0);
        person->flags |= person_flag::kHeldByEvent;
        person->follow = kNoPerson;
        weatherFlag(city, person);
        return v0;
    }

    // The same, following the target actor's person.
    int EvActor_Follow(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, GuestPtr<ActorRef> target)
    {
        int32_t v0 = port::guestV0();
        if (actor->person == kNoPerson || target->person == kNoPerson)
            return v0;
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        if ((person->flags & person_flag::kAwayByCar) != 0)
            return v0;
        leaveBuilding(city, person, v0);
        person->flags |= person_flag::kHeldByEvent;
        person->follow = target->person;
        weatherFlag(city, person);
        return v0;
    }

    // The actor's person leaves any building and is free again (flags 0x80 and 0x100 cleared).
    void EvActor_Release(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        if ((person->flags & person_flag::kAwayByCar) != 0)
            return;
        int32_t v0 = 0;
        leaveBuilding(city, person, v0);
        person->flags &= ~(person_flag::kRuns | person_flag::kWalking);
    }

    // Phones the player for the actor (mm_PhoneCall_Post), unless their person stands on no building of theirs
    // (then 0). Actors without a person always call.
    int EvActor_Notify(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        if (actor->person != kNoPerson)
        {
            const GuestPtr<CityMap> map = city->map;
            const GuestPtr<MapPerson> person = map->people + actor->person;
            const int z = sdk::fptosi(ps2f(64.0f) - ps2f(person->z));
            const int x = sdk::fptosi(ps2f(64.0f) + ps2f(person->x));
            const uint32_t tile = (static_cast<uint32_t>(x) + (static_cast<uint32_t>(z) << 7)) & 0xFFFFu;
            if (!Map_FindPersonObjectOnTile(map, person->index, tile))
                return 0;
        }
        return PhoneCall_Post(city->phoneCalls, actor->person, actor->family, actor->member, 0);
    }

    // Whether there is a shop (type flag 0x40) with a walkable entrance, other than the person's home, that the
    // person is not within 5 tiles of (the shop at the entrance tile, its footprint widened by 5).
    int EvActor_FindShop(GuestPtr<CityScene> city, GuestPtr<MapPerson> person)
    {
        port::GuestFrame<0xC0> frame;
        const GuestPtr<uint32_t> count{frame.ptr().address + 0xBCu};
        for (int list = 0; list < 80; ++list)
        {
            const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, count);
            const GuestPtr<uint16_t> end = items + static_cast<int32_t>(*count);
            for (GuestPtr<uint16_t> item = items; item < end; ++item)
            {
                const GuestPtr<MapObject> shop = Map_GetRecord(city->map, *item);
                if ((typeOf(shop)->flags & type_flag::kPeopleInside) == 0 || Map_TileIndexWalkable(city->map, shop->entranceTile) == 0 || shop->id == person->home)
                    continue;
                const GuestPtr<MapObject> at = Map_GetTileFirstObject(city->map, shop->entranceTile);
                const int size = typeOf(at)->size;
                const int x0 = xOf(at->tile), z0 = zOf(at->tile);
                const int z = sdk::fptosi(ps2f(64.0f) - ps2f(person->z));
                const int x = sdk::fptosi(ps2f(64.0f) + ps2f(person->x));
                if (!(x >= x0 - 5 && x < x0 + size + 5 && z >= z0 - 5 && z < z0 + size + 5))
                    return 1;
            }
        }
        return 0;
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

        // Whether the actor may go into building `to`: always into the event's own building, the person's target or
        // a building that does not count its people (type flag 0x40); otherwise as one more occupant when it must
        // arrive or there is room (the type's capacity).
        bool mayEnter(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor, GuestPtr<MapPerson> person, uint16_t to, int arrive)
        {
            if (to == actor->object || to == person->target)
                return true;
            const GuestPtr<MapObject> building = Map_GetRecord(city->map, to);
            const GuestPtr<BuildingType> type = typeOf(building);
            if ((type->flags & type_flag::kPeopleInside) == 0)
                return true;
            if (arrive == 0 && !(building->occupants < type->capacity))
                return false;
            building->occupants = static_cast<uint8_t>(building->occupants + 1);
            return true;
        }
    }

    // Moves the actor (or, for a person with flag 4, the vehicle heading for them) into the target building. From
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

    // In the first minute of the day the person takes the weather flag. Outside or at home, the person goes into
    // a shop away from them: tile lists from a random one on (64 tries), the first shop (type flag 0x40) with a
    // walkable entrance, not their home, that they are not within 5 tiles of; none found leaves them outside.
    void EvActor_Wander(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        port::GuestFrame<0xD0> frame;
        const GuestPtr<uint32_t> count{frame.ptr().address + 0xCCu};
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        if (city->clock / 60 == 0)
            weatherFlag(city, person);
        if (person->inside != kNoObject && person->inside != person->home)
            return;
        int list = Random_TimerMix() & 0x3F;
        for (int tries = 0; tries < 0x40; ++tries)
        {
            const GuestPtr<uint16_t> items = Map_GetTileList(city->map, list, count);
            if (++list >= 0x40)
                list = 0;
            GuestPtr<uint16_t> item = items;
            for (uint32_t i = 0; i < *count; ++i, ++item)
            {
                const GuestPtr<MapObject> shop = Map_GetRecord(city->map, *item);
                if ((typeOf(shop)->flags & type_flag::kPeopleInside) == 0 || Map_TileIndexWalkable(city->map, shop->entranceTile) == 0 || shop->id == person->home)
                    continue;
                const GuestPtr<MapObject> at = Map_GetTileFirstObject(city->map, shop->entranceTile);
                const int size = typeOf(at)->size;
                const int x0 = at->tile % 128, z0 = at->tile / 128;
                const int z = sdk::fptosi(ps2f(64.0f) - ps2f(person->z));
                const int x = sdk::fptosi(ps2f(64.0f) + ps2f(person->x));
                if (x >= x0 - 5 && x < x0 + size + 5 && z >= z0 - 5 && z < z0 + size + 5)
                    continue;
                person->inside = at->id;
                person->cooldown = 12;
                return;
            }
        }
        person->inside = kNoObject;
    }

    // An event actor pointed at with the cursor: with the pad focus held elsewhere nothing happens (0). An actor that is a family
    // member (person 6000) starts a family talk (argument 3). Any other actor has the building under its person found on the map
    // by the person's tile; a talk with that building and person starts (mm_CityScene_StartTalk, argument 2), and with none nothing
    // starts. The result is the talk's.
    int EvActor_PointCursor(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        if (globals::padFocusOwner.get() != 0)
            return 0;
        if (actor->person == kNoPerson)
            return CityScene_StartTalk(city, 1, actor->family, actor->member, 3);
        const GuestPtr<MapPerson> person = city->map->people + actor->person;
        const int z = sdk::fptosi(ps2f(64.0f) - person->z);
        const int x = sdk::fptosi(ps2f(64.0f) + person->x);
        const GuestPtr<MapObject> object = Map_FindPersonObjectOnTile(city->map, person->index, static_cast<uint32_t>(x + (z << 7)) & 0xFFFFu);
        if (!object)
            return 0;
        return CityScene_StartTalk(city, 0, object->id, person->index, 2);
    }

    // An event actor points at a building: unless someone holds the pad focus, a talk about the building (its id at +2) starts
    // and its person is selected from the actor's family and member (+4, +6). 1 when the talk started.
    int EvActor_PointAtBuilding(GuestPtr<CityScene> city, int actor, int building)
    {
        if (globals::padFocusOwner.get() != 0)
            return 0;
        if (CityScene_StartTalk(city, 0, port::load<uint16_t>(static_cast<uint32_t>(building) + 2u), 0x1770, 0) == 0)
            return 0;
        CityScene_TalkSelectPerson(city, port::load<uint16_t>(static_cast<uint32_t>(actor) + 4u), port::load<uint16_t>(static_cast<uint32_t>(actor) + 6u));
        return 1;
    }

    // ---- the party popup

    void PartyPopup_Draw(int popup, int pass)
    {
        if (pass == 2)
            Frame_Draw(GuestPtr<Frame>{port::load<uint32_t>(static_cast<uint32_t>(popup) + 4u)}); // the popup's frame
    }

    // Shows notice 1 and closes on Cross (0x40).
    void PartyPopup_Update(int, GuestPtr<CityScene> city)
    {
        Notice_Show(city->notice, 1);
        if ((Pad_Pressed(4) & pad::kCross) != 0)
            CityScene_PopMode(city);
    }

    // The vtable steps down to the derived class's destructor state and back to the base class's; the GS is waited for
    // before the frame it may still draw is deleted.
    int PartyPopup_dtor(int popup, int16_t deleteFlag)
    {
        if (popup != 0)
        {
            const uint32_t object = static_cast<uint32_t>(popup);
            port::store<uint32_t>(object, globals::kPartyPopupVtable);
            sdk::sceGsSyncPath(0, 0);
            const uint32_t frame = port::load<uint32_t>(object + 4u);
            if (frame != 0u)
            {
                Frame_DeletingDtor(GuestPtr<Frame>{frame}, 1);
                port::store<uint32_t>(object + 4u, 0u);
            }
            port::store<uint32_t>(object, globals::kPartyPopupBaseVtable);
            if (0 < deleteFlag)
                sdk::operator_delete(object);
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
    PORT_FN(EvActor_Detach);
    PORT_FN(EvActor_Follow);
    PORT_FN(EvActor_Release);
    PORT_FN(EvActor_Notify);
    PORT_FN(EvActor_FindShop);
    PORT_FN(EvActor_MoveTo);
    PORT_FN(EvActor_Wander);
    PORT_FN(EvActor_PointCursor);
    PORT_FN(EvActor_PointAtBuilding);
    PORT_FN(PartyPopup_Draw);
    PORT_FN(PartyPopup_Update);
    PORT_FN(PartyPopup_dtor);
}
