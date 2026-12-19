// The city scene: its modes, clock, approval and mission progress, the frame's update and draw, and the player's markers.

#include "enhance.h"
#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"

#include <cstddef>

namespace mm
{
    // ---- the scene

    namespace
    {
        // The city scene: the stage object base, the starting state (6:00, the third month, approval 50, the four hudVisible flags and
        // the city flag bit 1 set, the fade at 128), the building types loaded, and each part made in turn and kept in its field: the talk,
        // status panel, camera (placed with the eye and target vectors at 0x1B2480 and 0x1B2490), pause menu, minimap, city cursor, phone
        // calls, event manager, wants window, town's pages, laptop, city camera, lights, player, applicants, markers, notice and the map,
        // which the terrain is then generated on (the stage's parameters). The stage's 32 introduced families are put in the applicants,
        // and the people of each (charType not zero and its type not marked) get their introduction picked. The pad's focus is
        // released.
        // CityScene_ctor's frame.
        struct SceneCtorFrame
        {
            uint8_t gap_00[0x70];
            Vec4 eye;                  // +0x70 the camera's first eye (0, 0, -5)
            Vec4 target;               // +0x80 and target (the origin)
        };
        static_assert(offsetof(SceneCtorFrame, eye) == 0x70 && offsetof(SceneCtorFrame, target) == 0x80 &&
                      sizeof(SceneCtorFrame) == 0x90);
    }

    GuestPtr<CityScene> CityScene_ctor(GuestPtr<CityScene> city)
    {
        port::GuestFrameOf<SceneCtorFrame> frame;
        Stage_ctor(static_cast<int>(city.address));
        city->clock = 0x5460; // 6:00
        city->monthCount = 3;
        city->approval = 0x32;
        city->weatherToday = 0;
        city->weatherTomorrow = 0;
        city->weatherYesterday = 0;
        city->flags = 0u;
        city->flags = city->flags | city_flag::kTintByClaim;
        city->pendingApproval = 0;
        city->trafficPhase = 0;
        city->trafficTimer = 0;
        city->unk_9C = 0;
        city->waterLevel = 0.5f;
        city->prosperity = 0xFA;
        city->prosperityCount = 0;
        city->conduct = 0xFA;
        city->conductCount = 0;
        city->paydayScore = 0;
        city->hudVisible[0] = 1;
        city->hudVisible[1] = 1;
        city->hudVisible[2] = 1;
        city->hudVisible[3] = 1;
        city->talkOverlay = 0;
        city->fadeLevel = 0x80;
        city->fade = 0;
        city->fadeOverAll = 0;
        BldgType_LoadAll();
        // A part of `size` bytes made by `constructor` (0 when the allocation fails).
        const auto build = [](uint32_t size, auto constructor) -> uint32_t {
            uint32_t object = sdk::operator_new(size);
            if (object != 0u)
                object = constructor(object);
            return object;
        };
        city->talk = GuestPtr<TalkSession>{build(0xC0u, [](uint32_t o) { return Talk_ctor(GuestPtr<TalkSession>{o}).address; })};
        city->statusPanel = GuestPtr<StatusPanel>{build(0xC0u, [](uint32_t o) { return StatusPanel_ctor(GuestPtr<StatusPanel>{o}).address; })};
        city->camera = GuestPtr<Camera>{build(0x310u, [](uint32_t o) { return Camera_ctor(GuestPtr<Camera>{o}).address; })};
        frame->eye = *GuestPtr<Vec4>{globals::kCityEye};
        frame->target = *GuestPtr<Vec4>{globals::kCityTarget};
        Camera_SetEyeTarget(city->camera, frame.at(&SceneCtorFrame::eye), frame.at(&SceneCtorFrame::target));
        Camera_UpdateMatrices(city->camera);
        city->pauseMenu = GuestPtr<PauseMenu>{build(0x99Cu, [](uint32_t o) { return PauseMenu_ctor(GuestPtr<PauseMenu>{o}).address; })};
        city->minimap = GuestPtr<Minimap>{build(0x21DCu, [](uint32_t o) { return Minimap_ctor(GuestPtr<Minimap>{o}).address; })};
        city->cursor = GuestPtr<CityCursor>{build(0x1E0u, [](uint32_t o) { return CityCursor_ctor(GuestPtr<CityCursor>{o}).address; })};
        city->phoneCalls = GuestPtr<PhoneCalls>{build(0x7Cu, [](uint32_t o) { return PhoneCall_ctor(GuestPtr<PhoneCalls>{o}).address; })};
        city->events = GuestPtr<EventMgr>{build(0xB0u, [](uint32_t o) { return EventMgr_ctor(GuestPtr<EventMgr>{o}).address; })};
        city->wants = GuestPtr<WantsWin>{build(0x544u, [](uint32_t o) { return WantsWin_ctor(GuestPtr<WantsWin>{o}).address; })};
        city->bag = GuestPtr<Bag>{globals::bagObject.get()};
        city->stamina = GuestPtr<Stamina>{globals::staminaObject.get()};
        city->townPages = GuestPtr<TownPages>{build(0x64u, [](uint32_t o) { return TownPages_Init(GuestPtr<TownPages>{o}).address; })};
        city->laptop = GuestPtr<Laptop>{build(0x3E0u, [](uint32_t o) { return Laptop_ctor(GuestPtr<Laptop>{o}).address; })};
        city->cityCamera = GuestPtr<CityCamera>{build(0x540u, [](uint32_t o) { return CityCamera_ctor(GuestPtr<CityCamera>{o}).address; })};
        city->lights = GuestPtr<LightSet>{build(0x1B0u, [](uint32_t o) { return LightSet_ctor(GuestPtr<LightSet>{o}).address; })};
        city->player = GuestPtr<Player>{build(0x90u, [](uint32_t o) { return Player_ctor(GuestPtr<Player>{o}).address; })};
        city->applicants = GuestPtr<Applicants>{build(0x350u, [](uint32_t o) { return Applicants_ctor(GuestPtr<Applicants>{o}).address; })};
        city->markers = GuestPtr<Markers>{build(0x130u, [](uint32_t o) { return Markers_ctor(GuestPtr<Markers>{o}).address; })};
        city->notice = GuestPtr<Notice>{build(0x14u, [](uint32_t o) { return Notice_ctor(GuestPtr<Notice>{o}).address; })};
        city->map = GuestPtr<CityMap>{build(0x2F90u, [](uint32_t o) { return CityMap_ctor(GuestPtr<CityMap>{o}).address; })};
        city->overlay = GuestPtr<PartyPopup>{0u};
        TerrainGen_Generate(city->map, GuestPtr<uint8_t>::of(globals::stageState()->terrain[0]));
        city->modeStack[0] = city_mode::kLoadGame;
        city->modeDepth = 1;
        for (uint32_t i = 0; i < 0x20u; ++i)
        {
            const uint32_t family = globals::stageState()->introduced[i];
            if (family == 0u)
                continue;
            Applicants_AddAndShow(city->applicants, static_cast<int>(family), city->monthCount, 0);
            // Residents (not vehicles) who could introduce this family introduce another one.
            const GuestPtr<MapPerson> people = city->map->people;
            for (GuestPtr<MapPerson> person = people; person != people + kPersonSlots; ++person)
            {
                const uint32_t type = person->charType;
                if (type == 0u)
                    continue;
                const GuestPtr<CharClass> cls = globals::charClass(type);
                if ((cls->flags & class_flag::kVehicle) != 0u)
                    continue;
                if (person->introduces != family)
                    continue;
                person->introduces = static_cast<uint16_t>(Family_PickIntroduction(person->family, person->member, city));
            }
        }
        Pad_ReleaseFocus(-1);
        return city;
    }

