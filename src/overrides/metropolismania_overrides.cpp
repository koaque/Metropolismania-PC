// Game-specific runtime overrides for Metropolismania (USA), SLUS-20377, disc VER 1.02.
//
// tools/pipeline.py stage copies this file into the runtime's src/runner/ folder, where the
// upstream CMake glob compiles it into ps2EntryRunner. The descriptor below only matches the
// supported build (ELF name, entry point and file CRC32), so it never touches other games.
//
// Prefer config/metropolismania.template.toml (handler@0xADDR) for simple bindings. Use this
// file when a binding needs custom logic. Remember that many handlers do not advance ctx->pc:
// wrap them with registerFunction and fall back to $ra, as in the upstream walkthrough.

#include "crash_report.h"
#include "difftest.h"
#include "vu1aot.h"
#include "vu1test.h"
#include "game_overrides.h"
#include "iop_port.h"
#include "port.h"
#include "ps2_runtime.h"
#include "render_native.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "runtime/ps2_frame_skip.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace mm::bot
{
    // mission_bot.cpp: the buttons for this frame, or 0xFFFF outside the city.
    uint32_t frame(uint32_t gameState, uint32_t cityAddress);
}

#if defined(_WIN32)
// Keep the runtime's PS2X_PROFILE sampling profiler (patches/0108) in the link.
#pragma comment(linker, "/include:ps2x_sampling_profiler_anchor")
#endif

namespace
{
    constexpr uint32_t kEntryPoint = 0x00100008u;
    constexpr uint32_t kElfCrc32 = 0x4FA3F727u;

    // Addresses in SLUS_203.77 (see docs/GAME_NOTES.md).
    constexpr uint32_t kGameUpdate = 0x0012ABA0u;   // game object vtable +0xC, called once per frame
    constexpr uint32_t kOpenDiscFile = 0x0019ED60u; // mm_Movie_FileOpen(path, ...)

    // ------------------------------------------------------------------ trace mode (MMPC_TRACE=1)
    // Logs top-level game state changes and every file the game opens. Debug aid for boot triage;
    // off by default.

    uint32_t guestRead32(const uint8_t *rdram, uint32_t address)
    {
        uint32_t value = 0;
        std::memcpy(&value, rdram + (address & 0x01FFFFFCu), sizeof(value));
        return value;
    }

    std::string guestString(const uint8_t *rdram, uint32_t address, size_t maxLength = 128)
    {
        std::string out;
        for (size_t i = 0; i < maxLength; ++i)
        {
            const char ch = static_cast<char>(rdram[(address + i) & 0x01FFFFFFu]);
            if (ch == '\0')
                break;
            out.push_back(ch);
        }
        return out;
    }

    PS2Runtime::RecompiledFunction g_originalGameUpdate = nullptr;
    PS2Runtime::RecompiledFunction g_originalOpenDiscFile = nullptr;

    // ------------------------------------------------------------------ MMPC_AUTOPLAY
    // Test aid that presses buttons from the game's own state instead of wall-clock pad scripts:
    // MMPC_AUTOPLAY=1 pulses Cross through scene A (logos, memory card check, title, New Game; the cursor
    // is moved up to New Game first when a save makes the menu start on Load) and then lets go. MMPC_AUTOPLAY=city also pulses Start/Cross in states 3 to 5, which starts the
    // intro movie and gets through the dialogue to the city. MMPC_AUTOPLAY=load picks "Load" on the
    // title menu instead and loads the save the load screen preselects (the newest one in
    // original/mc0, see tools/mc_extract.py). MMPC_AUTOPLAY=explore loads the same way and then plays
    // the city at random (see exploreCity), so differential-test captures reach talks, menus and the
    // build screens. Presses only happen from GameUpdate, which the movie blocks, so the movie plays to
    // its end (MMPC_SKIP_MOVIES=1 skips it). MMPC_AUTOPLAY=script loads the same way and then plays a button script in the city
    // (see cityScript), the same one LOCAL-AI/tools/pcsx2_drive.py plays in PCSX2, so both can be captured at the same frames.
    enum class Autoplay
    {
        Off,
        Title,
        City,
        Load,
        Explore,
        Script,
        Bot, // the mission bot (mission_bot.cpp): a new game, then it plays the city
    };

