// Mission bot (MMPC_AUTOPLAY=bot): a test player for the whole game. It reads the game's state through the readable port's
// structs and plays with the pad, as a player would: it walks up to residents and talks to them, answers phone calls, goes
// through the talks' menus, and places the families that apply. Its aim is coverage of the game's own triggers, not to
// play well: it prefers residents who fit an event that has not started yet (the event table in guest memory, EventType),
// and it logs every event type that starts and ends, the stages, the months and anything that looks stuck, into a report.
//
// Cheats only make the run shorter and never start anything themselves: the player is moved next to the resident it wants
// (instead of walking there) and to a place for an applicant's home, and the money can be kept topped up. With
// MMPC_BOT_TOUR=1 it uses the game's own developer combination instead (stage flag 2, Circle + Start + Select in the city)
// to end each stage after a while, which goes through every stage, briefing, mission movie and the ending quickly.
// Base-game bugs stay as they are: the bot changes no game code, and the lockstep runs compare the port with the original.
//
// Switches (all optional):
//   MMPC_BOT_REPORT=<file>      the JSON report (written each game month and at the end), default bot_report.json
//   MMPC_BOT_CHEATS=<list>      teleport,money (the default) or none; devmode adds stage flag 2 (families apply more
//                               readily, the game's own approval keys)
//   MMPC_BOT_TOUR=1             end each stage with the game's own combination after MMPC_BOT_TOUR_FRAMES city frames (900)
//   MMPC_BOT_STOP_STAGE=<n>     exit when stage n starts; MMPC_BOT_FRAMES=<n> exit after n city frames
//   MMPC_BOT_HANG=<frames>      city frames without the clock moving that count as a hang (default 3600)
//   MMPC_BOT_SEED=<n>           the bot's own random choices (the game's randomness is untouched)
// Run it headless and fast: PS2X_HEADLESS=1 PS2X_TURBO=1 MMPC_SKIP_MOVIES=1 (headless runs skip the emulated drawing).

