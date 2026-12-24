// Enhancements beyond the original game, off unless asked for. See enhance.h.

#include "enhance.h"

#include "game_globals.h"
#include "runtime/ps2_host.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace port::enhance
{
    namespace
    {
        // A setting's number: the whole text a finite number above 0 (so "nan", "inf", "0" or "2x" are not taken).
        bool positiveNumber(const char *text, float &out)
        {
            if (text == nullptr || text[0] == '\0')
                return false;
            char *end = nullptr;
            const float value = std::strtof(text, &end);
            if (end == text || *end != '\0' || !std::isfinite(value) || value <= 0.0f)
                return false;
            out = value;
            return true;
        }
    }

    static constexpr double kGameRate = 62.0; // at most this many pictures a second: the game's own frames alone

    float widescreen()
    {
        static const float factor = [] {
            const char *value = std::getenv("MMPC_WIDESCREEN");
            if (value == nullptr || value[0] == '\0' || std::strcmp(value, "0") == 0)
                return 1.0f;
            const char *renderer = std::getenv("MMPC_RENDERER");
            if (renderer == nullptr || (std::strcmp(renderer, "native") != 0 && std::strcmp(renderer, "split") != 0 &&
                                        std::strcmp(renderer, "side") != 0))
            {
                std::cerr << "[mm] widescreen: off, it needs the native renderer (MMPC_RENDERER=native)" << std::endl;
                return 1.0f;
            }
            float w = 16.0f, h = 9.0f;
            if (std::strcmp(value, "1") != 0)
            {
                const char *colon = std::strchr(value, ':');
                const std::string width = colon != nullptr ? std::string(value, colon) : std::string();
                if (colon == nullptr || !positiveNumber(width.c_str(), w) || !positiveNumber(colon + 1, h))
                {
                    std::cerr << "[mm] widescreen: off, \"" << value << "\" is not a shape such as 16:9 (MMPC_WIDESCREEN)" << std::endl;
                    return 1.0f;
                }
            }
            const float k = std::clamp((w / h) / (4.0f / 3.0f), 1.0f, 3.0f);
            std::cerr << "[mm] widescreen: the city's view " << k << " times as wide as 4:3 (MMPC_WIDESCREEN=" << value << ")"
                      << std::endl;
            return k;
        }();
        return factor;
    }

    float viewDistance()
    {
        static const float factor = [] {
            const char *value = std::getenv("MMPC_VIEW_DISTANCE");
            if (value == nullptr || value[0] == '\0' || std::strcmp(value, "off") == 0 || std::strcmp(value, "1") == 0)
                return 1.0f;
            const char *renderer = std::getenv("MMPC_RENDERER");
            if (renderer == nullptr || (std::strcmp(renderer, "native") != 0 && std::strcmp(renderer, "split") != 0 &&
                                        std::strcmp(renderer, "side") != 0))
            {
                std::cerr << "[mm] view distance: off, it needs the native renderer (MMPC_RENDERER=native)" << std::endl;
                return 1.0f;
            }
            // 4 at most (max): farther, the render thread could not keep 60 frames a second looking along the streets
            // (measured 2026-11-18: 8 times, which reached the whole map from anywhere, ran at 13 to 24).
            constexpr float kMost = 4.0f;
            float asked = kMost;
            if (std::strcmp(value, "max") != 0 && !positiveNumber(value, asked))
            {
                std::cerr << "[mm] view distance: off, \"" << value << "\" is not one (1 to 4, or max; MMPC_VIEW_DISTANCE)" << std::endl;
                return 1.0f;
            }
            const float f = std::clamp(asked, 1.0f, kMost);
            std::cerr << "[mm] view distance: the city drawn " << f << " times as far (MMPC_VIEW_DISTANCE=" << value
                      << (asked > kMost ? ", 4 at most" : "") << ")" << std::endl;
            return f;
        }();
        return factor;
    }

    bool extrasOn()
    {
        static const bool on = widescreen() != 1.0f || viewDistance() != 1.0f;
        return on;
    }

    bool extrasNow() { return extrasOn() || lookMarginX() > 0.0f; }

    namespace
    {
        // MMPC_FRAME_RATE: 0 the game's own frames alone, below 0 auto, else pictures a second.
        double askedRate()
        {
            static const double asked = [] {
                const char *value = std::getenv("MMPC_FRAME_RATE"), *older = std::getenv("MMPC_HIGH_REFRESH");
                if (value == nullptr || value[0] == '\0')
                {
                    if (older == nullptr || !(std::strcmp(older, "1") == 0 || std::strcmp(older, "on") == 0))
                        return 0.0;
                    value = "auto";
                }
                double rate = -1.0;
                if (std::strcmp(value, "auto") != 0)
                {
                    float number = 0.0f;
                    if (!positiveNumber(value, number))
                    {
                        std::cerr << "[mm] frame rate: 60, \"" << value << "\" is not one (auto, or 60 to 300; MMPC_FRAME_RATE)" << std::endl;
                        return 0.0;
                    }
                    rate = number <= kGameRate ? 0.0 : std::min(static_cast<double>(number), 300.0);
                }
                if (rate == 0.0)
                    return 0.0;
                const char *renderer = std::getenv("MMPC_RENDERER");
                if (renderer == nullptr || (std::strcmp(renderer, "native") != 0 && std::strcmp(renderer, "split") != 0 &&
                                            std::strcmp(renderer, "side") != 0))
                {
                    std::cerr << "[mm] frame rate: 60, more needs the native renderer (MMPC_RENDERER=native)" << std::endl;
                    return 0.0;
                }
                std::cerr << "[mm] frame rate: ";
                if (rate < 0.0)
                    std::cerr << "by the display";
                else
                    std::cerr << rate;
                std::cerr << ", the game itself at its own 59.94 (MMPC_FRAME_RATE)" << std::endl;
                return rate;
            }();
            return asked;
        }
    }

    bool highRefresh() { return askedRate() != 0.0; }

    bool rateByDisplay() { return askedRate() < 0.0; }

    double pictureRate(double hz, bool ownRhythm)
    {
        const double asked = askedRate();
        if (asked >= 0.0)
            return asked;
        // A little under the display's rate, so that one with adaptive sync shows every picture the moment it is there: at the rate
        // or above it falls back to its fixed rhythm. One that keeps that rhythm anyway gets a little more than it shows (150 at
        // 144), so that there is a new picture at each of its refreshes.
        const double rate = std::floor(std::min(hz, 300.0) - std::max(3.0, hz * 0.02));
        if (hz <= 0.0)
            return 120.0;
        if (!(rate > kGameRate + 5.0))
            return 0.0;
        return ownRhythm ? std::min(std::round(hz * 1.04), 300.0) : rate;
    }

    namespace
    {
        bool s_sidePass = false;
        uint32_t s_cityWorld = 0;
        // tiles from -64 to 191 on both axes (the walk's window reaches past the map's edges)
        constexpr int kTileOrigin = 64, kTileSide = 256;
        std::vector<uint8_t> &ps2Tiles()
        {
            static std::vector<uint8_t> tiles(kTileSide * kTileSide, 0);
            return tiles;
        }
        int tileIndex(int col, int row)
        {
            col += kTileOrigin;
            row += kTileOrigin;
            return col < 0 || row < 0 || col >= kTileSide || row >= kTileSide ? -1 : row * kTileSide + col;
        }
    }

    bool inSidePass() { return s_sidePass; }
    void setSidePass(bool on) { s_sidePass = on; }
    void noteCityWorld(uint32_t city) { s_cityWorld = city; }
    uint32_t takeCityWorld() { return std::exchange(s_cityWorld, 0u); }

    void clearPs2Tiles() { std::fill(ps2Tiles().begin(), ps2Tiles().end(), uint8_t{0}); }
    void notePs2Tile(int col, int row)
    {
        if (const int i = tileIndex(col, row); i >= 0)
            ps2Tiles()[static_cast<size_t>(i)] = 1;
    }
    bool isPs2Tile(int col, int row)
    {
        const int i = tileIndex(col, row);
        return i >= 0 && ps2Tiles()[static_cast<size_t>(i)] != 0;
    }

    std::atomic<uint64_t> &wideFrames()
    {
        static std::atomic<uint64_t> frames{0};
        return frames;
    }

    // ---- mouse look

    namespace
    {
        enum class MouseMode
        {
            Off,
            Hold,
            Always
        };

        struct MouseSettings
        {
            MouseMode mode = MouseMode::Hold;
            float sensitivity = 1.0f;
            bool invert = false;
        };

        const MouseSettings &mouseSettings()
        {
            static const MouseSettings settings = [] {
                MouseSettings s;
                if (const char *mode = std::getenv("MMPC_MOUSE_LOOK"))
                {
                    if (std::strcmp(mode, "off") == 0 || std::strcmp(mode, "0") == 0)
                        s.mode = MouseMode::Off;
                    else if (std::strcmp(mode, "always") == 0)
                        s.mode = MouseMode::Always;
                }
                if (float k = 1.0f; positiveNumber(std::getenv("MMPC_MOUSE_SENSITIVITY"), k))
                    s.sensitivity = std::clamp(k, 0.05f, 20.0f);
                if (const char *invert = std::getenv("MMPC_MOUSE_INVERT"))
                    s.invert = invert[0] == '1' || std::strcmp(invert, "on") == 0;
                if (s.mode != MouseMode::Off && !ps2x::host::headless())
                    std::cerr << "[mm] mouse look: " << (s.mode == MouseMode::Hold ? "while the right button is held" : "always")
                              << ", sensitivity " << s.sensitivity << (s.invert ? ", inverted" : "") << " (MMPC_MOUSE_LOOK)"
                              << std::endl;
                return s;
            }();
            return settings;
        }

        // Radians a pixel of mouse movement turns, at sensitivity 1 (about 2,500 pixels a full turn).
        constexpr float kRadiansPerPixel = 0.0025f;
        constexpr uint32_t kRightButton = 1u << 2; // SDL_BUTTON_RMASK

        struct MouseFrame
        {
            float turn = 0.0f, pitch = 0.0f;
            int zoom = 0;
            float wheelLeft = 0.0f; // wheel movement short of a step
            bool captured = false;
            bool walked = false; // mouseFrame ran since the last frame list went out (mouseEndFrame)
            bool looking = false, turned = false; // the mouse looks around this frame, and the player's turn was asked for
            ps2x::host::MouseTravel travel;       // the mouse's way when it was last taken
            float pitchStep = 0.0f;
            double scriptYaw = 0.0, scriptPitch = 0.0; // a script's way so far, in radians
            float marginX = 0.0f, marginY = 0.0f;
        };

        MouseFrame &mouse()
        {
            static MouseFrame frame;
            return frame;
        }

        // MMPC_MOUSE_SCRIPT (enhance.h).
        struct MouseScript
        {
            bool on = false;
            uint64_t frame = 0;
            std::map<uint64_t, ps2x::host::MouseState> lines;
        };

        MouseScript &mouseScript()
        {
            static MouseScript script = [] {
                MouseScript s;
                const char *path = std::getenv("MMPC_MOUSE_SCRIPT");
                if (path == nullptr || path[0] == '\0')
                    return s;
                std::ifstream in(path);
                if (!in)
                {
                    std::cerr << "[mm] mouse script: cannot open " << path << std::endl;
                    return s;
                }
                s.on = true;
                std::string line;
                while (std::getline(in, line))
                {
                    if (line.empty() || line[0] == '#')
                        continue;
                    std::istringstream fields(line);
                    uint64_t frame = 0;
                    ps2x::host::MouseState state;
                    if (fields >> frame >> state.dx >> state.dy >> state.wheel >> state.buttons)
                    {
                        state.focused = true;
                        s.lines[frame] = state;
                    }
                }
                std::cerr << "[mm] mouse script: " << s.lines.size() << " frame(s) from " << path << std::endl;
                return s;
            }();
            return script;
        }
    }

    bool mouseScripted() { return mouseScript().on; }

    namespace
    {
        // "<number>[:<number>]", in degrees, as radians; false when unset.
        bool anglesFrom(const char *name, double &yaw, double &pitch)
        {
            const char *value = std::getenv(name);
            if (value == nullptr || value[0] == '\0')
                return false;
            constexpr double kRadians = 3.14159265358979 / 180.0;
            const char *colon = std::strchr(value, ':');
            yaw = std::atof(value) * kRadians;
            pitch = colon != nullptr ? std::atof(colon + 1) * kRadians : 0.0;
            return true;
        }

        struct Angles
        {
            bool on = false;
            double yaw = 0.0, pitch = 0.0;
        };
        const Angles &mouseSpin()
        {
            static const Angles spin = [] {
                Angles a;
                a.on = anglesFrom("MMPC_MOUSE_SPIN", a.yaw, a.pitch);
                return a;
            }();
            return spin;
        }
        const Angles &mouseLate()
        {
            static const Angles late = [] {
                Angles a;
                a.on = anglesFrom("MMPC_MOUSE_LATE", a.yaw, a.pitch);
                return a;
            }();
            return late;
        }

        float radiansPerPixel() { return kRadiansPerPixel * mouseSettings().sensitivity; }

        // The part of the mouse's way that looks around: all of it, or what it went with the right button held.
        ps2x::host::MouseTravel travelNow()
        {
            if (const Angles &spin = mouseSpin(); spin.on)
            {
                static const auto start = std::chrono::steady_clock::now();
                const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                ps2x::host::MouseTravel t;
                t.x = t.heldX = spin.yaw * seconds / radiansPerPixel();
                t.y = t.heldY = spin.pitch * seconds / radiansPerPixel() * (mouseSettings().invert ? -1.0 : 1.0);
                return t;
            }
            return ps2x::host::mouseTravel();
        }
        double lookX(const ps2x::host::MouseTravel &t) { return mouseSettings().mode == MouseMode::Always ? t.x : t.heldX; }
        double lookY(const ps2x::host::MouseTravel &t)
        {
            return (mouseSettings().mode == MouseMode::Always ? t.y : t.heldY) * (mouseSettings().invert ? -1.0 : 1.0);
        }

        // The scripted way, for the pictures (window thread).
        std::atomic<double> s_scriptYaw{0.0}, s_scriptPitch{0.0};

        // As the frames' list goes: the camera of the frame being made, and the one of the list before.
        Look s_look, s_lookBefore;
        bool s_lookNoted = false, s_lookBeforeKnown = false;

        // The margin a frame gets: the mouse is up to three and a half frames ahead of the picture shown, and may be starting off.
        float marginFor(float step, float least)
        {
            constexpr float kFramesAhead = 3.5f, kMost = 0.27f; // 15.5 degrees
            return std::min(least + kFramesAhead * std::fabs(step), kMost);
        }
    }

    void noteLook(const Look &camera)
    {
        const MouseFrame &m = mouse();
        s_look = camera;
        s_look.known = true;
        s_look.on = m.looking && highRefresh();
        s_look.turns = m.turned;
        s_look.yaw = mouseScript().on ? m.scriptYaw : lookX(m.travel) * radiansPerPixel();
        s_look.pitch = mouseScript().on ? m.scriptPitch : lookY(m.travel) * radiansPerPixel();
        s_look.yawStep = m.turn;
        s_look.pitchStep = m.pitchStep;
        s_look.marginX = m.marginX;
        s_look.marginY = m.marginY;
        s_lookNoted = true;
    }

    bool takeLook(Look &before, Look &now)
    {
        const bool noted = std::exchange(s_lookNoted, false);
        if (noted)
        {
            now = before = s_look;
            if (s_lookBeforeKnown)
                before = s_lookBefore;
            // the mouse's way is taken as this frame has it: what it did while nobody walked was dropped
            before.yaw = now.yaw - now.yawStep;
            before.pitch = now.pitch - now.pitchStep;
            s_lookBefore = now;
        }
        s_lookBeforeKnown = noted;
        return noted;
    }

    static Label s_label;
    void noteLabel(const Label &label) { s_label = label; }
    Label takeLabel() { return std::exchange(s_label, {}); }

    void lookTravel(double &yaw, double &pitch)
    {
        if (mouseScript().on)
        {
            yaw = s_scriptYaw.load(std::memory_order_relaxed);
            pitch = s_scriptPitch.load(std::memory_order_relaxed);
            return;
        }
        const ps2x::host::MouseTravel t = travelNow();
        yaw = lookX(t) * radiansPerPixel();
        pitch = lookY(t) * radiansPerPixel();
    }

    float lookMarginX() { return mouse().marginX; }
    float lookMarginY() { return mouse().marginY; }

    void mousePitchWas(float pitch) { mouse().pitch = pitch; }

    void mouseFrame()
    {
        const MouseSettings &s = mouseSettings();
        MouseFrame &m = mouse();
        m.turn = m.pitchStep = 0.0f;
        m.zoom = 0;
        m.walked = true;
        m.looking = m.turned = false;
        m.marginX = m.marginY = 0.0f;
        MouseScript &script = mouseScript();
        const bool spinning = mouseSpin().on;
        if (s.mode == MouseMode::Off || (ps2x::host::headless() && !script.on && !spinning))
            return;
        ps2x::host::MouseState state;
        if (script.on)
        {
            state.focused = true;
            if (const auto line = script.lines.find(script.frame); line != script.lines.end())
                state = line->second;
            ++script.frame;
        }
        else
        {
            state = ps2x::host::takeMouse();
            if (spinning)
            {
                state = {};
                state.travel = travelNow();
                state.buttons = kRightButton;
                state.focused = true;
            }
            // what counts is the part of the way that looks around
            state.dx = static_cast<float>(lookX(state.travel) - lookX(m.travel));
            state.dy = static_cast<float>(lookY(state.travel) - lookY(m.travel)) * (s.invert ? -1.0f : 1.0f);
            m.travel = state.travel;
        }
        // held: the button let go a moment ago, what the mouse did before that still counts
        const bool held = s.mode == MouseMode::Always || (state.buttons & kRightButton) != 0;
        const bool looking = state.focused && (held || (!script.on && m.captured && (state.dx != 0.0f || state.dy != 0.0f)));
        if ((state.focused && held) != m.captured)
        {
            m.captured = state.focused && held;
            if (!script.on && !spinning)
                ps2x::host::setMouseCaptured(m.captured);
        }
        if (state.focused)
        {
            m.wheelLeft += state.wheel;
            while (m.wheelLeft >= 1.0f)
            {
                --m.zoom; // wheel forward: in
                m.wheelLeft -= 1.0f;
            }
            while (m.wheelLeft <= -1.0f)
            {
                ++m.zoom;
                m.wheelLeft += 1.0f;
            }
        }
        if (looking)
        {
            const float k = kRadiansPerPixel * s.sensitivity;
            m.turn = state.dx * k;
            // Heights grow downwards in the game, but the angle here is the eye's height over the player: mouse up (dy below
            // 0) raises the view (lowers the eye) unless inverted, as most third-person games do.
            m.pitchStep = (s.invert ? -state.dy : state.dy) * k;
            m.pitch = std::clamp(m.pitch + m.pitchStep, -1.6f, 1.6f);
            m.looking = true;
            if (highRefresh())
            {
                m.marginX = marginFor(m.turn, 0.07f); // 4 degrees and 2 at rest
                m.marginY = marginFor(m.pitchStep, 0.035f);
            }
            if (script.on)
            {
                m.scriptYaw += m.turn;
                m.scriptPitch += m.pitchStep;
                s_scriptYaw.store(m.scriptYaw + mouseLate().yaw, std::memory_order_relaxed);
                s_scriptPitch.store(m.scriptPitch + mouseLate().pitch, std::memory_order_relaxed);
                if (mouseLate().on)
                {
                    m.marginX = std::max(m.marginX, static_cast<float>(std::fabs(mouseLate().yaw)));
                    m.marginY = std::max(m.marginY, static_cast<float>(std::fabs(mouseLate().pitch)));
                }
            }
        }
        if (script.on && (state.dx != 0.0f || state.dy != 0.0f || state.wheel != 0.0f))
            std::cerr << "[mm] mouse frame " << script.frame - 1 << ": " << (looking ? "looking" : "not looking") << ", turn " << m.turn
                      << ", pitch " << m.pitch << ", zoom " << m.zoom << std::endl;
    }

    void mouseEndFrame()
    {
        MouseFrame &m = mouse();
        const bool walked = m.walked;
        m.walked = false;
        if (!walked)
            m.looking = false, m.marginX = m.marginY = 0.0f;
        m.turn = 0.0f; // the frame's share is used up: a frame without mouseFrame (a menu) has none
        m.zoom = 0;
        const MouseSettings &s = mouseSettings();
        if (walked || s.mode == MouseMode::Off || ps2x::host::headless() || mouseScript().on)
            return;
        // No walking that frame (a menu, a talk, a load): what the mouse did meanwhile is let go, not turned or zoomed later,
        // and the pointer is free again until the player walks.
        m.travel = ps2x::host::takeMouse().travel;
        m.wheelLeft = 0.0f;
        if (m.captured)
        {
            m.captured = false;
            ps2x::host::setMouseCaptured(false);
        }
    }

    float mouseTurn()
    {
        mouse().turned = true;
        return mouse().turn;
    }

    float mousePitch() { return mouse().pitch; }

    int mouseZoom() { return mouse().zoom; }

    void mouseResetPitch() { mouse().pitch = 0.0f; }

    namespace
    {
        // tag address -> span; few per frame, and taken as the lists go out (a list that never does is dropped with the
        // oldest marks)
        std::vector<std::pair<uint32_t, uint8_t>> &marks()
        {
            static std::vector<std::pair<uint32_t, uint8_t>> list;
            return list;
        }
    }

    void markFrameList(Span span)
    {
        // the marks serve the wider view, the extras pass and the in-between frames (whose camera upload they find)
        if (!extrasOn() && !highRefresh())
            return;
        auto &list = marks();
        const uint32_t address = mm::globals::dmaListPtr & 0x7FFFFFF0u;
        for (auto &mark : list)
            if (mark.first == address)
            {
                mark.second = static_cast<uint8_t>(span);
                return;
            }
        if (list.size() >= 64)
            list.erase(list.begin());
        list.emplace_back(address, static_cast<uint8_t>(span));
    }

    uint8_t takeFrameListMark(uint32_t tagAddress)
    {
        auto &list = marks();
        for (size_t i = 0; i < list.size(); ++i)
            if (list[i].first == tagAddress)
            {
                const uint8_t span = list[i].second;
                list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                return span;
            }
        return 0;
    }

    bool frameListMarked() { return !marks().empty(); }

    namespace
    {
        constexpr uint32_t kInstanceSlots = 1800; // gfx.cpp InstanceBuf_Init: two buffers of as many
        uint32_t s_mover = 0;                     // kind and index of the one being drawn, 0 for none
        uint32_t s_parts[2][kInstanceSlots];      // by buffer and slot: the part in it

        // Which instance slot starts at `address`: its buffer and place, or false.
        bool slotAt(uint32_t address, uint32_t &buffer, uint32_t &slot)
        {
            for (buffer = 0; buffer < 2; ++buffer)
            {
                const uint32_t first = mm::globals::instanceBuffers[buffer].address & 0x01FFFFFFu;
                const uint32_t offset = (address & 0x01FFFFFFu) - first;
                if (first != 0 && offset < kInstanceSlots * sizeof(mm::InstanceSlot) && offset % sizeof(mm::InstanceSlot) == 0)
                {
                    slot = offset / static_cast<uint32_t>(sizeof(mm::InstanceSlot));
                    return true;
                }
            }
            return false;
        }
    }

    Moving::Moving(Mover kind, uint32_t index)
    {
        if (highRefresh())
            s_mover = (static_cast<uint32_t>(kind) << 28) | ((index & 0xFFFFu) << 12);
    }

    Moving::~Moving() { s_mover = 0; }

    void noteInstance(uint32_t slot, uint32_t matrix)
    {
        if (!highRefresh())
            return;
        uint32_t buffer = 0, place = 0;
        if (slotAt(slot, buffer, place)) // the part by its node's matrix: its place in the list changes when an umbrella opens
            s_parts[buffer][place] = s_mover != 0 ? s_mover | ((matrix >> 4) & 0xFFFu) : 0;
    }

    uint32_t instancePart(uint32_t tagAddress)
    {
        uint32_t buffer = 0, place = 0;
        return slotAt(tagAddress, buffer, place) ? s_parts[buffer][place] : 0;
    }
}