    Autoplay autoplayMode()
    {
        static const Autoplay mode = []()
        {
            const char *value = std::getenv("MMPC_AUTOPLAY");
            if (!value || value[0] == '\0' || value[0] == '0')
                return Autoplay::Off;
            if (std::strcmp(value, "city") == 0)
                return Autoplay::City;
            if (std::strcmp(value, "explore") == 0)
                return Autoplay::Explore;
            if (std::strcmp(value, "script") == 0)
                return Autoplay::Script;
            if (std::strcmp(value, "bot") == 0)
                return Autoplay::Bot;
            return std::strcmp(value, "load") == 0 ? Autoplay::Load : Autoplay::Title;
        }();
        return mode;
    }

    // Raw pad bits; the game sees them byte-swapped (for example Down 0x4000, Cross 0x40, Start 0x800).
    constexpr uint16_t kPadSelect = 0x0001u, kPadStart = 0x0008u, kPadUp = 0x0010u, kPadRight = 0x0020u,
                       kPadDown = 0x0040u, kPadLeft = 0x0080u, kPadTriangle = 0x1000u, kPadCircle = 0x2000u,
                       kPadCross = 0x4000u, kPadSquare = 0x8000u;

    // Random play in the city (game state 6), driven by the city's mode (CityScene +0x10, see
    // mm_CityScene_Update): 1 is the city view, 2 the laptop, 3/4 applicants, 5 a talk, 6 the pause
    // menu, 7 the Town's Pages, 8 wants, 9/11 the bag. In the city view it walks or turns, lays road,
    // selects (Cross: talk to what is targeted), opens the laptop (Square), the applicants (Circle+Down)
    // or the Town's Pages (Circle+Right), jumps, zooms, or waits. In any other mode it picks among Up, Down, Cross and
    // Triangle (cancel), and backs out with Triangle after 30 s. The pause menu only ever gets Triangle:
    // confirming there can quit to the title. Seeded, so runs start the same way.
    uint16_t exploreCity(const uint8_t *rdram, uint32_t city)
    {
        static uint32_t rng = 0x2545F491u;
        static uint32_t holdFrames = 0, gapFrames = 0, modeFrames = 0, lastMode = 0xFFFFFFFFu;
        static uint16_t held = 0;
        auto next = [](uint32_t range)
        {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            return rng % range;
        };
        const uint32_t mode = guestRead32(rdram, city + 0x10u);
        if (mode != lastMode)
        {
            std::cerr << "[mm:explore] city mode " << static_cast<int32_t>(lastMode) << " -> " << mode << std::endl;
            lastMode = mode;
            modeFrames = 0;
        }
        ++modeFrames;
        if (holdFrames > 0)
        {
            --holdFrames;
            return held;
        }
        if (gapFrames > 0) // released buttons between actions, so every press is a new edge
        {
            --gapFrames;
            return 0;
        }
        gapFrames = 6;
        holdFrames = 3;
        if (mode == 6u || (mode != 1u && modeFrames > 30u * 60u))
            return held = kPadTriangle;
        if (mode == 1u)
        {
            // Player modes (mm_Player_Update): Circle+Left walks (holding Cross lays road), Circle+Up turns
            // and picks targets for Cross. Triangle jumps, the shoulder buttons zoom.
            static const uint16_t kDirections[] = {kPadUp, kPadRight, kPadDown, kPadLeft};
            static const uint16_t kShoulders[] = {0x0100u, 0x0200u, 0x0400u, 0x0800u};
            const uint32_t roll = next(100);
            if (roll < 30)
            {
                holdFrames = 10 + next(50);
                return held = kDirections[next(4)];
            }
            if (roll < 38)
            {
                holdFrames = 20 + next(60);
                return held = static_cast<uint16_t>(kDirections[next(4)] | kPadCross);
            }
            if (roll < 52)
                return held = kPadCross;
            if (roll < 60)
                return held = kPadSquare;
            if (roll < 66)
                return held = static_cast<uint16_t>(kPadCircle | kPadDown);
            if (roll < 71)
                return held = static_cast<uint16_t>(kPadCircle | kPadRight);
            if (roll < 79)
                return held = static_cast<uint16_t>(kPadCircle | kPadLeft);
            if (roll < 83)
                return held = static_cast<uint16_t>(kPadCircle | kPadUp);
            if (roll < 86)
                return held = kPadTriangle;
            if (roll < 89)
                return held = kShoulders[next(4)];
            if (roll < 91)
                return held = kPadSelect;
            holdFrames = 0;
            gapFrames = 10 + next(60); // let the city run
            return held = 0;
        }
        const uint32_t roll = next(100);
        if (roll < 30)
            return held = kPadDown;
        if (roll < 45)
            return held = kPadUp;
        if (roll < 75)
            return held = kPadCross;
        return held = kPadTriangle;
    }

