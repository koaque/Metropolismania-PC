// The game's `new` and `delete`: making an object (the block, then its constructor) and the member clean-up the destructors repeat
// (delete the object a field points to, then zero the field).

#pragma once

#include "game_functions.h"
#include "virtuals.h"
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

    // new T[count] for a class with a constructor (its function's address): the 16 bytes the compiler keeps in front, then every element
    // constructed.
    template <typename T>
    inline GuestPtr<T> newArray(uint32_t constructor, int count)
    {
        const GuestPtr<void> block = sdk::mw_NewArray(count * sizeof(T) + 16);
        return sdk::construct_new_array(block, constructor, 0, sizeof(T), count).template as<T>();
    }

    // delete[] array, for an array from newArray.
    template <typename T>
    inline void deleteArray(GuestPtr<T> array)
    {
        sdk::mw_DeleteArray(array.template as<uint8_t>() - 16);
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

    // The same as destroy for an object whose destructor is virtual.
    template <typename T>
    inline void destroyVirtual(GuestPtr<T> &field)
    {
        const GuestPtr<T> object = field;
        if (object)
        {
            port::callGuest<void>(deletingDtorOf(object), object, 1);
            field = null;
        }
    }
}
