// The launcher (plan Z-D1): an optional window that edits settings.ini and starts the game. The game still starts without
// it (`pipeline.py play`, or the runner on its own). SDL3 and Dear ImGui on SDL's GPU API, the libraries the runtime builds.
//
// It finds the repository from its own folder (the nearest folder above it with tools/pipeline.py), or from --root <dir>; in
// a packaged folder (`pipeline.py package`) its own folder is the root. Without the game's files in original/ it asks for the
// player's disc image and puts them there (disc.h); --import <image> does the same without a window.
// settings.ini keeps its comments, its order and the lines the launcher has no control for: a changed key's value is
// replaced on its line (a commented-out default line is taken back in), a new key goes under its section. Launch starts
// ps2EntryRunner beside the launcher the way `pipeline.py play` does: the card copied to original/mc0-backups/<date-time>
// first (the newest ten kept), MMPC_SETTINGS pointing at the file, the log in logs/play-<date-time>.log.

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"

#include "disc.h"
#include "runtime/ps2_host_pads.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace launcher
{
    // ---------------------------------------------------------------- text helpers

    std::string trim(const std::string &s)
    {
        size_t a = 0, b = s.size();
        while (a < b && std::isspace(static_cast<unsigned char>(s[a])))
            ++a;
        while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
            --b;
        return s.substr(a, b - a);
    }

    std::string lower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }

    std::vector<std::string> splitList(const std::string &value)
    {
        std::vector<std::string> out;
        std::stringstream in(value);
        std::string item;
        while (std::getline(in, item, ','))
            if (!trim(item).empty())
                out.push_back(trim(item));
        return out;
    }

    std::string joinList(const std::vector<std::string> &items)
    {
        std::string out;
        for (const std::string &item : items)
            out += (out.empty() ? "" : ", ") + item;
        return out;
    }

    std::string stamp()
    {
        const std::time_t now = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char text[32];
        std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
        return text;
    }

    // ---------------------------------------------------------------- settings.ini, kept line for line

    // One line of the file as the game reads it (src/overrides/settings.cpp): `key = value`, a trailing # or ; comment.
    struct Parsed
    {
        bool active = false;    // a key line the game reads
        bool commented = false; // "# key = value": a default shown but not set
        std::string key, value;
    };

    Parsed parseLine(const std::string &raw)
    {
        Parsed p;
        std::string line = trim(raw);
        if (line.empty() || line[0] == '[')
            return p;
        if (line[0] == '#' || line[0] == ';')
        {
            line = trim(line.substr(1));
            p.commented = true;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            return p;
        std::string key = trim(line.substr(0, eq));
        if (key.empty() || key.find(' ') != std::string::npos)
            return p;
        std::string value = trim(line.substr(eq + 1));
        if (const size_t comment = value.find_first_of("#;"); comment != std::string::npos)
            value = trim(value.substr(0, comment));
        p.key = lower(key);
        p.value = value;
        p.active = !p.commented;
        return p;
    }

    struct IniFile
    {
        std::vector<std::string> lines;

        bool load(const fs::path &path)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return false;
            lines.clear();
            std::string line;
            while (std::getline(in, line))
            {
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (lines.empty() && line.rfind("\xEF\xBB\xBF", 0) == 0) // an editor's UTF-8 mark, not part of the first line
                    line.erase(0, 3);
                lines.push_back(line);
            }
            return true;
        }

        // Written beside it first and put in its place once whole, so a full disk never leaves half a settings file.
        bool save(const fs::path &path) const
        {
            fs::path part = path;
            part += ".part";
            {
                std::ofstream out(part, std::ios::binary | std::ios::trunc);
                for (const std::string &line : lines)
                    out << line << '\n';
                out.close();
                if (!out)
                {
                    std::error_code ignored;
                    fs::remove(part, ignored);
                    return false;
                }
            }
            std::error_code error;
            fs::rename(part, path, error);
            if (!error)
                return true;
            std::error_code ignored;
            fs::remove(part, ignored);
            return false;
        }

        // The value the game would take: the last active line of the key.
        std::optional<std::string> get(const std::string &key) const
        {
            std::optional<std::string> found;
            for (const std::string &line : lines)
            {
                const Parsed p = parseLine(line);
                if (p.active && p.key == key && !p.value.empty())
                    found = p.value;
            }
            return found;
        }

        // `key = value` on the key's last active line (its comment and alignment kept), else on its commented-out line,
        // else a new line at the end of `section` (the section added when missing).
        void set(const std::string &key, const std::string &value, const std::string &section)
        {
            int active = -1, commented = -1;
            for (size_t i = 0; i < lines.size(); ++i)
            {
                const Parsed p = parseLine(lines[i]);
                if (p.key != key)
                    continue;
                if (p.active)
                    active = static_cast<int>(i);
                else if (p.commented && commented < 0)
                    commented = static_cast<int>(i);
            }
            if (active >= 0 || commented >= 0)
            {
                std::string &line = lines[static_cast<size_t>(active >= 0 ? active : commented)];
                std::string body = line;
                if (active < 0) // uncomment: drop the leading # or ; and the space after it
                {
                    const size_t mark = body.find_first_of("#;");
                    body = body.substr(mark + 1);
                    if (!body.empty() && body[0] == ' ')
                        body.erase(0, 1);
                }
                const size_t eq = body.find('=');
                const size_t valueStart = body.find_first_not_of(' ', eq + 1);
                const size_t commentAt = valueStart == std::string::npos ? std::string::npos : body.find_first_of("#;", valueStart);
                std::string head = body.substr(0, eq + 1) + " " + value;
                if (commentAt != std::string::npos)
                {
                    // keep the comment in its column when the value still fits before it
                    const size_t width = commentAt;
                    if (head.size() + 1 < width)
                        head.append(width - head.size(), ' ');
                    else
                        head += "  ";
                    head += body.substr(commentAt);
                }
                line = head;
                return;
            }
            const std::string header = "[" + section + "]";
            size_t insertAt = lines.size();
            for (size_t i = 0; i < lines.size(); ++i)
            {
                if (trim(lines[i]) != header)
                    continue;
                insertAt = i + 1;
                while (insertAt < lines.size() && trim(lines[insertAt]).rfind('[', 0) != 0)
                    ++insertAt;
                while (insertAt > i + 1 && trim(lines[insertAt - 1]).empty())
                    --insertAt;
                lines.insert(lines.begin() + static_cast<long>(insertAt), key + " = " + value);
                return;
            }
            if (!lines.empty() && !trim(lines.back()).empty())
                lines.push_back("");
            lines.push_back(header);
            lines.push_back(key + " = " + value);
        }

        // The key back to its default: its active lines commented out (the game then uses its own default).
        void unset(const std::string &key)
        {
            for (std::string &line : lines)
            {
                const Parsed p = parseLine(line);
                if (p.active && p.key == key)
                    line = "# " + trim(line);
            }
        }
    };

    // ---------------------------------------------------------------- what can be set

    enum class Kind
    {
        Choice, // one of `choices`, or a typed value when `freeText`
        Text,   // any text (a size, a position, a folder)
        Keys,   // keyboard keys for a PS2 button
        Pad     // controller button places for a PS2 button
    };

    struct Setting
    {
        const char *key;
        const char *section;
        const char *label;
        Kind kind;
        std::vector<const char *> choices; // the first is the default
        const char *tip = nullptr;
        bool freeText = false;
    };

    const std::vector<Setting> &displaySettings()
    {
        static const std::vector<Setting> list = {
            {"renderer", "display", "Renderer", Kind::Choice, {"native", "emulated", "split"},
             "native: sharp, progressive, any resolution. emulated: the PS2's graphics chip. split: both side by side."},
            {"render_scale", "display", "Resolution", Kind::Choice, {"auto", "1", "2", "3", "4", "5", "6", "7", "8"},
             "Times 640x448. auto: the largest that fits the window."},
            {"msaa", "display", "MSAA", Kind::Choice, {"1", "2", "4", "8"}, "Samples a pixel."},
            {"smaa", "display", "SMAA", Kind::Choice, {"off", "on"}, "Smooths the edges MSAA leaves."},
            {"anisotropic", "display", "Anisotropic filtering", Kind::Choice, {"16", "8", "4", "2", "1"},
             "1 samples as the PS2 does."},
            {"filter_2d", "display", "Text and HUD", Kind::Choice, {"sharp", "smooth", "ps2"}},
            {"widescreen", "display", "Widescreen", Kind::Choice, {"off", "16:9", "21:9"}, "Any W:H can be typed.", true},
            {"view_distance", "display", "View distance", Kind::Choice, {"off", "1.5", "2", "3", "4"},
             "The city drawn that many times as far."},
            {"frame_rate", "display", "Frame rate", Kind::Choice, {"60", "auto", "120", "141", "150", "240", "300"},
             "Pictures a second; the game keeps its speed. auto: by the monitor. Any number up to 300 can be typed.", true},
            {"fullscreen", "display", "Fullscreen", Kind::Choice, {"off", "on"}, "F11 switches while playing."},
            {"window_size", "display", "Window size", Kind::Text, {""}, "WxH, for example 1280x960."},
            {"window_position", "display", "Window position", Kind::Text, {""}, "X,Y on the desktop."},
            {"gpu", "display", "Graphics API", Kind::Choice, {"auto", "d3d12", "vulkan"}},
            {"geometry", "display", "Geometry", Kind::Choice, {"auto", "gpu fast", "gpu compatible", "cpu"},
             "Where the models are worked out. The picture is the same. gpu compatible: for cards on which gpu fast is wrong."},
            {"vsync", "display", "VSync", Kind::Choice, {"off", "on"}},
            {"game_rate", "display", "Game rate", Kind::Choice, {"ps2", "host"},
             "ps2: 59.94 Hz. host: the monitor's rate when within 58 to 62 Hz.", true},
        };
        return list;
    }

    const std::vector<Setting> &otherSettings()
    {
        static const std::vector<Setting> list = {
            {"sound", "sound", "Sound", Kind::Choice, {"on", "off"}},
            {"skip_movies", "start", "Skip opening movies", Kind::Choice, {"off", "on"}},
            {"save_folder", "saves", "Save folder", Kind::Text, {""}, "The memory card folder. Empty: original/mc0."},
        };
        return list;
    }

    const std::vector<Setting> &mouseSettings()
    {
        static const std::vector<Setting> list = {
            {"mouse_look", "controls", "Mouse look", Kind::Choice, {"hold", "always", "off"},
             "hold: while the right button is held. always: whenever the game window has the focus."},
            {"mouse_sensitivity", "controls", "Mouse sensitivity", Kind::Choice, {"1", "0.5", "0.75", "1.5", "2", "3"}, nullptr,
             true},
            {"mouse_invert", "controls", "Invert mouse", Kind::Choice, {"off", "on"}},
        };
        return list;
    }

    struct Button
    {
        const char *name;   // the key in [controls]
        const char *label;
        const char *keys;   // the game's default keys
        const char *pad;    // the game's default controller places
    };

    const std::array<Button, 16> kButtons = {{
        {"cross", "Cross", "X, Space", "south"},
        {"circle", "Circle", "C, Escape", "east"},
        {"square", "Square", "Z, Num0", "west"},
        {"triangle", "Triangle", "V, Num1", "north"},
        {"l1", "L1", "Q", "l1"},
        {"r1", "R1", "E", "r1"},
        {"l2", "L2", "LShift", "l2"},
        {"r2", "R2", "RShift", "r2"},
        {"start", "Start", "Enter", "start"},
        {"select", "Select", "Tab", "back"},
        {"l3", "L3", "", "l3"},
        {"r3", "R3", "", "r3"},
        {"up", "Up", "Up, W", "up"},
        {"down", "Down", "Down, S", "down"},
        {"left", "Left", "Left, A", "left"},
        {"right", "Right", "Right, D", "right"},
    }};

    // The key names the runtime reads (patches/0164, PS2X_KEYS) for an SDL scancode; empty when it has none. The runtime
    // asks Windows for a letter by what is printed on the key, so a letter is named by the keyboard's own layout (on a
    // French keyboard the key right of Tab is A); the other keys are the same place on every layout.
    // A layout that prints another alphabet on the letter keys (Russian, Greek, Hebrew, Thai) has Windows name those keys by
    // the US letter in their place, so they are named that way. F11 is the game's fullscreen key, never a button.
    std::string keyName(SDL_Scancode code)
    {
        const SDL_Keycode printed = SDL_GetKeyFromScancode(code, SDL_KMOD_NONE, false);
        if (printed >= SDLK_A && printed <= SDLK_Z)
            return std::string(1, static_cast<char>('A' + (printed - SDLK_A)));
        if (code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z && printed >= 0x80 && (printed & SDLK_SCANCODE_MASK) == 0)
            return std::string(1, static_cast<char>('A' + (code - SDL_SCANCODE_A)));
        if (code == SDL_SCANCODE_F11)
            return "";
        if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_9)
            return std::string(1, static_cast<char>('1' + (code - SDL_SCANCODE_1)));
        if (code == SDL_SCANCODE_0)
            return "0";
        if (code >= SDL_SCANCODE_F1 && code <= SDL_SCANCODE_F12)
            return "F" + std::to_string(1 + (code - SDL_SCANCODE_F1));
        if (code >= SDL_SCANCODE_KP_1 && code <= SDL_SCANCODE_KP_9)
            return "Num" + std::to_string(1 + (code - SDL_SCANCODE_KP_1));
        switch (code)
        {
        case SDL_SCANCODE_KP_0: return "Num0";
        case SDL_SCANCODE_UP: return "Up";
        case SDL_SCANCODE_DOWN: return "Down";
        case SDL_SCANCODE_LEFT: return "Left";
        case SDL_SCANCODE_RIGHT: return "Right";
        case SDL_SCANCODE_SPACE: return "Space";
        case SDL_SCANCODE_RETURN: return "Enter";
        case SDL_SCANCODE_ESCAPE: return "Escape";
        case SDL_SCANCODE_TAB: return "Tab";
        case SDL_SCANCODE_BACKSPACE: return "Backspace";
        case SDL_SCANCODE_LSHIFT: return "LShift";
        case SDL_SCANCODE_RSHIFT: return "RShift";
        case SDL_SCANCODE_LCTRL: return "LCtrl";
        case SDL_SCANCODE_RCTRL: return "RCtrl";
        case SDL_SCANCODE_LALT: return "LAlt";
        case SDL_SCANCODE_RALT: return "RAlt";
        case SDL_SCANCODE_INSERT: return "Insert";
        case SDL_SCANCODE_DELETE: return "Delete";
        case SDL_SCANCODE_HOME: return "Home";
        case SDL_SCANCODE_END: return "End";
        case SDL_SCANCODE_PAGEUP: return "PageUp";
        case SDL_SCANCODE_PAGEDOWN: return "PageDown";
        default: return "";
        }
    }

    // Controller button places as [controls] names them (pad_<button> = south, ...).
    std::string padName(SDL_GamepadButton button)
    {
        switch (button)
        {
        case SDL_GAMEPAD_BUTTON_SOUTH: return "south";
        case SDL_GAMEPAD_BUTTON_EAST: return "east";
        case SDL_GAMEPAD_BUTTON_WEST: return "west";
        case SDL_GAMEPAD_BUTTON_NORTH: return "north";
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return "up";
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "down";
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "left";
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "right";
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return "l1";
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return "r1";
        case SDL_GAMEPAD_BUTTON_START: return "start";
        case SDL_GAMEPAD_BUTTON_BACK: return "back";
        case SDL_GAMEPAD_BUTTON_LEFT_STICK: return "l3";
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return "r3";
        default: return "";
        }
    }

    // ---------------------------------------------------------------- the app

    struct App
    {
        fs::path root, exeDir, settingsPath;
        IniFile ini;
        bool dirty = false;
        std::string status;
        int page = 0;

        // press-to-bind: the [controls] key waiting for a key or a controller button
        std::string capturing;
        bool capturingPad = false;
        Uint64 captureStarted = 0;

        // the controllers connected now
        std::vector<SDL_Gamepad *> pads;

        SDL_Process *game = nullptr;
        SDL_IOStream *gameLog = nullptr;
        std::string gameLogName;
        std::string crashReport; // of the last session, when it left one
        int gameCode = 0;        // and what it ended with
        fs::file_time_type launched{};

        std::mutex folderMutex;
        std::optional<std::string> pickedFolder, pickedDisc;
        DiscImport discImport;

        bool discReady() const
        {
            std::error_code error;
            return fs::exists(root / "original" / "SLUS_203.77", error);
        }
        void chooseDisc(SDL_Window *window)
        {
            static const SDL_DialogFileFilter kImages[] = {{"Disc images", "cue;bin;iso"}};
            SDL_ShowOpenFileDialog(
                [](void *user, const char *const *list, int) {
                    auto *self = static_cast<App *>(user);
                    if (list != nullptr && list[0] != nullptr)
                    {
                        std::lock_guard<std::mutex> lock(self->folderMutex);
                        self->pickedDisc = list[0];
                    }
                },
                this, window, kImages, 1, nullptr, false);
        }
        void pollDisc()
        {
            std::optional<std::string> image;
            {
                std::lock_guard<std::mutex> lock(folderMutex);
                image.swap(pickedDisc);
            }
            if (image && !discImport.running())
            {
                setStatus("");
                discImport.start(*image, root / "original");
            }
            std::string error;
            if (discImport.finished(error))
                setStatus(error.empty() ? "Ready to play" : error);
        }

        fs::path gameExe() const
        {
#ifdef _WIN32
            return exeDir / "ps2EntryRunner.exe";
#else
            return exeDir / "ps2EntryRunner";
#endif
        }

        void setStatus(const std::string &text) { status = text; }

        bool loadSettings()
        {
            if (!fs::exists(settingsPath))
            {
                std::error_code error;
                fs::copy_file(root / "config" / "default_settings.ini", settingsPath, error);
            }
            dirty = false;
            const bool loaded = ini.load(settingsPath);
            // high_refresh (before v1.1) became frame_rate: shown, and with the next save written, as that
            if (const auto older = ini.get("high_refresh"))
            {
                if (!ini.get("frame_rate"))
                    ini.set("frame_rate", *older == "on" || *older == "1" || *older == "yes" || *older == "true" ? "auto" : "60", "display");
                ini.unset("high_refresh");
            }
            return loaded;
        }

        bool saveSettings()
        {
            if (!ini.save(settingsPath))
            {
                setStatus("Could not write " + settingsPath.string());
                return false;
            }
            dirty = false;
            setStatus("Saved");
            return true;
        }

        std::string value(const Setting &s) const { return ini.get(s.key).value_or(s.choices.empty() ? "" : s.choices[0]); }

        void change(const Setting &s, const std::string &v)
        {
            if (v.empty() || (s.kind == Kind::Choice && v == s.choices[0] && !ini.get(s.key)))
                ini.unset(s.key);
            else
                ini.set(s.key, v, s.section);
            dirty = true;
            setStatus("");
        }

        // The card a play session uses: save_folder (relative to settings.ini), else original/mc0.
        fs::path card() const
        {
            if (const auto folder = ini.get("save_folder"))
            {
                const fs::path p(*folder);
                return p.is_relative() ? (settingsPath.parent_path() / p).lexically_normal() : p;
            }
            return root / "original" / "mc0";
        }

        // As `pipeline.py play`: a copy of the card in original/mc0-backups/<date-time>, the newest ten kept.
        void backUpCard()
        {
            const fs::path from = card();
            std::error_code error;
            if (!fs::is_directory(from, error) || fs::is_empty(from, error))
                return;
            const fs::path backups = root / "original" / "mc0-backups";
            fs::create_directories(backups, error);
            fs::path to = backups / stamp();
            for (int n = 2; fs::exists(to); ++n)
                to = backups / (stamp() + "-" + std::to_string(n));
            // copied under a working name and named a backup only once whole: a copy that fails (a full disk) is no backup,
            // and only whole ones count toward the ten kept, so a failure never pushes a good one out
            fs::path part = to;
            part += ".part";
            fs::remove_all(part, error);
            error.clear();
            fs::copy(from, part, fs::copy_options::recursive, error);
            if (!error)
                fs::rename(part, to, error);
            if (error)
            {
                std::error_code ignored;
                fs::remove_all(part, ignored);
                setStatus("The save backup could not be made (" + error.message() + ")");
                return;
            }
            std::vector<fs::path> kept;
            for (const auto &entry : fs::directory_iterator(backups, error))
            {
                const std::string name = entry.path().filename().string();
                if (!entry.is_directory() || name.find("_slot1") != std::string::npos)
                    continue;
                if (name.size() > 5 && name.compare(name.size() - 5, 5, ".part") == 0) // one a stopped launch left behind
                {
                    std::error_code ignored;
                    fs::remove_all(entry.path(), ignored);
                    continue;
                }
                kept.push_back(entry.path());
            }
            std::sort(kept.begin(), kept.end());
            for (size_t i = 0; i + 10 < kept.size(); ++i)
            {
                fs::remove_all(kept[i], error);
                fs::remove_all(fs::path(kept[i].string() + "_slot1"), error);
            }
        }

        void launch()
        {
            if (game != nullptr)
                return;
            if (dirty && !saveSettings())
                return;
            const fs::path exe = gameExe(), elf = root / "original" / "SLUS_203.77";
            if (!fs::exists(exe))
            {
                setStatus("No " + exe.filename().string() + " beside the launcher: build first (pipeline.py build)");
                return;
            }
            if (!fs::exists(elf))
            {
                setStatus("The game's files are missing: choose your disc image");
                return;
            }
            backUpCard();
            std::error_code error;
            fs::create_directories(root / "logs", error);
            gameLogName = (root / "logs" / ("play-" + stamp() + ".log")).string();
            gameLog = SDL_IOFromFile(gameLogName.c_str(), "w");
            const std::string exeText = exe.string(), elfText = elf.string(), dirText = exeDir.string();
            const char *args[] = {exeText.c_str(), elfText.c_str(), nullptr};
            SDL_Environment *env = SDL_CreateEnvironment(true);
            SDL_SetEnvironmentVariable(env, "MMPC_SETTINGS", settingsPath.string().c_str(), true);
            SDL_SetEnvironmentVariable(env, "MMPC_CRASH_DIR", (root / "logs").string().c_str(), true); // crash_report.h
            crashReport.clear();
            launched = fs::file_time_type::clock::now();
            const SDL_PropertiesID props = SDL_CreateProperties();
            SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args);
            SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
            SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, dirText.c_str());
            if (gameLog != nullptr)
            {
                SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_REDIRECT);
                SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_POINTER, gameLog);
                SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
            }
            game = SDL_CreateProcessWithProperties(props);
            SDL_DestroyProperties(props);
            SDL_DestroyEnvironment(env);
            if (game == nullptr)
            {
                setStatus(std::string("Could not start the game: ") + SDL_GetError());
                if (gameLog != nullptr)
                    SDL_CloseIO(gameLog);
                gameLog = nullptr;
                return;
            }
            setStatus("Running");
        }

        void pollGame()
        {
            int code = 0;
            if (game == nullptr || !SDL_WaitProcess(game, false, &code))
                return;
            SDL_DestroyProcess(game);
            game = nullptr;
            gameCode = code;
            if (gameLog != nullptr)
                SDL_CloseIO(gameLog);
            gameLog = nullptr;
            // the report a crash leaves (src/overrides/crash_report.h)
            std::error_code error;
            for (const auto &entry : fs::directory_iterator(root / "logs", error))
            {
                const std::string name = entry.path().filename().string();
                std::error_code ignored;
                if (name.rfind("crash-", 0) == 0 && entry.path().extension() == ".txt" && entry.last_write_time(ignored) >= launched)
                    crashReport = name;
            }
            if (!crashReport.empty())
                setStatus("The game crashed and left a report");
            else
                setStatus(code == 0 ? "The game closed" : "The game closed with code " + std::to_string(code) + "; log: " + gameLogName);
        }

        void showCrashReport()
        {
            // the logs folder, where the file can be picked up and attached to a report
            if (!SDL_OpenURL((root / "logs").string().c_str()))
                setStatus(std::string("Could not open the logs folder: ") + SDL_GetError());
        }

        // ------------------------------------------------ input for press-to-bind

        void startCapture(const std::string &key, bool pad)
        {
            capturing = key;
            capturingPad = pad;
            captureStarted = SDL_GetTicks();
        }

        void addBinding(const std::string &key, const std::string &name, const char *defaults)
        {
            std::vector<std::string> items = splitList(ini.get(key).value_or(defaults));
            if (std::find(items.begin(), items.end(), name) == items.end())
                items.push_back(name);
            ini.set(key, joinList(items), "controls");
            dirty = true;
            capturing.clear();
        }

        // true when the event was taken for a binding
        bool captureEvent(const SDL_Event &e)
        {
            if (capturing.empty())
                return false;
            const Button *button = nullptr;
            for (const Button &b : kButtons)
                if (capturing == b.name || capturing == std::string("pad_") + b.name)
                    button = &b;
            if (button == nullptr)
            {
                capturing.clear();
                return false;
            }
            if (!capturingPad && e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat)
            {
                const std::string name = keyName(e.key.scancode);
                if (!name.empty())
                    addBinding(capturing, name, button->keys);
                return true;
            }
            if (capturingPad && e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)
            {
                const std::string name = padName(static_cast<SDL_GamepadButton>(e.gbutton.button));
                if (!name.empty())
                    addBinding(capturing, name, button->pad);
                return true;
            }
            if (capturingPad && e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e.gaxis.value > 16000 &&
                (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER))
            {
                addBinding(capturing, e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? "l2" : "r2", button->pad);
                return true;
            }
            return e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP || e.type == SDL_EVENT_TEXT_INPUT;
        }
    };

    // ---------------------------------------------------------------- look

    ImVec4 rgb(int r, int g, int b, float a = 1.0f) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); }

    const ImVec4 kAccent = rgb(0xE0, 0x7B, 0x24);      // primary actions
    const ImVec4 kAccentHover = rgb(0xF0, 0x8E, 0x3A);
    const ImVec4 kSecondary = rgb(0x3A, 0x40, 0x4C);
    const ImVec4 kSecondaryHover = rgb(0x4A, 0x52, 0x60);
    const ImVec4 kDanger = rgb(0xB0, 0x3A, 0x2E);
    const ImVec4 kDangerHover = rgb(0xC8, 0x4A, 0x3C);

    void applyStyle()
    {
        ImGuiStyle &s = ImGui::GetStyle();
        s.WindowRounding = 0.0f;
        s.ChildRounding = 0.0f;
        s.FrameRounding = 2.0f;
        s.GrabRounding = 2.0f;
        s.PopupRounding = 2.0f;
        s.TabRounding = 2.0f;
        s.WindowBorderSize = 1.0f;
        s.ChildBorderSize = 1.0f;
        s.FrameBorderSize = 1.0f;
        s.WindowPadding = ImVec2(16, 14);
        s.FramePadding = ImVec2(10, 6);
        s.ItemSpacing = ImVec2(10, 8);
        s.ScrollbarSize = 12.0f;
        ImVec4 *c = s.Colors;
        c[ImGuiCol_Text] = rgb(0xE6, 0xE8, 0xEC);
        c[ImGuiCol_TextDisabled] = rgb(0x8A, 0x90, 0x9C);
        c[ImGuiCol_WindowBg] = rgb(0x16, 0x18, 0x1D);
        c[ImGuiCol_ChildBg] = rgb(0x1C, 0x1F, 0x25);
        c[ImGuiCol_PopupBg] = rgb(0x1C, 0x1F, 0x25);
        c[ImGuiCol_Border] = rgb(0x3A, 0x3F, 0x4B);
        c[ImGuiCol_FrameBg] = rgb(0x24, 0x28, 0x30);
        c[ImGuiCol_FrameBgHovered] = rgb(0x2C, 0x31, 0x3B);
        c[ImGuiCol_FrameBgActive] = rgb(0x33, 0x39, 0x45);
        c[ImGuiCol_Header] = rgb(0x2C, 0x31, 0x3B);
        c[ImGuiCol_HeaderHovered] = rgb(0x38, 0x3E, 0x4A);
        c[ImGuiCol_HeaderActive] = kAccent;
        c[ImGuiCol_Button] = kSecondary;
        c[ImGuiCol_ButtonHovered] = kSecondaryHover;
        c[ImGuiCol_ButtonActive] = kAccent;
        c[ImGuiCol_CheckMark] = kAccent;
        c[ImGuiCol_SliderGrab] = kAccent;
        c[ImGuiCol_SliderGrabActive] = kAccentHover;
        c[ImGuiCol_Separator] = rgb(0x3A, 0x3F, 0x4B);
        c[ImGuiCol_NavCursor] = kAccent;
    }

    bool filledButton(const char *label, const ImVec4 &color, const ImVec4 &hover, const ImVec2 &size = ImVec2(0, 0))
    {
        ImGui::PushStyleColor(ImGuiCol_Button, color);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, hover);
        ImGui::PushStyleColor(ImGuiCol_Border, color);
        const bool pressed = ImGui::Button(label, size);
        ImGui::PopStyleColor(4);
        return pressed;
    }

    // ---------------------------------------------------------------- pages

    void settingRow(App &app, const Setting &s)
    {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(s.label);
        if (s.tip != nullptr && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", s.tip);
        ImGui::TableSetColumnIndex(1);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::PushID(s.key);
        const std::string current = app.value(s);
        if (s.kind == Kind::Choice)
        {
            if (ImGui::BeginCombo("##v", current.c_str()))
            {
                for (const char *choice : s.choices)
                    if (ImGui::Selectable(choice, current == choice))
                        app.change(s, choice);
                if (s.freeText)
                {
                    static char typed[64];
                    ImGui::Separator();
                    ImGui::SetNextItemWidth(160);
                    if (ImGui::InputTextWithHint("##typed", "type a value", typed, sizeof(typed),
                                                 ImGuiInputTextFlags_EnterReturnsTrue) && typed[0] != '\0')
                    {
                        app.change(s, trim(typed));
                        typed[0] = '\0';
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndCombo();
            }
        }
        else
        {
            char buffer[512];
            std::snprintf(buffer, sizeof(buffer), "%s", current.c_str());
            const bool folder = std::string(s.key) == "save_folder";
            if (folder)
                ImGui::SetNextItemWidth(-90);
            if (ImGui::InputText("##v", buffer, sizeof(buffer)))
                app.change(s, trim(buffer));
            if (folder)
            {
                ImGui::SameLine();
                if (ImGui::Button("Browse", ImVec2(-FLT_MIN, 0)))
                {
                    const std::string start = app.card().string();
                    SDL_ShowOpenFolderDialog(
                        [](void *user, const char *const *list, int) {
                            App *self = static_cast<App *>(user);
                            if (list != nullptr && list[0] != nullptr)
                            {
                                std::lock_guard<std::mutex> lock(self->folderMutex);
                                self->pickedFolder = list[0];
                            }
                        },
                        &app, SDL_GetKeyboardFocus(), start.c_str(), false);
                }
            }
        }
        if (s.tip != nullptr && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", s.tip);
        ImGui::PopID();
    }

    void settingsTable(App &app, const char *id, const std::vector<Setting> &list)
    {
        if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg))
            return;
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthFixed, 200.0f);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        for (const Setting &s : list)
            settingRow(app, s);
        ImGui::EndTable();
    }

    // A PS2 button's bindings: each as a chip that removes it when clicked, then "+" to press a new one.
    void bindingCell(App &app, const std::string &key, const char *defaults, bool pad)
    {
        ImGui::PushID(key.c_str());
        std::vector<std::string> items = splitList(app.ini.get(key).value_or(defaults));
        for (size_t i = 0; i < items.size(); ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Button(items[i].c_str()))
            {
                items.erase(items.begin() + static_cast<long>(i));
                if (items.empty())
                    app.ini.set(key, pad ? "none" : "none", "controls");
                else
                    app.ini.set(key, joinList(items), "controls");
                app.dirty = true;
                ImGui::PopID();
                break;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Click to remove");
            ImGui::SameLine();
            ImGui::PopID();
        }
        const bool waiting = app.capturing == key;
        if (waiting)
        {
            if (filledButton(pad ? "Press a button" : "Press a key", kAccent, kAccentHover))
                app.capturing.clear();
            if (SDL_GetTicks() - app.captureStarted > 6000)
                app.capturing.clear();
        }
        else if (ImGui::Button("+"))
            app.startCapture(key, pad);
        if (!waiting && ImGui::IsItemHovered())
            ImGui::SetTooltip(pad ? "Add a controller button" : "Add a key");
        ImGui::PopID();
    }

    void settingsTable(App &app, const char *id, const std::vector<Setting> &list);

    void controlsPage(App &app)
    {
        settingsTable(app, "mouse", mouseSettings());
        ImGui::Spacing();
        if (!ImGui::BeginTable("controls", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg |
                                                  ImGuiTableFlags_BordersInnerH))
            return;
        ImGui::TableSetupColumn("PS2 button", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("Keyboard", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        std::string controllers; // the column is named after what is connected
        for (SDL_Gamepad *pad : app.pads)
            if (const char *name = SDL_GetGamepadName(pad))
                controllers += (controllers.empty() ? "" : ", ") + std::string(name);
        if (controllers.empty())
            controllers = "Controller";
        ImGui::TableSetupColumn(controllers.c_str(), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        for (const Button &b : kButtons)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(b.label);
            ImGui::TableSetColumnIndex(1);
            bindingCell(app, b.name, b.keys, false);
            ImGui::TableSetColumnIndex(2);
            bindingCell(app, std::string("pad_") + b.name, b.pad, true);
        }
        ImGui::EndTable();
        ImGui::Spacing();
        if (filledButton("Default controls", kDanger, kDangerHover))
        {
            for (const Button &b : kButtons)
            {
                app.ini.unset(b.name);
                app.ini.unset(std::string("pad_") + b.name);
            }
            app.dirty = true;
        }
    }

    void frame(App &app, SDL_Window *window)
    {
        const ImGuiViewport *view = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(view->WorkPos);
        ImGui::SetNextWindowSize(view->WorkSize);
        ImGui::Begin("Launcher", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                              ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.5f);
        ImGui::TextUnformatted("METROPOLISMANIA PC");
        ImGui::PopFont();
        ImGui::Separator();

        const float bar = ImGui::GetFrameHeightWithSpacing() + 18.0f;
        ImGui::BeginChild("nav", ImVec2(170, -bar), ImGuiChildFlags_Borders);
        static const char *kPages[] = {"Display", "Sound and saves", "Controls"};
        for (int i = 0; i < 3; ++i)
            if (ImGui::Selectable(kPages[i], app.page == i, 0, ImVec2(0, 28)))
                app.page = i;
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("page", ImVec2(0, -bar), ImGuiChildFlags_Borders);
        if (app.page == 0)
            settingsTable(app, "display", displaySettings());
        else if (app.page == 1)
            settingsTable(app, "other", otherSettings());
        else
            controlsPage(app);
        ImGui::EndChild();

        ImGui::Spacing();
        const bool running = app.game != nullptr;
        if (app.discImport.running())
        {
            if (filledButton("Stop", kDanger, kDangerHover, ImVec2(140, 0)))
                app.discImport.cancel();
            ImGui::SameLine();
            ImGui::ProgressBar(app.discImport.progress(), ImVec2(200, 0));
        }
        else if (!running && !app.discReady())
        {
            if (filledButton("Choose disc image", kAccent, kAccentHover, ImVec2(180, 0)))
                app.chooseDisc(window);
        }
        else
        {
            ImGui::BeginDisabled(running);
            if (filledButton(running ? "Running" : "Launch", kAccent, kAccentHover, ImVec2(140, 0)))
                app.launch();
            ImGui::EndDisabled();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!app.dirty);
        if (filledButton("Save", kSecondary, kSecondaryHover, ImVec2(100, 0)))
            app.saveSettings();
        ImGui::SameLine();
        if (filledButton("Revert", kSecondary, kSecondaryHover, ImVec2(100, 0)))
        {
            app.loadSettings();
            app.setStatus("Reverted");
        }
        ImGui::EndDisabled();
        if (!running && !app.crashReport.empty())
        {
            ImGui::SameLine();
            if (filledButton("Open crash report", kSecondary, kSecondaryHover, ImVec2(150, 0)))
                app.showCrashReport();
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", app.dirty && app.status.empty() ? "Unsaved changes" : app.status.c_str());
        ImGui::End();
    }

    fs::path findRoot(int argc, char **argv, const fs::path &exeDir)
    {
        for (int i = 1; i + 1 < argc; ++i)
            if (std::string(argv[i]) == "--root")
                return fs::absolute(argv[i + 1]);
        for (fs::path p = exeDir; !p.empty(); p = p.parent_path())
        {
            if (fs::exists(p / "tools" / "pipeline.py") && fs::exists(p / "config" / "default_settings.ini"))
                return p;
            if (p == p.parent_path())
                break;
        }
        return exeDir;
    }

    // --selftest <folder>: the settings file's round trip without a window, for tests. default_settings.ini is copied to
    // <folder>/settings.ini and changed as the pages would change it (a choice with a comment after it, a commented-out key, a
    // folder, two bindings, a value set back to empty, a key in a section the file lacks), saved and read again. Every line
    // not changed must be there as it was, and the changed lines keep their comments. Each check goes to <folder>/selftest.txt
    // (and standard output); 0 when all held.
    int selfTest(const fs::path &root, const fs::path &folder)
    {
        int failed = 0;
        std::ostringstream report;
        const auto note = [&](const std::string &line) {
            std::printf("%s\n", line.c_str());
            report << line << '\n';
        };
        const auto check = [&](bool ok, const std::string &what) {
            note(std::string(ok ? "PASS " : "FAIL ") + what);
            failed += ok ? 0 : 1;
        };
        std::error_code error;
        fs::create_directories(folder, error);
        App app;
        app.root = root;
        app.settingsPath = folder / "settings.ini";
        fs::remove(app.settingsPath, error);
        check(app.loadSettings(), "a fresh settings.ini from config/default_settings.ini");
        const std::vector<std::string> before = app.ini.lines;
        for (const auto *list : {&displaySettings(), &otherSettings(), &mouseSettings()})
            for (const Setting &s : *list)
                if (s.kind == Kind::Choice && !s.freeText)
                {
                    const std::string v = app.value(s);
                    check(std::find_if(s.choices.begin(), s.choices.end(), [&](const char *c) { return v == c; }) != s.choices.end(),
                          std::string(s.key) + " reads as one of its choices (" + v + ")");
                }
        const auto setting = [](const char *key) -> const Setting & {
            for (const auto *list : {&displaySettings(), &otherSettings(), &mouseSettings()})
                for (const Setting &s : *list)
                    if (std::string(s.key) == key)
                        return s;
            std::abort();
        };
        app.change(setting("msaa"), "4");
        app.change(setting("window_size"), "1600x1200");
        app.change(setting("save_folder"), "selftest-card");
        app.change(setting("mouse_look"), "always");
        app.change(setting("window_position"), "");
        app.addBinding("cross", "J", "X, Space");
        app.addBinding("pad_cross", "east", "south");
        app.ini.set("selftest_key", "1", "selftest");
        check(app.saveSettings(), "saved");

        IniFile after;
        check(after.load(app.settingsPath), "read again");
        check(after.get("msaa").value_or("") == "4", "msaa = 4");
        check(after.get("window_size").value_or("") == "1600x1200", "window_size uncommented and set");
        check(after.get("save_folder").value_or("") == "selftest-card", "save_folder uncommented and set");
        check(after.get("mouse_look").value_or("") == "always", "mouse_look = always");
        check(!after.get("window_position"), "window_position still unset");
        check(after.get("cross").value_or("") == "X, Space, J", "cross keeps its defaults and adds J");
        check(after.get("pad_cross").value_or("") == "south, east", "pad_cross keeps south and adds east");
        check(after.get("selftest_key").value_or("") == "1", "a key in a new section");

        const std::vector<std::string> changed = {"msaa", "window_size", "save_folder", "mouse_look", "cross", "pad_cross"};
        size_t kept = 0, missing = 0;
        for (const std::string &line : before)
        {
            const Parsed p = parseLine(line);
            const bool wasChanged = std::find(changed.begin(), changed.end(), p.key) != changed.end();
            if (!wasChanged)
            {
                if (std::find(after.lines.begin(), after.lines.end(), line) != after.lines.end())
                    ++kept;
                else
                {
                    ++missing;
                    note("     line lost: " + line);
                }
                continue;
            }
            // a changed line keeps the comment after its value
            const std::string body = line.substr(line.find('=') + 1);
            const size_t mark = body.find_first_of("#;");
            if (mark == std::string::npos)
                continue;
            const std::string comment = trim(body.substr(mark));
            const bool found = std::any_of(after.lines.begin(), after.lines.end(), [&](const std::string &l) {
                return parseLine(l).key == p.key && l.find(comment) != std::string::npos;
            });
            check(found, p.key + " keeps its comment");
        }
        check(missing == 0, std::to_string(kept) + " unchanged lines kept as they were");
        note(app.settingsPath.string() + ": " + std::to_string(failed) + " check(s) failed");
        std::ofstream(folder / "selftest.txt", std::ios::binary | std::ios::trunc) << report.str();
        return failed == 0 ? 0 : 1;
    }

    void loadFont()
    {
        ImGuiIO &io = ImGui::GetIO();
        ImGui::GetStyle().FontSizeBase = 17.0f;
        static const char *kFonts[] = {"C:/Windows/Fonts/segoeui.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                       "/usr/share/fonts/TTF/DejaVuSans.ttf", "/System/Library/Fonts/SFNS.ttf"};
        for (const char *path : kFonts)
            if (fs::exists(path) && io.Fonts->AddFontFromFileTTF(path) != nullptr)
                return;
        io.Fonts->AddFontDefault();
    }
}

int main(int argc, char **argv)
{
    using namespace launcher;
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--selftest")
        {
            const char *base = SDL_GetBasePath();
            const fs::path exeDir = base != nullptr ? fs::path(base) : fs::current_path();
            return selfTest(findRoot(argc, argv, exeDir), fs::absolute(argv[i + 1]));
        }
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--import")
        {
            const char *base = SDL_GetBasePath();
            DiscImport import;
            import.start(argv[i + 1], findRoot(argc, argv, base != nullptr ? fs::path(base) : fs::current_path()) / "original");
            std::string error;
            while (!import.finished(error))
                SDL_Delay(20);
            std::printf("%s\n", error.empty() ? "The disc's files are in place." : error.c_str());
            return error.empty() ? 0 : 1;
        }
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
    {
        SDL_Log("SDL_Init: %s", SDL_GetError());
        return 1;
    }
    App app;
    const char *base = SDL_GetBasePath();
    app.exeDir = base != nullptr ? fs::path(base) : fs::current_path();
    app.root = findRoot(argc, argv, app.exeDir);
    app.settingsPath = app.root / "settings.ini";
    app.loadSettings();
    if (!app.discReady())
        app.setStatus("Needs your own Metropolismania disc (USA), as a .cue, .bin or .iso");
    ps2x::host::pads::loadLayouts((app.root / "gamecontrollerdb.txt").string().c_str());

    const float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    SDL_Window *window = SDL_CreateWindow("Metropolismania PC", static_cast<int>(900 * scale), static_cast<int>(640 * scale),
                                          SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window == nullptr)
    {
        SDL_Log("SDL_CreateWindow: %s", SDL_GetError());
        return 1;
    }
    SDL_SetWindowMinimumSize(window, 760, 520);
    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_ShowWindow(window);
    SDL_GPUDevice *device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL |
                                                    SDL_GPU_SHADERFORMAT_METALLIB,
                                                false, nullptr);
    if (device == nullptr || !SDL_ClaimWindowForGPUDevice(device, window))
    {
        SDL_Log("GPU device: %s", SDL_GetError());
        return 1;
    }
    SDL_SetGPUSwapchainParameters(device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_VSYNC);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    applyStyle();
    ImGui::GetStyle().ScaleAllSizes(scale);
    ImGui::GetStyle().FontScaleDpi = scale;
    loadFont();
    ImGui_ImplSDL3_InitForSDLGPU(window);
    ImGui_ImplSDLGPU3_InitInfo info{};
    info.Device = device;
    info.ColorTargetFormat = SDL_GetGPUSwapchainTextureFormat(device, window);
    info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    ImGui_ImplSDLGPU3_Init(&info);

    // --launch (for other launchers): straight into the game, this window out of the way; it closes with the game, and comes back
    // when the game crashed or could not start.
    bool launchOnly = std::any_of(argv + 1, argv + argc, [](const char *a) { return std::string(a) == "--launch"; });
    if (launchOnly)
    {
        app.launch();
        launchOnly = app.game != nullptr;
        if (launchOnly)
            SDL_MinimizeWindow(window);
    }

    bool done = false;
    while (!done)
    {
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            if (e.type == SDL_EVENT_JOYSTICK_ADDED)
                ps2x::host::pads::addGuessedLayout(e.jdevice.which);
            if (e.type == SDL_EVENT_GAMEPAD_ADDED && SDL_GetGamepadFromID(e.gdevice.which) == nullptr)
                if (SDL_Gamepad *pad = SDL_OpenGamepad(e.gdevice.which))
                    app.pads.push_back(pad);
            if (e.type == SDL_EVENT_GAMEPAD_REMOVED)
                if (SDL_Gamepad *pad = SDL_GetGamepadFromID(e.gdevice.which))
                {
                    std::erase(app.pads, pad);
                    SDL_CloseGamepad(pad);
                }
            if (app.captureEvent(e))
                continue;
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT ||
                (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && e.window.windowID == SDL_GetWindowID(window)))
                done = true;
        }
        {
            std::lock_guard<std::mutex> lock(app.folderMutex);
            if (app.pickedFolder)
            {
                for (const Setting &s : otherSettings())
                    if (std::string(s.key) == "save_folder")
                        app.change(s, *app.pickedFolder);
                app.pickedFolder.reset();
            }
        }
        app.pollGame();
        if (launchOnly && app.game == nullptr)
        {
            launchOnly = false;
            done = app.gameCode == 0;
            if (!done)
                SDL_RestoreWindow(window);
        }
        app.pollDisc();
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)
        {
            SDL_Delay(30);
            continue;
        }
        ImGui_ImplSDLGPU3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        frame(app, window);
        ImGui::Render();
        ImDrawData *draw = ImGui::GetDrawData();
        SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(device);
        SDL_GPUTexture *target = nullptr;
        SDL_WaitAndAcquireGPUSwapchainTexture(commands, window, &target, nullptr, nullptr);
        if (target != nullptr && draw->DisplaySize.x > 0.0f && draw->DisplaySize.y > 0.0f)
        {
            ImGui_ImplSDLGPU3_PrepareDrawData(draw, commands);
            SDL_GPUColorTargetInfo color{};
            color.texture = target;
            color.clear_color = SDL_FColor{0.086f, 0.094f, 0.114f, 1.0f};
            color.load_op = SDL_GPU_LOADOP_CLEAR;
            color.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(commands, &color, 1, nullptr);
            ImGui_ImplSDLGPU3_RenderDrawData(draw, commands, pass);
            SDL_EndGPURenderPass(pass);
        }
        SDL_SubmitGPUCommandBuffer(commands);
    }
    if (app.dirty)
        app.saveSettings();
    SDL_WaitForGPUIdle(device);
    ImGui_ImplSDL3_Shutdown();
    ImGui_ImplSDLGPU3_Shutdown();
    ImGui::DestroyContext();
    for (SDL_Gamepad *pad : app.pads)
        SDL_CloseGamepad(pad);
    SDL_ReleaseWindowFromGPUDevice(device, window);
    SDL_DestroyGPUDevice(device);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