    // MMPC_AUTOPLAY=script in the city: MMPC_AUTOPLAY_SCRIPT is a file of lines "FRAMES BUTTONS_HEX [shot NAME]" (# starts a
    // comment), the buttons in the game's own bit order (Cross 0x40, Start 0x800, Up 0x1000, Right 0x2000, Down 0x4000, Left 0x8000,
    // Triangle 0x10, Circle 0x20, Square 0x80, L2 0x01, R2 0x02, L1 0x04, R1 0x08, Select 0x100). It starts MMPC_AUTOPLAY_SETTLE game
    // frames (default 1200, past the stage title) after the first city frame and is timed by the game's frame counter (0x001BDCAC), so a slow frame does not
    // shift it; a line with "shot NAME" logs "[mm:shot] NAME" when it ends (a wrapper captures the window then).
    struct ScriptStep
    {
        uint32_t frames;
        uint16_t buttons;
        std::string shot;
    };

    // MMPC_SHOT_NATIVE=<dir>: at each shot the native renderer's next frame goes to <dir>/<NAME>.ppm at its full resolution.
    // MMPC_SHOT_VRAM=<dir>: at each shot the GS is drained and its 4 MB of VRAM written to <dir>/<NAME>.vram (both fields of the
    // frame, in the GS's own layout; LOCAL-AI/tools/vram_frame.py decodes them, as it decodes PCSX2's savestates).
    void logShot(PS2Runtime *runtime, const std::string &name, uint32_t counter)
    {
        std::cerr << "[mm:shot] " << name << " frame=" << counter << std::endl;
        if (const char *native = std::getenv("MMPC_SHOT_NATIVE")) // the native renderer's next frame (docs/RENDERER.md)
            mm::render::requestShot(std::string(native) + "/" + name + ".ppm");
        const char *dir = std::getenv("MMPC_SHOT_VRAM");
        if (dir == nullptr || runtime == nullptr)
            return;
        runtime->gs().refreshDisplaySnapshot();
        uint32_t size = 0;
        const uint8_t *data = runtime->gs().lockDisplaySnapshot(size);
        if (data != nullptr)
        {
            std::ofstream file(std::string(dir) + "/" + name + ".vram", std::ios::binary);
            file.write(reinterpret_cast<const char *>(data), size);
        }
        runtime->gs().unlockDisplaySnapshot();
    }

    uint16_t cityScript(const uint8_t *rdram, PS2Runtime *runtime)
    {
        static const std::vector<ScriptStep> steps = []()
        {
            std::vector<ScriptStep> out;
            const char *path = std::getenv("MMPC_AUTOPLAY_SCRIPT");
            std::ifstream file(path ? path : "");
            std::string line;
            while (std::getline(file, line))
            {
                line = line.substr(0, line.find('#'));
                std::istringstream words(line);
                ScriptStep step{};
                std::string hex, word, name;
                if (!(words >> step.frames >> hex))
                    continue;
                step.buttons = static_cast<uint16_t>(std::stoul(hex, nullptr, 16));
                if (words >> word >> name && word == "shot")
                    step.shot = name;
                out.push_back(step);
            }
            std::cerr << "[mm:script] " << out.size() << " step(s) from " << (path ? path : "(MMPC_AUTOPLAY_SCRIPT not set)") << std::endl;
            return out;
        }();
        static const uint32_t settle = []()
        {
            const char *value = std::getenv("MMPC_AUTOPLAY_SETTLE");
            return value ? static_cast<uint32_t>(std::strtoul(value, nullptr, 10)) : 1200u;
        }();
        static bool started = false;
        static uint32_t cityStart = 0;
        static size_t reported = 0;
        const uint32_t counter = guestRead32(rdram, 0x001BDCACu);
        if (!started)
        {
            started = true;
            cityStart = counter;
            std::cerr << "[mm:script] city at frame counter " << counter << std::endl;
        }
        const uint32_t elapsed = counter - cityStart;
        if (elapsed < settle)
            return 0;
        uint32_t at = elapsed - settle;
        for (size_t i = 0; i < steps.size(); ++i)
        {
            // a step's shot is logged once the counter has passed its end
            if (at < steps[i].frames)
            {
                // the frames that draw both fields of a shot are not skipped (PS2X_FRAMESKIP)
                if (!steps[i].shot.empty() && steps[i].frames - at <= 4u)
                    ps2xFrameSkipSuspend(4u);
                for (; reported < i; ++reported)
                    if (!steps[reported].shot.empty())
                        logShot(runtime, steps[reported].shot, counter);
                const uint16_t game = steps[i].buttons;
                return static_cast<uint16_t>(((game & 0xFFu) << 8) | (game >> 8)); // raw pad bits are the game's byte-swapped
            }
            at -= steps[i].frames;
        }
        for (; reported < steps.size(); ++reported)
            if (!steps[reported].shot.empty())
                logShot(runtime, steps[reported].shot, counter);
        if (reported == steps.size())
        {
            std::cerr << "[mm:script] done" << std::endl;
            ++reported;
        }
        return 0;
    }

