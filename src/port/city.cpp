// The city scene: its modes, clock, approval and mission progress, the frame's update and draw, and the player's markers.

#include "enhance.h"
#include "game_functions.h"
#include "game_globals.h"
#include "interface.h"
#include "lifetime.h"
#include "render.h"
#include "sdk.h"

#include <algorithm>
#include <cstddef>

namespace mm
{
    namespace
    {
        // What a save keeps of the city itself: the clock through the flags.
        constexpr int kSavedClockBytes = offsetof(CityScene, paydayScore) - offsetof(CityScene, clock);
    }

    // ---- the scene

    namespace
    {
        // The city scene: the stage object base, the starting state (6:00, the third month, approval 50, the four shown flags and
        // the city flag bit 1 set, the fade at 128), the building types loaded, and each part made in turn and kept in its field: the talk,
        // status panel, camera (placed with the eye and target vectors at kCityEye and kCityTarget), pause menu, minimap, city cursor, phone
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

    // A new city scene: 6:00 of the fourth month (months count from 0), approval 50, fine weather, prosperity and conduct in the middle,
    // everything drawn and the screen black. Then its parts: the building types, the talk session, panels, menus, cursor, phone, events,
    // lights, player, map and the rest (the bag and the stamina are the game's, kept between stages), the ground made from the stage's
    // terrain, and the mode that loads the game. The families the stage has introduced already are on the applicants' list at once;
    // a resident who was to introduce one of them gets another.
    GuestPtr<CityScene> CityScene_ctor(GuestPtr<CityScene> city)
    {
        port::GuestFrameOf<SceneCtorFrame> frame;
        Stage_ctor(city);
        city->clock = clockTime(6);
        city->monthCount = 3;
        city->approval = 50;
        city->weatherToday = weather::kClear;
        city->weatherTomorrow = weather::kClear;
        city->weatherYesterday = weather::kClear;
        city->flags = 0;
        city->flags |= city_flag::kTintByClaim;
        city->pendingApproval = 0;
        city->trafficPhase = 0;
        city->trafficTimer = 0;
        city->unk_9C = 0;
        city->waterLevel = 0.5f;
        city->prosperity = 250;
        city->prosperityCount = 0;
        city->conduct = 250;
        city->conductCount = 0;
        city->paydayScore = 0;
        city->shown[city_part::kBuildings] = 1;
        city->shown[city_part::kPeople] = 1;
        city->shown[city_part::kCursor] = 1;
        city->shown[city_part::kMinimap] = 1;
        city->talkOverlay = 0;
        city->fadeLevel = 128;
        city->fade = 0;
        city->fadeOverAll = 0;
        BldgType_LoadAll();
        city->talk = lifetime::create(Talk_ctor);
        city->statusPanel = lifetime::create(StatusPanel_ctor);
        city->camera = lifetime::create(Camera_ctor);
        frame->eye = *globals::kCityEye;
        frame->target = *globals::kCityTarget;
        Camera_SetEyeTarget(city->camera, frame.at(&SceneCtorFrame::eye), frame.at(&SceneCtorFrame::target));
        Camera_UpdateMatrices(city->camera);
        city->pauseMenu = lifetime::create(PauseMenu_ctor);
        city->minimap = lifetime::create(Minimap_ctor);
        city->cursor = lifetime::create(CityCursor_ctor);
        city->phoneCalls = lifetime::create(PhoneCall_ctor);
        city->events = lifetime::create(EventMgr_ctor);
        city->wants = lifetime::create(WantsWin_ctor);
        city->bag = globals::bagObject;
        city->stamina = globals::staminaObject;
        city->townPages = lifetime::create(TownPages_Init);
        city->laptop = lifetime::create(Laptop_ctor);
        city->cityCamera = lifetime::create(CityCamera_ctor);
        city->lights = lifetime::create(LightSet_ctor);
        city->player = lifetime::create(Player_ctor);
        city->applicants = lifetime::create(Applicants_ctor);
        city->markers = lifetime::create(Markers_ctor);
        city->notice = lifetime::create(Notice_ctor);
        city->map = lifetime::create(CityMap_ctor);
        city->overlay = null;
        TerrainGen_Generate(city->map, ptrTo(globals::stageState->terrain));
        city->modeStack[0] = city_mode::kLoadGame;
        city->modeDepth = 1;
        for (uint32_t i = 0; i < 32; ++i)
        {
            const uint32_t family = globals::stageState->introduced[i];
            if (family == 0)
                continue;
            Applicants_AddAndShow(city->applicants, family, city->monthCount, 0);
            // Residents (not vehicles) who could introduce this family introduce another one.
            const GuestPtr<MapPerson> people = city->map->people;
            for (GuestPtr<MapPerson> person = people; person != people + kPersonSlots; ++person)
            {
                const uint32_t type = person->charType;
                if (type == 0)
                    continue;
                const GuestPtr<CharClass> cls = globals::charClass(type);
                if ((cls->flags & class_flag::kVehicle) != 0)
                    continue;
                if (person->introduces != family)
                    continue;
                person->introduces = Family_PickIntroduction(person->family, person->member, city);
            }
        }
        Pad_ReleaseFocus(pad_focus::kAnyone);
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
    // of the map (kind 0 is always 100), times 100 over the families in the city; 0 without any. Unknown kinds use
    // v0 as it came in.
    int CityScene_MissionProgress(GuestPtr<CityScene> city)
    {
        int32_t value = port::guestV0();
        switch (globals::stageState->missionKind)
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
        const int32_t families = globals::familiesInCity;
        if (families == 0)
            return 0;
        int32_t percent = divide(static_cast<uint32_t>(value) * 100, families);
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
        Stage_SaveState(city, mc);
        SaveFile_Write(mc, city.field(&CityScene::clock), kSavedClockBytes);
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
        Talk_SelectPerson(city->talk, family, member);
        return city->talk->view->forcedChoice;
    }

    // One tick of the city clock: 30 seconds before 6:00, then 3. Every 110 ticks the popular flag (4) is checked: a
    // popular city loses a point of approval and the flag below 100 (or with flag kFarewellParty); otherwise, without flag kFarewellParty, it
    // becomes popular at 118 and event kManInTheLimelight is queued from 100. At midnight the month advances: holiday months (0,
    // 3, 7, 10) get flag kHolidayMonth, the weather moves on a day (tomorrow rain on every fifth month from the second, snow in
    // months 11, 0 and 1), the placement history moves, and in months 9 to 2 flag kColdGoingRound is set with a one-in-two
    // chance. The traffic lights then step (trafficTimer counts to 1000; phases from 0, 400, 500 and 900).
    void CityScene_TickClock(GuestPtr<CityScene> city)
    {
        city->clock += city->clock < clockTime(6) ? 30 : 3;
        ++globals::popularityTicks;
        if (globals::popularityTicks >= 110)
        {
            const uint32_t flags = city->flags;
            if ((flags & city_flag::kPopular) != 0)
            {
                --city->approval;
                if (city->approval < 100 || (city->flags & city_flag::kFarewellParty) != 0)
                    city->flags &= ~city_flag::kPopular;
            }
            else if ((flags & city_flag::kFarewellParty) == 0)
            {
                if (city->approval >= 118)
                    city->flags = flags | city_flag::kPopular;
                else if (city->approval >= 100)
                    Event_Trigger(city->events, event_id::kManInTheLimelight, city, null);
            }
            globals::popularityTicks = 0;
        }
        if (city->clock >= kSecondsPerDay)
        {
            city->clock -= kSecondsPerDay;
            ++city->monthCount;
            const int month = city->monthCount % 12;
            if (month == 0 || month == 3 || month == 7 || month == 10)
                city->flags |= city_flag::kHolidayMonth;
            else
                city->flags &= ~city_flag::kHolidayMonth;
            city->weatherYesterday = city->weatherToday;
            city->weatherToday = city->weatherTomorrow;
            if (city->monthCount % 5 == 2)
            {
                const int m = city->monthCount % 12;
                city->weatherTomorrow = m == 11 || m == 0 || m == 1 ? weather::kSnow : weather::kRain;
            }
            else
                city->weatherTomorrow = weather::kClear;
            CityMap_PushNewBuildings(city->map);
            city->flags &= ~city_flag::kColdGoingRound;
            if ((month < 3 || month >= 9) && (Random_TimerMix() & 0x100) < 64)
                city->flags |= city_flag::kColdGoingRound;
        }
        ++city->trafficTimer;
        if (city->trafficTimer >= 1000)
            city->trafficTimer = 0;
        const int timer = city->trafficTimer;
        city->trafficPhase = timer < 400 ? 0 : timer < 500 ? 1 : timer < 900 ? 2 : 3;
    }

    // One call per frame of the save: state 0 opens the file (made if need be), 1 waits for it (an open that failed, a negative
    // descriptor, ends it with 2), 2 packs the map's tiles and starts the write, 3 waits for the write, frees the pack buffer
    // and ends with 1 (done) or 2 (the write failed). The other states do nothing. 0 while it is not finished.
    int CityScene_SaveStep(GuestPtr<CityScene> city, GuestPtr<McManager> mc)
    {
        if (globals::saveStepStarted == 0)
        {
            globals::saveStepState = 0;
            globals::saveStepStarted = 1;
        }
        const auto advance = [&] { ++globals::saveStepState; };
        switch (globals::saveStepState)
        {
        case 0:
            globals::saveStepRequest = SaveFile_Open(mc, card_file::kCreate | card_file::kRead | card_file::kWrite);
            advance();
            return 0;
        case 1:
            if (SaveFile_IsDone(mc, globals::saveStepRequest) == 0)
                return 0;
            if (mc->fd < 0)
            {
                globals::saveStepState = 0;
                return 2;
            }
            advance();
            return 0;
        case 2:
            MapSave_PackTiles(city->map);
            globals::saveStepRequest = CityScene_SaveGame(city, mc);
            advance();
            return 0;
        case 3:
            if (SaveFile_IsDone(mc, globals::saveStepRequest) == 0)
                return 0;
            MapSave_FreeBuffer(city->map);
            globals::saveStepState = 0;
            return SaveFile_GetResult(mc, globals::saveStepRequest) < 0 ? 2 : 1;
        default:
            return 0;
        }
    }

    // Adds the family to the applicants (with the month count) and shows it when `select` is not 0; then every resident of a
    // class that counts (flag kVehicle clear) whose introduction is this family gets a new one.
    void CityScene_AddApplicantFamily(GuestPtr<CityScene> city, uint32_t family, int select)
    {
        Applicants_AddAndShow(city->applicants, family, city->monthCount, select);
        const GuestPtr<MapPerson> people = city->map->people;
        for (GuestPtr<MapPerson> person = people; person != people + kPersonSlots; ++person)
        {
            const uint32_t type = person->charType;
            if (type == 0)
                continue;
            const GuestPtr<CharClass> cls = globals::charClass(type);
            if ((cls->flags & class_flag::kVehicle) != 0 || person->introduces != family)
                continue;
            person->introduces = Family_PickIntroduction(person->family, person->member, city);
        }
    }

    // Starts a talk (mm_Talk_Start on the city's session): when it starts, the city's mode stack moves one place down
    // with mode kTalk (the talk) on top, and the applicants window is set to 2. 1 when it started, otherwise 0. `origin` is
    // how the talk began (talk_origin): the cursor, the town pages, an event actor at a person, or a phone call (also the town
    // pages for a family without a home while stage flag kEveryoneFriend is set).
    int CityScene_StartTalk(GuestPtr<CityScene> city, int byFamily, int target, int member, int origin)
    {
        if (Talk_Start(city->talk, byFamily, target, member, origin, city) == 0)
            return 0;
        for (int i = 3; i >= 0; --i)
            city->modeStack[i + 1] = city->modeStack[i];
        city->modeStack[0] = city_mode::kTalk;
        ++city->modeDepth;
        city->applicants->enabled = 2;
        return 1;
    }

    // Every sixth call the approval rating (approval) takes one step towards the pending change (pendingApproval), is kept within -99 and 120,
    // and the status panel is refreshed when it moved.
    void CityScene_UpdateApproval(GuestPtr<CityScene> city)
    {
        if (globals::approvalStarted == 0)
        {
            globals::approvalTicks = 0;
            globals::approvalStarted = 1;
        }
        const int32_t ticks = globals::approvalTicks + 1;
        globals::approvalTicks = ticks;
        if (ticks < 6)
            return;
        globals::approvalTicks = 0;
        bool moved = false;
        const int32_t pending = city->pendingApproval;
        if (pending > 0)
        {
            ++city->approval;
            moved = true;
            city->pendingApproval = pending - 1;
        }
        else if (pending < 0)
        {
            --city->approval;
            moved = true;
            ++city->pendingApproval;
        }
        city->approval = std::clamp<int32_t>(city->approval, -99, 120);
        if (moved)
            StatusPanel_Update(city->statusPanel, city);
    }

    namespace
    {
        void tickMap(GuestPtr<CityScene> city) { port::callGuest<int64_t>(city->map->vtable->tick, city->map, city); }

        // Square (Circle not held) opens the laptop, Select the pause menu; otherwise the whole city goes on, and with Circle held the pad
        // picks the phone or the chalk (up, left), the applicants (down) or the Town's Pages (right, once owned).
        void walkAbout(GuestPtr<CityScene> city)
        {
            if (padPressed(pad::kSquare) && !padHeld(pad::kCircle))
                CityScene_PushMode(city, city_mode::kLaptop);
            else if (padPressed(pad::kSelect) && !padHeld(pad::kCircle))
                CityScene_PushMode(city, city_mode::kPause);
            else
            {
                CityScene_TickClock(city);
                const int pad = PhoneCall_Update(city->phoneCalls, city);
                StatusPanel_Update(city->statusPanel, city);
                Player_Update(city->player, city);
                CityCamera_Update(city->cityCamera, city);
                tickMap(city);
                Applicants_Update(city->applicants, city);
                WantsWin_Update(city->wants, city);
                Event_Update(city->events, city);
                CityCursor_Update(city->cursor, city, pad);
                Markers_CheckCircle(city->markers, city, pad);
                if (city->modeStack[0] == city_mode::kWalk && pad != 0 && padHeld(pad::kCircle))
                {
                    if (padPressed(pad::kUp))
                        Player_SetMode(city->player, player_mode::kPhone);
                    else if (padPressed(pad::kDown))
                        CityScene_PushMode(city, city_mode::kApplicants);
                    else if (padPressed(pad::kLeft))
                        Player_SetMode(city->player, player_mode::kChalk);
                    else if (padPressed(pad::kRight) && (Laptop_CountActive() & (1u << laptop_entry::kTownPages)) != 0)
                        CityScene_PushMode(city, city_mode::kTownPages);
                }
            }
        }

        // Under the developers' unlock: Select and Start end the scene (with L2 the stage goes back one), Start with up or down changes the
        // approval.
        void developerButtons(GuestPtr<CityScene> city)
        {
            if ((Pad_Held(0) & (pad::kSelect | pad::kStart)) == (pad::kSelect | pad::kStart))
            {
                if (padHeld(pad::kL2))
                    --globals::stageState->stage;
                city->flags |= city_flag::kSceneEnds;
            }
            if (padHeld(pad::kStart))
            {
                if (padPressed(pad::kUp))
                    city->pendingApproval += 10;
                if (padPressed(pad::kDown))
                    city->pendingApproval -= 10;
            }
        }

        // A new city until 6:14.
        void firstMorning(GuestPtr<CityScene> city)
        {
            CityScene_TickClock(city);
            if (city->clock >= clockTime(6, 14))
            {
                city->modeStack[0] = city_mode::kWalk;
                Pad_ReleaseFocus(pad_focus::kFirstMorning);
            }
            StatusPanel_Update(city->statusPanel, city);
            Player_Update(city->player, city);
            CityCamera_Update(city->cityCamera, city);
            tickMap(city);
            Applicants_Update(city->applicants, city);
            WantsWin_Update(city->wants, city);
            PhoneCall_Update(city->phoneCalls, city);
        }

        // Sky, terrain, buildings, people, the player, the water and the weather, with a talk's two passes where they belong.
        void drawWorld(GuestPtr<CityScene> city)
        {
            if (port::enhance::widescreen() != 1.0f) // enhancement: this frame is drawn with the wider view (enhance.h)
                port::enhance::wideFrames().fetch_add(1, std::memory_order_relaxed);
            DmaList_QueueClearZ();
            port::enhance::markFrameList(port::enhance::Span::Sky);
            Sky_Draw(city->cityCamera);
            // enhancement (MMPC_WIDESCREEN): the renderer takes in the wider view through this camera's upload (enhance.h)
            port::enhance::markFrameList(port::enhance::Span::WorldCamera);
            Packet_Draw(ptrTo(city->cityCamera->base.packet));
            const GuestPtr<CityCamera> camera = city->cityCamera;
            const int zoom = CityCamera_GetZoomLevel(camera, city);
            LightSet_UpdateByClock(city->lights, city->clock, city->weatherToday);
            Terrain_Draw(city->map, ptrTo(camera->base.view), ptrTo(camera->base.eye), zoom, city->weatherToday, city->clock,
                         city->waterLevel);
            CityRender_DrawTerrain(city->map, city);
            DmaList_QueueGsDefaults();
            if (city->shown[city_part::kBuildings] != 0)
            {
                LightSet_SelectProgram(city->lights, 1);
                CityRender_CollectObjects(city->map, city);
            }
            if (city->modeStack[0] == city_mode::kTalk)
                callVirtual(city->talk, &WidgetVtable::draw, 0);
            LightSet_SelectProgram(city->lights, 0);
            Perf_AdaptDrawRange();
            if (city->shown[city_part::kPeople] != 0)
            {
                CityRender_UpdatePeople(city->map, city);
                Player_Draw(city->player, city);
            }
            if (city->modeStack[0] == city_mode::kTalk)
                callVirtual(city->talk, &WidgetVtable::draw, 1);
            CityRender_DrawWater(city->map, city);
            const int32_t today = city->weatherToday;
            if (today == weather::kRain)
                CityRender_DrawWeather(city->map, city, 0, ptrTo(city->cityCamera->base.view));
            else if (today == weather::kSnow)
                CityRender_DrawWeather(city->map, city, 1, ptrTo(city->cityCamera->base.view));
            CityRender_DrawPlacement(city->map, 0);
            CityRender_DrawPlacement(city->map, 1);
            CityRender_DrawClaimMet(city->map);
            DmaList_QueueGsDefaults();
            LightSet_SelectProgram(city->lights, 0);
        }

        // The minimap, the phone, the markers, the mode's window, the applicants, the cursor, the status panel and the notice.
        void drawInterface(GuestPtr<CityScene> city)
        {
            port::enhance::markFrameList(port::enhance::Span::Hud); // enhancement (MMPC_WIDESCREEN): the HUD starts here
            if (port::enhance::extrasNow()) // enhancement: the extras pass draws the rest of a wider or longer view (extras.cpp)
                port::enhance::noteCityWorld(city.address);
            Packet_Draw(ptrTo(city->camera->packet));
            DmaList_QueueClearZ();
            if (city->shown[city_part::kMinimap] != 0 && (globals::stageState->flags & stage_flag::kMinimap) != 0)
                Minimap_Draw(city->minimap);
            PhoneCall_Draw(city->phoneCalls);
            Markers_Draw(city->markers);
            switch (city->modeStack[0])
            {
            case city_mode::kLaptop:
                Laptop_Draw(city->laptop);
                break;
            case city_mode::kTalk:
                callVirtual(city->talk, &WidgetVtable::draw, 2);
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
            if (city->shown[city_part::kCursor] != 0)
                CityCursor_Draw(city->cursor);
            StatusPanel_Draw(city->statusPanel);
            if (city->overlay)
                callVirtual(city->overlay, &PartyPopupVtable::draw, 2);
            Notice_Draw(city->notice);
        }

        // A talk's overlay, the fade and its next step.
        void drawFade(GuestPtr<CityScene> city)
        {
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
                    city->fadeLevel = city->fade + 128;
                }
            }
        }
    }

