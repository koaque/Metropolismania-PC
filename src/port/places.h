// The tile under a place in the world (mm::worldX and worldZ in game_globals.h are the way back): the map's middle is at 0, its rows run
// against z.

#pragma once

#include "game_types.h"
#include "sdk.h"

namespace mm
{
    inline int columnAt(ps2f x) { return sdk::fptosi(64.0f + x); }
    inline int rowAt(ps2f z) { return sdk::fptosi(64.0f - z); }
}