    int CityScene_GetMode(GuestPtr<CityScene> city) { return city->modeStack[0]; }

    int CityScene_GetFade(GuestPtr<CityScene> city) { return city->fade; }

    int CityScene_InFarewellParty(GuestPtr<CityScene> city) { return (city->flags & city_flag::kFarewellParty) != 0; }

    // Starts a fade unless one runs: -0x80 when the fade level is 0, +0x80 otherwise.
    void CityScene_StartFade(GuestPtr<CityScene> city, int speed)
    {
        if (city->fade != 0)
            return;
        city->fade = city->fadeLevel == 0 ? -0x80 : 0x80;
        city->fadeSpeed = speed;
    }

    // The mode stack holds 5 modes, the current one in modeStack[0].
    void CityScene_PushMode(GuestPtr<CityScene> city, int mode)
    {
        for (int i = 4; i > 0; --i)
            city->modeStack[i] = city->modeStack[i - 1];
        city->modeStack[0] = mode;
        ++city->modeDepth;
    }

    // Pops a mode unless only the bottom one is left.
    void CityScene_PopMode(GuestPtr<CityScene> city)
    {
        if (city->modeDepth <= 1)
            return;
        for (int i = 0; i < 4; ++i)
            city->modeStack[i] = city->modeStack[i + 1];
        --city->modeDepth;
    }

    // A resident moves in with the prosperity and conduct of its class (traits bits 9-11 and 12-14): two decaying averages
    // (x10); once ten have been seen, the old sum keeps 9/10.
    void CityScene_RecordPlacementScore(GuestPtr<CityScene> city, int conduct, int prosperity)
    {
        if (++city->prosperityCount > 9)
        {
            city->prosperity = city->prosperity * 9 / 10;
            city->prosperityCount = 10;
        }
        city->prosperity += prosperity * 10;
        if (++city->conductCount > 9)
        {
            city->conduct = city->conduct * 9 / 10;
            city->conductCount = 10;
        }
        city->conduct += conduct * 10;
    }

    void CityScene_AddApproval(GuestPtr<CityScene> city, int delta) { city->pendingApproval += delta; }

    // Approval below 0: 0, below 51: 1, below 101: 2, else 3.
    int CityScene_ApprovalTier(GuestPtr<CityScene> city)
    {
        const int approval = city->approval;
        if (approval < 0)
            return 0;
        if (approval < 51)
            return 1;
        return approval < 101 ? 2 : 3;
    }

    // Residents: below 100 rank 1, then 300, 500, 1000, 1500, 2000 and 2500 (rank 8 beyond).
    int CityScene_PopulationRank(GuestPtr<CityScene> city)
    {
        static constexpr int kLimits[] = {100, 300, 500, 1000, 1500, 2000, 2500};
        const int population = city->map->population;
        for (int rank = 0; rank < 7; ++rank)
            if (population < kLimits[rank])
                return rank + 1;
        return 8;
    }

    int CityScene_ProsperityTier(GuestPtr<CityScene> city)
    {
        if (city->prosperity < 200)
            return 0;
        return city->prosperity < 300 ? 1 : 2;
    }

    int CityScene_ConductTier(GuestPtr<CityScene> city)
    {
        if (city->conduct < 200)
            return 0;
        return city->conduct < 300 ? 1 : 2;
    }

    // The mission's progress in percent (0..100): by the stage's mission kind (the stage state's missionKind) a building count
    // of the map (kind 0 is always 100), times 100 over the target (0x1F32E0); 0 without a target. Unknown kinds use
    // v0 as it came in.
    int CityScene_MissionProgress(GuestPtr<CityScene> city)
    {
        int32_t value = port::guestV0();
        switch (static_cast<uint32_t>(globals::stageState()->missionKind))
        {
        case mission::kNone:
            return 100;
        case mission::kOffices:
            value = city->map->categoryCount[category::kOffice];
            break;
        case mission::kLessons:
            value = city->map->categoryCount[category::kLessons];
            break;
        case mission::kFishingPorts:
            value = city->map->categoryCount[category::kFishingPort];
            break;
        case mission::kFields:
            value = city->map->categoryCount[category::kField];
            break;
        case mission::kBigHomes:
            value = city->map->bigCategory5Count;
            break;
        default:
            break;
        }
        const int32_t families = globals::familiesInCity.get();
        if (families == 0)
            return 0;
        int32_t percent = divide(static_cast<int32_t>(static_cast<uint32_t>(value) * 100u), families);
        if (percent >= 101)
            percent = 100;
        return percent < 0 ? 0 : percent;
    }

    // Saving the city: the pending approval is applied (kept within -99..120), then every part writes its state and
    // the save file is closed (its result returned).
    int CityScene_SaveGame(GuestPtr<CityScene> city, GuestPtr<McManager> mc)
    {
        if (city->pendingApproval != 0)
        {
            city->approval += city->pendingApproval;
            city->pendingApproval = 0;
            if (city->approval < -99)
                city->approval = -99;
            else if (city->approval >= 121)
                city->approval = 120;
        }
        Stage_SaveState(static_cast<int>(city.address), mc);
        SaveFile_Write(mc, static_cast<int>(city.field(&CityScene::clock).address), 0x34);
        CityCamera_SaveState(city->cityCamera, mc);
        Player_SaveState(city->player, mc);
        Applicants_SaveState(city->applicants, mc);
        Wants_SaveState(city->wants, mc);
        Family_SaveState(mc);
        Map_SaveState(city->map, mc);
        Bag_SaveState(city->bag, mc);
        Stamina_SaveState(city->stamina, mc);
        Laptop_SaveState(city->laptop, mc);
        Event_SaveState(city->events, mc);
        return SaveFile_Close(mc);
    }