    void autoplayFrame(const uint8_t *rdram, uint32_t state, uint32_t sceneA, uint32_t city, PS2Runtime *runtime)
    {
        constexpr uint16_t kStart = kPadStart, kDown = kPadDown, kUp = kPadUp, kCross = kPadCross;
        static uint32_t frame = 0;
        ++frame;
        const Autoplay mode = autoplayMode();
        // The bot starts a new game, or loads the newest save with MMPC_BOT_START=load.
        static const bool botLoads = [] {
            const char *start = std::getenv("MMPC_BOT_START");
            return start && std::strcmp(start, "load") == 0;
        }();
        const bool loading = mode == Autoplay::Load || mode == Autoplay::Explore || mode == Autoplay::Script ||
                             (mode == Autoplay::Bot && botLoads);
        const bool pulse = (frame % 24u) < 4u;
        uint16_t buttons = 0;
        if (mode == Autoplay::Bot)
        {
            const uint32_t bot = mm::bot::frame(state, city);
            if (bot != 0xFFFFu)
            {
                ps2xSetInjectedPadButtons(static_cast<uint16_t>(bot));
                return;
            }
        }
        if (mode == Autoplay::Explore && state == 6u && city != 0u)
            buttons = exploreCity(rdram, city);
        else if (mode == Autoplay::Script && state == 6u && city != 0u)
            buttons = cityScript(rdram, runtime);
        else if (loading && state <= 2u && sceneA != 0u && guestRead32(rdram, sceneA + 0xC0u) == 6u &&
            guestRead32(rdram, sceneA + 0x3Cu) == 0u)
            buttons = pulse ? kDown : 0; // title menu (scene A sub-state 6): cursor +0x3C from New Game to Load
        else if (!loading && state <= 2u && sceneA != 0u && guestRead32(rdram, sceneA + 0xC0u) == 6u &&
                 guestRead32(rdram, sceneA + 0x3Cu) != 0u)
            buttons = pulse ? kUp : 0; // title menu: with a save on the card the cursor starts on Load (Title_PressStart); up to New Game
        else if (state <= 2u && pulse)
            buttons = kCross;
        else if (mode != Autoplay::Title && state >= 3u && state <= 5u && (frame % 48u) < 4u)
            buttons = (frame % 96u) < 48u ? kStart : kCross;
        ps2xSetInjectedPadButtons(buttons);
    }

    // ------------------------------------------------------------------ MMPC_WEATHER=0, 2 or 3 Capture aid: the city's
    // weather today (CityScene +0x90: 0 clear, 2 rain, 3 snow) is set to this value before every city frame, so a run
    // reaches the rain or snow drawing without the game days the weather rule waits for (mm_CityScene_TickClock turns
    // it at midnight only, and a new stage starts clear). Off by default.
    int32_t forcedWeather()
    {
        static const int32_t value = []()
        {
            const char *text = std::getenv("MMPC_WEATHER");
            return text && text[0] != '\0' ? static_cast<int32_t>(std::strtol(text, nullptr, 10)) : -1;
        }();
        return value;
    }

    bool g_sceneLines = false; // installTrace: a line every 300 updates too

