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
//   MMPC_BOT_CLAIM_WEIGHTS=b,w,h how much an applicant that meets open claims of businesses (shops, inns, lessons,
//                               restaurants, public: their customers), of workplaces (offices, factories, fields,
//                               ports) and of homes is worth (10,4,0 by default; once per kind, not per claim)
//   MMPC_BOT_SELECTIVE=0        place every applicant; by default only what meets an open claim (or the mission's
//                               theme while it is short), and homes while few homes have open claims: every new
//                               family building raises the unmet claim meters of the whole town once more
//   MMPC_BOT_INTRODUCE=0        do not seek out residents whose introduction (the family "Introduce me!" offers) the bot
//                               would place, nor ask them for it
//   MMPC_BOT_RESERVE=<n>        answer No to a family phoning to move in while fewer than n of the list's 32 places are
//                               free, unless the bot would place it now (off by default; a full list takes nobody), from
//                               stage MMPC_BOT_RESERVE_STAGE on (1)
//   MMPC_BOT_PLAY_FROM=<n>      pass the stages before n as the tour does and play from stage n (to reach a stage's story fast)
//   MMPC_BOT_STAGE_MONTHS=<n>   end a stage not cleared after n game months with the developer combination (off by default)
//   MMPC_BOT_INVITE=0           make no calls from the Town's Pages; by default the bot calls a known family every
//                               MMPC_BOT_INVITE_GAP city view frames (3000) while the applicant list has room, asks for an
//                               introduction and takes the offer when it would place that family (in every talk)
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
        // Entry 4 opens the Town's Pages (city mode 7): the families the player knows, by family type; choosing one closes
        // the book and calls them (TownPages_Update state 4), which is how a player invites the families a town needs.
        constexpr int32_t kLaptopPages = 4;

        bool laptopHas(int32_t entry)
        {
            const int32_t count = static_cast<int32_t>(globals::laptopEntryCount.get());
            for (int32_t i = 0; i < count && i < 14; ++i)
                if (port::load<int32_t>(globals::kLaptopEntries + 4u * static_cast<uint32_t>(i)) == entry)
                    return true;
            return false;
        }

        // The Book Shop (building and family type 0xCD) is the only shop that sells the Town's Pages (goods kind 4, $20;
        // GOODS.BIN): while the laptop lacks entry 4, a Book Shop family is wanted whatever the claims say.
        constexpr uint32_t kBookShop = 0xCD;
        bool wantBookShop(uint32_t type) { return type == kBookShop && !laptopHas(kLaptopPages); }

        // City modes (CityScene.modeStack[0]).
        constexpr int32_t kModeCity = 1, kModeLaptop = 2, kModeApplicantsA = 3, kModeApplicantsB = 4, kModeTalk = 5,
                          kModePause = 6, kModePages = 7, kModeParty = 12;

        struct Config
        {
            std::string report = "bot_report.json";
            bool teleport = true, money = true, devmode = false, approval = false, tour = false;
            bool place = true; // MMPC_BOT_PLACE=0: leave the applicants to place themselves (the game picks roadside plots)
            bool roads = true; // MMPC_BOT_ROADS=0: lay no roads
            uint32_t tourFrames = 900, hangFrames = 3600, maxFrames = 0, seed = 0x13572468u, talkGap = 600;
            int32_t claimWeights[3] = {10, 4, 0}; // businesses (categories 6-10), workplaces (1-4), homes (5)
            bool selective = true;
            bool invite = true; // MMPC_BOT_INVITE=0: never call families from the Town's Pages
            bool introduce = true; // MMPC_BOT_INTRODUCE=0: residents are not sought out for their introductions
            int32_t reserve = 0;   // MMPC_BOT_RESERVE=n: free applicant places kept for families the bot would place
            int32_t reserveStage = 1; // MMPC_BOT_RESERVE_STAGE: the first stage it applies to (stage 0 grows slower with it)
            uint32_t inviteGap = 3000; // city view frames (the clock running) between calls
            int32_t stageMonths = 0; // MMPC_BOT_STAGE_MONTHS=n: a stage not cleared after n game months is ended
            int32_t playFrom = 0;    // MMPC_BOT_PLAY_FROM=n: stages before n pass as in the tour, play starts at n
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
                if (const char *v = env("MMPC_BOT_CLAIM_WEIGHTS"))
                {
                    char *end = const_cast<char *>(v);
                    for (int i = 0; i < 3 && *end != 0; ++i)
                    {
                        out.claimWeights[i] = static_cast<int32_t>(std::strtol(end, &end, 10));
                        if (*end == ',')
                            ++end;
                    }
                }
                if (const char *v = env("MMPC_BOT_SELECTIVE"))
                    out.selective = v[0] != '0';
                if (const char *v = env("MMPC_BOT_INVITE"))
                    out.invite = v[0] != '0';
                if (const char *v = env("MMPC_BOT_INTRODUCE"))
                    out.introduce = v[0] != '0';
                if (const char *v = env("MMPC_BOT_RESERVE"))
                    out.reserve = static_cast<int32_t>(std::strtol(v, nullptr, 10));
                if (const char *v = env("MMPC_BOT_RESERVE_STAGE"))
                    out.reserveStage = static_cast<int32_t>(std::strtol(v, nullptr, 10));
                if (const char *v = env("MMPC_BOT_INVITE_GAP"))
                    out.inviteGap = static_cast<uint32_t>(std::strtoul(v, nullptr, 10));
                if (const char *v = env("MMPC_BOT_PLAY_FROM"))
                    out.playFrom = static_cast<int32_t>(std::strtol(v, nullptr, 10));
                if (const char *v = env("MMPC_BOT_STAGE_MONTHS"))
                    out.stageMonths = static_cast<int32_t>(std::strtol(v, nullptr, 10));
                if (const char *v = env("MMPC_BOT_SEED"))
                    out.seed = static_cast<uint32_t>(std::strtoul(v, nullptr, 0));
                std::cerr << "[bot] report " << out.report << ", cheats" << (out.teleport ? " teleport" : "")
                          << (out.money ? " money" : "") << (out.devmode ? " devmode" : "") << (out.tour ? ", tour" : "")
                          << ", hang after " << out.hangFrames << " frames" << std::endl;
                return out;
            }();
            return c;
        }

        // While the reserve is on, the last three places on the list are only for story families: the Crazy Cult adds its
        // families straight to the list from its talks (EvCrazyCult_Answer; a full list drops them and the chain waits
        // forever) and asks for three free places before its last three.
        constexpr int32_t kStoryPlaces = 3;

        // MMPC_BOT_RESERVE in force: set, and the stage reached MMPC_BOT_RESERVE_STAGE.
        int32_t reserveNow()
        {
            return config().reserve > 0 && globals::stageState()->stage >= config().reserveStage ? config().reserve : 0;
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
            uint8_t category = 0; // the claimant's
            uint8_t level = 0;    // its meter's level (ClaimMeter_Level: 1 showing, 2 above the high threshold, close to falling)
        };

        std::vector<OpenClaim> openClaims(GuestPtr<CityScene> city);
        bool wouldPlace(GuestPtr<CityScene> city, uint32_t type, const std::vector<OpenClaim> *known = nullptr);
        bool typeSupplies(uint32_t type, uint16_t id);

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
            uint32_t talkPhase[2] = {0, 0};            // the talk events' kind << 8 | var, logged on change
            bool entryOpen = false;                    // a name entry is taking input (state 1)
            uint32_t menuLogged = 0;                   // menuPicks + 1 of the menu last logged (MMPC_BOT_DEBUG)
            uint32_t nameEntries = 0;                  // name entries opened in this talk
            int32_t entryStart = 0;                    // the entry's length when it opened
            uint32_t follows = 0;                      // frames spent beside a story event's actor (followTarget)
            uint32_t inviteFamily = 0;                 // the family the Town's Pages are opened for (chooseInvite), 0 none
            uint32_t lastInviteFrame = 0;              // city frame of the last invitation attempt
            uint32_t invitesTried = 0, invitesCalled = 0;
            bool inviteTalk = false;                   // the running talk is the call to inviteFamily (talk origin 1)
            std::map<uint32_t, uint32_t> lastCalled;   // family -> city frame the bot last chose to call them
            uint32_t offered = 0, accepted = 0;        // the family this talk's introduction offers, and the one taken
            uint32_t introOffers = 0, introAccepted = 0, introApplied = 0;
            uint32_t moveInAsked = 0, moveInDeclined = 0; // families phoning to move in, and the bot's Noes (MMPC_BOT_RESERVE)
            std::set<uint32_t> declined;               // families the bot said No to (their calls are let go while that holds)
            uint32_t ringsDeclined = 0;
            // shopping (the Town's Pages): the shop aimed at, the side tried, the goods' name, the talk being with it
            int32_t shopTarget = -1;
            uint32_t shopSide = 0, lastShopTry = 0, shopTalks = 0;
            std::string shopItem;
            bool shopTalk = false;
            bool gossiped = false;                     // "Gossip" picked in this call (it raises the friendship)
            uint32_t knownFamilies = 0, invitable = 0; // at the last month line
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
            uint32_t lastSpot = ~0u;                    // the footprint tried last (x0 | z0 << 7 | size << 14)
            std::set<uint32_t> refusedSpots;           // footprints the game refused this stage
            uint16_t held = 0;
            uint32_t holdFrames = 0, gapFrames = 0;
            std::map<uint32_t, uint32_t> lastTalkFrame; // person -> city frame of the bot's last talk with them
            std::map<uint32_t, uint32_t> talksWith;     // person -> the bot's own talks with them this stage
            uint32_t lastPlacedFrame = 0;              // city frame of the last home the bot placed (or of the stage start)
            uint32_t tourFramesInStage = 0;
            int32_t stageStartMonth = -1;              // the month of the stage's first month line
            bool skipping = false;                     // ending the stage with the developer combination
            uint32_t stagesSkipped = 0;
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
                << ",\n  \"follow_frames\": " << s.follows << ",\n  \"invites_tried\": " << s.invitesTried
                << ",\n  \"move_in_asked\": " << s.moveInAsked << ",\n  \"move_in_declined\": " << s.moveInDeclined
                << ",\n  \"rings_declined\": " << s.ringsDeclined
                << ",\n  \"shop_talks\": " << s.shopTalks << ",\n  \"stages_skipped\": " << s.stagesSkipped << ",\n  \"invites_called\": " << s.invitesCalled << ",\n  \"introductions_offered\": " << s.introOffers
                << ",\n  \"introductions_accepted\": " << s.introAccepted << ",\n  \"introductions_applied\": " << s.introApplied
                << ",\n  \"known_families\": " << s.knownFamilies << ",\n  \"invitable\": " << s.invitable << ",\n  \"roads_laid\": " << s.roadsLaid << ",\n  \"building_talks\": " << s.buildingTalks << ",\n  \"aim_fails\": " << s.aimFails << ",\n  \"placed\": " << s.placed << ",\n  \"place_fails\": " << s.placeFails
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

        // MMPC_BOT_MAPDUMP=<file>: the city as text once a game day (appended), by STRTYPE.BIN category: # road, O office
        // (1), I factory (2), P fishing port (3), F field (4), H home (5), N inn (6), L lessons and leisure (7), S shop (8),
        // R restaurant (9), C public service (10), M my home, x building prohibited, r a rubble heap, k keep out, _ leveled land, ~ water, . open ground, @ the
        // player. North (z rows) runs down the page.
        void dumpMap(GuestPtr<CityScene> city, const std::string &title)
        {
            static const char *path = env("MMPC_BOT_MAPDUMP");
            if (!path)
                return;
            std::ofstream out(path, std::ios::binary | std::ios::app);
            if (!out)
                return;
            static const char kCategory[11] = {' ', 'O', 'I', 'P', 'F', 'H', 'N', 'L', 'S', 'R', 'C'};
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
                        const uint32_t type = map->objects[o].type;
                        const uint8_t category = globals::buildingType(type)->category;
                        if (category >= 1 && category <= 10)
                            c = kCategory[category];
                        else if (type >= 5 && type <= 8)
                            c = 'M';
                        else if (type >= 9 && type <= 11)
                            c = "xrk"[type - 9];
                        else if (type == 3 && c == '.')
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
            // The talk events' phases (most story events keep theirs in var): every change is logged with the actors'
            // persons and families, so a chain that stalls shows the phase it waits in.
            for (int slot = 0; slot < 2; ++slot)
            {
                const GuestPtr<EventData> talk = events->talks[slot];
                const uint32_t phase = talk && talk->kind != 0 ? (static_cast<uint32_t>(talk->kind) << 8) | talk->var : 0u;
                if (phase == s.talkPhase[slot])
                    continue;
                s.talkPhase[slot] = phase;
                if (phase != 0)
                {
                    std::ostringstream o;
                    o << "event " << static_cast<int>(talk->kind) << " \"" << eventTitle(talk->kind) << "\" (talk slot " << slot
                      << ") phase " << static_cast<int>(talk->var) << ", actors";
                    for (int a = 0; a < 4; ++a)
                    {
                        const ActorRef &actor = *(GuestPtr<ActorRef>::of(talk->actor) + a);
                        o << " " << actor.person << "/" << actor.family;
                    }
                    o << ", " << when(city);
                    std::cerr << "[bot] " << o.str() << std::endl;
                }
            }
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
                s.stageStartMonth = -1;
                // The stage before was ended with the developer combination: its stage flag 2 goes again (the game keeps
                // the stage flags until a new game, Stage_Reset), unless the devmode cheat wants it.
                if (s.skipping && !config().devmode)
                    stage->flags = static_cast<uint16_t>(stage->flags & ~2u);
                s.skipping = false;
                s.centreX = s.centreZ = -1; // a new town: a new plan
                s.roadTiles.clear();
                s.roadPhase = 0;
                s.lastRoadView = 0;
                s.refusedSpots.clear();
                s.lastSpot = ~0u;
                s.talksWith.clear();
                s.lastPlacedFrame = s.cityFrames;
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
                if (s.stageStartMonth < 0)
                    s.stageStartMonth = s.month;
                // The families the Town's Pages list (known) and those of them that could be called to apply now.
                s.knownFamilies = s.invitable = 0;
                for (uint32_t family = 1; family < 10000u; ++family)
                    if (Family_IsKnown(family) != 0)
                    {
                        ++s.knownFamilies;
                        if (Family_CanApply(family, city) != 0)
                            ++s.invitable;
                    }
                std::ostringstream o;
                o << when(city) << ": population " << s.population << " (quota " << stage->quota << "), approval " << s.approval
                  << ", money " << s.money << ", applicants " << city->applicants->count << ", open claims "
                  << openClaims(city).size() << ", events seen " << s.events.size() << ", known families " << s.knownFamilies
                  << " (" << s.invitable << " could apply), calls " << s.invitesCalled << ", introductions " << s.introApplied << " applied of " << s.introAccepted << " accepted, "
                  << s.introOffers << " offered, move-ins declined " << s.moveInDeclined << " of " << s.moveInAsked << " (" << s.ringsDeclined << " calls let go)";
                if (stage->missionKind != 0)
                    o << ", mission " << CityScene_MissionProgress(city) << "% of " << stage->missionTarget << "%";
                o << " (city frame " << s.cityFrames << ")";
                milestone(o.str());
                // What the town misses (MMPC_BOT_DEBUG): the open claims by the claimant's category and item, each with the
                // waiting applicants (states 1 and 2) whose building would supply it, and the rubble heaps on the map
                // (buildings that fell). An item nobody waiting supplies is what the town cannot get by itself.
                if (debug())
                {
                    std::map<std::pair<uint32_t, uint32_t>, int32_t> byItem;
                    int32_t atRisk = 0;
                    for (const OpenClaim &c : openClaims(city))
                    {
                        ++byItem[{c.category, c.id}];
                        atRisk += c.level >= 2 ? 1 : 0;
                    }
                    int32_t rubble = 0;
                    for (int32_t i = 0; i < kObjectSlots; ++i)
                        rubble += city->map->objects[i].type == 10 ? 1 : 0;
                    std::ostringstream claimsLine;
                    claimsLine << "[bot] claims " << when(city) << ": rubble heaps " << rubble << ", close to falling " << atRisk << "; open (category/item x count +suppliers waiting):";
                    for (const auto &[key, n] : byItem)
                    {
                        int32_t suppliers = 0;
                        for (int32_t i = 0; i < city->applicants->count && i < 32; ++i)
                        {
                            const ApplicantEntry &entry = city->applicants->entries[i];
                            const int32_t kind = static_cast<uint16_t>(entry.state);
                            if ((kind == 1 || kind == 2) && typeSupplies(entry.type, static_cast<uint16_t>(key.second)))
                                ++suppliers;
                        }
                        claimsLine << " " << key.first << "/0x" << std::hex << key.second << std::dec << "x" << n << "+" << suppliers;
                    }
                    std::cerr << claimsLine.str() << std::endl;
                }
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
            // A resident whose introduction (MapPerson.introduces, what "Introduce me!" offers) the bot would take now, with
            // the friendship the entry needs (24, Words_LoadForPerson): worth a talk, most for a building that is not a home.
            const std::vector<OpenClaim> claims = config().introduce ? openClaims(city) : std::vector<OpenClaim>{};
            std::map<uint32_t, int32_t> introBonus; // family type -> bonus
            const auto introductionBonus = [&](const MapPerson &person) {
                if (!config().introduce || person.introduces == 0 || Family_CanApply(person.introduces, city) == 0)
                    return 0;
                // Below friendship 24 "Introduce me!" is hidden (Words_LoadForPerson); talks raise the friendship (the
                // talk status, then points per talk), so such a resident is still worth going back to, a little.
                const bool friendly = Family_GetFriendship(person.family, person.member) >= 24;
                const uint32_t type = static_cast<uint32_t>(Family_GetTypeIndex(static_cast<int>(person.introduces)));
                auto known = introBonus.find(type);
                if (known == introBonus.end())
                {
                    const bool take = wouldPlace(city, type, &claims);
                    known = introBonus.emplace(type, !take ? 0 : globals::buildingType(type)->category == 5 ? 3 : 15).first;
                }
                return friendly ? known->second : known->second / 3;
            };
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
                // A person a running story event names among its actors (the Crazy Cult's members, whom the player must
                // ask in turn, EvCrazyCult_Answer 5; the Cave Man's talk chain): sought out.
                int32_t story = 0;
                for (int slot = 0; slot < 2 && story == 0; ++slot)
                {
                    const GuestPtr<EventData> talk = city->events->talks[slot];
                    if (!talk || talk->kind == 0)
                        continue;
                    for (int a = 0; a < 6; ++a)
                        if ((GuestPtr<ActorRef>::of(talk->actor) + a)->person == i)
                            story = 30;
                }
                // The story and introduction bonuses fade with the bot's talks with the person this stage (a long run
                // spent months talking to the same two residents, the bonus keeping them on top while nothing came of it).
                const auto talked = s.talksWith.find(i);
                const int32_t fade = 1 + (talked == s.talksWith.end() ? 0 : static_cast<int32_t>(talked->second) / 3);
                const int32_t score = personScore(city, person, onBuilding) + (introductionBonus(person) + story) / fade;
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

        // An object that keeps a building off its tiles: every type without flag 4, which the ground types have (wasteland,
        // leveled land, road, a rubble heap, keep out: flags 0x4004 to 0x4006); buildings, my home and building prohibited
        // (0x4000) lack it.
        bool isStructure(uint32_t type)
        {
            return (globals::buildingType(type)->flags & 4u) == 0;
        }

        // Whether a building of `category` stands within `margin` tiles of the footprint at (x0, z0).
        bool categoryNear(GuestPtr<CityMap> map, int32_t x0, int32_t z0, int32_t size, int32_t margin, uint8_t category)
        {
            for (int32_t z = std::max(0, z0 - margin); z < std::min(128, z0 + size + margin); ++z)
                for (int32_t x = std::max(0, x0 - margin); x < std::min(128, x0 + size + margin); ++x)
                    for (uint16_t o = map->tiles[x + z * 128].firstObject; o != kNoObject; o = map->objects[o].nextOnTile)
                        if (globals::buildingType(map->objects[o].type)->category == category)
                            return true;
            return false;
        }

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

        // A family a running story event names among its actors (the two talk events' actor lists; the Crazy Cult names
        // the Zen Monk's, the Shadow Monk's and its first four families at its start and waits for their homes,
        // Map_FindFamilyHome): always let in and placed, whatever the claims, so a chain never waits on the bot.
        bool storyFamily(GuestPtr<CityScene> city, uint32_t family)
        {
            if (family == 0)
                return false;
            for (int slot = 0; slot < 2; ++slot)
            {
                const GuestPtr<EventData> talk = city->events->talks[slot];
                if (!talk || talk->kind == 0)
                    continue;
                for (int a = 0; a < 6; ++a)
                    if ((GuestPtr<ActorRef>::of(talk->actor) + a)->family == family)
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
                if (btype->category == 0 || ClaimMeter_Level(obj.claimMeter) == 0)
                    continue;
                // A wish claim counts up with what the neighbours supply (a home's claim on factories within 4 tiles is a
                // complaint about them): no building placed meets it, so only needs are open claims here.
                const GuestPtr<ClaimEntry> entry = Claim_GetList(btype->claimB) + obj.claimSlot;
                if (entry->id == 0 || entry->id == 0x32 || entry->wish != 0)
                    continue;
                out.push_back({entry->id, obj.tile & 0x7F, obj.tile >> 7, btype->size, entry->reach, btype->category,
                               static_cast<uint8_t>(ClaimMeter_Level(obj.claimMeter))});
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
            // The mission's theme (CityScene_MissionProgress: offices 1, lessons and leisure 7, fishing ports 3, fields 4,
            // homes 5 of size 3 and up), weighed above the claims while its share is short of the target.
            static const int32_t kMissionCategory[] = {-1, 1, 7, 3, 4, 5};
            const GuestPtr<StageState> stage = globals::stageState();
            const int32_t mission = stage->missionKind;
            const int32_t wanted = mission >= 1 && mission < 6 ? kMissionCategory[mission] : -1;
            const bool missionShort = wanted >= 0 && CityScene_MissionProgress(city) < stage->missionTarget;
            // Growth raises every unmet claim meter in town (each new family building adds a scan with `rise`,
            // MapObjects_Tick; a meter at 255 brings its building down), so the selective bot grows the town in step with
            // its needs: homes while at most kHomeClaimsOpen homes have an open claim. (Letting homes in also while no
            // family waiting could meet those claims brought stage 0 down from 124 residents to 71 in a month.)
            constexpr size_t kHomeClaimsOpen = 6;
            const size_t homeClaims = static_cast<size_t>(
                std::count_if(claims.begin(), claims.end(), [](const OpenClaim &c) { return c.category == 5; }));
            // The brake: with kRiskBrake or more claims close to falling (meter level 2: about nine more new family buildings
            // and they fall, together, as the runs' collapses showed), only an applicant that meets one of them is placed,
            // ranked by how many it meets: every other placement only brings the fall nearer.
            constexpr size_t kRiskBrake = 3;
            const size_t atRisk = static_cast<size_t>(
                std::count_if(claims.begin(), claims.end(), [](const OpenClaim &c) { return c.level >= 2; }));
            int32_t best = -1, bestScore = -1;
            for (int32_t i = 0; i < applicants->count && i < 32; ++i)
            {
                const ApplicantEntry &entry = applicants->entries[i];
                const int32_t kind = static_cast<uint16_t>(entry.state);
                if (kind != 1 && kind != 2)
                    continue;
                // The open claims it meets, by the claimant's kind (businesses, workplaces, homes), each kind counted
                // once: one shop that many homes want must not outweigh the homes the businesses wait for.
                int32_t score = 1, firstClaim = -1, claimKind = 3;
                bool meets[3] = {false, false, false};
                const GuestPtr<BuildingType> btype = globals::buildingType(entry.type);
                if (wanted >= 0 && btype->category == wanted && (mission != 5 || btype->size >= 3))
                    score += missionShort ? 40 : 5;
                if (wantBookShop(entry.type))
                    score += 30;
                if (storyFamily(city, entry.family))
                {
                    if (100 > bestScore)
                    {
                        best = i;
                        bestScore = 100;
                        s.targetClaim = -1;
                    }
                    continue;
                }
                for (size_t c = 0; c < claims.size(); ++c)
                {
                    const int32_t kind = claims[c].category >= 6 ? 0 : claims[c].category == 5 ? 2 : 1;
                    if (config().claimWeights[kind] <= 0 || !typeSupplies(entry.type, claims[c].id))
                        continue;
                    meets[kind] = true;
                    if (kind < claimKind) // the claim it goes for: a business's first, then a workplace's, then a home's
                    {
                        claimKind = kind;
                        firstClaim = static_cast<int32_t>(c);
                    }
                }
                for (int kind = 0; kind < 3; ++kind)
                    if (meets[kind])
                        score += config().claimWeights[kind];
                // A full list nobody on it passes the gates for: nothing is placed, no family can apply and no
                // introduction lands (Applicants_Add), and the panel cannot turn anyone down, so the town stands still
                // (a long run's stage 5 for eight months). After 20000 city frames like that the gates are lifted.
                const bool deadlocked = applicants->count >= 32 && s.cityFrames - s.lastPlacedFrame > 20000u;
                if (config().selective && atRisk >= kRiskBrake && !deadlocked)
                {
                    int32_t riskMet = 0;
                    for (const OpenClaim &c : claims)
                        riskMet += c.level >= 2 && typeSupplies(entry.type, c.id) ? 1 : 0;
                    if (riskMet == 0 && !wantBookShop(entry.type))
                        continue;
                    score += 20 * riskMet;
                }
                if (config().selective && !deadlocked)
                {
                    bool meetsAny = meets[0] || meets[1] || meets[2];
                    for (size_t c = 0; c < claims.size() && !meetsAny; ++c)
                        meetsAny = typeSupplies(entry.type, claims[c].id);
                    const bool theme = missionShort && btype->category == wanted;
                    const bool take = btype->category == 5 ? meets[0] || meets[1] || homeClaims <= kHomeClaimsOpen
                                                           : meetsAny || theme || wantBookShop(entry.type);
                    if (!take)
                        continue;
                    if (firstClaim < 0) // it meets a claim the weights leave out: still go for it
                        for (size_t c = 0; c < claims.size() && firstClaim < 0; ++c)
                            if (typeSupplies(entry.type, claims[c].id))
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

        // Whether the selective bot would place a family of building type `type` now (the rule chooseApplicant applies):
        // a home while it meets a business's or workplace's open claim or few homes have open claims (or big homes for a
        // mission about them); anything else when it meets an open claim or is the mission's theme while that is short.
        // Without MMPC_BOT_SELECTIVE, always.
        bool wouldPlace(GuestPtr<CityScene> city, uint32_t type, const std::vector<OpenClaim> *known)
        {
            if (!config().selective || wantBookShop(type))
                return true;
            // Public services (category 10: hospital, police, schools, playgrounds) are what every building's needs come
            // down to (the run's claim lines: everyone waits for a hospital and the police, no applicant supplies them),
            // and they come only through introductions, often a chain (a school teacher who knows the hospital): always
            // taken, so a chain is not cut at a link no claim asks for yet.
            if (globals::buildingType(type)->category == 10)
                return true;
            const std::vector<OpenClaim> claims = known ? *known : openClaims(city);
            size_t homeClaims = 0;
            bool meetsOther = false, meetsAny = false;
            for (const OpenClaim &c : claims)
            {
                homeClaims += c.category == 5 ? 1u : 0u;
                if (!typeSupplies(type, c.id))
                    continue;
                meetsAny = true;
                meetsOther = meetsOther || c.category != 5;
            }
            static const int32_t kMissionCategory[] = {-1, 1, 7, 3, 4, 5};
            const GuestPtr<StageState> stage = globals::stageState();
            const int32_t mission = stage->missionKind;
            const int32_t wanted = mission >= 1 && mission < 6 ? kMissionCategory[mission] : -1;
            const GuestPtr<BuildingType> btype = globals::buildingType(type);
            const bool theme = wanted >= 0 && btype->category == wanted && (mission != 5 || btype->size >= 3) &&
                               CityScene_MissionProgress(city) < stage->missionTarget;
            if (btype->category == 5)
                return meetsOther || homeClaims <= 6 || theme;
            return meetsAny || theme;
        }

        // A family to call from the Town's Pages: a known one (Family_IsKnown, what the book lists; in the city or not), the
        // one called longest ago (never first, then the lowest id), none called within MMPC_BOT_INVITE_GAP x 20 city view
        // frames. A call is a chat; what it is for is "Introduce me!": the family offers one of its acquaintances
        // (Family_PickIntroduction: the first free to apply), and the bot takes the offer when it would place that family.
        uint32_t chooseInvite(GuestPtr<CityScene> city)
        {
            (void)city;
            const State &s = state();
            uint32_t best = 0, bestFrame = ~0u;
            for (uint32_t family = 1; family < 10000u; ++family)
            {
                if (Family_IsKnown(family) == 0)
                    continue;
                const auto last = s.lastCalled.find(family);
                const uint32_t at = last == s.lastCalled.end() ? 0u : last->second;
                if (last != s.lastCalled.end() && s.viewFrames - at < 20u * config().inviteGap)
                    continue;
                if (best == 0 || at < bestFrame)
                {
                    best = family;
                    bestFrame = at;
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
                        if (isStructure(map->objects[o].type))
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
                const GuestPtr<BuildingType> placingType = globals::buildingType(applicants->entries[cursor].type);
                const int32_t size = std::max<int32_t>(1, placingType->size);
                // Homes complain about factories within 4 tiles (their wish claim): neither goes within 5 of the other.
                const uint8_t avoid = placingType->category == 2 ? 5 : placingType->category == 5 ? 2 : 0;
                const int32_t before = (size - 1) / 2;
                // A compact town: a home is safe only while every one of its needs has a supplier within reach (10 to 18
                // tiles), so the road spots nearest an anchor come first: the claimant when meeting a claim, else the
                // town's centre. Each try takes the next nearest road piece (a little shuffled) and one of its sides.
                int32_t ax = s.centreX, az = s.centreZ;
                if (s.targetClaim >= 0)
                {
                    ax = s.claimTarget.x0 + s.claimTarget.size / 2;
                    az = s.claimTarget.z0 + s.claimTarget.size / 2;
                }
                if (s.placeTries > 1 && s.lastSpot != ~0u) // the spot before this one was refused
                    s.refusedSpots.insert(s.lastSpot);
                std::vector<std::pair<int32_t, std::pair<int32_t, int32_t>>> order;
                order.reserve(s.roadTiles.size() / 4 + 1);
                for (const auto &tile : s.roadTiles)
                {
                    if (((tile.first | tile.second) & 1) != 0) // each 2 x 2 road piece once, by its corner
                        continue;
                    const int32_t d = std::max(std::abs(tile.first - ax), std::abs(tile.second - az));
                    order.push_back({d * 4 + static_cast<int32_t>(nextRandom(4)), tile});
                }
                std::sort(order.begin(), order.end());
                const size_t tries = 4 * std::min<size_t>(order.size(), 400);
                for (size_t attempt = 0; attempt < tries; ++attempt)
                {
                    const auto [rx, rz] = order[attempt / 4].second;
                    const int32_t bx = rx & ~1, bz = rz & ~1; // the road piece's corner
                    int32_t x0 = bx, z0 = bz;
                    switch ((attempt + s.placeTries) % 4)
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
                                if (isStructure(map->objects[o].type))
                                    open = false;
                        }
                    const uint32_t spot = static_cast<uint32_t>(x0) | static_cast<uint32_t>(z0) << 7 | static_cast<uint32_t>(size) << 14;
                    if (!open || s.refusedSpots.count(spot) != 0 || (avoid != 0 && categoryNear(map, x0, z0, size, 5, avoid)))
                        continue;
                    s.lastSpot = spot;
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

        // ---- story events that wait for the player beside a person: their Update goes on once the player stands within a
        // tile of the actor (Player_DistanceToPerson <= 1, then EvActor_PointCursor starts the talk itself). The event
        // table row (EventData.kind), the phase (var) and the actor, read from each Update: EvEscort (Forgetful Granny 2,
        // Bodyguard 5), EvShoppingTogether (1), EvMissingChildren (6), EvNoodles (13; its three groups by byPhase),
        // EvCaveMan (15), EvAlien (16), EvThief (17).
        struct FollowPhase
        {
            uint8_t kind, var, actor;
        };
        constexpr FollowPhase kFollowPhases[] = {
            {2, 1, 0},     {2, 2, 0},     {5, 1, 0},     {5, 2, 0},     {1, 7, 0},     {6, 7, 1},     {6, 12, 1},
            {13, 7, 4},    {13, 0x10, 5}, {13, 0x19, 6}, {13, 9, 4},    {13, 0x12, 5}, {13, 0x1B, 6}, {13, 0x2C, 3},
            {13, 0x2E, 3}, {13, 0x39, 3}, {13, 0x3A, 2}, {15, 25, 0},   {15, 26, 0},   {16, 7, 0},    {16, 22, 0},
            {17, 3, 0},    {17, 18, 2},
        };

        // The person a running talk event waits beside, or -1.
        int32_t followTarget(GuestPtr<CityScene> city)
        {
            for (int slot = 0; slot < 2; ++slot)
            {
                const GuestPtr<EventData> talk = city->events->talks[slot];
                if (!talk || talk->kind == 0)
                    continue;
                for (const FollowPhase &phase : kFollowPhases)
                    if (phase.kind == talk->kind && phase.var == talk->var)
                    {
                        const ActorRef &actor = *(GuestPtr<ActorRef>::of(talk->actor) + phase.actor);
                        if (actor.person < kNoPerson)
                            return actor.person;
                    }
            }
            return -1;
        }

        // ---- shopping: a shop sells four goods at a time (Goods_GetRecordOffset): records of its type's group (GOODS.BIN
        // section A), picked by the shop family's variant and, for groups with perVariant 2 and up, the season.
        GuestPtr<GoodsRecord> shopGoods(GuestPtr<CityScene> city, const MapObject &obj, uint32_t i)
        {
            const GuestPtr<GoodsGroup> group = globals::goodsGroup(obj.type);
            if (group->variants == 0)
                return GuestPtr<GoodsRecord>{0u};
            uint32_t offset = i + group->perVariant * (static_cast<uint32_t>(obj.family) % group->variants) * 4u;
            if (group->perVariant >= 2)
                offset += static_cast<uint32_t>((city->monthCount % 12) / 4) * 4u;
            return GuestPtr<GoodsRecord>{globals::goodsSectionB.get() + 0x88u * (offset + group->first)};
        }

        std::string goodsName(GuestPtr<GoodsRecord> record)
        {
            std::string out;
            const uint32_t at = globals::goodsSectionC.get() + record->name;
            for (uint32_t i = 0; i < 0x20; ++i)
            {
                const char ch = static_cast<char>(port::load<uint8_t>(at + i));
                if (ch == '\0')
                    break;
                out.push_back(ch);
            }
            return out;
        }

        // A built building (flag 0x20) with people inside (type flag 0x40) that sells goods of `kind` now, nearest the
        // player; -1 for none. The goods' name goes to s.shopItem.
        int32_t findShop(GuestPtr<CityScene> city, uint8_t kind)
        {
            State &s = state();
            const GuestPtr<CityMap> map = city->map;
            const float px = static_cast<float>(city->player->position.x), pz = static_cast<float>(city->player->position.z);
            int32_t best = -1;
            float bestDistance = 1e9f;
            for (int32_t i = 0; i < kObjectSlots; ++i)
            {
                const MapObject &obj = map->objects[i];
                if (obj.type == 0 || (obj.flags & 0x20u) == 0 || (globals::buildingType(obj.type)->flags & 0x40u) == 0)
                    continue;
                for (uint32_t g = 0; g < 4; ++g)
                {
                    const GuestPtr<GoodsRecord> record = shopGoods(city, obj, g);
                    if (!record || record->kind != kind)
                        continue;
                    const float dx = worldX(obj.tile & 0x7F) - px, dz = worldZ(obj.tile >> 7) - pz;
                    if (dx * dx + dz * dz < bestDistance)
                    {
                        best = i;
                        bestDistance = dx * dx + dz * dz;
                        s.shopItem = goodsName(record);
                    }
                }
            }
            return best;
        }

        // Talking to the shop: the player beside the middle of one side of its footprint (a side a try, four tries),
        // facing it; Cross once the pick ray has the building (Player_PickTarget: target, not a person).
        uint16_t aimShop(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<Player> player = city->player;
            const MapObject &obj = city->map->objects[s.shopTarget];
            if (obj.type == 0 || s.shopSide >= 4u)
            {
                s.step = 0;
                s.shopTarget = -1;
                return 0;
            }
            if (player->target == static_cast<int32_t>(obj.id) && player->targetIsPerson == 0)
            {
                s.step = 0;
                s.shopTalk = true;
                ++s.shopTalks;
                if (debug())
                    std::cerr << "[bot] shopping for " << s.shopItem << " at building " << obj.id << " (type 0x" << std::hex << obj.type
                              << std::dec << "), " << when(city) << std::endl;
                return press(kCross, 3, 20);
            }
            if (s.stepFrames > 12)
            {
                ++s.shopSide;
                s.stepFrames = 0;
            }
            if (player->step == 0 && s.stepFrames == 1)
            {
                const int32_t size = std::max<int32_t>(1, globals::buildingType(obj.type)->size);
                const int32_t x0 = obj.tile & 0x7F, z0 = obj.tile >> 7;
                int32_t tx = x0 + size / 2, tz = z0 + size / 2;
                switch (s.shopSide)
                {
                case 0: tz = z0 + size; break; // south of it (rows grow downward)
                case 1: tz = z0 - 1; break;    // north
                case 2: tx = x0 + size; break; // east
                default: tx = x0 - 1; break;   // west
                }
                const float x = worldX(tx), z = worldZ(tz);
                const float cx = static_cast<float>(x0) - 64.0f + static_cast<float>(size) * 0.5f;
                const float cz = 64.0f - static_cast<float>(z0) - static_cast<float>(size) * 0.5f;
                moveTo(player, x, z);
                player->heading = headingTowards(cx - x, cz - z);
            }
            return 0;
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
                // A family the bot has told No calls again and again (base game): while the same No would still be the
                // answer, Square lets the call go (PhoneCall_Update) instead of a talk each time. Never the boss (0xB2).
                const GuestPtr<PhoneCalls> phone = city->phoneCalls;
                const uint32_t family = phone->calls[std::clamp(phone->shown, 0, 3)].family;
                if (reserveNow() > 0 && family != 0 && s.declined.count(family) != 0 && !storyFamily(city, family) &&
                    city->applicants->count >= 32 - reserveNow())
                {
                    const uint32_t type = static_cast<uint32_t>(Family_GetTypeIndex(static_cast<int>(family)));
                    if (type != 0xB2u && !wouldPlace(city, type))
                    {
                        ++s.ringsDeclined;
                        return press(kSquare, 3, 40);
                    }
                }
                ++s.calls;
                return press(kCircle, 3, 40);
            }
            // The town plan: the centre is where the player stands when the stage starts; a batch of 24 road blocks now, then
            // another every 3000 frames of the city view while the plan has blocks left.
            // The tour (MMPC_BOT_TOUR, or a stage before MMPC_BOT_PLAY_FROM): no town, the stage ends after tourFrames.
            const bool touring = config().tour || globals::stageState()->stage < config().playFrom;
            if (config().roads && !touring)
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
            // A stage not cleared after MMPC_BOT_STAGE_MONTHS game months (and no Mission Cleared letter waiting) is ended
            // with the game's own developer combination, so a long run reaches every stage and still plays each for real.
            if (config().stageMonths > 0 && s.stageStartMonth >= 0 && city->monthCount - s.stageStartMonth >= config().stageMonths &&
                !laptopHas(kLaptopResign))
            {
                if (!s.skipping)
                {
                    s.skipping = true;
                    ++s.stagesSkipped;
                    milestone("stage " + std::to_string(globals::stageState()->stage) + " not cleared after " +
                              std::to_string(config().stageMonths) + " months: ended with the developer combination at " + when(city) +
                              ", population " + std::to_string(city->map->population));
                }
                globals::stageState()->flags = static_cast<uint16_t>(globals::stageState()->flags | 2u);
                return press(static_cast<uint16_t>(kCircle | kStart | kSelect), 30, 30);
            }
            if (touring)
            {
                s.skipping = !config().tour; // its stage flag 2 goes again when play starts (watchCity)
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
            // A story event waits for the player beside one of its people: stay within a tile of them (with the teleport
            // cheat; else the bot stands still and the event's own pointing at them still comes) and do nothing else.
            if (const int32_t follow = followTarget(city); follow >= 0 && s.step != 1)
            {
                ++s.follows;
                const GuestPtr<MapPerson> person = city->map->people + follow;
                const float px = static_cast<float>(person->x), pz = static_cast<float>(person->z);
                const float dx = static_cast<float>(player->position.x) - px, dz = static_cast<float>(player->position.z) - pz;
                if (config().teleport && player->step == 0 && dx * dx + dz * dz > 0.6f * 0.6f)
                {
                    moveTo(player, px + 0.5f, pz);
                    player->heading = headingTowards(-0.5f, 0.0f);
                }
                return 0;
            }
            // A shopping trip for the Town's Pages (goods kind 4: laptop entry 4), every 3000 city frames while the laptop
            // lacks it and some shop in town sells it now (with the teleport cheat).
            if (s.step == 4)
            {
                ++s.stepFrames;
                return aimShop(city);
            }
            if (config().teleport && s.step == 0 && !laptopHas(kLaptopPages) && s.cityFrames - s.lastShopTry > 3000u)
            {
                s.lastShopTry = s.cityFrames;
                if (const int32_t shop = findShop(city, 4); shop >= 0)
                {
                    s.shopTarget = shop;
                    s.shopSide = 0;
                    s.step = 4;
                    s.stepFrames = 0;
                    return 0;
                }
            }
            // Applicants waiting: open the list (Circle + Down).
            if (config().place && s.step != 1 && chooseApplicant(city) >= 0 && s.cityFrames - s.lastApplicantsFrame > 600u)
            {
                s.lastApplicantsFrame = s.cityFrames;
                s.stepFrames = 0;
                return press(static_cast<uint16_t>(kCircle | kDown), 3, 30);
            }
            // A family the town needs, called from the Town's Pages (laptop entry 4), every MMPC_BOT_INVITE_GAP city frames
            // at most while few families wait for a spot.
            if (config().invite && s.step == 0 && laptopHas(kLaptopPages) && s.viewFrames - s.lastInviteFrame > config().inviteGap &&
                s.cityFrames - s.lastLaptopFrame > 600u)
            {
                s.lastInviteFrame = s.viewFrames; // the clock stands still in talks: a gap of talk frames would be no gap
                int32_t waiting = 0;
                for (int32_t i = 0; i < city->applicants->count && i < 32; ++i)
                {
                    const int32_t kind = static_cast<uint16_t>(city->applicants->entries[i].state);
                    waiting += kind == 1 || kind == 2 ? 1 : 0;
                }
                if (city->applicants->count < 32) // a full list takes nobody (Applicants_Add)
                    if (const uint32_t family = chooseInvite(city); family != 0)
                    {
                        s.inviteFamily = family;
                        s.lastCalled[family] = s.viewFrames;
                        ++s.invitesTried;
                        s.lastLaptopFrame = s.cityFrames;
                        s.wantLaptop = kLaptopPages;
                        if (debug())
                            std::cerr << "[bot] inviting family " << family << " (type 0x" << std::hex << Family_GetTypeIndex(static_cast<int>(family))
                                      << std::dec << "), " << waiting << " waiting, " << when(city) << std::endl;
                        return press(kSquare, 3, 30);
                    }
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
                    ++s.talksWith[s.aimPerson];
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

        // The Town's Pages (city mode 7) in its waiting state (2): to the row of the family to call and Cross. The contents
        // (the first pages) list the family types with known families in type order, ten a page (rows 0-4 left, 5-9 right,
        // 10 CLOSE); Cross on one flips to its first page, where its known families follow in id order (family types are
        // runs of ids, TownPages_SelectedEntry), ten a page. Right from the left column goes to the right one and from
        // there turns the page (the cursor table at 0x1B1A70: x 0 on the left), Left the other way; Up and Down step rows.
        // Square goes back to the contents; Triangle closes the book (also when nothing is wanted or it takes too long).
        uint16_t townPages(GuestPtr<CityScene> city)
        {
            State &s = state();
            const GuestPtr<TownPages> pages = city->townPages;
            if (pages->mode != 2)
                return 0;
            // inviteTalk still set here: the book opened again without the call starting (Talk_Start refused it)
            if (s.inviteFamily == 0 || s.inviteTalk || s.modeFrames > 2400u || !pages->index)
            {
                s.inviteFamily = 0;
                s.inviteTalk = false;
                return press(kTriangle, 3, 20);
            }
            const GuestPtr<TownPagesIndex> index = pages->index;
            const int32_t types = globals::familyTypeCount.get();
            const int32_t type = Family_GetTypeIndex(static_cast<int>(s.inviteFamily));
            if (type < 0 || type >= types || index[type].count == 0)
            {
                s.inviteFamily = 0;
                return press(kTriangle, 3, 20);
            }
            int32_t targetPage = 0, targetRow = 0;
            if (pages->page < pages->contentsPages)
            {
                int32_t before = 0;
                for (int32_t t = 0; t < type; ++t)
                    before += index[t].count != 0 ? 1 : 0;
                targetPage = before / 10;
                targetRow = before % 10;
            }
            else
            {
                int32_t listing = -1; // the type whose listing this page belongs to
                for (int32_t t = 0; t < types; ++t)
                    if (index[t].count != 0 && index[t].startPage <= pages->page)
                        listing = t;
                if (listing != type)
                    return press(kSquare, 3, 10);
                int32_t before = 0;
                for (uint32_t f = index[type].firstFamily; f < s.inviteFamily; ++f)
                    before += Family_IsKnown(f) != 0 ? 1 : 0;
                targetPage = index[type].startPage + before / 10;
                targetRow = before % 10;
            }
            if (pages->page < targetPage)
                return press(kRight, 2, 4);
            if (pages->page > targetPage)
                return press(kLeft, 2, 4);
            if (pages->row == 10 || pages->row > targetRow)
                return press(kUp, 2, 4);
            if (pages->row < targetRow)
                return press(kDown, 2, 4);
            if (pages->page >= pages->contentsPages)
            {
                ++s.invitesCalled;
                s.inviteTalk = true; // the talk that starts once the book has closed
            }
            return press(kCross, 3, 20);
        }

        // A text box's text, read back from its cells (each holds the glyph pointer fontData + character * 0x90 at +0x54,
        // mm_TextBox_AppendText; the blank glyph is character 0). Rows are joined with a space, trailing blanks dropped.
        std::string textOf(GuestPtr<TextBox> box)
        {
            std::string out;
            if (!box)
                return out;
            const uint32_t font = globals::fontData.get();
            for (int32_t row = 0; row < box->rows && row < 8; ++row)
            {
                std::string line;
                for (int32_t column = 0; column < box->columns && column < 64; ++column)
                {
                    const uint32_t glyph = port::load<uint32_t>(box->cells + 0x60u * static_cast<uint32_t>(row * box->columns + column) + 0x54u);
                    const uint32_t ch = glyph >= font ? (glyph - font) / 0x90u : 0u;
                    line += ch >= 0x20u && ch < 0x7Fu ? static_cast<char>(ch) : ' ';
                }
                while (!line.empty() && line.back() == ' ')
                    line.pop_back();
                if (!line.empty())
                    out += (out.empty() ? "" : " ") + line;
            }
            return out;
        }

        uint16_t talk()
        {
            State &s = state();
            ++s.stepFrames;
            // A very long talk (three game hours of frames): back out, whatever the window (checked first, so no branch
            // below can keep the bot in a talk for ever).
            if (s.modeFrames > 3u * 3600u && s.modeFrames % 600u == 0u)
                return press(kTriangle, 3, 10);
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
                    if (conv->nameEntry)
                    {
                        const GuestPtr<NameEntry> entry = conv->nameEntry;
                        std::cerr << ", name entry state " << entry->state << " length " << entry->length << "/"
                                  << static_cast<int>(entry->maxLength) << " \"" << std::string(entry->name, strnlen(entry->name, 24))
                                  << "\" slide " << entry->slideFrames;
                    }
                    std::cerr << ", city modes";
                    for (int32_t d = 0; d < city->modeDepth && d < 8; ++d)
                        std::cerr << " " << city->modeStack[d];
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
                    {
                        s.entryOpen = false;
                        return 0;
                    }
                    if (!s.entryOpen)
                    {
                        s.entryOpen = true;
                        ++s.nameEntries;
                        s.entryStart = entry->length;
                    }
                    // The same question again and again (the script did not take the answer, or the bot said no to it):
                    // something else typed each time, a couple of keys after the default.
                    if (s.nameEntries > 2 && entry->length < s.entryStart + 2 && entry->length < entry->maxLength - 1)
                        return press(nextRandom(3) == 0 ? kCross : kRight, 2, 4);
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
                    // Done at three keys, or at the entry's limit (maxLength - 1: a riddle's three-letter box takes two,
                    // and a key typed at the limit only replaces the last one, so waiting for three never ended).
                    if (entry->length >= std::max(1, std::min(3, static_cast<int32_t>(entry->maxLength) - 1)))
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
                    // MMPC_BOT_DEBUG: each menu once as it opens, its entries' texts.
                    if (debug() && conv->menu)
                    {
                        const GuestPtr<MenuWin> menu = conv->menu.as<MenuWin>();
                        const GuestPtr<ListMenu> list = menu->list;
                        if (list && list->itemCount > 0 && s.menuLogged != s.menuPicks + 1u)
                        {
                            s.menuLogged = s.menuPicks + 1u;
                            std::cerr << "[bot] menu (code " << conv->code << ", talk origin " << city->talk->origin << ", pick "
                                      << s.menuPicks << "):";
                            for (int32_t i = 0; i < list->itemCount && i < 31; ++i)
                                std::cerr << (i ? " |" : "") << " " << textOf(GuestPtr<TextBox>{list->items[i].text.address});
                            // the lines it answers (the message window's four lines as shown, MsgWin.lines)
                            std::string line(conv->base.lines, sizeof(conv->base.lines));
                            for (char &ch : line)
                                if (static_cast<unsigned char>(ch) < 0x20u || static_cast<unsigned char>(ch) >= 0x7Fu)
                                    ch = ' ';
                            std::cerr << "  <- \"" << line.substr(0, 160) << "\"" << std::endl;
                        }
                    }
                    // Introductions, chosen on purpose (by the entries' words): an offer ("Please introduce me! | I'm not
                    // interested", the offered family in the script's result, WordsFn_GetIntroduction) is taken when the
                    // bot would place that family's building now (wouldPlace), in any talk; in a call the bot made from the
                    // Town's Pages, "Introduce me!" is asked for, else "Gossip" once (it raises the friendship the entry
                    // needs, Words_LoadForFamily), else the call ends ("See you later").
                    if (conv->menu && s.menuPicks < 8)
                    {
                        const GuestPtr<ListMenu> list = conv->menu.as<MenuWin>()->list;
                        const int32_t count = list ? std::min<int32_t>(list->itemCount, 31) : 0;
                        std::vector<std::string> items;
                        for (int32_t i = 0; i < count; ++i)
                            items.push_back(textOf(GuestPtr<TextBox>{list->items[i].text.address}));
                        const auto find = [&](const char *words) {
                            for (int32_t i = 0; i < count; ++i)
                                if (items[static_cast<size_t>(i)] == words)
                                    return i;
                            return -1;
                        };
                        int32_t target = -1;
                        if (const int32_t yes = find("Please introduce me!"); yes >= 0 && count == 2)
                        {
                            const uint32_t family = globals::words()->ctx->result;
                            // An offer without a family in the script's result is a story event's own (the Crazy Cult's
                            // "I want you to meet someone called Asuka": the script asks again until it is taken): taken.
                            const bool spare = reserveNow() == 0 || city->applicants->count < 32 - kStoryPlaces;
                            const bool take = family == 0 || storyFamily(city, family) ||
                                              (spare && wouldPlace(city, static_cast<uint32_t>(Family_GetTypeIndex(static_cast<int>(family)))));
                            target = take ? yes : 1 - yes;
                            if (s.offered != family)
                            {
                                s.offered = family;
                                ++s.introOffers;
                                if (take)
                                {
                                    s.accepted = family;
                                    ++s.introAccepted;
                                }
                                if (debug())
                                    std::cerr << "[bot] introduction offered: family " << family << " (type 0x" << std::hex
                                              << Family_GetTypeIndex(static_cast<int>(family)) << std::dec << "), "
                                              << (take ? "taken" : "declined") << std::endl;
                            }
                        }
                        else if (s.inviteTalk && count == 2 && items[0] == "Yes" && items[1] == "No")
                        {
                            // an old contact offering to move in themselves ("In that case, I will move to your town.")
                            const std::string shown(conv->base.lines, sizeof(conv->base.lines));
                            if (shown.find("move to your") != std::string::npos)
                            {
                                target = storyFamily(city, s.inviteFamily) ||
                                                 wouldPlace(city, static_cast<uint32_t>(Family_GetTypeIndex(static_cast<int>(s.inviteFamily))))
                                             ? 0
                                             : 1;
                                if (s.offered != s.inviteFamily)
                                {
                                    s.offered = s.inviteFamily;
                                    ++s.introOffers;
                                    if (target == 0)
                                    {
                                        s.accepted = s.inviteFamily;
                                        ++s.introAccepted;
                                    }
                                    if (debug())
                                        std::cerr << "[bot] contact " << s.inviteFamily << " offers to move in, "
                                                  << (target == 0 ? "taken" : "declined") << std::endl;
                                }
                            }
                        }
                        else if (s.shopTalk && !laptopHas(kLaptopPages) && !s.shopItem.empty())
                        {
                            // "Talk | Shop", then the goods ("<name>   $<price>" ... "Don't buy"), then "I'll take it"
                            target = find("Shop");
                            for (int32_t i = 0; i < count && target < 0; ++i)
                                if (items[static_cast<size_t>(i)].rfind(s.shopItem, 0) == 0)
                                    target = i;
                            if (target < 0)
                                target = find("I'll take it");
                        }
                        else if (reserveNow() > 0 && count == 2 && items[0] == "Yes" && items[1] == "No")
                        {
                            // A family phoning to move in ("Can I move to your town?"): Yes, unless the list (32 places, a
                            // full one takes nobody: Applicants_Add) is down to MMPC_BOT_RESERVE free places and the bot
                            // would not place this family now. The free places are kept for what the town needs.
                            const std::string shown(conv->base.lines, sizeof(conv->base.lines));
                            const uint32_t family = static_cast<uint32_t>(city->talk->family);
                            if (family != 0 && (shown.find("move to your town") != std::string::npos ||
                                                shown.find("Can I move") != std::string::npos))
                            {
                                const bool room = city->applicants->count < 32 - reserveNow();
                                const bool spare = city->applicants->count < 32 - kStoryPlaces;
                                const bool take = storyFamily(city, family) ||
                                                  (spare && (room || wouldPlace(city, static_cast<uint32_t>(Family_GetTypeIndex(static_cast<int>(family))))));
                                target = take ? 0 : 1;
                                if (s.offered != family)
                                {
                                    s.offered = family;
                                    ++s.moveInAsked;
                                    s.moveInDeclined += take ? 0u : 1u;
                                    if (!take)
                                        s.declined.insert(family);
                                    if (debug())
                                        std::cerr << "[bot] family " << family << " asks to move in, " << (take ? "yes" : "no")
                                                  << " (" << city->applicants->count << " listed)" << std::endl;
                                }
                            }
                        }
                        else if (!s.inviteTalk && config().introduce && find("Introduce me!") >= 0 && city->talk->person >= 0 &&
                                 city->talk->person < static_cast<int32_t>(kNoPerson))
                        {
                            const MapPerson &person = *(city->map->people + city->talk->person);
                            if (person.introduces != 0 && Family_CanApply(person.introduces, city) != 0 &&
                                wouldPlace(city, static_cast<uint32_t>(Family_GetTypeIndex(static_cast<int>(person.introduces)))))
                                target = find("Introduce me!");
                        }
                        else if (s.inviteTalk)
                        {
                            target = find("Introduce me!");
                            if (target < 0 && !s.gossiped)
                                target = find("Gossip");
                            if (target < 0)
                                target = find("See you later");
                        }
                        if (target >= 0)
                        {
                            if (s.menuDowns < static_cast<uint32_t>(count) + 2u) // to the top first (the list stops there)
                            {
                                ++s.menuDowns;
                                return press(kUp, 2, 3);
                            }
                            if (s.menuDowns < static_cast<uint32_t>(count + 2 + target))
                            {
                                ++s.menuDowns;
                                return press(kDown, 2, 3);
                            }
                            if (debug())
                                std::cerr << "[bot] picked \"" << items[static_cast<size_t>(target)] << "\"" << std::endl;
                            s.gossiped = s.gossiped || items[static_cast<size_t>(target)] == "Gossip";
                            s.menuDowns = 0;
                            ++s.menuPicks;
                            return press(kCross, 2, 12);
                        }
                    }
                    // After four picks the last entry (the list stops there: a shop's "leave"), after eight the first (a
                    // question whose last entry asks it again, "no, once more"), then at random again, and so on.
                    const uint32_t phase = (s.menuPicks / 4u) % 3u;
                    if (phase == 2)
                    {
                        if (s.menuDowns < 10)
                        {
                            ++s.menuDowns;
                            return press(kUp, 2, 3);
                        }
                        s.menuDowns = 0;
                        ++s.menuPicks;
                        return press(kCross, 2, 12);
                    }
                    if (phase == 1)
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
                // A talk ended: did the introduction it took bring an application (WordsFn_InviteIntroduced adds it)?
                if (lastMode == kModeTalk)
                {
                    if (s.accepted != 0)
                    {
                        const bool applied = Applicants_Find(city->applicants, s.accepted) != 0;
                        s.introApplied += applied ? 1u : 0u;
                        if (debug())
                            std::cerr << "[bot] introduced family " << s.accepted << (applied ? " applied" : " did not apply") << ", "
                                      << when(city) << std::endl;
                    }
                    s.offered = s.accepted = 0;
                    if (s.shopTalk && laptopHas(kLaptopPages))
                        milestone("bought the Town's Pages (" + s.shopItem + ") at " + when(city));
                    s.shopTalk = false;
                    if (s.inviteTalk)
                    {
                        s.inviteTalk = false;
                        s.inviteFamily = 0;
                    }
                }
                s.gossiped = false;
                lastMode = mode;
                s.stepFrames = 0;
                s.modeFrames = 0;
                s.talkDone = false;
                s.answerDecided = false;
                s.menuPicks = 0;
                s.menuDowns = 0;
                s.nameEntries = 0;
                s.entryOpen = false;
                s.menuLogged = 0;
            }
            if (mode == kModeCity)
                ++s.viewFrames;
            if (city->player->mode == 2)
                return placing(city);
            if (s.step == 3)
            {
                ++s.placed; // placement mode ended without the bot giving up: the home has its spot
                s.lastPlacedFrame = s.cityFrames;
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
            case kModePages:
                return townPages(city);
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