    // Hand on to the talk; the callees' v0 is left as they leave it.
    // The result is v0 as it came in.
    int CityScene_TalkEndChoosing(GuestPtr<CityScene> city)
    {
        Talk_EndChoosing(city->talk);
        return port::guestV0();
    }

    // The result is the slot found (what mm_Talk_SelectPerson leaves in v0).
    int CityScene_TalkSelectPerson(GuestPtr<CityScene> city, int family, int member)
    {
        Talk_SelectPerson(city->talk, static_cast<uint32_t>(family), static_cast<uint32_t>(member));
        return city->talk->view->forcedChoice;
    }

    // One tick of the city clock: 30 seconds before 6:00, then 3. Every 110 ticks the popular flag (4) is checked: a
    // popular city loses a point of approval and the flag below 100 (or with flag 8); otherwise, without flag 8, it
    // becomes popular at 118 and event 0x206 is queued from 100. At midnight the month advances: holiday months (0,
    // 3, 7, 10) get flag 2, the weather moves on a day (tomorrow rain on every fifth month from the second, snow in
    // months 11, 0 and 1), the placement history moves, and in months 9 to 2 flag 0x20 is set with a one-in-two
    // chance. The traffic lights then step (trafficTimer counts to 1000; phases from 0, 400, 500 and 900).
    void CityScene_TickClock(GuestPtr<CityScene> city)
    {
        city->clock = city->clock + (city->clock < clockTime(6) ? 30 : 3);
        globals::popularityTicks.set(globals::popularityTicks.get() + 1);
        if (globals::popularityTicks.get() >= 110)
        {
            const uint32_t flags = city->flags;
            if ((flags & city_flag::kPopular) != 0)
            {
                city->approval = city->approval - 1;
                if (city->approval < 100 || (city->flags & city_flag::kFarewellParty) != 0)
                    city->flags = city->flags & ~city_flag::kPopular;
            }
            else if ((flags & city_flag::kFarewellParty) == 0)
            {
                if (city->approval >= 118)
                    city->flags = flags | city_flag::kPopular;
                else if (city->approval >= 100)
                    Event_Trigger(city->events, 0x206, city, GuestPtr<MapPerson>{0});
            }
            globals::popularityTicks.set(0);
        }
        if (city->clock >= kSecondsPerDay)
        {
            city->clock = city->clock - kSecondsPerDay;
            city->monthCount = city->monthCount + 1;
            const int month = city->monthCount % 12;
            if (month == 0 || month == 3 || month == 7 || month == 10)
                city->flags = city->flags | city_flag::kHolidayMonth;
            else
                city->flags = city->flags & ~city_flag::kHolidayMonth;
            city->weatherYesterday = city->weatherToday;
            city->weatherToday = city->weatherTomorrow;
            if (city->monthCount % 5 == 2)
            {
                const int m = city->monthCount % 12;
                city->weatherTomorrow = m == 11 || m == 0 || m == 1 ? 3 : 2;
            }
            else
                city->weatherTomorrow = 0;
            CityMap_PushNewBuildings(city->map);
            city->flags = city->flags & ~city_flag::kColdGoingRound;
            if ((month < 3 || month >= 9) && (Random_TimerMix() & 0x100) < 0x40)
                city->flags = city->flags | city_flag::kColdGoingRound;
        }
        city->trafficTimer = city->trafficTimer + 1;
        if (city->trafficTimer >= 1000)
            city->trafficTimer = 0;
        const int timer = city->trafficTimer;
        city->trafficPhase = timer < 400 ? 0 : timer < 500 ? 1 : timer < 900 ? 2 : 3;
    }

    // One call per frame of the save: state 0 opens the file (mode 0x203), 1 waits for it (an open that failed, a negative
    // descriptor, ends it with 2), 2 packs the map's tiles and starts the write, 3 waits for the write, frees the pack buffer
    // and ends with 1 (done) or 2 (the write failed). The other states do nothing. 0 while it is not finished.
    int CityScene_SaveStep(GuestPtr<CityScene> city, GuestPtr<McManager> mc)
    {
        if (globals::saveStepStarted.get() == 0)
        {
            globals::saveStepState.set(0);
            globals::saveStepStarted.set(1);
        }
        const auto advance = [&] { globals::saveStepState.set(globals::saveStepState.get() + 1); };
        switch (globals::saveStepState.get())
        {
        case 0:
            globals::saveStepRequest.set(SaveFile_Open(mc, 0x203));
            advance();
            return 0;
        case 1:
            if (SaveFile_IsDone(mc, globals::saveStepRequest.get()) == 0)
                return 0;
            if (mc->fd < 0)
            {
                globals::saveStepState.set(0);
                return 2;
            }
            advance();
            return 0;
        case 2:
            MapSave_PackTiles(city->map);
            globals::saveStepRequest.set(CityScene_SaveGame(city, mc));
            advance();
            return 0;
        case 3:
            if (SaveFile_IsDone(mc, globals::saveStepRequest.get()) == 0)
                return 0;
            MapSave_FreeBuffer(city->map);
            globals::saveStepState.set(0);
            return SaveFile_GetResult(mc, globals::saveStepRequest.get()) < 0 ? 2 : 1;
        default:
            return 0;
        }
    }

    // Adds the family to the applicants (with the month count) and shows it when `select` is not 0; then every resident of a
    // class that counts (flag 1 clear) whose introduction is this family gets a new one.
    void CityScene_AddApplicantFamily(GuestPtr<CityScene> city, uint32_t family, int select)
    {
        Applicants_AddAndShow(city->applicants, static_cast<int>(family), city->monthCount, select);
        const GuestPtr<MapPerson> people = city->map->people;
        for (GuestPtr<MapPerson> person = people; person != people + kPersonSlots; ++person)
        {
            const uint32_t type = person->charType;
            if (type == 0)
                continue;
            const GuestPtr<CharClass> cls = globals::charClass(type);
            if ((cls->flags & class_flag::kVehicle) != 0 || person->introduces != family)
                continue;
            person->introduces = static_cast<uint16_t>(Family_PickIntroduction(person->family, person->member, city));
        }
    }

    // Starts a talk (mm_Talk_Start on the city's session): when it starts, the city's mode stack moves one place down
    // with mode 5 (the talk) on top, and the applicants window is set to 2. 1 when it started, otherwise 0. `origin` is
    // how the talk began: 0 the cursor, 1 the town pages, 2 an event actor at a person, 3 a phone call (or the town
    // pages for a family without a home while stage flag 2 is set).
    int CityScene_StartTalk(GuestPtr<CityScene> city, int byFamily, int target, int member, int origin)
    {
        if (Talk_Start(city->talk, byFamily, target, member, origin, city) == 0)
            return 0;
        for (int i = 3; i >= 0; --i)
            city->modeStack[i + 1] = city->modeStack[i];
        city->modeStack[0] = city_mode::kTalk;
        city->modeDepth = city->modeDepth + 1;
        city->applicants->enabled = 2;
        return 1;
    }

