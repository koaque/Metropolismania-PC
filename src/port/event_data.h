// An event's data: what is cleared when the event ends and saved with the city. It begins at the kind; the object's class says how long
// it is.

#pragma once

#include "game_types.h"
#include "sdk.h"
#include "virtuals.h"

namespace mm
{
    inline GuestPtr<void> eventData(GuestPtr<EventData> event) { return event.field(&EventData::kind); }
    inline int eventSize(GuestPtr<EventData> event) { return callVirtual<int>(event, &EventDataVtable::dataSize); }
}
