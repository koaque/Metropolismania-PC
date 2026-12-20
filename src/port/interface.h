// What the windows and menus do alike.

#pragma once

#include "game_constants.h"
#include "game_functions.h"

namespace mm
{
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