    // Every sixth call the approval rating (approval) takes one step towards the pending change (pendingApproval), is kept within -99 and 120,
    // and the status panel is refreshed when it moved.
    void CityScene_UpdateApproval(GuestPtr<CityScene> city)
    {
        if (globals::approvalStarted.get() == 0)
        {
            globals::approvalTicks.set(0);
            globals::approvalStarted.set(1);
        }
        const int32_t ticks = globals::approvalTicks.get() + 1;
        globals::approvalTicks.set(ticks);
        if (ticks < 6)
            return;
        globals::approvalTicks.set(0);
        bool moved = false;
        const int32_t pending = city->pendingApproval;
        if (pending > 0)
        {
            city->approval = city->approval + 1;
            moved = true;
            city->pendingApproval = pending - 1;
        }
        else if (pending < 0)
        {
            city->approval = city->approval - 1;
            moved = true;
            city->pendingApproval = city->pendingApproval + 1;
        }
        int32_t rating = city->approval;
        if (rating < -0x63)
            rating = -0x63;
        else if (rating >= 0x79)
            rating = 0x78;
        city->approval = rating;
        if (moved)
            StatusPanel_Update(city->statusPanel, city);
    }

    // One frame of the city scene: the building types are called with the clock, then the mode's update runs (the mode is modeStack[0]).
    // Walking, Square (Circle not held) opens the laptop and Select the pause menu; otherwise the whole city is stepped, and with
    // Circle held the pad picks the phone or the chalk (up, left), the applicants (down) or the Town's Pages (right, once owned);
    // the developers' unlock adds button cheats. The applicants and the placing of a home answer with the mode to go to. Loading a
    // game answers with its own result, the pause menu with 2 when it is done. Then the common part: approval, an event's overlay,
    // notices, and the whole draw: sky, terrain, buildings, people, player, water and sky passes, minimap, phone, markers, the
    // mode's window, applicants, cursor, status panel and fades. The answer is 1 when the scene ends (the city sound state reset and
    // the member meters cleared), else 0.
    uint32_t CityScene_Update(GuestPtr<CityScene> city)
    {
        port::GuestFrame<0x50> frame;
        // Widget methods (talk session) and the overlay's methods by vtable slot (neither vtable has a layout yet).
        const auto virtualCall = [](uint32_t object, uint32_t vtableAt, uint32_t slot, auto... args) {
            return port::callGuest<int64_t>(port::load<uint32_t>(port::load<uint32_t>(object + vtableAt) + slot), object, args...);
        };
        const auto updateMap = [&]() { port::callGuest<int64_t>(city->map->vtable->tick, city->map, city); };
        BldgType_CallAll(city->clock);
        const int32_t mode = city->modeStack[0];
        switch (mode)
        {
        case city_mode::kLoadGame:
            DmaList_QueueClearScreen();
            return static_cast<uint32_t>(CityScene_LoadGame(city));
        case city_mode::kWalk:
        {
            if ((Pad_Pressed(0) & pad::kSquare) != 0u && (Pad_Held(0) & pad::kCircle) == 0u)
                CityScene_PushMode(city, city_mode::kLaptop);
            else if ((Pad_Pressed(0) & pad::kSelect) != 0u && (Pad_Held(0) & pad::kCircle) == 0u)
                CityScene_PushMode(city, city_mode::kPause);
            else
            {
                CityScene_TickClock(city);
                const int pad = PhoneCall_Update(city->phoneCalls, city);
                StatusPanel_Update(city->statusPanel, city);
                Player_Update(city->player, city);
                CityCamera_Update(city->cityCamera, city);
                updateMap();
                Applicants_Update(city->applicants, city);
                WantsWin_Update(city->wants, city);
                Event_Update(city->events, city);
                CityCursor_Update(city->cursor, city, pad);
                Markers_CheckCircle(city->markers, city, pad);
                if (city->modeStack[0] == city_mode::kWalk && pad != 0 && (Pad_Held(0) & pad::kCircle) != 0u)
                {
                    if ((Pad_Pressed(0) & pad::kUp) != 0u)
                        Player_SetMode(city->player, player_mode::kPhone);
                    else if ((Pad_Pressed(0) & pad::kDown) != 0u)
                        CityScene_PushMode(city, city_mode::kApplicants);
                    else if ((Pad_Pressed(0) & pad::kLeft) != 0u)
                        Player_SetMode(city->player, player_mode::kChalk);
                    else if ((Pad_Pressed(0) & pad::kRight) != 0u && (Laptop_CountActive() & (1u << laptop_entry::kTownPages)) != 0u)
                        CityScene_PushMode(city, city_mode::kTownPages);
                }
            }
            if ((globals::stageState()->flags & stage_flag::kEveryoneFriend) != 0u)
            {
                if ((Pad_Held(0) & (pad::kSelect | pad::kStart)) == (pad::kSelect | pad::kStart))
                {
                    if ((Pad_Held(0) & pad::kL2) != 0u)
                        globals::stageState()->stage = globals::stageState()->stage - 1;
                    city->flags = city->flags | city_flag::kSceneEnds;
                }
                if ((Pad_Held(0) & pad::kStart) != 0u)
                {
                    if ((Pad_Pressed(0) & pad::kUp) != 0u)
                        city->pendingApproval = city->pendingApproval + 10;
                    if ((Pad_Pressed(0) & pad::kDown) != 0u)
                        city->pendingApproval = city->pendingApproval - 10;
                }
            }
            break;
        }
        case city_mode::kLaptop:
            Laptop_Update(city->laptop, city);
            StatusPanel_Update(city->statusPanel, city);
            break;
        case city_mode::kApplicants:
        {
            const int answer = Applicants_Update(city->applicants, city);
            if (answer == city_mode::kWalk)
                CityScene_PopMode(city);
            else if (answer != city_mode::kApplicants)
                CityScene_PushMode(city, answer);
            break;
        }
        case city_mode::kPlaceHome:
            Player_Update(city->player, city);
            CityCamera_Update(city->cityCamera, city);
            if (Applicants_Update(city->applicants, city) == city_mode::kApplicants)
                CityScene_PopMode(city);
            break;
        case city_mode::kTalk:
            CityCamera_UpdateTimeOfDay(city->cityCamera, city);
            virtualCall(city->talk.address, 8u, 0x14u); // Update
            StatusPanel_Update(city->statusPanel, city);
            break;
        case city_mode::kPause:
            if (PauseMenu_Update(city->pauseMenu, city) != 0)
            {
                Sound_SetCity(GuestPtr<CityScene>{0u});
                return 2;
            }
            break;
        case city_mode::kTownPages:
            TownPages_Update(city->townPages, city);
            break;
        case city_mode::kNotebook:
            WantsWin_Update(city->wants, city);
            break;
        case city_mode::kBag:
            BagMenu_Update(city->bag, city);
            break;
        case city_mode::kBuildingList:
            CityCursor_Update(city->cursor, city, 1);
            break;
        case city_mode::kPlaceGoods:
            Player_Update(city->player, city);
            CityCamera_Update(city->cityCamera, city);
            BagMenu_Update(city->bag, city);
            break;
        case city_mode::kFirstMorning:
            CityScene_TickClock(city);
            if (!(city->clock < clockTime(6, 14)))
            {
                city->modeStack[0] = city_mode::kWalk;
                Pad_ReleaseFocus(2);
            }
            StatusPanel_Update(city->statusPanel, city);
            Player_Update(city->player, city);
            CityCamera_Update(city->cityCamera, city);
            updateMap();
            Applicants_Update(city->applicants, city);
            WantsWin_Update(city->wants, city);
            PhoneCall_Update(city->phoneCalls, city);
            break;
        default:
            break;
        }
        CityScene_UpdateApproval(city);
        if (city->overlay)
            port::callGuest<void>(city->overlay->vtable->update, city->overlay, city);
        Notice_Tick(city->notice);
        if (port::enhance::widescreen() != 1.0f) // enhancement: this frame is drawn with the wider view (enhance.h)
            port::enhance::wideFrames().fetch_add(1, std::memory_order_relaxed);
        DmaList_QueueClearZ();
        Sky_Draw(city->cityCamera);
        // enhancement (MMPC_WIDESCREEN): the renderer takes in the wider view through this camera's upload (enhance.h)
        port::enhance::markFrameList(port::enhance::Span::WorldCamera);
        Packet_Draw(GuestPtr<uint32_t>::of(city->cityCamera->base.packet));
        const GuestPtr<CityCamera> camera = city->cityCamera;
        const int zoom = CityCamera_GetZoomLevel(camera, city);
        LightSet_UpdateByClock(city->lights, city->clock, city->weatherToday);
        Terrain_Draw(city->map, GuestPtr<Vec4>::of(camera->base.view[0]), GuestPtr<Vec4>::of(camera->base.eye), zoom, city->weatherToday, city->clock,
                     city->waterLevel);
        CityRender_DrawTerrain(city->map, city);
        DmaList_QueueGsDefaults();
        if (city->hudVisible[0] != 0)
        {
            LightSet_SelectProgram(city->lights, 1);
            CityRender_CollectObjects(city->map, city);
        }
        if (city->modeStack[0] == city_mode::kTalk)
            virtualCall(city->talk.address, 8u, 0x20u, 0); // Draw
        LightSet_SelectProgram(city->lights, 0);
        Perf_AdaptDrawRange();
        if (city->hudVisible[1] != 0)
        {
            CityRender_UpdatePeople(city->map, city);
            Player_Draw(city->player, city);
        }
        if (city->modeStack[0] == city_mode::kTalk)
            virtualCall(city->talk.address, 8u, 0x20u, 1);
        CityRender_DrawWater(city->map, city);
        const int32_t today = city->weatherToday;
        if (today == weather::kRain)
            CityRender_DrawWeather(city->map, city, 0, GuestPtr<Vec4>::of(city->cityCamera->base.view[0]));
        else if (today == weather::kSnow)
            CityRender_DrawWeather(city->map, city, 1, GuestPtr<Vec4>::of(city->cityCamera->base.view[0]));
        CityRender_DrawPlacement(city->map, 0);
        CityRender_DrawPlacement(city->map, 1);
        CityRender_DrawClaimMet(city->map);
        DmaList_QueueGsDefaults();
        LightSet_SelectProgram(city->lights, 0);
        port::enhance::markFrameList(port::enhance::Span::Hud); // enhancement (MMPC_WIDESCREEN): the HUD starts here
        if (port::enhance::extrasOn()) // enhancement: the extras pass draws the rest of a wider or longer view (extras.cpp)
            port::enhance::noteCityWorld(city.address);
        Packet_Draw(GuestPtr<uint32_t>::of(city->camera->packet));
        DmaList_QueueClearZ();
        if (city->hudVisible[3] != 0 && (globals::stageState()->flags & stage_flag::kMinimap) != 0u)
            Minimap_Draw(city->minimap);
        PhoneCall_Draw(city->phoneCalls);
        Markers_Draw(city->markers);
        switch (city->modeStack[0])
        {
        case city_mode::kLaptop:
            Laptop_Draw(city->laptop);
            break;
        case city_mode::kTalk:
            virtualCall(city->talk.address, 8u, 0x20u, 2);
            break;
        case city_mode::kTownPages:
            TownPages_Draw(city->townPages);
            break;
        case city_mode::kNotebook:
            WantsWin_Draw(city->wants);
            break;
        case city_mode::kBag:
        case city_mode::kPlaceGoods:
            BagMenu_Draw(city->bag);
            break;
        case city_mode::kPause:
            PauseMenu_Draw(city->pauseMenu);
            break;
        default:
            break;
        }
        Applicants_Draw(city->applicants);
        if (city->hudVisible[2] != 0)
            CityCursor_Draw(city->cursor);
        StatusPanel_Draw(city->statusPanel);
        if (city->overlay)
            port::callGuest<void>(city->overlay->vtable->draw, city->overlay, 2);
        Notice_Draw(city->notice);
        if (city->talkOverlay != 0)
        {
            DmaList_QueueGsDefaults();
            DmaList_QueueOtherOverlay();
        }
        if (city->fadeLevel != 0)
            DmaList_QueueFade(city->fadeLevel, city->fadeOverAll);
        const int32_t fade = city->fade;
        if (fade != 0)
        {
            if (fade > 0)
            {
                city->fade = fade - city->fadeSpeed;
                if (city->fade < 0)
                    city->fade = 0;
                city->fadeLevel = city->fade;
            }
            else
            {
                city->fade = fade + city->fadeSpeed;
                if (city->fade > 0)
                    city->fade = 0;
                city->fadeLevel = city->fade + 0x80;
            }
        }
        if ((city->flags & city_flag::kSceneEnds) == 0u)
            return 0;
        Sound_SetCity(GuestPtr<CityScene>{0u});
        MemberMeters_Reset(GuestPtr<int32_t>{globals::friendshipCounts.address});
        return 1;
    }

