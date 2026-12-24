# Settings

`python tools/pipeline.py play` starts the game in a window with no time limit, set up by `settings.ini` in the
repository. The first `play` writes that file with the defaults below and comments; edit it with any text editor, or with
the launcher (`launcher.exe` beside the game, built with it), which edits every key, binds controls by pressing them
and starts the game (`--launch` starts it straight away, for other launchers, and closes with it). The launcher changes a key on its own line, so the comments, the order and the lines it has no
control for stay as they were (`launcher.exe --selftest <folder>` checks that on a copy of the defaults). The file is yours:
it is not committed (`.gitignore`).

The executable reads it at start-up (`src/overrides/settings.cpp`): `key = value` lines, `[section]` headers and `#` or `;`
comments are skipped. Each key stands for a switch the runtime already has, and a switch set in the environment wins over
the file, so `--env` and one-off variables still work. The start of the log names the file and every switch it set, and
lists the lines it did not understand.

| Key | Values | Default | Switch |
|---|---|---|---|
| `renderer` | `native`, `emulated`, `split` | `native` | `MMPC_RENDERER` ([RENDERER.md](RENDERER.md)): native draws the game at any resolution as one progressive picture a frame; emulated is the PS2's graphics chip, as the original draws; split shows both side by side |
| `render_scale` | `auto`, `1` to `8` | `auto` | `MMPC_RENDER_SCALE`: the native picture is 640x448 times this; auto takes the largest that fits the window's height |
| `msaa` | `1`, `2`, `4`, `8` | `1` | `MMPC_RENDER_MSAA`: samples a pixel (native renderer) |
| `smaa` | `off`, `on` | `off` | `MMPC_RENDER_SMAA`: SMAA 1x (subpixel morphological antialiasing, the reference implementation's high preset) on the finished picture: smooths the edges MSAA leaves (the 2D, the textures' own edges) at the cost of three full-screen passes; works with or without MSAA (native renderer) |
| `anisotropic` | `1` (or `off`), `2`, `4`, `8`, `16` | `16` | `MMPC_RENDER_ANISO`: anisotropic filtering, the most texture samples a pixel along a slanted or distant surface (native renderer); `1` samples as the PS2 does, once a pixel, which makes distant ground and roofs shimmer ([details](RENDERER.md)) |
| `filter_2d` | `sharp`, `smooth`, `ps2` | `sharp` | `MMPC_RENDER_FILTER_2D`: how the 2D drawn one texel to one pixel (text, the HUD, movies) is enlarged (native renderer): sharp keeps each texel crisp; smooth blends between texels where the PS2 does (its text and pictures); ps2 shows the PS2's own 640x448 picture of it, enlarged |
| `widescreen` | `off`, `on` (16:9), `16:9`, `21:9`, any `W:H` | `off` | `MMPC_WIDESCREEN`: the city's view opened wider at the same height, the HUD at its proportions (native renderer; [details](RENDERER.md#widescreen-n6)) |
| `view_distance` | `off`, `1.5`, `2`, `3`, `4` (`max`) | `off` | `MMPC_VIEW_DISTANCE`: the city drawn that many times as far, with the fog moved out as far; the town's logic stays the PS2's (native renderer; [details](RENDERER.md#view-distance-and-the-extras-pass-n6)) |
| `frame_rate` | `auto`, `60`, a number up to `300` | `auto` | `MMPC_FRAME_RATE`: pictures a second. Above 60 the camera, the people, the cars, the water, the rain and the snow move smoothly between the game's frames, and mouse look follows the mouse in every picture; the game keeps its speed. `auto` goes by the monitor: just under its rate when it has adaptive sync (141 at 144 Hz), a little above when not (150). A monitor of up to about 70 Hz gets the game's own frames (native renderer; [details](RENDERER.md#any-frame-rate)). `high_refresh`, the older setting, counts as `auto` |
| `fullscreen` | `on`, `off` | `off` | `PS2X_FULLSCREEN`: borderless fullscreen; F11 switches while playing |
| `window_size` | `WxH` | 640x448 | `PS2X_WINDOW_SIZE` |
| `window_position` | `X,Y` | centred | `PS2X_WINDOW_POS` |
| `gpu` | `auto`, `d3d12`, `vulkan` | `auto` | `PS2X_GPU`: the graphics API under SDL3 |
| `geometry` | `auto`, `gpu fast`, `gpu compatible`, `cpu` | `auto` | `MMPC_RENDER_GEOMETRY` (`auto`, `fast`, `compatible`, `cpu`): where the native renderer works out the vertices of the models and the terrain; the picture is the same bit for bit ([details](RENDERER.md#geometry-on-the-gpu-gg)). auto takes the first of the three that gives the CPU's results on a check at the start |
| `vsync` | `on`, `off` | `off` | `PS2X_VSYNC`: wait for the monitor's refresh when showing a frame (no tearing in exclusive fullscreen; windowed, the desktop already prevents it); it adds up to a refresh of delay |
| `game_rate` | `ps2`, `host`, a number | `ps2` | `PS2X_VSYNC_HZ`: the game's vertical blank; `host` runs it at the monitor's rate when that is within 58 to 62 Hz (60.00 instead of 59.94, so no frame is shown twice every few seconds) |
| `sound` | `on`, `off` | `on` | `PS2X_SPU2=0` when off |
| `skip_movies` | `on`, `off` | `off` | `MMPC_SKIP_MOVIES`: skip the opening movies |
| `save_folder` | a folder | `original/mc0` | `MMPC_CARD_DIR`: the memory card folder, one folder a save (relative to the settings file); `play` and the launcher back it up before a session |
| `mouse_look` | `hold`, `always`, `off` | `hold` | `MMPC_MOUSE_LOOK`: in the city the mouse looks around: sideways turns the player and the camera behind them, up and down swing the camera over them, the wheel steps the zoom; `hold` while the right button is held, `always` whenever the window has the focus |
| `mouse_sensitivity` | a number | `1` | `MMPC_MOUSE_SENSITIVITY`: at 1 about 2,500 pixels make a full turn |
| `mouse_invert` | `on`, `off` | `off` | `MMPC_MOUSE_INVERT`: mouse up lowers the view |
| `cross`, `circle`, `square`, `triangle`, `l1`, `r1`, `l2`, `r2`, `start`, `select`, `l3`, `r3`, `up`, `down`, `left`, `right` | key names, several with commas | see below | `PS2X_KEYS`: the keyboard keys for that PS2 button (Windows). Names: `A` to `Z`, `0` to `9`, `F1` to `F12`, `Up`, `Down`, `Left`, `Right`, `Space`, `Enter`, `Escape`, `Tab`, `Backspace`, `Shift`, `LShift`, `RShift`, `Ctrl`, `LCtrl`, `RCtrl`, `Alt`, `LAlt`, `RAlt`, `Num0` to `Num9`, `Insert`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`. A button left out keeps its keys; `none` leaves it with none |
| `pad_` + a PS2 button name | controller button places, several with commas | see below | `PS2X_PAD_BUTTONS`: the controller buttons for that PS2 button, by place: `south`, `east`, `west`, `north` (Xbox A, B, X, Y; PlayStation Cross, Circle, Square, Triangle), `up`, `down`, `left`, `right`, `l1`, `r1`, `l2`, `r2`, `start`, `back`, `l3`, `r3`; for example `pad_cross = east` and `pad_circle = south` for a Nintendo-style layout. A button left out keeps its default |
| any `PS2X_...` or `MMPC_...` name | its value | | that switch as it is (for the developer switches) |

Controls by default: Cross `X` and `Space`, Circle `C` and `Escape`, Square `Z` and `Num0`, Triangle `V` and `Num1`, L1 `Q`,
R1 `E`, L2 `LShift`, R2 `RShift`, Start `Enter`, Select `Tab`, the directions the arrow keys and `W` `A` `S` `D`; on a
controller south Cross, east Circle, west Square, north Triangle, the shoulders L1 and R1, the triggers L2 and R2, Start,
Back Select and the stick clicks L3 and R3.

Controllers (`patches/0174`): Xbox, PlayStation 3 to 5, Switch, Steam, 8BitDo and other common ones work as they are, over
USB or Bluetooth, and can be plugged in and out while playing. With several connected, the one last touched plays. Others
are recognised by their layout, from SDL's list and the community's
[SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB), which the build puts beside the game as
`gamecontrollerdb.txt`. A gamepad neither list has gets the usual layout; if its buttons come out in the wrong places,
rebind them, or put a `gamecontrollerdb.txt` with a line for it beside `settings.ini`. Flight sticks and wheels are left
alone. The original game does not use the controller's vibration. `PS2X_PAD_LOG = 1` writes each controller found, and
every button as the game sees it, to the log.

Where the file is read from: the file named by `MMPC_SETTINGS` (`play` sets it to the repository's `settings.ini`), or
else `settings.ini` beside the executable. `MMPC_SETTINGS=none` reads no file; the test commands of `tools/pipeline.py`
(`run`, `capture`, `difftest`, the VU1 tests) set that, so a capture or a comparison never depends on someone's settings;
those runs also keep the emulated renderer unless they set `MMPC_RENDERER`. Without a file (and without the switch in
the environment) the game starts with the defaults above: the native renderer at the window's scale, 4:3, in a window.
`renderer = emulated` (or `MMPC_RENDERER=emulated`) brings back the PS2's graphics chip, as the original draws.

## If the game crashes

It writes a report, `logs/crash-<date-time>.txt` (the launcher then has a button that opens the folder): what happened, where in
the program, the Windows version, the processor, the graphics card and the settings. It names no folders and holds nothing of the
game, and nothing is sent anywhere. To report a crash, attach that file to an issue. A small debug dump lies beside it (`.dmp`,
the threads' stacks); the ten newest reports are kept.

`python tools/crash_lookup.py <report>` names the functions and source lines behind a report's addresses, with the very build that
crashed: the play build in `build/play`, or a release's program kept by `pipeline.py package --version` in `dist/symbols/`.
`MMPC_CRASH_DIR` names another folder, and `MMPC_CRASH_TEST=<game, render or window>:<read, throw, abort or stack>` crashes on
purpose, to test it (`src/overrides/crash_report.cpp`; Windows only).
