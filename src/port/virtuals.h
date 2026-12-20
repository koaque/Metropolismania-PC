// Calls through an object's class table (its vtable), for the classes that have one.

#pragma once

#include "game_types.h"

#include <type_traits>

namespace mm
{
    // The class table's address, wherever the class keeps it (a widget's is its base's).
    template <typename T>
    inline uint32_t vtableOf(GuestPtr<T> object)
    {
        const auto address = [](const auto &vtable) {
            if constexpr (std::is_same_v<std::remove_cvref_t<decltype(vtable)>, uint32_t>)
                return vtable;
            else
                return vtable.address;
        };
        if constexpr (requires { object->vtable; })
            return address(object->vtable);
        else if constexpr (requires { object->base.vtable; })
            return address(object->base.vtable);
        else
            return address(object->base.base.vtable);
    }

    // The function in a slot of the object's table, by the slot's offset, for the tables that have no struct.
    template <typename T>
    inline uint32_t virtualSlot(GuestPtr<T> object, uint32_t offset) { return port::load<uint32_t>(vtableOf(object) + offset); }

    // The object's deleting destructor. A table with a struct says where it is (the stage scene's is not where the others have it);
    // in the tables without one it is the third word.
    template <typename T>
    inline uint32_t deletingDtorOf(GuestPtr<T> object)
    {
        if constexpr (requires { object->vtable->dtor; })
            return object->vtable->dtor;
        else if constexpr (requires { object->base.vtable->dtor; })
            return object->base.vtable->dtor;
        else if constexpr (requires { object->base.base.vtable->dtor; })
            return object->base.base.vtable->dtor;
        else
            return virtualSlot(object, 8);
    }

    // Calls a virtual function: callVirtual(talk->view, &WidgetVtable::draw, pass).
    template <typename Result = int64_t, typename T, typename Vtable, typename... Args>
    inline Result callVirtual(GuestPtr<T> object, uint32_t Vtable::*slot, Args... args)
    {
        return port::callGuest<Result>((*GuestPtr<Vtable>{vtableOf(object)}).*slot, object, args...);
    }
}