    // Loading a saved game, one step a call (the step in the word at 0x1BDC68; its state words: the card index 0x1BDA78, a "start a new
    // load" flag 0x1BDA7C, the wait texts 0x1BDC7C and 0x1BDC78, the sprite 0x1BDC80, the fade 0x1BDC84, a timer 0x1BDC70 and the
    // file handle 0x1BDC74). 0 without the flag takes the pad, fades and turns the city sound to its state (mode 13); with it, clears
    // the flag and makes the wait text, the sprite and a memory card manager (loadCard) and goes on to 1. 1 steps the manager and fades in,
    // then by the card's state: 4 waits, 3 and a missing save go to 0x15, 2 shows the "no memory card" lines (0x14, a timer of 200
    // frames); a save found whose time matches the chosen one resets the manager (step 2). 2 prepares the save folder (1 goes on, 2 to
    // 0xA), 3 opens the file, 4 waits for it (an open that failed goes to 0xA), 5 reads every part of the city (the stage state, the
    // 0x34 bytes from clock on, the camera, player, applicants, wants, families, map, bag, stamina, laptop and events) and closes the file,
    // 6 unpacks the map's tiles when the file is closed, 7 and 8 check the folder and the result (a bad result goes to 0xA), 9 fades out
    // (16 a frame) and then finishes the load: the city mode 1 and a fade in, the manager, sprite and text freed. 0xA gives up
    // (0x15), 0x14 counts out the message, 0x15 shows the failure text and 0x16 answers (Cross retries from step 1, Triangle goes
    // on to 0x17), 0x17 fades out and frees everything, 0x18 and 0x19 wait for the sound to be quiet (the answer 2). The result is 0
    // while loading goes on, 2 when it ended without a load.
    int CityScene_LoadGame(GuestPtr<CityScene> city)
    {
        if (globals::loadGameStarted.get() == 0)
        {
            globals::loadGameState.set(0);
            globals::loadGameStarted.set(1);
        }
        const auto mc = [&]() { return city->loadCard; };
        const auto nextState = [&]() { globals::loadGameState.set(globals::loadGameState.get() + 1); };
        const auto setState = [&](int32_t value) { globals::loadGameState.set(value); };
        // A text box of `columns` by `rows` (style `style`), or 0 when the allocation fails.
        const auto newBox = [](int columns, int rows, int style) -> uint32_t {
            const uint32_t memory = sdk::operator_new(0x40u);
            return memory != 0u ? TextBox_Init(GuestPtr<TextBox>{memory}, columns, rows, style).address : 0u;
        };
        // The wait texts, the sprite and the manager, freed (the manager first only when asked).
        const auto freeBox = [&](uint32_t at) {
            const uint32_t box = port::load<uint32_t>(at);
            if (box != 0u)
            {
                TextBox_dtor(GuestPtr<TextBox>{box}, 1);
                port::store<uint32_t>(at, 0u);
            }
        };
        const auto freeManager = [&]() {
            if (mc().address != 0u)
            {
                const GuestPtr<McManager> manager = mc();
                city->loadCard = GuestPtr<McManager>{0u};
                McManager_dtor(manager, 1);
            }
        };
        const auto freeSprite = [&]() {
            const uint32_t sprite = globals::loadGameSprite.get();
            if (sprite != 0u)
                port::callGuest<void>(port::load<uint32_t>(port::load<uint32_t>(sprite) + 8u), sprite, 1);
            globals::loadGameSprite.set(0u);
        };
        bool draw = false;
        switch (globals::loadGameState.get())
        {
        case 0:
            if (globals::loadGameFromTitle.get() == 0)
            {
                city->modeStack[0] = city_mode::kFirstMorning;
                Pad_TakeFocus(2, -1);
                CityScene_StartFade(city, 2);
                Sound_SetCity(city);
            }
            else
            {
                globals::loadGameFromTitle.set(0);
                globals::loadGameInfoText.set(newBox(0x14, 3, -2));
                TextBox_SetText(GuestPtr<TextBox>{globals::loadGameInfoText.get()}, GuestPtr<char>{globals::kLoadedSaveInfo}, 0);
                TextBox_SetPos(GuestPtr<TextBox>{globals::loadGameInfoText.get()}, 0x71A0, 0x7C20, 0xFF0000);
                TextBox_SetCharSize(GuestPtr<TextBox>{globals::loadGameInfoText.get()}, 0, 0xB0, 0, 0xE0);
                globals::loadGameRetryText.set(0);
                WaitText_Create(GuestPtr<char>{globals::kLoadTextLoading});
                uint32_t sprite = sdk::operator_new(0x38u);
                if (sprite != 0u)
                    sprite = static_cast<uint32_t>(TexSprite_Load(GuestPtr<TexSprite>{sprite},
                                                                  static_cast<int>(globals::kPathReportTex), 1));
                globals::loadGameSprite.set(sprite);
                TexSprite_SetPosScale(GuestPtr<TexSprite>{globals::loadGameSprite.get()}, 0, 0, 1, ps2f(2.0f), ps2f(2.0f));
                uint32_t manager = sdk::operator_new(0x28u);
                if (manager != 0u)
                    manager = McManager_ctor(GuestPtr<McManager>{manager}).address;
                city->loadCard = GuestPtr<McManager>{manager};
                McManager_ClearSlots(mc());
                globals::loadGameFade.set(0x80);
                nextState();
                draw = true;
            }
            break;
        case 1:
        {
            McManagerUpdate(mc());
            if (globals::loadGameFade.get() > 0)
            {
                globals::loadGameFade.set(globals::loadGameFade.get() - 0x10);
                if (globals::loadGameFade.get() < 0)
                    globals::loadGameFade.set(0);
            }
            const int status = McManager_GetCardStatus(mc(), globals::loadGameCard.get());
            draw = true;
            if (status == 4)
                break;
            if (status == 3)
            {
                setState(0x15);
                break;
            }
            if (status == 2)
            {
                WaitText_Set(GuestPtr<char>{globals::kLoadTextNoCard});
                WaitText_Append(GuestPtr<char>{globals::loadGameCard.get() != 0 ? globals::kLoadTextSlot2 : globals::kLoadTextSlot1});
                globals::loadGameTimer.set(0);
                setState(0x14);
                break;
            }
            const GuestPtr<CardDirEntry> loaded = globals::loadedSaveEntry();
            const GuestPtr<CardDirEntry> entry = McManager_FindSave(mc(), GuestPtr<char>::of(loaded->name[0]),
                                                                    globals::loadGameCard.get());
            if (entry.address == 0u)
            {
                setState(0x15);
                break;
            }
            const CardTime &now = entry->modified, &was = loaded->modified;
            if (now.year != was.year || now.month != was.month || now.day != was.day || now.hour != was.hour || now.minute != was.minute)
            {
                setState(0x15);
                break;
            }
            WaitText_Set(GuestPtr<char>{globals::kLoadTextLoading});
            McManager_ResetState(mc());
            nextState();
            break;
        }
        case 2:
        {
            const int result = SaveFile_PrepareDir(mc(), globals::loadGameCard.get(),
                                                   static_cast<int>(GuestPtr<char>::of(globals::loadedSaveEntry()->name[0]).address), 0);
            if (result == 1)
                nextState();
            else if (result == 2)
                setState(0xA);
            draw = true;
            break;
        }
        case 3:
            globals::loadGameHandle.set(SaveFile_Open(mc(), 1));
            nextState();
            draw = true;
            break;
        case 4:
            if (SaveFile_IsDone(mc(), globals::loadGameHandle.get()) != 0)
            {
                if (mc()->fd < 0)
                    setState(0xA);
                else
                    nextState();
            }
            draw = true;
            break;
        case 5:
        {
            const GuestPtr<McManager> manager = mc();
            MapSave_AllocBuffer(city->map);
            Stage_LoadState(static_cast<int>(city.address), manager);
            SaveFile_Read(manager, static_cast<int>(port::guest(&city->clock)), 0x34); // the clock through the flags
            CityCamera_LoadState(city->cityCamera, manager);
            Player_LoadState(city->player, manager);
            Applicants_LoadState(city->applicants, manager);
            Wants_LoadState(city->wants, manager);
            Family_LoadState(manager);
            Map_LoadState(city->map, manager);
            Bag_LoadState(city->bag, manager);
            Stamina_LoadState(city->stamina, manager);
            Laptop_LoadState(city->laptop, manager);
            Event_LoadState(city->events, manager);
            globals::loadGameHandle.set(SaveFile_Close(manager));
            nextState();
            draw = true;
            break;
        }
        case 6:
            if (SaveFile_IsDone(mc(), globals::loadGameHandle.get()) != 0)
            {
                MapSave_UnpackTiles(city->map);
                nextState();
            }
            draw = true;
            break;
        case 7:
        {
            const int result = SaveFile_PrepareDir(mc(), globals::loadGameCard.get(), static_cast<int>(globals::kLoadTextDots), 0);
            if (result == 1)
                nextState();
            else if (result == 2)
                setState(0x15);
            draw = true;
            break;
        }
        case 8:
            if (SaveFile_IsDone(mc(), globals::loadGameHandle.get()) != 0)
            {
                if (SaveFile_GetResult(mc(), globals::loadGameHandle.get()) != 0)
                    setState(0xA);
                else
                {
                    globals::loadGameFade.set(0);
                    nextState();
                }
            }
            draw = true;
            break;
        case 9:
            globals::loadGameFade.set(globals::loadGameFade.get() + 0x10);
            if (globals::loadGameFade.get() <= 0x80)
            {
                draw = true;
                break;
            }
            setState(0);
            Sound_SetCity(city);
            Event_InitForCity(city->events);
            city->modeStack[0] = city_mode::kWalk;
            CityScene_StartFade(city, 2);
            freeManager();
            freeSprite();
            freeBox(globals::loadGameInfoText.address);
            WaitText_Delete();
            break;
        case 0xA:
        {
            const int result = SaveFile_PrepareDir(mc(), globals::loadGameCard.get(), static_cast<int>(globals::kLoadTextDots), 0);
            if (result != 0)
                setState(0x15);
            draw = true;
            break;
        }
        case 0x14:
            globals::loadGameTimer.set(globals::loadGameTimer.get() + 1);
            if (!(globals::loadGameTimer.get() < 0xC9))
                setState(0x15);
            draw = true;
            break;
        case 0x15:
            McManager_ClearSlots(mc());
            globals::loadGameRetryText.set(newBox(0x12, 2, -1));
            TextBox_SetText(GuestPtr<TextBox>{globals::loadGameRetryText.get()}, GuestPtr<char>{globals::kLoadTextRetry}, 0);
            TextBox_SetPos(GuestPtr<TextBox>{globals::loadGameRetryText.get()}, 0x7420, 0x81C0, 0xFF0000);
            WaitText_Set(GuestPtr<char>{globals::kLoadTextFailed});
            nextState();
            draw = true;
            break;
        case 0x16:
        {
            const uint32_t pad = Pad_Pressed(0);
            if (pad == pad::kCross)
            {
                freeBox(globals::loadGameRetryText.address);
                Sound_PlaySe(se::kDecide, 0, 0x3C, 0.0f, 0.0f);
                WaitText_Set(GuestPtr<char>{globals::kLoadTextChecking});
                setState(1);
                draw = true;
            }
            else if (pad == pad::kTriangle)
            {
                Sound_PlaySe(se::kCancel, 0, 0x3C, 0.0f, 0.0f);
                nextState();
            }
            else
                draw = true;
            break;
        }
        case 0x17:
            globals::loadGameFade.set(globals::loadGameFade.get() + 0x10);
            if (globals::loadGameFade.get() <= 0x80)
            {
                draw = true;
                break;
            }
            freeBox(globals::loadGameRetryText.address);
            freeManager();
            freeSprite();
            freeBox(globals::loadGameInfoText.address);
            WaitText_Delete();
            nextState();
            break;
        case 0x18:
            if (Sound_IsBusy() == 0)
                nextState();
            break;
        case 0x19:
            if (Sound_IsDriverBusy() == 0)
            {
                setState(0);
                return 2;
            }
            break;
        default:
            break;
        }
        if (draw)
        {
            DmaList_QueueClearZ();
            TexSprite_Draw(GuestPtr<TexSprite>{globals::loadGameSprite.get()});
            TextBox_Draw(GuestPtr<TextBox>{globals::loadGameInfoText.get()});
            if (globals::loadGameRetryText.get() != 0u)
                TextBox_Draw(GuestPtr<TextBox>{globals::loadGameRetryText.get()});
            WaitText_Draw();
            if (globals::loadGameFade.get() > 0)
            {
                DmaList_QueueClearZ();
                DmaList_QueueFade(globals::loadGameFade.get(), 0);
            }
        }
        return 0;
    }

