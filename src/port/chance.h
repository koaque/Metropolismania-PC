// Chance as the game asks for it.

#pragma once

#include "game_functions.h"

namespace mm
{
    // A number from 0 up to (not including) `count`, from the game's own generator (its numbers are never negative).
    inline int randomBelow(int count) { return static_cast<int32_t>(Random_Next()) % count; }
}
