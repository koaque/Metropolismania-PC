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

#include <algorithm>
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
                           kLeft = 0x0080u, kTriangle = 0x1000u, kCircle = 0x2000u, kCross = 0x4000u, kSquare = 0x8000u;

        // The laptop's entries (Laptop_RunEntry): 12 is the resignation letter the boss's Mission Cleared call adds
        // (EvMsg_Answer 2); running it starts the farewell party and the stage ends.
        constexpr int32_t kLaptopResign = 12;

        bool laptopHas(int32_t entry)
        {
            const int32_t count = static_cast<int32_t>(globals::laptopEntryCount.get());
            for (int32_t i = 0; i < count && i < 14; ++i)
                if (port::load<int32_t>(globals::kLaptopEntries + 4u * static_cast<uint32_t>(i)) == entry)
                    return true;
            return false;
        }

        // City modes (CityScene.modeStack[0]).
        constexpr int32_t kModeCity = 1, kModeLaptop = 2, kModeApplicantsA = 3, kModeApplicantsB = 4, kModeTalk = 5,
                          kModePause = 6, kModeParty = 12;

        struct Config
        {
            std::string report = "bot_report.json";
            bool teleport = true, money = true, devmode = false, approval = false, tour = false;
            bool place = true; // MMPC_BOT_PLACE=0: leave the applicants to place themselves (the game picks roadside plots)
            bool roads = true; // MMPC_BOT_ROADS=0: lay no roads
            uint32_t tourFrames = 900, hangFrames = 3600, maxFrames = 0, seed = 0x13572468u, talkGap = 600;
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
                    out.approval = list.find("approval") != std::string::npos; // needs devmode (stage flag 2)
                    out.devmode = out.devmode || out.approval;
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
                if (const char *v = env("MMPC_BOT_PLACE"))
                    out.place = v[0] != '0';
                if (const char *v = env("MMPC_BOT_ROADS"))
                    out.roads = v[0] != '0';
                if (const char *v = env("MMPC_BOT_TALK_GAP"))
                    out.talkGap = static_cast<uint32_t>(std::strtoul(v, nullptr, 10));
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

        // A claim some building has open (openClaims): the item, the claimant's footprint and the claim's reach.
        struct OpenClaim
        {
            uint16_t id = 0;
            int32_t x0 = 0, z0 = 0, size = 0, reach = 0;
        };

        std::vector<OpenClaim> openClaims(GuestPtr<CityScene> city);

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
            bool answerDecided = false; // the talk's typed answer: right or a few keys, chosen once
            uint32_t rightAnswers = 0;
            uint32_t menuPicks = 0, menuDowns = 0; // menu choices made in this talk, Down presses towards the last entry
            uint32_t lastApplicantsFrame = 0;      // city frame the applicants list was last opened
            uint32_t lastLaptopFrame = 0;          // city frame the laptop was last opened for an entry
            int32_t wantLaptop = -1;               // the laptop entry the bot opened it for
            uint32_t resignations = 0, otherPresses = 0;
            uint32_t viewFrames = 0, lastTalkView = 0; // city frames in the city view (the clock runs), at the last own talk
            // the town plan
            int32_t centreX = -1, centreZ = -1;        // where the player stood when the stage started
            std::vector<std::pair<int32_t, int32_t>> roadJob, roadTiles; // blocks being laid; road tiles seen (for placing)
            int32_t targetClaim = -1;                  // the open claim the chosen applicant meets (chooseApplicant), -1 none
            OpenClaim claimTarget;
            size_t roadJobNext = 0;
            uint32_t roadPhase = 0, roadFrames = 0, lastRoadView = 0, roadsLaid = 0;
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
                << ",\n  \"calls\": " << s.calls << ",\n  \"resignations\": " << s.resignations << ",\n  \"right_answers\": " << s.rightAnswers
                << ",\n  \"roads_laid\": " << s.roadsLaid << ",\n  \"building_talks\": " << s.buildingTalks << ",\n  \"aim_fails\": " << s.aimFails << ",\n  \"placed\": " << s.placed << ",\n  \"place_fails\": " << s.placeFails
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

        // MMPC_BOT_MAPDUMP=<file>: the city as text once a game day (appended): # road, H housing, M my home, S business,
        // O office, F field, P port, A amusement park, R ranch, G pig farm, g small goods, _ leveled land, ~ water,
        // . open ground, @ the player. North (z rows) runs down the page.
        void dumpMap(GuestPtr<CityScene> city, const std::string &title)
        {
            static const char *path = env("MMPC_BOT_MAPDUMP");
            if (!path)
                return;
            std::ofstream out(path, std::ios::binary | std::ios::app);
            if (!out)
                return;
            static const char kCategory[16] = {' ', '.', '_', '#', 'F', ' ', 'S', 'O', 'H', 'P', 'M', 'A', 'R', 'G', 'g', 'x'};
            const GuestPtr<CityMap> map = city->map;
            const int32_t px = static_cast<int32_t>(std::floor(64.0f + static_cast<float>(city->player->position.x)));
            const int32_t pz = static_cast<int32_t>(std::floor(64.0f - static_cast<float>(city->player->position.z)));
            out << "== " << title << "\n";
            for (int32_t z = 0; z < 128; ++z)
            {
                std::string row(128, '.');
                for (int32_t x = 0; x < 128; ++x)
                {
                    const MapTile &tile = map->tiles[x + z * 128];
                    char c = static_cast<float>(tile.height) > 0.5f ? '~' : '.';
                    if ((tile.flags & 0x10u) != 0)
                        c = '#';
                    for (uint16_t o = tile.firstObject; o != kNoObject; o = map->objects[o].nextOnTile)
                    {
                        const uint8_t category = globals::buildingType(map->objects[o].type)->category;
                        if (category >= 4 && category < 16 && category != 5)
                            c = kCategory[category];
                        else if (category == 2 && c == '.')
                            c = '_';
                    }
                    if (x == px && z == pz)
                        c = '@';
                    row[static_cast<size_t>(x)] = c;
                }
                out << row << "\n";
            }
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
                s.centreX = s.centreZ = -1; // a new town: a new plan
                s.roadTiles.clear();
                s.roadPhase = 0;
                s.lastRoadView = 0;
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
                  << ", money " << s.money << ", applicants " << city->applicants->count << ", open claims "
                  << openClaims(city).size() << ", events seen " << s.events.size()
                  << " (city frame " << s.cityFrames << ")";
                milestone(o.str());
                writeReport("month");
                dumpMap(city, o.str());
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

        // ---- claims: what the residents miss nearby (BldgClaims). A building's claim is entry claimSlot of its type's claim
        // list (CLAIM.BIN section B, BuildingType.claimB; 0x18 none); it is open while unmet (object flag 8 clear) with its
        // meter showing (above the low threshold). A type supplies the items of its section C list (claimC); a claimed id
        // from 0x8000 is a group of items (section D). Id 0x32 is the road claim (no entrance).

        bool typeSupplies(uint32_t type, uint16_t id)
        {
            const GuestPtr<BuildingType> btype = globals::buildingType(type);
            for (GuestPtr<ClaimSupply> supply = Claim_GetSupplies(btype->claimC); supply->id != 0; ++supply)
            {
                if (id < 0x8000u)
                {
                    if (supply->id == id)
                        return true;
                    continue;
                }
                for (GuestPtr<uint16_t> item = Claim_GetGroup(id); *item != 0; ++item)
                    if (*item == supply->id)
                        return true;
            }
            return false;
        }

        std::vector<OpenClaim> openClaims(GuestPtr<CityScene> city)
        {
            std::vector<OpenClaim> out;
            const GuestPtr<CityMap> map = city->map;
            for (int32_t i = 0; i < kObjectSlots; ++i)
            {
                const MapObject &obj = map->objects[i];
                if (obj.type == 0 || obj.claimSlot == 0x18 || (obj.flags & 8u) != 0)
                    continue;
                const GuestPtr<BuildingType> btype = globals::buildingType(obj.type);
                if (btype->category < 6 || ClaimMeter_Level(obj.claimMeter) == 0)
                    continue;
                const GuestPtr<ClaimEntry> entry = Claim_GetList(btype->claimB) + obj.claimSlot;
                if (entry->id == 0 || entry->id == 0x32)
                    continue;
                out.push_back({entry->id, obj.tile & 0x7F, obj.tile >> 7, btype->size, entry->reach});
            }
            return out;
        }

        // The applicant to place: a family that has applied and has no spot yet (states 1 and 2; 3 has its spot and the card
        // then only offers to move it): the one whose building meets the most open claims, then one that counts for the
        // stage's mission. The claim it is for (the first it meets) becomes the placement's target (s.targetClaim).
        int32_t chooseApplicant(GuestPtr<CityScene> city)
        {
            State &s = state();
            const std::vector<OpenClaim> claims = openClaims(city);
            s.targetClaim = -1;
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
                int32_t score = 1, firstClaim = -1;
                if (wanted >= 0 && globals::buildingType(entry.type)->category == wanted)
                    score += 5;
                for (size_t c = 0; c < claims.size(); ++c)
                    if (typeSupplies(entry.type, claims[c].id))
                    {
                        score += 10;
                        if (firstClaim < 0)
                            firstClaim = static_cast<int32_t>(c);
                    }
                if (score > bestScore)
                {
                    best = i;
                    bestScore = score;
                    s.targetClaim = firstClaim;
                    if (firstClaim >= 0)
                        s.claimTarget = claims[static_cast<size_t>(firstClaim)];
                }
            }
            return best;
        }

        // ---- the town plan: a grid of roads every 8 tiles around where the player starts the stage, laid outward ring by
        // ring (so it stays connected) in batches, in walk mode with Cross held: the game's own Map_PlaceRoad puts a 2 x 2
        // road piece under the player each frame and refuses water and buildings by itself (Map_CheckPlacement).

        bool tileIsRoad(GuestPtr<CityMap> map, int32_t x, int32_t z)
        {
            return x >= 0 && x < 128 && z >= 0 && z < 128 && (map->tiles[x + z * 128].flags & 0x10u) != 0;
        }

        // Whether a 2 x 2 block could take a road: land (not under water, not sea) and no building or field on it.
        bool blockOpen(GuestPtr<CityMap> map, int32_t bx, int32_t bz)
        {
            for (int32_t dz = 0; dz < 2; ++dz)
                for (int32_t dx = 0; dx < 2; ++dx)
                {
                    const int32_t x = 2 * bx + dx, z = 2 * bz + dz;
                    if (x < 1 || x > 126 || z < 1 || z > 126)
                        return false;
                    const MapTile &tile = map->tiles[x + z * 128];
                    if (static_cast<float>(tile.height) > 0.45f || (tile.flags & 0x20u) != 0)
                        return false;
                    for (uint16_t o = tile.firstObject; o != kNoObject; o = map->objects[o].nextOnTile)
                        if (globals::buildingType(map->objects[o].type)->category >= 4)
                            return false;
                }
            return true;
        }

        // The planned road blocks still to lay, nearest the centre first.
        std::vector<std::pair<int32_t, int32_t>> plannedRoads(GuestPtr<CityMap> map, int32_t cx, int32_t cz, size_t limit)
        {
            std::vector<std::pair<int32_t, int32_t>> out;
            for (int32_t ring = 0; ring < 40 && out.size() < limit; ++ring)
                for (int32_t bz = cz / 2 - ring; bz <= cz / 2 + ring; ++bz)
                    for (int32_t bx = cx / 2 - ring; bx <= cx / 2 + ring; ++bx)
                    {
                        if (std::max(std::abs(bx - cx / 2), std::abs(bz - cz / 2)) != ring)
                            continue;
                        const bool onLine = ((2 * bx - cx) % 8 + 8) % 8 == 0 || ((2 * bz - cz) % 8 + 8) % 8 == 0;
                        if (!onLine || tileIsRoad(map, 2 * bx, 2 * bz) || !blockOpen(map, bx, bz))
                            continue;
                        out.emplace_back(bx, bz);
                        if (out.size() >= limit)
                            return out;
                    }
            return out;
        }

        // A spot to try for the applicant's home: beside a road when there are roads (a road tile at random, two or three
        // tiles off it), else around the town's buildings, else anywhere. The game's own placement code looks for a free spot
        // near the cursor (Placement_FindSpot).
        void moveToPlacementSpot(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<CityMap> map = city->map;
            if (!s.roadTiles.empty() && s.placeTries < 30)
            {
                // The footprint (the family's building size) right beside a road piece, all of it open land and none of it
                // road; the cursor where Player_PlaceForApplicant centres that footprint (x0 = x - (size - 1) / 2).
                const GuestPtr<Applicants> applicants = city->applicants;
                const int32_t cursor = applicants->cursor >= 0 && applicants->cursor < 32 ? applicants->cursor : 0;
                const int32_t size = std::max<int32_t>(1, globals::buildingType(applicants->entries[cursor].type)->size);
                const int32_t before = (size - 1) / 2;
                // With a claim to meet, the road tiles within its reach of the claimant (the half that are nearest, so the
                // footprint beside them stays within reach); else any road tile.
                std::vector<std::pair<int32_t, int32_t>> nearby;
                if (s.targetClaim >= 0)
                {
                    const OpenClaim &c = s.claimTarget;
                    const int32_t cx = c.x0 + c.size / 2, cz = c.z0 + c.size / 2;
                    const int32_t limit = std::max<int32_t>(2, c.reach - size);
                    for (const auto &tile : s.roadTiles)
                        if (std::max(std::abs(tile.first - cx), std::abs(tile.second - cz)) <= limit)
                            nearby.push_back(tile);
                }
                const auto &pool = nearby.empty() ? s.roadTiles : nearby;
                for (int attempt = 0; attempt < 48; ++attempt)
                {
                    const auto [rx, rz] = pool[nextRandom(static_cast<uint32_t>(pool.size()))];
                    const int32_t bx = rx & ~1, bz = rz & ~1; // the road piece's corner
                    int32_t x0 = bx, z0 = bz;
                    switch (nextRandom(4))
                    {
                    case 0: x0 = bx + 2; break;        // east of the piece
                    case 1: x0 = bx - size; break;     // west
                    case 2: z0 = bz + 2; break;        // south (rows grow downward)
                    default: z0 = bz - size; break;    // north
                    }
                    bool open = x0 >= 1 && z0 >= 1 && x0 + size < 127 && z0 + size < 127;
                    for (int32_t dz = 0; dz < size && open; ++dz)
                        for (int32_t dx = 0; dx < size && open; ++dx)
                        {
                            const MapTile &tile = map->tiles[(x0 + dx) + (z0 + dz) * 128];
                            if ((tile.flags & 0x30u) != 0 || static_cast<float>(tile.height) > 0.45f)
                                open = false;
                            for (uint16_t o = tile.firstObject; o != kNoObject && open; o = map->objects[o].nextOnTile)
                                if (globals::buildingType(map->objects[o].type)->category >= 3)
                                    open = false;
                        }
                    if (!open)
                        continue;
                    const float half = static_cast<float>(size & 1) * 0.5f;
                    moveTo(city->player, worldX(x0 + before) - half, worldZ(z0 + before) + half);
                    return;
                }
            }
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

        void refreshRoadTiles(GuestPtr<CityMap> map)
        {
            State &s = state();
            s.roadTiles.clear();
            for (int32_t z = 0; z < 128; ++z)
                for (int32_t x = 0; x < 128; ++x)
                    if (tileIsRoad(map, x, z))
                        s.roadTiles.emplace_back(x, z);
        }

        // Laying a batch of the planned roads: walk mode (Circle + Left), then for each block the player stands on its middle
        // with Cross held (two frames a block, Cross held throughout), then back to the turning mode (Circle + Up).
        uint16_t layRoads(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<Player> player = city->player;
            ++s.roadFrames;
            if (s.roadFrames > 2000u) // something went wrong: give up this batch
            {
                s.roadPhase = 3;
                s.roadFrames = 0;
            }
            switch (s.roadPhase)
            {
            case 1:
                if (player->mode == 1)
                {
                    s.roadPhase = 2;
                    s.roadJobNext = 0;
                    return 0;
                }
                return press(static_cast<uint16_t>(kCircle | kLeft), 3, 6);
            case 2:
            {
                if (s.roadJobNext >= s.roadJob.size())
                {
                    s.roadPhase = 3;
                    return 0;
                }
                const auto [bx, bz] = s.roadJob[s.roadJobNext++];
                moveTo(player, worldX(2 * bx) + 0.5f, worldZ(2 * bz) - 0.5f);
                return press(kCross, 2, 0);
            }
            default:
                if (player->mode == 0)
                {
                    s.roadPhase = 0;
                    s.roadFrames = 0;
                    const size_t before = s.roadTiles.size();
                    refreshRoadTiles(city->map);
                    const size_t added = s.roadTiles.size() > before ? (s.roadTiles.size() - before) / 4u : 0u;
                    s.roadsLaid += static_cast<uint32_t>(added);
                    if (debug())
                    {
                        std::cerr << "[bot] roads: " << added << " of " << s.roadJob.size() << " planned blocks laid, "
                                  << s.roadTiles.size() << " road tiles, " << when(city);
                        int shown = 0;
                        for (const auto &[bx, bz] : s.roadJob)
                        {
                            if (tileIsRoad(city->map, 2 * bx, 2 * bz) || shown >= 4)
                                continue;
                            ++shown;
                            std::cerr << "; no road at (" << 2 * bx << "," << 2 * bz << ") heights";
                            for (int32_t d = 0; d < 4; ++d)
                                std::cerr << " " << static_cast<float>(city->map->tiles[(2 * bx + (d & 1)) + (2 * bz + (d >> 1)) * 128].height);
                        }
                        std::cerr << std::endl;
                    }
                    return 0;
                }
                return press(static_cast<uint16_t>(kCircle | kUp), 3, 6);
            }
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
            // The town plan: the centre is where the player stands when the stage starts; a batch of 24 road blocks now, then
            // another every 3000 frames of the city view while the plan has blocks left.
            if (config().roads && !config().tour)
            {
                if (s.centreX < 0)
                {
                    s.centreX = tileOfX(static_cast<float>(player->position.x)) & ~1;
                    s.centreZ = tileOfZ(static_cast<float>(player->position.z)) & ~1;
                    refreshRoadTiles(city->map);
                }
                if (s.roadPhase != 0)
                    return layRoads(city);
                if (s.step == 0 && (s.lastRoadView == 0 || s.viewFrames - s.lastRoadView > 3000u))
                {
                    s.lastRoadView = s.viewFrames | 1u;
                    s.roadJob = plannedRoads(city->map, s.centreX, s.centreZ, 24);
                    if (!s.roadJob.empty())
                    {
                        s.roadPhase = 1;
                        s.roadFrames = 0;
                        return layRoads(city);
                    }
                }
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
            // The resignation letter (laptop entry 12, after the boss's Mission Cleared call): once no family waits for a spot
            // (pending applications block resigning), open the laptop (Square) to run it.
            if (laptopHas(kLaptopResign) && chooseApplicant(city) < 0 && s.cityFrames - s.lastLaptopFrame > 600u)
            {
                s.lastLaptopFrame = s.cityFrames;
                s.wantLaptop = kLaptopResign;
                return press(kSquare, 3, 30);
            }
            // The approval cheat (with devmode's stage flag 2, the game's own keys: Start held + Up adds 10) up to the
            // popular rating (118), where families call to apply.
            if (config().approval && city->approval < 118 && s.cityFrames % 240u == 0u)
                return press(static_cast<uint16_t>(kStart | kUp), 3, 10);
            // Applicants waiting: open the list (Circle + Down).
            if (config().place && s.step != 1 && chooseApplicant(city) >= 0 && s.cityFrames - s.lastApplicantsFrame > 600u)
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
            // The clock stands still in talks, so a talk the bot starts itself waits for MMPC_BOT_TALK_GAP frames of the city
            // view since the last one (600 by default: half a game hour by day); calls are answered whenever they ring.
            if (s.viewFrames - s.lastTalkView < config().talkGap)
                return 0;
            const int32_t person = choosePerson(city);
            if (person < 0)
                return 0;
            s.lastTalkView = s.viewFrames;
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

        // The first answer a typed-answer entry accepts: the entry's strings after its first (the default), as
        // Words_MatchTypedAnswer compares them (the lookups of currentCode, answerRecord and bankString in words.cpp).
        std::string expectedAnswer()
        {
            const GuestPtr<Words> words = globals::words();
            const int lineCode = words->scriptWords[words->scriptPos] - 5000;
            const int lineBank = lineCode / 1000, lineIndex = lineCode % 1000;
            const auto typeBase = [] {
                return globals::wordsTables()->typeBases + static_cast<int32_t>(Words_GetBuildingTypeB(globals::words()));
            };
            const uint32_t line = lineBank == 2 ? globals::wordsTables()->lineRemap[lineIndex + typeBase()->line]
                                                : globals::wordsBank(lineBank)->lineOffsets[lineIndex];
            const int code = globals::wordsBank(lineBank)->lineCodes[static_cast<int32_t>(words->column + line)];
            if (code < 5000)
                return {};
            const int bank = (code - 5000) / 1000, index = (code - 5000) % 1000;
            const GuestPtr<WordsAnswer> record =
                bank == 2 ? globals::wordsBank(2)->answers + static_cast<int32_t>(globals::wordsTables()->answerRemap[index + typeBase()->answer])
                          : globals::wordsBank(bank)->answers + index;
            if ((record + 1)->first - record->first < 2)
                return {};
            const GuestPtr<WordsBank> strings = globals::wordsBank(bank);
            const uint32_t at = strings->strings.address + strings->stringOffsets[static_cast<int32_t>(record->first + 1u)];
            std::string out;
            for (uint32_t i = 0; i < 24; ++i)
            {
                const char ch = static_cast<char>(port::load<uint8_t>(at + i));
                if (ch == '\0')
                    break;
                out.push_back(ch);
            }
            return out;
        }

        // The laptop (city mode 2): in its waiting state (2) turn the carousel (Right) to the entry the bot wants and run it
        // (Cross); with nothing wanted, or after 20 s, leave (Triangle).
        uint16_t laptopMenu(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<Laptop> laptop = city->laptop;
            if (laptop->state != 2)
                return 0;
            if (s.wantLaptop < 0 || s.modeFrames > 1200u)
            {
                s.wantLaptop = -1;
                return press(kTriangle, 3, 20);
            }
            const int32_t at = port::load<int32_t>(globals::kLaptopEntries + 4u * static_cast<uint32_t>(laptop->selected));
            if (at == s.wantLaptop)
            {
                if (at == kLaptopResign)
                {
                    ++s.resignations;
                    milestone("resigning (laptop entry 12) at " + when(city) + ", population " + std::to_string(city->map->population));
                }
                s.wantLaptop = -1;
                return press(kCross, 3, 30);
            }
            return press(kRight, 3, 10);
        }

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
                    // Every other typed answer is the one the script accepts (a riddle's right answer), written into the
                    // entry as typing it would leave it; the rest are a few keys (the wrong-answer branch).
                    if (entry->length == 0 && !s.answerDecided)
                    {
                        s.answerDecided = true;
                        const std::string answer = expectedAnswer();
                        if (!answer.empty() && nextRandom(2) == 0)
                        {
                            const size_t length = std::min<size_t>(answer.size(), std::min<size_t>(entry->maxLength, 23));
                            std::memcpy(entry->name, answer.data(), length);
                            entry->name[length] = '\0';
                            entry->length = static_cast<int32_t>(length);
                            ++s.rightAnswers;
                            if (debug())
                                std::cerr << "[bot] typed answer: the accepted one (" << answer << ")" << std::endl;
                            return press(kTriangle, 2, 20);
                        }
                    }
                    if (entry->length >= 3)
                        return press(kTriangle, 2, 20);
                    return press(nextRandom(3) == 0 ? kRight : kCross, 2, 4);
                }
                if (s.talkDone)
                {
                    const int32_t window = conv->base.base.state;
                    if (window == 3 || window == 6)
                        return press(kCross, 2, 10);
                    // A menu or a typed answer after the end (a phone call's follow-up question, a tutorial's choice): handled
                    // as any other; a menu that cannot be cancelled would hold Triangle forever (the stuck tutorial call).
                    if (window == 7 || window == 8)
                        s.talkDone = false;
                    else
                        return press(kTriangle, 2, 10);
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
                s.answerDecided = false;
                s.menuPicks = 0;
                s.menuDowns = 0;
            }
            if (mode == kModeCity)
                ++s.viewFrames;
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
            case kModeLaptop:
                return laptopMenu(city);
            case kModeParty:
                // The farewell party's popup (PartyPopup_Update) closes on Cross.
                if (++s.stepFrames > 30)
                {
                    s.stepFrames = 0;
                    return press(kCross, 3, 20);
                }
                return 0;
            case kModePause:
                // Only Triangle: confirming in the pause menu can quit to the title.
                if (++s.stepFrames > 30)
                {
                    s.stepFrames = 0;
                    return press(kTriangle, 3, 20);
                }
                return 0;
            default:
                // Other windows (the Town's Pages, the wants list, the bag): Triangle backs out; Cross in between, for a
                // window that waits for it.
                if (++s.stepFrames > 30)
                {
                    s.stepFrames = 0;
                    return press(++s.otherPresses % 3u == 0u ? kCross : kTriangle, 3, 20);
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