    // Deletes everything the city scene owns, in this order: pause menu, minimap, cursor, phone calls, event manager, wants
    // window, applicants window, player, map, lights, city camera, laptop, Town's Pages, camera, status panel, the talk, the
    // markers, the notice, the overlay object; then all building types and the stage object base (flag 0). Each child is
    // deleted with flag 1 and its field cleared; the applicants window, talk, markers and overlay delete themselves through
    // their own vtables (the deleting destructor is slot 2).
    GuestPtr<CityScene> CityScene_dtor(GuestPtr<CityScene> city, int16_t deleteFlag)
    {
        if (!city)
            return city;
        // A child deleted by its destructor (flag 1), then its field cleared.
        const auto direct = [&]<typename T>(GuestPtr<T> CityScene::*member, auto destroy) {
            if (const GuestPtr<T> object = (*city).*member)
            {
                destroy(object, 1);
                (*city).*member = GuestPtr<T>{0};
            }
        };
        // A child deleted through its own vtable (at `vtableAt` in it; slot +8, the deleting destructor).
        const auto virtualDelete = [&]<typename T>(GuestPtr<T> CityScene::*member, uint32_t vtableAt) {
            if (const GuestPtr<T> object = (*city).*member)
            {
                port::callGuest<void>(port::load<uint32_t>(port::load<uint32_t>(object.address + vtableAt) + 8u), object, 1);
                (*city).*member = GuestPtr<T>{0};
            }
        };
        direct(&CityScene::pauseMenu, PauseMenu_dtor);
        direct(&CityScene::minimap, Minimap_DeletingDtor);
        direct(&CityScene::cursor, CityCursor_dtor);
        direct(&CityScene::phoneCalls, PhoneCall_DeletingDtor);
        direct(&CityScene::events, EventMgr_dtor);
        direct(&CityScene::wants, WantsWin_dtor);
        virtualDelete(&CityScene::applicants, offsetof(Applicants, vtable));
        direct(&CityScene::player, Player_DeletingDtor);
        direct(&CityScene::map, CityMap_DeletingDtor);
        direct(&CityScene::lights, LightSet_DeletingDtor);
        direct(&CityScene::cityCamera, CityCamera_DeletingDtor);
        direct(&CityScene::laptop, Laptop_dtor);
        direct(&CityScene::townPages, TownPages_dtor);
        direct(&CityScene::camera, Camera_DeletingDtor);
        direct(&CityScene::statusPanel, StatusPanel_dtor);
        virtualDelete(&CityScene::talk, offsetof(Widget, vtable));
        virtualDelete(&CityScene::markers, offsetof(Markers, vtable));
        direct(&CityScene::notice, Notice_dtor);
        virtualDelete(&CityScene::overlay, 0u);
        BldgType_DeleteAll();
        Stage_DeletingDtor(static_cast<int>(city.address), 0);
        if (0 < deleteFlag)
            sdk::operator_delete(city.address);
        return city;
    }

