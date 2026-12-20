// The money and the payday, which the talk scripts' goods and the events both change.

#pragma once

#include "game_functions.h"
#include "game_globals.h"

namespace mm
{
    // The money changes by `delta`. It stops at 0, and at the largest value when the sum wrapped round.
    inline void changeMoney(int32_t delta)
    {
        const GuestPtr<StageState> stage = globals::stageState;
        const int32_t sum = static_cast<uint32_t>(stage->money) + static_cast<uint32_t>(delta);
        stage->money = sum;
        if (sum < 0)
            stage->money = delta > 0 ? INT32_MAX : 0;
    }

    // How good the month was: the score, two for each family that moved in, four less for each that left.
    inline int32_t paydayPoints(GuestPtr<CityScene> city)
    {
        return city->paydayScore + 2 * globals::familiesJoinedSincePayday - 4 * globals::familiesLeftSincePayday;
    }

    // The payday: after a good month (100 points) the salary rises by `rise`; it is paid, and the counts start again. Returns whether the
    // month was good.
    inline bool payDay(GuestPtr<CityScene> city, int32_t rise)
    {
        const GuestPtr<StageState> stage = globals::stageState;
        const bool good = paydayPoints(city) >= 100;
        if (good)
        {
            stage->salary += rise;
            if (stage->salary < 0)
                stage->salary = INT32_MAX;
        }
        changeMoney(stage->salary);
        city->paydayScore = 0;
        globals::familiesLeftSincePayday = 0;
        globals::familiesJoinedSincePayday = 0;
        return good;
    }
}