#include "game_functions.h"
#include "game_globals.h"
#include "port.h"
#include "ps2_runtime.h"
#include "runtime/ps2_frame_skip.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace mm::bot
{
    namespace
    {
        // Raw pad bits as the runtime takes them (the game sees them byte-swapped).
        constexpr uint16_t kSelect = 0x0001u, kStart = 0x0008u, kUp = 0x0010u, kRight = 0x0020u, kDown = 0x0040u,
                           kLeft = 0x0080u, kTriangle = 0x1000u, kCircle = 0x2000u, kCross = 0x4000u;

        // City modes (CityScene.modeStack[0]).
        constexpr int32_t kModeCity = 1, kModeLaptop = 2, kModeApplicantsA = 3, kModeApplicantsB = 4, kModeTalk = 5,
                          kModePause = 6;

        struct Config
        {
            std::string report = "bot_report.json";
            bool teleport = true, money = true, devmode = false, tour = false;
            uint32_t tourFrames = 900, hangFrames = 3600, maxFrames = 0, seed = 0x13572468u;
            int32_t stopStage = -1;
        };

        const char *env(const char *name)
        {
            const char *value = std::getenv(name);
            return value && value[0] != '\0' ? value : nullptr;
        }

        const Config &config()
        {
            static const Config c = [] {
                Config out;
                if (const char *v = env("MMPC_BOT_REPORT"))
                    out.report = v;
                if (const char *v = env("MMPC_BOT_CHEATS"))
                {
                    const std::string list = v;
                    out.teleport = list.find("teleport") != std::string::npos;
                    out.money = list.find("money") != std::string::npos;
                    out.devmode = list.find("devmode") != std::string::npos;
                }
                if (const char *v = env("MMPC_BOT_TOUR"))
                    out.tour = v[0] == '1';
                if (const char *v = env("MMPC_BOT_TOUR_FRAMES"))
                    out.tourFrames = static_cast<uint32_t>(std::strtoul(v, nullptr, 10));
                if (const char *v = env("MMPC_BOT_HANG"))
                    out.hangFrames = static_cast<uint32_t>(std::strtoul(v, nullptr, 10));
                if (const char *v = env("MMPC_BOT_FRAMES"))
                    out.maxFrames = static_cast<uint32_t>(std::strtoul(v, nullptr, 10));
                if (const char *v = env("MMPC_BOT_STOP_STAGE"))
                    out.stopStage = static_cast<int32_t>(std::strtol(v, nullptr, 10));
                if (const char *v = env("MMPC_BOT_SEED"))
                    out.seed = static_cast<uint32_t>(std::strtoul(v, nullptr, 0));
                std::cerr << "[bot] report " << out.report << ", cheats" << (out.teleport ? " teleport" : "")
                          << (out.money ? " money" : "") << (out.devmode ? " devmode" : "") << (out.tour ? ", tour" : "")
                          << ", hang after " << out.hangFrames << " frames" << std::endl;
                return out;
            }();
            return c;
        }

        bool debug()
        {
            static const bool on = env("MMPC_BOT_DEBUG") != nullptr;
            return on;
        }

        uint32_t g_rng = 0;
        uint32_t nextRandom(uint32_t range)
        {
            if (g_rng == 0)
                g_rng = config().seed | 1u;
            g_rng ^= g_rng << 13;
            g_rng ^= g_rng >> 17;
            g_rng ^= g_rng << 5;
            return range == 0 ? 0 : g_rng % range;
        }

        std::string eventTitle(uint32_t kind)
        {
            std::string out;
            const uint32_t at = globals::eventType(kind).address;
            for (uint32_t i = 0; i < 0x20; ++i)
            {
                const char ch = static_cast<char>(port::load<uint8_t>(at + i));
                if (ch == '\0')
                    break;
                out.push_back(ch == '"' || ch == '\\' ? '\'' : ch);
            }
            return out;
        }

        // ---- what the run saw

        struct EventSeen
        {
            uint32_t starts = 0, ends = 0;
            std::string first; // when it first started
        };

        struct State
        {
            uint32_t cityFrames = 0, totalFrames = 0;
            int32_t stage = -2, month = -1, lastClock = -1;
            uint32_t clockStill = 0;
            std::map<uint32_t, EventSeen> events;
            std::set<uint32_t> running;  // event kinds in a talk record or an event slot last frame
            std::vector<std::string> milestones, problems;
            uint32_t talks = 0, buildingTalks = 0, calls = 0, placed = 0, placeFails = 0, aimFails = 0;
            int32_t modeDepth = 0;
            bool talkDone = false;      // the talk's conversation reached its end
            uint32_t menuPicks = 0, menuDowns = 0; // menu choices made in this talk, Down presses towards the last entry
            uint32_t lastApplicantsFrame = 0;      // city frame the applicants list was last opened
            std::set<uint32_t> placedTypes;
            int32_t population = 0, approval = 0, money = 0;
            // the bot's own plan
            int32_t step = 0;           // 0 choose, 1 aiming at a person, 2 in the applicants panel, 3 placing
            uint32_t stepFrames = 0;
            uint32_t modeFrames = 0;    // city frames in the current city mode
            uint32_t aimPerson = 0;
            uint32_t placeTries = 0;
            uint16_t held = 0;
            uint32_t holdFrames = 0, gapFrames = 0;
            std::map<uint32_t, uint32_t> lastTalkFrame; // person -> city frame of the bot's last talk with them
            uint32_t tourFramesInStage = 0;
            bool reported = false;
        };

        State &state()
        {
            static State s;
            return s;
        }

        std::string when(GuestPtr<CityScene> city)
        {
            std::ostringstream o;
            const int32_t clock = city->clock;
            o << "stage " << globals::stageState()->stage << " month " << city->monthCount << " " << (clock / 3600) % 24 << ":"
              << ((clock / 60) % 60 < 10 ? "0" : "") << (clock / 60) % 60;
            return o.str();
        }

        void writeReport(const char *why)
        {
            State &s = state();
            std::ofstream out(config().report, std::ios::binary | std::ios::trunc);
            if (!out)
                return;
            out << "{\n  \"why\": \"" << why << "\",\n  \"city_frames\": " << s.cityFrames << ",\n  \"frames\": " << s.totalFrames
                << ",\n  \"stage\": " << s.stage << ",\n  \"month\": " << s.month << ",\n  \"population\": " << s.population
                << ",\n  \"approval\": " << s.approval << ",\n  \"money\": " << s.money << ",\n  \"talks\": " << s.talks
                << ",\n  \"calls\": " << s.calls << ",\n  \"building_talks\": " << s.buildingTalks << ",\n  \"aim_fails\": " << s.aimFails << ",\n  \"placed\": " << s.placed << ",\n  \"place_fails\": " << s.placeFails
                << ",\n  \"placed_types\": [";
            bool first = true;
            for (uint32_t t : s.placedTypes)
            {
                out << (first ? "" : ", ") << t;
                first = false;
            }
            out << "],\n  \"events\": {";
            first = true;
            for (const auto &[kind, seen] : s.events)
            {
                out << (first ? "\n" : ",\n") << "    \"" << kind << "\": {\"title\": \"" << eventTitle(kind) << "\", \"starts\": " << seen.starts
                    << ", \"ends\": " << seen.ends << ", \"first\": \"" << seen.first << "\"}";
                first = false;
            }
            out << "\n  },\n  \"milestones\": [";
            first = true;
            for (const std::string &m : s.milestones)
            {
                out << (first ? "\n" : ",\n") << "    \"" << m << "\"";
                first = false;
            }
            out << "\n  ],\n  \"problems\": [";
            first = true;
            for (const std::string &m : s.problems)
            {
                out << (first ? "\n" : ",\n") << "    \"" << m << "\"";
                first = false;
            }
            out << "\n  ]\n}\n";
        }

        void milestone(const std::string &text)
        {
            state().milestones.push_back(text);
            std::cerr << "[bot] " << text << std::endl;
        }

        void problem(const std::string &text)
        {
            state().problems.push_back(text);
            std::cerr << "[bot] PROBLEM " << text << std::endl;
            writeReport("problem");
        }

        [[noreturn]] void finish(const char *why)
        {
            std::cerr << "[bot] done: " << why << std::endl;
            writeReport(why);
            std::exit(0);
        }

        // ---- watching

        void watchEvents(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<EventMgr> events = city->events;
            std::set<uint32_t> now;
            for (int i = 0; i < 2; ++i)
            {
                const GuestPtr<EventData> record = events->talks[i];
                if (record && record->kind != 0)
                    now.insert(record->kind);
            }
            for (const EventSlot &slot : events->slots)
                if (slot.kind != 0)
                    now.insert(slot.kind);
            for (uint32_t kind : now)
                if (!s.running.count(kind))
                {
                    EventSeen &seen = s.events[kind];
                    if (seen.starts++ == 0)
                    {
                        seen.first = when(city);
                        std::cerr << "[bot] event " << kind << " \"" << eventTitle(kind) << "\" first started, " << seen.first << std::endl;
                    }
                }
            for (uint32_t kind : s.running)
                if (!now.count(kind))
                    ++s.events[kind].ends;
            s.running = std::move(now);
        }

        void watchCity(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<StageState> stage = globals::stageState();
            s.population = city->map->population;
            s.approval = city->approval;
            s.money = stage->money;
            if (stage->stage != s.stage)
            {
                s.stage = stage->stage;
                s.tourFramesInStage = 0;
                std::ostringstream o;
                o << "stage " << s.stage << " starts: quota " << stage->quota << ", mission kind " << stage->missionKind << " target "
                  << stage->missionTarget << " (city frame " << s.cityFrames << ")";
                milestone(o.str());
                if (config().stopStage >= 0 && s.stage >= config().stopStage)
                    finish("stop stage reached");
            }
            if (city->monthCount != s.month)
            {
                s.month = city->monthCount;
                std::ostringstream o;
                o << when(city) << ": population " << s.population << " (quota " << stage->quota << "), approval " << s.approval
                  << ", money " << s.money << ", applicants " << city->applicants->count << ", events seen " << s.events.size()
                  << " (city frame " << s.cityFrames << ")";
                milestone(o.str());
                writeReport("month");
            }
            // The clock stands still only while a mode other than the city view runs (talks, menus); a long stretch of that
            // is worth a look, and in the city view itself it should never happen.
            // Talks and menus stop the clock by design (a tutorial call runs long), so they get five times the slack.
            const uint32_t limit = city->modeStack[0] == kModeCity ? config().hangFrames : 5u * config().hangFrames;
            if (city->clock == s.lastClock)
            {
                if (++s.clockStill == limit)
                {
                    std::ostringstream o;
                    o << "the clock has not moved for " << s.clockStill << " frames at " << when(city) << ", city mode "
                      << city->modeStack[0] << ", player mode " << city->player->mode << ", bot step " << s.step;
                    problem(o.str());
                }
            }
            else
            {
                s.clockStill = 0;
                s.lastClock = city->clock;
            }
        }

        // ---- acting

        // One press: held for a few frames, then released for a few, so the game sees a new edge each time.
        uint16_t press(uint16_t buttons, uint32_t hold = 3, uint32_t gap = 4)
        {
            State &s = state();
            s.held = buttons;
            s.holdFrames = hold;
            s.gapFrames = gap;
            return buttons;
        }

        int32_t tileOfX(float x) { return static_cast<int32_t>(std::floor(64.0f + x)); }
        int32_t tileOfZ(float z) { return static_cast<int32_t>(std::floor(64.0f - z)); }
        float worldX(int32_t tileX) { return static_cast<float>(tileX) - 64.0f + 0.5f; }
        float worldZ(int32_t tileZ) { return 64.0f - static_cast<float>(tileZ) - 0.5f; }

        // The game's ray (Player_PickTarget) goes from the player along (-sin h, 0, -cos h).
        float headingTowards(float dx, float dz) { return std::atan2(-dx, -dz); }

        void moveTo(GuestPtr<Player> player, float x, float z)
        {
            player->position.x = x;
            player->position.z = z;
        }

        // How much a resident is worth talking to now: event types that have not started yet and whose person conditions
        // (EventType: character types, home types, home claim meter) this resident meets; the talk-started kinds (levels 2 to 4).
        // Whether the resident stands on the tiles of a building with people inside (type flag 0x40): the pick ray then takes
        // the building, so the talk is with its family; off such tiles (roads, open ground) the ray finds the resident.
        bool onBuildingTile(GuestPtr<CityScene> city, const MapPerson &person, uint32_t index)
        {
            const int32_t x = tileOfX(static_cast<float>(person.x)), z = tileOfZ(static_cast<float>(person.z));
            if (x < 0 || x > 127 || z < 0 || z > 127)
                return false;
            const GuestPtr<MapObject> here = Map_FindPersonObjectOnTile(city->map, index, static_cast<uint32_t>(x + z * 128));
            return here && (globals::buildingType(here->type)->flags & 0x40u) != 0;
        }

        int32_t personScore(GuestPtr<CityScene> city, const MapPerson &person, bool onBuilding)
        {
            const State &s = state();
            const uint32_t typeCount = 96;
            int32_t score = 1;
            const GuestPtr<MapObject> home = city->map->objects + person.home;
            const int meterLevel = person.home < kNoObject ? ClaimMeter_Level(home->claimMeter) : 2;
            for (uint32_t kind = 1; kind < typeCount; ++kind)
            {
                const GuestPtr<EventType> type = globals::eventType(kind);
                if (type->level < 2 || type->level > 4)
                    continue;
                if (city->map->population < static_cast<int32_t>(type->population))
                    continue;
                bool fits = type->charTypes[0] == 0;
                for (int i = 0; i < 4 && type->charTypes[i] != 0 && !fits; ++i)
                    fits = type->charTypes[i] == person.charType;
                if (!fits)
                    continue;
                if (type->claimMeter == 1 && meterLevel != 0)
                    continue;
                // where the person stands (EventType.place): 3 between two buildings wants a talk on the street; 1 in its
                // home and 2 at its target are building tiles
                if (type->place == 3 && onBuilding)
                    continue;
                if ((type->place == 1 || type->place == 2) && !onBuilding)
                    continue;
                if (type->homeTypes[0] != 0)
                {
                    bool homeFits = false;
                    for (int i = 0; i < 4 && type->homeTypes[i] != 0; ++i)
                        homeFits = homeFits || type->homeTypes[i] == home->type;
                    if (!homeFits)
                        continue;
                }
                const auto seen = s.events.find(kind);
                score += (seen == s.events.end() || seen->second.starts == 0) ? 20 : 2;
            }
            return score;
        }

        // A resident to talk to: on the map, outside, a class that counts as a resident, not talked to by the bot in the last
        // game hour (1200 city frames); the best scored, the nearest of equals.
        int32_t choosePerson(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<CityMap> map = city->map;
            const GuestPtr<Player> player = city->player;
            int32_t best = -1, bestScore = 0;
            float bestDistance = 1e9f;
            for (uint32_t i = 0; i < kNoPerson; ++i)
            {
                const MapPerson &person = *(map->people + static_cast<int32_t>(i));
                if (person.family == 0 || person.inside != kNoObject || person.charType == 0)
                    continue;
                if ((person.flags & 0x20u) != 0) // held by an event
                    continue;
                const auto last = s.lastTalkFrame.find(i);
                if (last != s.lastTalkFrame.end() && s.cityFrames - last->second < 1200u)
                    continue;
                const bool onBuilding = onBuildingTile(city, person, i);
                const int32_t score = personScore(city, person, onBuilding);
                const float dx = static_cast<float>(person.x) - static_cast<float>(player->position.x);
                const float dz = static_cast<float>(person.z) - static_cast<float>(player->position.z);
                const float distance = dx * dx + dz * dz;
                if (score > bestScore || (score == bestScore && distance < bestDistance))
                {
                    best = static_cast<int32_t>(i);
                    bestScore = score;
                    bestDistance = distance;
                }
            }
            return best;
        }

        // The applicant to place: a family that has applied and has no spot yet (states 1 and 2; 3 has its spot and the card
        // then only offers to move it); among them one whose building counts for the stage's mission.
        int32_t chooseApplicant(GuestPtr<CityScene> city)
        {
            const GuestPtr<Applicants> applicants = city->applicants;
            static const int32_t kMissionCategory[] = {-1, 1, 7, 3, 4, 5};
            const int32_t mission = globals::stageState()->missionKind;
            const int32_t wanted = mission >= 0 && mission < 6 ? kMissionCategory[mission] : -1;
            int32_t best = -1, bestScore = -1;
            for (int32_t i = 0; i < applicants->count && i < 32; ++i)
            {
                const ApplicantEntry &entry = applicants->entries[i];
                const int32_t kind = static_cast<uint16_t>(entry.state);
                if (kind != 1 && kind != 2)
                    continue;
                int32_t score = 1;
                if (wanted >= 0 && globals::buildingType(entry.type)->category == wanted)
                    score += 5;
                if (score > bestScore)
                {
                    best = i;
                    bestScore = score;
                }
            }
            return best;
        }

        // A spot to try for the applicant's home: around the town's buildings first (a resident's home, chosen at random),
        // then anywhere on the map. The game's own placement code looks for a free spot near the cursor (Placement_FindSpot).
        void moveToPlacementSpot(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<CityMap> map = city->map;
            if (s.placeTries < 20)
            {
                for (int attempt = 0; attempt < 64; ++attempt)
                {
                    const MapPerson &person = *(map->people + static_cast<int32_t>(nextRandom(kNoPerson)));
                    if (person.family == 0 || person.home >= kNoObject)
                        continue;
                    const uint16_t tile = (map->objects + person.home)->tile;
                    const int32_t x = (tile & 0x7F) + static_cast<int32_t>(nextRandom(9)) - 4;
                    const int32_t z = (tile >> 7) + static_cast<int32_t>(nextRandom(9)) - 4;
                    if (x < 2 || x > 125 || z < 2 || z > 125)
                        continue;
                    moveTo(city->player, worldX(x), worldZ(z));
                    return;
                }
            }
            moveTo(city->player, worldX(8 + static_cast<int32_t>(nextRandom(112))), worldZ(8 + static_cast<int32_t>(nextRandom(112))));
        }

        // The city view: phone calls, applicants, then a resident to talk to.
        uint16_t cityView(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<Player> player = city->player;
            ++s.stepFrames;
            // A call is ringing (PhoneCall_Update state 1): Circle takes it.
            if (city->phoneCalls->state == 1)
            {
                ++s.calls;
                return press(kCircle, 3, 40);
            }
            if (config().tour)
            {
                if (++s.tourFramesInStage >= config().tourFrames)
                {
                    globals::stageState()->flags = static_cast<uint16_t>(globals::stageState()->flags | 2u);
                    return press(static_cast<uint16_t>(kCircle | kStart | kSelect), 30, 30);
                }
                return 0;
            }
            // Applicants waiting: open the list (Circle + Down).
            if (s.step != 1 && chooseApplicant(city) >= 0 && s.cityFrames - s.lastApplicantsFrame > 600u)
            {
                s.lastApplicantsFrame = s.cityFrames;
                s.stepFrames = 0;
                return press(static_cast<uint16_t>(kCircle | kDown), 3, 30);
            }
            // A resident to talk to.
            if (s.step == 1)
            {
                const GuestPtr<MapPerson> person = city->map->people + static_cast<int32_t>(s.aimPerson);
                // The ray takes a building on its way (a resident often stands on a shop's or a home's tiles), and a talk
                // with a building is a talk with its family too: after a few frames any target will do.
                const bool onPerson = player->target == static_cast<int32_t>(s.aimPerson) && player->targetIsPerson != 0;
                if (onPerson || (player->target != -1 && s.stepFrames > 6))
                {
                    s.step = 0;
                    s.lastTalkFrame[s.aimPerson] = s.cityFrames;
                    ++s.talks;
                    if (!onPerson)
                        ++s.buildingTalks;
                    if (debug())
                        std::cerr << "[bot] talk " << s.talks << " with " << (onPerson ? "person " : "the building of person ")
                                  << s.aimPerson << " (character type " << static_cast<int>(person->charType) << "), " << when(city)
                                  << std::endl;
                    return press(kCross, 3, 20);
                }
                if (s.stepFrames > 20)
                {
                    s.step = 0; // the ray did not find them: someone else next time
                    s.lastTalkFrame[s.aimPerson] = s.cityFrames;
                    ++s.aimFails;
                    if (debug())
                        std::cerr << "[bot] aim failed: person " << s.aimPerson << " at (" << static_cast<float>(person->x) << ", "
                                  << static_cast<float>(person->z) << ") inside " << person->inside << ", player at ("
                                  << static_cast<float>(player->position.x) << ", " << static_cast<float>(player->position.z)
                                  << ") heading " << static_cast<float>(player->heading) << " mode " << player->mode << " step "
                                  << player->step << ", target " << player->target << (player->targetIsPerson ? " (person)" : "")
                                  << std::endl;
                }
                else if (config().teleport && player->step == 0)
                {
                    // stand close, facing them: 0.5 away off building tiles (the ray's first tile is then the resident's
                    // own, so it finds them), 0.8 on them (the building is the target either way)
                    const float angle = static_cast<float>(nextRandom(8)) * 0.7853982f;
                    const float px = static_cast<float>(person->x), pz = static_cast<float>(person->z);
                    const float away = onBuildingTile(city, *person, s.aimPerson) ? 0.8f : 0.5f;
                    const float x = px + away * std::sin(angle), z = pz + away * std::cos(angle);
                    moveTo(player, x, z);
                    player->heading = headingTowards(px - x, pz - z);
                }
                return 0;
            }
            const int32_t person = choosePerson(city);
            if (person < 0)
                return 0;
            s.aimPerson = static_cast<uint32_t>(person);
            s.step = 1;
            s.stepFrames = 0;
            return 0;
        }

        // Placing an applicant's home (player mode 2, in whatever city mode): move to a spot, then Cross; placing ends the mode
        // (Player_PlaceForApplicant gives the entry its tile and state 3 and the card flies back). After 40 spots, Triangle.
        uint16_t placing(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<Player> player = city->player;
            if (s.step != 3)
            {
                s.step = 3;
                s.placeTries = 0;
                s.stepFrames = 0;
            }
            ++s.stepFrames;
            if (player->step != 0)
                return 0;
            if (s.placeTries >= 40)
            {
                ++s.placeFails;
                s.step = 0;
                return press(kTriangle, 3, 30);
            }
            if (s.stepFrames % 2u == 1u)
            {
                ++s.placeTries;
                if (config().teleport)
                    moveToPlacementSpot(city);
                return press(0, 0, 3); // let a frame see the new spot (the highlight, Placement_FindSpot)
            }
            return press(kCross, 3, 10);
        }

        // The applicants panel (modes 3 and 4): the cursor to the chosen entry, Cross; Triangle once nothing fits.
        uint16_t applicantsPanel(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<Applicants> applicants = city->applicants;
            ++s.stepFrames;
            if (applicants->mode != 2) // sliding, notices, the card flying: Cross closes a notice
                return s.stepFrames % 90u == 89u ? press(kCross) : 0;
            const int32_t want = chooseApplicant(city);
            if (want < 0 || s.stepFrames > 600)
            {
                s.stepFrames = 0;
                return press(kTriangle, 3, 20);
            }
            if (applicants->cursor < want)
                return press(kRight);
            if (applicants->cursor > want)
                return press(kLeft);
            return press(kCross, 3, 30);
        }

        // A talk: Cross through the text, now and then a different menu entry; Triangle if it goes on very long.
        GuestPtr<CityScene> g_city{0u};
        GuestPtr<CityScene> currentCity() { return g_city; }

        uint16_t talk()
        {
            State &s = state();
            ++s.stepFrames;
            if (debug() && s.modeFrames % 300u == 0u)
            {
                const GuestPtr<Words> words = globals::words();
                std::cerr << "[bot] talk " << s.modeFrames << " frames: script position " << words->scriptPos << " column "
                          << words->column << ", city mode depth " << s.modeDepth << ", pad focus " << globals::padFocusOwner.get()
                          << " mask 0x" << std::hex << globals::padFocusMask.get() << std::dec;
                const GuestPtr<CityScene> city = currentCity();
                if (city && city->talk && city->talk->conversation)
                {
                    const GuestPtr<TalkConv> conv = city->talk->conversation.as<TalkConv>();
                    std::cerr << ", conversation state " << conv->base.base.state << " code " << conv->code << " type delay "
                              << conv->base.typeDelay << " read " << (conv->base.readAt.address - port::guest(conv->base.source))
                              << " menu " << conv->menu.address << " ended " << conv->ended;
                }
                std::cerr << std::endl;
            }
            // A conversation that reached its end (code -0x1777, TalkConv_NextLine) is closed with Cross; the talk then goes
            // back to choosing whom to talk to, where another Cross would start the same conversation again (the loop the first
            // runs fell into), so from then on Triangle leaves.
            const GuestPtr<CityScene> city = currentCity();
            if (city && city->talk && city->talk->conversation)
            {
                const GuestPtr<TalkConv> conv = city->talk->conversation.as<TalkConv>();
                if (conv->code == -0x1777)
                    s.talkDone = true;
                // A typed answer (state 8, NameEntry_HandleInput): Cross types the key under the cursor, Triangle finishes.
                // A few keys, then finish (a name with a default is taken as it is).
                if (conv->base.base.state == 8 && conv->nameEntry)
                {
                    const GuestPtr<NameEntry> entry = conv->nameEntry;
                    if (entry->state != 1)
                        return 0;
                    if (entry->length >= 3)
                        return press(kTriangle, 2, 20);
                    return press(nextRandom(3) == 0 ? kRight : kCross, 2, 4);
                }
                if (s.talkDone)
                {
                    const int32_t window = conv->base.base.state;
                    return press(window == 3 || window == 6 ? kCross : kTriangle, 2, 10);
                }
                // A menu (state 7): a few choices at random, then the last entry (the list stops there; it is the "no" or
                // "leave" the cancel takes too), so a shop or a question that leads back to itself ends.
                if (conv->base.base.state == 7)
                {
                    if (s.menuPicks >= 4)
                    {
                        if (s.menuDowns < 10)
                        {
                            ++s.menuDowns;
                            return press(kDown, 2, 3);
                        }
                        s.menuDowns = 0;
                        ++s.menuPicks;
                        return press(kCross, 2, 12);
                    }
                    const uint32_t roll = nextRandom(10);
                    if (roll < 6)
                    {
                        ++s.menuPicks;
                        return press(kCross, 2, 12);
                    }
                    return press(roll < 9 ? kDown : kUp, 2, 3);
                }
            }
            if (s.modeFrames > 3u * 3600u && s.modeFrames % 600u == 0u)
                return press(kTriangle, 3, 10); // a very long talk: try to back out
            const uint32_t roll = nextRandom(100);
            if (roll < 80)
                return press(kCross, 2, 3);
            if (roll < 92)
                return press(kDown, 2, 3);
            return press(kUp, 2, 3);
        }

        uint16_t cityFrame(GuestPtr<CityScene> city)
        {
            State &s = state();
            g_city = city;
            ++s.cityFrames;
            ++s.modeFrames;
            s.modeDepth = city->modeDepth;
            watchCity(city);
            watchEvents(city);
            if (config().money && globals::stageState()->money < 50000)
                globals::stageState()->money = 100000;
            if (config().devmode)
                globals::stageState()->flags = static_cast<uint16_t>(globals::stageState()->flags | 2u);
            if (config().maxFrames != 0 && s.cityFrames >= config().maxFrames)
                finish("frame limit");
            if (s.cityFrames % 3600u == 0u)
                writeReport("running");
            if (s.holdFrames > 0)
            {
                --s.holdFrames;
                return s.held;
            }
            if (s.gapFrames > 0)
            {
                --s.gapFrames;
                return 0;
            }
            static int32_t lastMode = -1;
            const int32_t mode = city->modeStack[0];
            if (mode != lastMode)
            {
                lastMode = mode;
                s.stepFrames = 0;
                s.modeFrames = 0;
                s.talkDone = false;
                s.menuPicks = 0;
                s.menuDowns = 0;
            }
            if (city->player->mode == 2)
                return placing(city);
            if (s.step == 3)
            {
                ++s.placed; // placement mode ended without the bot giving up: the home has its spot
                s.step = 0;
                std::cerr << "[bot] placed a home after " << s.placeTries << " spot(s), " << when(city) << std::endl;
            }
            switch (mode)
            {
            case kModeCity:
                return cityView(city);
            case kModeApplicantsA:
            case kModeApplicantsB:
                return applicantsPanel(city);
            case kModeTalk:
                return talk();
            case kModePause:
            case kModeLaptop:
            default:
                if (++s.stepFrames > 30)
                {
                    s.stepFrames = 0;
                    return press(kTriangle, 3, 20);
                }
                return 0;
            }
        }
    }

    bool enabled()
    {
        static const bool on = [] {
            const char *mode = std::getenv("MMPC_AUTOPLAY");
            return mode && std::strcmp(mode, "bot") == 0;
        }();
        return on;
    }

    // Once a frame from GameUpdate (metropolismania_overrides.cpp): the buttons for this frame. `gameState` is the game
    // object's state (6 the city); outside the city the caller's own new-game presses apply (it gets 0xFFFF back).
    uint32_t frame(uint32_t gameState, uint32_t cityAddress)
    {
        static const bool init = [] {
            config();
            if (const char *headless = std::getenv("PS2X_HEADLESS"); headless && headless[0] == '1')
            {
                ps2xFrameSkipSetAlways(true);
                std::cerr << "[bot] headless: the emulated VU1 and GS draw nothing (frame skip always)" << std::endl;
            }
            std::atexit([] { writeReport("exit"); });
            return true;
        }();
        (void)init;
        ++state().totalFrames;
        if (gameState != 6u || cityAddress == 0u)
            return 0xFFFFu;
        return cityFrame(GuestPtr<CityScene>{cityAddress});
    }
}