    // ---- the clock

    // time + (offset mod one hour), wrapped at one day (seconds). The first argument is unused.
    int Clock_AddWrap(int, int time, int offset)
    {
        int result = time + offset % 3600;
        if (result >= 86400)
            result -= 86400;
        return result;
    }

    // ---- the player's markers

    // Four marker matrices, identity moved to the offsets at 0x1B0DB0 and 0.1 down.
    GuestPtr<Markers> Markers_ctor(GuestPtr<Markers> markers)
    {
        markers->vtable = globals::kMarkersVtable;
        markers->model = globals::markersModel.get();
        markers->markerModel = globals::menuWindowModel.get();
        markers->nodes[0] = 1;
        markers->nodes[1] = 2;
        markers->nodes[2] = 3;
        markers->nodes[3] = -1;
        const GuestPtr<ps2f> offsets{globals::kMarkerOffsets};
        for (int i = 0; i < 4; ++i)
        {
            const GuestPtr<Vec4> matrix = GuestPtr<Vec4>::of(markers->matrices[4 * i]);
            Mat4_Copy(matrix, GuestPtr<Vec4>{globals::kIdentityMatrix}); // identity
            matrix[3].x = offsets[2 * i];
            matrix[3].y = offsets[2 * i + 1];
            matrix[3].z = -0.1f;
        }
        markers->visible = 0;
        markers->circleHeld = 0;
        return markers;
    }

