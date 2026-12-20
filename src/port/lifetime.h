// The game's `new` and `delete`: making an object (the block, then its constructor) and the member clean-up the destructors repeat
// (delete the object a field points to, then zero the field).

#pragma once

#include "game_functions.h"
#include "sdk.h"

namespace mm::lifetime
{
    // new T(arguments...): a block of T's size, then the constructor; null when the allocation fails. A derived class whose struct is
    // its base's gives its own size.
    template <typename T, typename... Parameters, typename... Arguments>
    inline GuestPtr<T> createSized(uint32_t size, GuestPtr<T> (*constructor)(GuestPtr<T>, Parameters...), Arguments... arguments)
    {
        const GuestPtr<T> object = sdk::operator_new(size).template as<T>();
        return object ? constructor(object, arguments...) : object;
    }

    template <typename T, typename... Parameters, typename... Arguments>
    inline GuestPtr<T> create(GuestPtr<T> (*constructor)(GuestPtr<T>, Parameters...), Arguments... arguments)
    {
        return createSized(static_cast<uint32_t>(sizeof(T)), constructor, arguments...);
    }

    // A text box of `columns` by `rows` with the style given.
    inline GuestPtr<TextBox> newTextBox(int columns, int rows, int style) { return create(TextBox_Init, columns, rows, style); }

    // delete field; field = 0: the deleting destructor and the zero only when there is an object.
    template <typename T, typename Result, typename Flag>
    inline void destroy(GuestPtr<T> &field, Result (*destructor)(GuestPtr<T>, Flag))
    {
        const GuestPtr<T> object = field;
        if (object)
        {
            destructor(object, 1);
            field = null;
        }
    }

    inline void destroy(GuestPtr<TextBox> &field) { destroy(field, TextBox_dtor); }
    inline void destroy(GuestPtr<Frame> &field) { destroy(field, Frame_DeletingDtor); }

    // The vtable's address, wherever the class keeps it (a widget's is its base's).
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

    // The function in a slot of the object's vtable, by the slot's offset.
    template <typename T>
    inline uint32_t virtualSlot(GuestPtr<T> object, uint32_t offset) { return port::load<uint32_t>(vtableOf(object) + offset); }

    // The same as destroy for an object whose destructor is virtual: the deleting destructor is the vtable's slot 2.
    template <typename T>
    inline void destroyVirtual(GuestPtr<T> &field)
    {
        const GuestPtr<T> object = field;
        if (object)
        {
            port::callGuest<void>(virtualSlot(object, 8), object, 1);
            field = null;
        }
    }
}