    void tracedGameUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        // Game object layout (from mm_GameUpdate): +4 state, +8 scene C, +0xC scene A, +0x14 scene B.
        // Scene A keeps its sub-state at +0xC0 and a counter at +0xC4.
        static uint32_t lastState = 0xFFFFFFFFu, lastSub = 0xFFFFFFFFu;
        static uint32_t frames = 0, lastLogFrame = 0;
        static const auto start = std::chrono::steady_clock::now();
        static auto lastLog = start;
        const uint32_t self = getRegU32(ctx, 4);
        const uint32_t state = guestRead32(rdram, self + 4u);
        static const bool named = (mmpc_crash::nameThread("game"), true);
        (void)named;
        mmpc_crash::gameStep(state);
        mmpc_crash::testPoint("game");
        const int32_t weather = forcedWeather();
        if (weather >= 0 && state == 6u)
        {
            const uint32_t city = guestRead32(rdram, self + 8u); // scene C, the city
            if (city != 0u)
                std::memcpy(rdram + ((city + 0x90u) & 0x01FFFFFCu), &weather, sizeof(weather));
        }
        if (autoplayMode() != Autoplay::Off)
            autoplayFrame(rdram, state, guestRead32(rdram, self + 0xCu), guestRead32(rdram, self + 8u), runtime);
        static const bool traceOn = []()
        {
            const char *flag = std::getenv("MMPC_TRACE");
            return flag && std::strcmp(flag, "1") == 0;
        }();
        // MMPC_FRAME_PACING=1: a game frame that takes long enough to make the next vertical blank late (more than 12 ms
        // in GameUpdate, or more than 25 ms from one GameUpdate to the next), with the game state and the city's mode.
        static const bool pacingOn = []()
        {
            const char *flag = std::getenv("MMPC_FRAME_PACING");
            return flag && flag[0] == '1';
        }();
        if (pacingOn)
        {
            using Clock = std::chrono::steady_clock;
            static Clock::time_point lastStart{};
            const Clock::time_point begin = Clock::now();
            const double sinceLast =
                lastStart.time_since_epoch().count() != 0 ? std::chrono::duration<double, std::milli>(begin - lastStart).count() : 0.0;
            lastStart = begin;
            const uint32_t city = state == 6u ? guestRead32(rdram, self + 8u) : 0u;
            const uint32_t cityMode = city != 0u ? guestRead32(rdram, city + 0x10u) : 0xFFFFFFFFu;
            if (!traceOn)
                g_originalGameUpdate(rdram, ctx, runtime);
            const double took = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
            if (took > 12.0 || sinceLast > 25.0)
                std::cerr << "[pacing] GameUpdate " << took << " ms, " << sinceLast << " ms after the one before (state " << state
                          << ", city mode " << static_cast<int32_t>(cityMode) << ")" << std::endl;
            if (!traceOn)
                return;
        }
        if (!traceOn)
        {
            g_originalGameUpdate(rdram, ctx, runtime);
            return;
        }
        const uint32_t sceneA = guestRead32(rdram, self + 0xCu);
        const uint32_t sub = (state == 2u && sceneA != 0u) ? guestRead32(rdram, sceneA + 0xC0u) : 0xFFFFFFFFu;
        ++frames;
        // in play a line when the game goes to another part of itself, for the log of a bug report; in test runs every 300 updates too
        if (state != lastState || sub != lastSub || (g_sceneLines && (frames % 300u) == 0u))
        {
            const auto now = std::chrono::steady_clock::now();
            const double elapsed = std::chrono::duration<double>(now - start).count();
            const double span = std::chrono::duration<double>(now - lastLog).count();
            const double fps = span > 0.0 ? (frames - lastLogFrame) / span : 0.0;
            std::cerr << "[mm:scene] t=" << std::fixed << std::setprecision(1) << elapsed << "s frame=" << std::dec << frames
                      << " fps=" << fps << " state=" << state << " sceneA=0x" << std::hex << sceneA
                      << " sceneA.sub=" << std::dec << static_cast<int32_t>(sub) << std::endl;
            lastState = state;
            lastSub = sub;
            lastLog = now;
            lastLogFrame = frames;
        }
        g_originalGameUpdate(rdram, ctx, runtime);
    }

    void tracedOpenDiscFile(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        std::cerr << "[mm:file] open \"" << guestString(rdram, getRegU32(ctx, 4)) << "\"" << std::endl;
        g_originalOpenDiscFile(rdram, ctx, runtime);
    }

    void installTrace(PS2Runtime &runtime)
    {
        const char *flag = std::getenv("MMPC_TRACE");
        const bool trace = flag && std::strcmp(flag, "1") == 0;
        g_sceneLines = trace || autoplayMode() != Autoplay::Off || forcedWeather() >= 0;
        // and in play, for crash reports (the launcher and `pipeline.py play` set MMPC_CRASH_DIR)
        if (g_sceneLines || std::getenv("MMPC_CRASH_DIR") != nullptr || std::getenv("MMPC_CRASH_TEST") != nullptr)
        {
            g_originalGameUpdate = runtime.lookupFunction(kGameUpdate);
            runtime.registerFunction(kGameUpdate, tracedGameUpdate);
        }
        if (forcedWeather() >= 0)
            std::cerr << "[mm] the city's weather is held at " << forcedWeather() << " (MMPC_WEATHER)" << std::endl;
        if (!trace)
            return;
        g_originalOpenDiscFile = runtime.lookupFunction(kOpenDiscFile);
        runtime.registerFunction(kOpenDiscFile, tracedOpenDiscFile);
        std::cerr << "[mm] trace mode on (MMPC_TRACE=1)" << std::endl;
    }

    // ------------------------------------------------------------------ MMPC_SKIP_MOVIES=1
    // Test aid while PSS movie playback is incomplete: the disc search for a movie file finds nothing, so the player gives up at
    // once and mm_PlayMissionMovie / mm_PlayOpeningMovie still return 1 ("played"), as they do when a movie ends. Ported code
    // calls the game's own functions directly, so the hook sits on the SDK call, which it reaches through the function table.
    constexpr uint32_t kSearchFile = 0x0011A8F8u; // sceCdSearchFile(record, path): 0 when the file is not on the disc
    PS2Runtime::RecompiledFunction g_originalSearchFile = nullptr;

    // MMPC_MOVIE=<name> (test aid, for example MISSION2 or ENDING): every movie the game looks for is that one instead
    // (\DATA\MPEG\<name>.PSS), so a new game's briefing tests how any movie plays and ends. The path is rewritten in
    // the game's own buffer before the search.
    const char *movieInstead()
    {
        static const char *name = []() -> const char *
        {
            const char *value = std::getenv("MMPC_MOVIE");
            return value && value[0] != '\0' && std::strlen(value) <= 8 ? value : nullptr;
        }();
        return name;
    }

    void skipMovieSearch(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const std::string path = guestString(rdram, getRegU32(ctx, 5));
        const size_t pss = path.find(".PSS");
        if (path.size() >= 4 && pss != std::string::npos)
        {
            if (const char *name = movieInstead())
            {
                const size_t slash = path.rfind('\\', pss);
                const std::string instead = path.substr(0, slash == std::string::npos ? 0 : slash + 1) + name + path.substr(pss);
                if (instead.size() <= path.size())
                {
                    std::memcpy(rdram + (getRegU32(ctx, 5) & 0x01FFFFFFu), instead.c_str(), instead.size() + 1);
                    std::cerr << "[mm] movie " << path << " played as " << instead << " (MMPC_MOVIE)" << std::endl;
                }
                g_originalSearchFile(rdram, ctx, runtime);
                return;
            }
            std::cerr << "[mm] skipped movie (MMPC_SKIP_MOVIES=1): " << path << std::endl;
            setReturnS32(ctx, 0);
            ctx->pc = getRegU32(ctx, 31);
            return;
        }
        g_originalSearchFile(rdram, ctx, runtime);
    }

    void installMovieSkip(PS2Runtime &runtime)
    {
        const char *flag = std::getenv("MMPC_SKIP_MOVIES");
        const bool skip = flag && std::strcmp(flag, "1") == 0;
        if (!skip && movieInstead() == nullptr)
            return;
        g_originalSearchFile = runtime.lookupFunction(kSearchFile);
        runtime.registerFunction(kSearchFile, skipMovieSearch);
        if (movieInstead() != nullptr)
            std::cerr << "[mm] every movie is played as " << movieInstead() << " (MMPC_MOVIE)" << std::endl;
        else
            std::cerr << "[mm] movies will be skipped (MMPC_SKIP_MOVIES=1)" << std::endl;
    }

    // ------------------------------------------------------------------ MMPC_TRACE_GS=1
    // Logs the first double-buffer swaps: which buffer is displayed, where each context draws and
    // what the clear packet targets (sceGsDBuffDc layout: disp[2] 0x00, giftag0 0x50, draw01 0x60,
    // draw02 0xE0, clear0 0x160, giftag1 0x1C0, draw11 0x1D0, draw12 0x250, clear1 0x2D0).
    constexpr uint32_t kGsSwapDBuffDc = 0x00103D08u;
    PS2Runtime::RecompiledFunction g_originalSwapDBuffDc = nullptr;

    uint64_t guestRead64(const uint8_t *rdram, uint32_t address)
    {
        uint64_t value = 0;
        std::memcpy(&value, rdram + (address & 0x01FFFFF8u), sizeof(value));
        return value;
    }

    void tracedSwapDBuffDc(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        static uint32_t calls = 0;
        const uint32_t db = getRegU32(ctx, 4);
        const uint32_t which = getRegU32(ctx, 5) & 1u;
        if (calls++ < 6u)
        {
            const uint32_t set = which ? 0x1D0u : 0x60u;
            const uint32_t clear = which ? 0x2D0u : 0x160u;
            const uint64_t dispfb = guestRead64(rdram, db + which * 40u + 16u);
            const uint64_t otherDispfb = guestRead64(rdram, db + (which ^ 1u) * 40u + 16u);
            const uint64_t frame1 = guestRead64(rdram, db + set);
            const uint64_t frame2 = guestRead64(rdram, db + set + 0x80u);
            const uint64_t xyoff1 = guestRead64(rdram, db + set + 0x20u);
            const uint64_t xyoff2 = guestRead64(rdram, db + set + 0x80u + 0x20u);
            const uint64_t prim = guestRead64(rdram, db + clear + 0x10u);
            const uint64_t xyzA = guestRead64(rdram, db + clear + 0x30u);
            const uint64_t xyzB = guestRead64(rdram, db + clear + 0x40u);
            std::cerr << std::hex << "[mm:gs] swap which=" << which << " display.fbp=0x" << (dispfb & 0x1FF)
                      << " (other disp.fbp=0x" << (otherDispfb & 0x1FF) << ") frame1.fbp=0x" << (frame1 & 0x1FF)
                      << " frame2.fbp=0x" << (frame2 & 0x1FF) << " xyoff1=0x" << xyoff1 << " xyoff2=0x" << xyoff2
                      << " clear.prim=0x" << prim << " ctxt=" << ((prim >> 9) & 1) << " xyzA=0x" << xyzA << " xyzB=0x" << xyzB
                      << std::dec << std::endl;
        }
        g_originalSwapDBuffDc(rdram, ctx, runtime);
    }

    void installGsTrace(PS2Runtime &runtime)
    {
        const char *flag = std::getenv("MMPC_TRACE_GS");
        if (!flag || std::strcmp(flag, "1") != 0)
            return;
        g_originalSwapDBuffDc = runtime.lookupFunction(kGsSwapDBuffDc);
        runtime.registerFunction(kGsSwapDBuffDc, tracedSwapDBuffDc);
    }

    // ------------------------------------------------------------------ MMPC_TRACE_CALLS=1
    // Every 2 s, logs how often a few frame-loop functions ran, by caller ($ra), and the host time
    // spent inside them. The runtime processes DMA kicks (VIF1, VU1, GIF) synchronously, so the
    // time inside the VIF1 kick and sceGsSyncPath shows where a game frame goes.
    struct TracedCall
    {
        uint32_t address;
        const char *name;
        PS2Runtime::RecompiledFunction original;
    };
    TracedCall g_tracedCalls[] = {
        {0x00187290u, "mm_DmaList_KickFrame", nullptr},
        {0x0012ABA0u, "mm_GameUpdate", nullptr},
        {0x00103418u, "sceGsSyncPath", nullptr},
        {0x00103380u, "sceGsSyncV", nullptr},
        {0x00103D08u, "sceGsSwapDBuffDc", nullptr},
        {0x0019C4C0u, "mm_Movie_VblankHandler", nullptr},
        {0x001040F0u, "sceDmaSend", nullptr},
        {0x0019C480u, "mm_Movie_DmaEndHandler", nullptr},
        {0x001A0960u, "mm_Movie_PictureQueuePop", nullptr},
        {0x0010BF90u, "sceMpegGetPicture", nullptr},
        {0x0019E060u, "mm_Movie_Yield", nullptr},
        {0x0010DC10u, "RotateThreadReadyQueue", nullptr},
        {0x0019E450u, "mm_Movie_Open", nullptr},
        {0x0019E780u, "mm_Movie_OnAudioPacket", nullptr},
        {0x0019C140u, "mm_Movie_AudioStart", nullptr},
        {0x0019BC90u, "mm_Movie_AudioSendToIop", nullptr},
        {0x0019B940u, "mm_Movie_CopyToIop", nullptr},
    };
    constexpr size_t kTracedCallCount = sizeof(g_tracedCalls) / sizeof(g_tracedCalls[0]);

    struct CallStats
    {
        uint64_t calls = 0;
        double seconds = 0.0;
    };

    void reportCalls(size_t index, uint32_t caller, double seconds)
    {
        static std::mutex mutex;
        static std::map<std::pair<size_t, uint32_t>, CallStats> stats;
        static auto lastReport = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lock(mutex);
        CallStats &entry = stats[{index, caller}];
        ++entry.calls;
        entry.seconds += seconds;
        const auto now = std::chrono::steady_clock::now();
        if (now - lastReport < std::chrono::seconds(2))
            return;
        std::cerr << "[mm:calls] last " << std::fixed << std::setprecision(1)
                  << std::chrono::duration<double>(now - lastReport).count() << " s:";
        for (const auto &[key, value] : stats)
            std::cerr << " " << g_tracedCalls[key.first].name << "<-0x" << std::hex << key.second << std::dec
                      << " n=" << value.calls << " ms=" << static_cast<uint64_t>(value.seconds * 1000.0) << ";";
        std::cerr << std::endl;
        stats.clear();
        lastReport = now;
    }

    template <size_t Index>
    void tracedCall(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t caller = getRegU32(ctx, 31);
        if (g_tracedCalls[Index].address == 0x0019E450u)
            std::cerr << "[mm:calls] movie setup: audio flag (0x1BD9E8) = " << guestRead32(rdram, 0x001BD9E8u) << std::endl;
        const auto start = std::chrono::steady_clock::now();
        g_tracedCalls[Index].original(rdram, ctx, runtime);
        reportCalls(Index, caller, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    }

    template <size_t... Indices>
    void installTracedCalls(PS2Runtime &runtime, std::index_sequence<Indices...>)
    {
        ((g_tracedCalls[Indices].original = runtime.lookupFunction(g_tracedCalls[Indices].address)), ...);
        ((g_tracedCalls[Indices].original ? static_cast<void>(runtime.registerFunction(g_tracedCalls[Indices].address, tracedCall<Indices>)) : void()), ...);
    }

    void installCallTrace(PS2Runtime &runtime)
    {
        const char *flag = std::getenv("MMPC_TRACE_CALLS");
        if (!flag || std::strcmp(flag, "1") != 0)
            return;
        installTracedCalls(runtime, std::make_index_sequence<kTracedCallCount>{});
        std::cerr << "[mm] call trace on (MMPC_TRACE_CALLS=1)" << std::endl;
    }

    // MMPC_CARD_DIR=<folder>: the memory card's folder instead of mc0 beside the ELF. tools/pipeline.py gives every test run
    // and difftest a fresh copy of the card in work/cards/ this way, so a test that saves (or a replay of the game's save code)
    // never writes into the saves played with. The runtime looks the folder up at each card access, so setting it here,
    // before the game starts, is enough.
    void applyCardFolder()
    {
        const char *folder = std::getenv("MMPC_CARD_DIR");
        if (folder == nullptr || folder[0] == '\0')
            return;
        PS2Runtime::IoPaths paths = PS2Runtime::getIoPaths();
        paths.mcRoot = std::filesystem::absolute(std::filesystem::path(folder));
        PS2Runtime::setIoPaths(paths);
        std::cerr << "[mm] memory card folder: " << paths.mcRoot.string() << " (MMPC_CARD_DIR)" << std::endl;
    }

    void applyMetropolismaniaOverrides(PS2Runtime &runtime)
    {
        applyCardFolder(); // first: the difftest's replays below already use the card
        // The readable port (src/port/) first: the debug wrappers below wrap whatever is registered.
        port::install(runtime);
        iop::install(runtime); // the readable port of the IOP modules (PS2X_IOP_NATIVE=0 turns it off)
        port::installCapture(runtime);
        port::installCallCounts(runtime);
        port::installMovieCheck(runtime);
        port::runDifftestIfRequested(runtime); // exits when MMPC_DIFFTEST is set
        port::runVu1TestIfRequested(); // exits when MMPC_VU1_TEST is set
        vu1aot::install(runtime.vu1()); // pre-timed VU1 programs (PS2X_VU1_AOT=0 turns them off)
        mm::render::install(runtime);   // the native renderer, with MMPC_RENDERER=native or side (docs/RENDERER.md)
        // The game steps its world once per frame, so frames it cannot draw in time are skipped to keep it at full speed
        // (PS2X_FRAMESKIP=0 turns that off; drawn frames are the same either way).
        ps2xFrameSkipSetDefault(true);
        installTrace(runtime);
        runtime.setProgramErrorHandler(mmpc_crash::programError);
        installMovieSkip(runtime);
        installGsTrace(runtime);
        installCallTrace(runtime);
        port::installGeneratedAudit(runtime); // last: it counts what the wrappers above hand on
    }
}

PS2_REGISTER_GAME_OVERRIDE(
    "metropolismania-us",
    "SLUS_203.77",
    kEntryPoint,
    kElfCrc32,
    applyMetropolismaniaOverrides);