    // The base model, then each marker's node with its matrix.
    void Markers_Draw(GuestPtr<Markers> markers)
    {
        if (markers->visible == 0)
            return;
        A3DObject_Draw(markers->model);
        for (int i = 0; i < 4; ++i)
        {
            const int node = markers->nodes[i];
            if (node == -1)
                continue;
            const GuestPtr<A3DObject> model = markers->markerModel;
            const GuestPtr<Vec4> nodeMatrix = worldMatrix(modelNode(model, node));
            for (int row = 0; row < 4; ++row)
                nodeMatrix[row] = markers->matrices[4 * i + row];
            A3DObject_DrawNode(model, node);
        }
    }

    // The building markers' Circle check (a markers method, named as a laptop one): while Circle alone (0x20) is held in the
    // city view (and `allowed`), the cursor is hidden and the markers shown, once per press, with the fourth marker on node 4
    // when laptop entry 4 is active; any other input hides them again. Returns whether they are shown.
    int Markers_CheckCircle(GuestPtr<Markers> markers, GuestPtr<CityScene> city, int allowed)
    {
        const uint32_t held = Pad_Held(0);
        if (held == pad::kCircle && CityScene_GetMode(city) == 1 && allowed != 0)
        {
            if (markers->circleHeld == 0)
            {
                city->hudVisible[2] = 0;
                markers->visible = 1;
                if ((Laptop_CountActive() & 0x10u) != 0)
                    markers->nodes[3] = 4;
            }
        }
        else
        {
            markers->circleHeld = (held & pad::kCircle) != 0 ? 1 : 0;
            if (markers->visible != 0)
            {
                city->hudVisible[2] = 1;
                markers->visible = 0;
            }
        }
        return markers->visible;
    }

    GuestPtr<Markers> Markers_dtor(GuestPtr<Markers> markers, int16_t deleteFlag)
    {
        if (markers)
        {
            markers->vtable = globals::kMarkersVtable;
            if (0 < deleteFlag)
                sdk::operator_delete(markers.address);
        }
        return markers;
    }

    PORT_FN(CityScene_ctor);
    PORT_FN(CityScene_GetMode);
    PORT_FN(CityScene_GetFade);
    PORT_FN(CityScene_InFarewellParty);
    PORT_FN(CityScene_StartFade);
    PORT_FN(CityScene_PushMode);
    PORT_FN(CityScene_PopMode);
    PORT_FN(CityScene_RecordPlacementScore);
    PORT_FN(CityScene_AddApproval);
    PORT_FN(CityScene_ApprovalTier);
    PORT_FN(CityScene_PopulationRank);
    PORT_FN(CityScene_ProsperityTier);
    PORT_FN(CityScene_ConductTier);
    PORT_FN(CityScene_MissionProgress);
    PORT_FN(CityScene_SaveGame);
    PORT_FN(CityScene_TalkEndChoosing);
    PORT_FN(CityScene_TalkSelectPerson);
    PORT_FN(CityScene_TickClock);
    PORT_FN(CityScene_SaveStep);
    PORT_FN(CityScene_AddApplicantFamily);
    PORT_FN(CityScene_StartTalk);
    PORT_FN(CityScene_UpdateApproval);
    PORT_FN(CityScene_Update);
    PORT_FN(CityScene_LoadGame);
    PORT_FN(CityScene_dtor);
    PORT_FN(Clock_AddWrap);
    PORT_FN(Markers_ctor);
    PORT_FN(Markers_Draw);
    PORT_FN(Markers_CheckCircle);
    PORT_FN(Markers_dtor);
}
