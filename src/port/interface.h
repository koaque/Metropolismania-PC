// What the windows and menus do alike.

#pragma once

#include "game_constants.h"
#include "game_functions.h"

namespace mm
{
    // The pad, as long as nobody has it to themselves (pad_focus): a button that went down this frame, one that is down, and one that went
    // down or has been down long enough to count again. Any of `buttons` will do.
    inline bool padPressed(uint32_t buttons) { return (Pad_Pressed(0) & buttons) != 0; }
    inline bool padHeld(uint32_t buttons) { return (Pad_Held(0) & buttons) != 0; }
    inline bool padRepeats(uint32_t buttons) { return (Pad_GetRepeat() & buttons) != 0; }

    // A sound effect at its own pitch, from nowhere in particular.
    inline int playSound(int sound) { return Sound_PlaySe(sound, 0, kOwnPitch, 0.0f, 0.0f); }

    // While a window covers the city its people, the cursor and the applicants' panel are off.
    inline void showCity(GuestPtr<CityScene> city, bool shown)
    {
        city->shown[city_part::kPeople] = shown ? 1 : 0;
        city->shown[city_part::kCursor] = shown ? 1 : 0;
        city->applicants->enabled = shown ? 1 : 0;
    }

    // Puts a model's place between two points, t of the way.
    inline void placeBetween(Vec4 &place, GuestPtr<Vec4> from, GuestPtr<Vec4> to, ps2f t)
    {
        const ps2f rest = 1.0f - t;
        place.x = rest * from->x + t * to->x;
        place.y = rest * from->y + t * to->y;
        place.z = rest * from->z + t * to->z;
    }
}