    // One frame of the city scene: the building types are called with the clock, then the mode's update runs (modeStack[0]), then the
    // approval, an event's overlay and the notices, and everything is drawn. The applicants and the placing of a home answer with the mode
    // to go to. Loading a game answers with its own result, the pause menu with 2 when it is done; else the answer is 1 when the scene ends
    // (the city sound state reset and the member meters cleared) and 0 while it goes on.
    uint32_t CityScene_Update(GuestPtr<CityScene> city)
    {
        port::GuestFrame<0x50> frame;
        BldgType_CallAll(city->clock);
        const int32_t mode = city->modeStack[0];
        switch (mode)
        {
        case city_mode::kLoadGame:
            DmaList_QueueClearScreen();
            return CityScene_LoadGame(city);
        case city_mode::kWalk:
            walkAbout(city);
            if ((globals::stageState->flags & stage_flag::kEveryoneFriend) != 0)
                developerButtons(city);
            break;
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
            callVirtual(city->talk, &WidgetVtable::update);
            StatusPanel_Update(city->statusPanel, city);
            break;
        case city_mode::kPause:
            if (PauseMenu_Update(city->pauseMenu, city) != 0)
            {
                Sound_SetCity(null);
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
            firstMorning(city);
            break;
        default:
            break;
        }
        CityScene_UpdateApproval(city);
        if (city->overlay)
            callVirtual(city->overlay, &PartyPopupVtable::update, city);
        Notice_Tick(city->notice);
        drawWorld(city);
        drawInterface(city);
        drawFade(city);
        if ((city->flags & city_flag::kSceneEnds) == 0)
            return 0;
        Sound_SetCity(null);
        MemberMeters_Reset(globals::friendshipCounts);
        return 1;
    }

    namespace
    {
        // Loading a saved game (loadGameState).
        enum : int32_t
        {
            kStarts = 0,        // from the title: the wait text, the picture and a memory card manager; else the new city begins
            kLooksForSave = 1,  // fades in, until the card shows the chosen save with the time it had
            kChecksFolder = 2,
            kOpensFile = 3,
            kFileOpens = 4,
            kReads = 5,         // every part of the city, in the order they were saved
            kUnpacksTiles = 6,  // once the file is closed
            kLeavesFolder = 7,
            kChecksResult = 8,
            kFinishes = 9,      // fades out, then the city begins
            kReadFailed = 10,
            kNoCard = 20,       // a message for 200 frames
            kAsksAgain = 21,
            kWaitsForAnswer = 22, // Cross looks for the save again, Triangle gives up
            kGivesUp = 23,      // fades out, everything is freed
            kSoundEnds = 24,
            kDriverEnds = 25,
        };

        bool sameMinute(const CardTime &a, const CardTime &b)
        {
            return a.year == b.year && a.month == b.month && a.day == b.day && a.hour == b.hour && a.minute == b.minute;
        }
    }

    // Loading a saved game, one step a call. Returns 0 while it goes on, 2 when it ended without a load.
    int CityScene_LoadGame(GuestPtr<CityScene> city)
    {
        if (globals::loadGameStarted == 0)
        {
            globals::loadGameState = kStarts;
            globals::loadGameStarted = 1;
        }
        const auto nextState = [&]() { ++globals::loadGameState; };
        // The wait texts, the sprite and the manager, freed (the manager first only when asked).
        const auto freeManager = [&]() {
            if (const GuestPtr<McManager> manager = city->loadCard)
            {
                city->loadCard = null;
                McManager_dtor(manager, 1);
            }
        };
        const auto freeSprite = [&]() {
            lifetime::destroyVirtual(*globals::loadGameSprite.ptr());
            globals::loadGameSprite = null;
        };
        bool draw = false;
        switch (globals::loadGameState)
        {
        case kStarts:
            if (globals::loadGameFromTitle == 0)
            {
                city->modeStack[0] = city_mode::kFirstMorning;
                Pad_TakeFocus(pad_focus::kFirstMorning, -1);
                CityScene_StartFade(city, 2);
                Sound_SetCity(city);
            }
            else
            {
                globals::loadGameFromTitle = 0;
                globals::loadGameInfoText = lifetime::newTextBox(20, 3, -2);
                TextBox_SetText(globals::loadGameInfoText, globals::loadedSaveInfo, 0);
                TextBox_SetPos(globals::loadGameInfoText, screen::x(90), screen::y(50), screen::kMenu);
                TextBox_SetCharSize(globals::loadGameInfoText, 0, screen::size(11), 0, screen::size(14));
                globals::loadGameRetryText = null;
                WaitText_Create(globals::kLoadTextLoading);
                const GuestPtr<TexSprite> sprite = lifetime::create(TexSprite_Load,
                                                                  globals::kPathReportTex, 1);
                globals::loadGameSprite = sprite;
                TexSprite_SetPosScale(globals::loadGameSprite, 0, 0, 1, 2.0f, 2.0f);
                const GuestPtr<McManager> manager = lifetime::create(McManager_ctor);
                city->loadCard = manager;
                McManager_ClearSlots(city->loadCard);
                globals::loadGameFade = 128;
                nextState();
                draw = true;
            }
            break;
        case kLooksForSave:
        {
            McManagerUpdate(city->loadCard);
            if (globals::loadGameFade > 0)
            {
                globals::loadGameFade -= 16;
                if (globals::loadGameFade < 0)
                    globals::loadGameFade = 0;
            }
            const int status = McManager_GetCardStatus(city->loadCard, globals::loadGameCard);
            draw = true;
            if (status == card_status::kChecking)
                break;
            if (status == card_status::kUnformatted)
            {
                globals::loadGameState = kAsksAgain;
                break;
            }
            if (status == card_status::kNoCard)
            {
                WaitText_Set(globals::kLoadTextNoCard);
                WaitText_Append(globals::loadGameCard != 0 ? globals::kLoadTextSlot2 : globals::kLoadTextSlot1);
                globals::loadGameTimer = 0;
                globals::loadGameState = kNoCard;
                break;
            }
            const GuestPtr<CardDirEntry> loaded = globals::loadedSaveEntry();
            const GuestPtr<CardDirEntry> entry = McManager_FindSave(city->loadCard, ptrTo(loaded->name),
                                                                    globals::loadGameCard);
            if (!entry)
            {
                globals::loadGameState = kAsksAgain;
                break;
            }
            if (!sameMinute(entry->modified, loaded->modified)) // another save has taken its place
            {
                globals::loadGameState = kAsksAgain;
                break;
            }
            WaitText_Set(globals::kLoadTextLoading);
            McManager_ResetState(city->loadCard);
            nextState();
            break;
        }
        case kChecksFolder:
        {
            const int result = SaveFile_PrepareDir(city->loadCard, globals::loadGameCard,
                                                   ptrTo(globals::loadedSaveEntry()->name), 0);
            if (result == 1)
                nextState();
            else if (result == 2)
                globals::loadGameState = kReadFailed;
            draw = true;
            break;
        }
        case kOpensFile:
            globals::loadGameHandle = SaveFile_Open(city->loadCard, card_file::kRead);
            nextState();
            draw = true;
            break;
        case kFileOpens:
            if (SaveFile_IsDone(city->loadCard, globals::loadGameHandle) != 0)
            {
                if (city->loadCard->fd < 0)
                    globals::loadGameState = kReadFailed;
                else
                    nextState();
            }
            draw = true;
            break;
        case kReads:
        {
            const GuestPtr<McManager> manager = city->loadCard;
            MapSave_AllocBuffer(city->map);
            Stage_LoadState(city, manager);
            SaveFile_Read(manager, city.field(&CityScene::clock), kSavedClockBytes);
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
            globals::loadGameHandle = SaveFile_Close(manager);
            nextState();
            draw = true;
            break;
        }
        case kUnpacksTiles:
            if (SaveFile_IsDone(city->loadCard, globals::loadGameHandle) != 0)
            {
                MapSave_UnpackTiles(city->map);
                nextState();
            }
            draw = true;
            break;
        case kLeavesFolder:
        {
            const int result = SaveFile_PrepareDir(city->loadCard, globals::loadGameCard, globals::kLoadTextDots, 0);
            if (result == 1)
                nextState();
            else if (result == 2)
                globals::loadGameState = kAsksAgain;
            draw = true;
            break;
        }
        case kChecksResult:
            if (SaveFile_IsDone(city->loadCard, globals::loadGameHandle) != 0)
            {
                if (SaveFile_GetResult(city->loadCard, globals::loadGameHandle) != 0)
                    globals::loadGameState = kReadFailed;
                else
                {
                    globals::loadGameFade = 0;
                    nextState();
                }
            }
            draw = true;
            break;
        case kFinishes:
            globals::loadGameFade += 16;
            if (globals::loadGameFade <= 128)
            {
                draw = true;
                break;
            }
            globals::loadGameState = kStarts;
            Sound_SetCity(city);
            Event_InitForCity(city->events);
            city->modeStack[0] = city_mode::kWalk;
            CityScene_StartFade(city, 2);
            freeManager();
            freeSprite();
            lifetime::destroy(*globals::loadGameInfoText.ptr());
            WaitText_Delete();
            break;
        case kReadFailed:
        {
            const int result = SaveFile_PrepareDir(city->loadCard, globals::loadGameCard, globals::kLoadTextDots, 0);
            if (result != 0)
                globals::loadGameState = kAsksAgain;
            draw = true;
            break;
        }
        case kNoCard:
            ++globals::loadGameTimer;
            if (globals::loadGameTimer >= 201)
                globals::loadGameState = kAsksAgain;
            draw = true;
            break;
        case kAsksAgain:
            McManager_ClearSlots(city->loadCard);
            globals::loadGameRetryText = lifetime::newTextBox(18, 2, -1);
            TextBox_SetText(globals::loadGameRetryText, globals::kLoadTextRetry, 0);
            TextBox_SetPos(globals::loadGameRetryText, screen::x(130), screen::y(140), screen::kMenu);
            WaitText_Set(globals::kLoadTextFailed);
            nextState();
            draw = true;
            break;
        case kWaitsForAnswer:
        {
            const uint32_t pad = Pad_Pressed(0);
            if (pad == pad::kCross)
            {
                lifetime::destroy(*globals::loadGameRetryText.ptr());
                playSound(se::kDecide);
                WaitText_Set(globals::kLoadTextChecking);
                globals::loadGameState = kLooksForSave;
                draw = true;
            }
            else if (pad == pad::kTriangle)
            {
                playSound(se::kCancel);
                nextState();
            }
            else
                draw = true;
            break;
        }
        case kGivesUp:
            globals::loadGameFade += 16;
            if (globals::loadGameFade <= 128)
            {
                draw = true;
                break;
            }
            lifetime::destroy(*globals::loadGameRetryText.ptr());
            freeManager();
            freeSprite();
            lifetime::destroy(*globals::loadGameInfoText.ptr());
            WaitText_Delete();
            nextState();
            break;
        case kSoundEnds:
            if (Sound_IsBusy() == 0)
                nextState();
            break;
        case kDriverEnds:
            if (Sound_IsDriverBusy() == 0)
            {
                globals::loadGameState = kStarts;
                return 2;
            }
            break;
        default:
            break;
        }
        if (draw)
        {
            DmaList_QueueClearZ();
            TexSprite_Draw(globals::loadGameSprite);
            TextBox_Draw(globals::loadGameInfoText);
            if (globals::loadGameRetryText)
                TextBox_Draw(globals::loadGameRetryText);
            WaitText_Draw();
            if (globals::loadGameFade > 0)
            {
                DmaList_QueueClearZ();
                DmaList_QueueFade(globals::loadGameFade, 0);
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
                (*city).*member = null;
            }
        };
        direct(&CityScene::pauseMenu, PauseMenu_dtor);
        direct(&CityScene::minimap, Minimap_DeletingDtor);
        direct(&CityScene::cursor, CityCursor_dtor);
        direct(&CityScene::phoneCalls, PhoneCall_DeletingDtor);
        direct(&CityScene::events, EventMgr_dtor);
        direct(&CityScene::wants, WantsWin_dtor);
        lifetime::destroyVirtual(city->applicants);
        direct(&CityScene::player, Player_DeletingDtor);
        direct(&CityScene::map, CityMap_DeletingDtor);
        direct(&CityScene::lights, LightSet_DeletingDtor);
        direct(&CityScene::cityCamera, CityCamera_DeletingDtor);
        direct(&CityScene::laptop, Laptop_dtor);
        direct(&CityScene::townPages, TownPages_dtor);
        direct(&CityScene::camera, Camera_DeletingDtor);
        direct(&CityScene::statusPanel, StatusPanel_dtor);
        lifetime::destroyVirtual(city->talk);
        lifetime::destroyVirtual(city->markers);
        direct(&CityScene::notice, Notice_dtor);
        lifetime::destroyVirtual(city->overlay);
        BldgType_DeleteAll();
        Stage_DeletingDtor(city, 0);
        if (0 < deleteFlag)
            sdk::operator_delete(city);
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

    // Four marker matrices, identity moved to the offsets at kMarkerOffsets and 0.1 down.
    GuestPtr<Markers> Markers_ctor(GuestPtr<Markers> markers)
    {
        markers->vtable = globals::kMarkersVtable;
        markers->model = globals::markersModel;
        markers->markerModel = globals::menuWindowModel;
        markers->nodes[0] = 1;
        markers->nodes[1] = 2;
        markers->nodes[2] = 3;
        markers->nodes[3] = -1;
        const GuestPtr<ps2f> offsets{globals::kMarkerOffsets};
        for (int i = 0; i < 4; ++i)
        {
            const GuestPtr<Vec4> matrix = ptrTo(markers->matrices[4 * i]);
            Mat4_Copy(matrix, globals::kIdentityMatrix); // identity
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
        if (held == pad::kCircle && CityScene_GetMode(city) == city_mode::kWalk && allowed != 0)
        {
            if (markers->circleHeld == 0)
            {
                city->shown[city_part::kCursor] = 0;
                markers->visible = 1;
                if ((Laptop_CountActive() & (1u << laptop_entry::kTownPages)) != 0)
                    markers->nodes[3] = 4;
            }
        }
        else
        {
            markers->circleHeld = (held & pad::kCircle) != 0 ? 1 : 0;
            if (markers->visible != 0)
            {
                city->shown[city_part::kCursor] = 1;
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
                sdk::operator_delete(markers);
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
