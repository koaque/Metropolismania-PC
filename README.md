# Metropolismania PC

**Metropolismania PC** is a work-in-progress, open-source native PC port of **Metropolismania** (街ingメーカー, *Machi-ing Maker*), the PlayStation 2 city builder by Indi (2001). All 1,481 of the game's functions have been rewritten as readable C++ source, and the rewritten functions are checked against the original by differential tests.

[日本語版はこの下にあります](#日本語) (Japanese version below; a summary, FAQ and keywords in both languages are at the very end)

> [!IMPORTANT]
> This repository contains **no game files**: no disc image, executable, IOP modules, movies, textures or BIOS, and none of the code generated from them. You need **your own copy** of Metropolismania for the PS2 (USA, SLUS-20377).

> [!WARNING]
> Experimental. Test runs reach every stage and the ending, but nobody has played the port through by hand yet. A Windows build is on the [Releases](https://github.com/koaque/Metropolismania-PC/releases) page; it needs your own disc image, which its launcher copies the game's files from on first start. See [docs/STATUS.md](docs/STATUS.md).

## The game

Metropolismania (街ingメーカー, *Machi-ing Maker*, in Japan) was made by Indi and published by Media Factory in Japan (2001) and by Natsume in North America and Europe (2002). It is a city builder played on foot. You are the town planner: you walk the streets, put up homes, shops and offices, and then have to talk people into actually living and working in them. A town only grows if its residents are happy.

Taking the game apart shows how much simulation sits under that small premise:

- **Families, not population numbers.** Every resident belongs to a family from `FAMILY.BIN`, with a home building, members, jobs and a daily schedule. Each family has a friendship meter (0 to 120); close friends get listed in your Town's Pages, where you can phone them, and they can introduce other families or agree to favours.
- **Buildings with opinions.** Businesses raise claims when their needs go unmet, and a claim meter keeps rising until the problem is fixed.
- **A calendar and a mood.** Each in-game day is a month, with weather, holiday months and a town approval rating from -99 to 120. At 118 and up the town counts as popular and families start calling to ask about moving in.
- **96 kinds of events.** Paydays and farewell parties, but also a thief, a forgetful granny, missing children, a crazy cult, a caveman and an alien, each with its own handlers.
- **Talking is the core.** Visiting a building or stopping someone in the street opens a talk view, and conversations run on the game's own little script language stored in `WORDS*.BIN`.
- **Mission goals per town.** Each stage sets a population target and a theme share (high-class, business, leisure, fishing, farming or industrial).

The full picture, subsystem by subsystem, is in [docs/map](docs/map/README.md). Disc layout, data formats and what the story events are about are in [docs/GAME_NOTES.md](docs/GAME_NOTES.md).

## The goal

It already runs well in PCSX2, so this project is not about making the game playable. It is about understanding it completely and giving it a native, readable codebase that can be fixed, modded and extended: widescreen, higher resolutions and other platforms without an emulator.

The approach is the one OpenRCT2 used for RollerCoaster Tycoon 2: keep the game running at every step and replace its code piece by piece.

1. **Map everything.** Every function in the game is named, classified by subsystem and given a full C prototype (`config/signatures.txt`), with its structs in `config/types/`. This step is done for all 1,481 game functions.
2. **Rewrite by hand.** [src/port](src/port/README.md) holds the game's code as readable C++, organised by subsystem (city, families, events, talks, the WORDS script, saves, sound, UI). Each rewritten function takes over from the original at its address. All 1,481 are done, and the game can be built from them alone.
3. **Prove it matches.** Every rewritten function is checked against the original by differential tests: calls recorded from a running game are replayed through both versions, and memory, registers and results must come out identical before the function counts as done.
4. **Understand it.** With every function rewritten, the code is gone over again to give it the names a real source tree would have: struct fields and typed tables instead of raw memory offsets (about 2,700 such lines when this pass began, a few dozen now: packet words, string bytes and SDK structures), the game's global variables, tables and strings by name instead of raw addresses, real names for placeholder functions and structs, pointers instead of plain numbers in the function signatures, names for the numbers the game's data and state are written in (flag bits, building types, schedules, menu states), each class in one file, the characters and steps of the story events as the game's own talk scripts tell them ([docs/GAME_NOTES.md](docs/GAME_NOTES.md)), and a map of how the city is drawn, down to each VU1 microcode program ([docs/RENDER_PIPELINE.md](docs/RENDER_PIPELINE.md)). The native renderer that replaces the emulated graphics hardware is built on it ([docs/RENDERER.md](docs/RENDERER.md)).

Progress per subsystem is tracked in [docs/PORT_STATUS.md](docs/PORT_STATUS.md). As far as we could find, this is the first decompilation or recompilation project for the game ([research notes](docs/RESEARCH.md)).

## Status

| Area | State |
|---|---|
| Boot, logos, title screen, memory card check | Works |
| Input | Works (keyboard, mouse, controllers, scripted) |
| The city | Works: with the native renderer (the default) 60 frames a second, every frame drawn. With the emulated PS2 graphics chip (`renderer = emulated`: CPU rendering, compiled VU1 programs, see docs/VU1_PROGRAMS.md) about 43 fps on average in the heavy views of the explore autoplay (lowest about 34) and 60 on the title and in menus; frame skip keeps the game close to its speed there, 50 to 58 game frames a second, with the frames that cannot be drawn in time left undrawn (`PS2X_FRAMESKIP=0` turns it off) |
| Movies, music, sound effects | Play, through a new SPU2 emulation (with reverb); a movie watched to its end hands over to the game (it froze there until 2026-11-12) |
| Saves | Memory card check passes; loading a save from a PCSX2 memory card works |
| Stages and the ending | Reached in test runs: the mission bot goes from a new game through all 25 stages and the ending, ending each stage with the game's own developer combination, and the readable port starts every stage at the same frame as the original code, with the same game state ([details](src/port/README.md#the-whole-game-the-mission-bot-and-lockstep-runs)). Not yet played through by hand |
| Mapping (names, types, prototypes) | Done for every game function |
| Readable source port | Done: all 1,481 of the game's functions rewritten, 1,476 of them verified against the original (99.7%); the movie decoder's four thread functions are checked picture by picture in live runs instead, and the opening movie's entry cannot be reached in play ([details](docs/PORT_STATUS.md)). `pipeline.py build --play` builds the game from this port alone, with none of the recompiled code, and it plays the same as the full build |
| Reverse-engineering pass | Done: struct fields by name (raw memory offsets down from about 2,700 lines to a few dozen: packet words, string bytes and SDK structures; the fields still unnamed are ones the game only copies or clears), global variables, tables and strings by name, placeholder names replaced, pointers typed in the signatures, the story events' characters and steps named from the game's own talk scripts, flag bits, types, schedules and states named in `src/port/game_constants.h`, each class in one file, the city's render pipeline mapped down to each of its 13 VU1 programs ([details](docs/RENDER_PIPELINE.md)) |
| Platform layer (SDK and C runtime) | Done for everything the port uses: 120 of the 768 SDK functions rewritten as plain C++ in `src/port/platform/`; 88 verified by replay, 25 numeric ones (soft float, libm) by random-input comparison, 7 not yet shown. No recompiled SDK function is reachable from the ported code, and the explore and new-game runs enter none ([details](docs/PLATFORM_FINDINGS.md)) |
| VU1 microcode | The city's programs run natively, checked against the interpreter ([details](docs/VU1_PROGRAMS.md)) |
| Sound driver (IOP) | All six sound modules run as readable C++ in `src/port/iop/`: the game's own driver (YYSOUND, 114 functions) and the five Sony modules under it (the SPU2 library and its remote calls, the MIDI sequencer, the sound effect input and the synthesizer), every function checked call by call against the original, with a test song and bank for the paths the game's own songs and banks never take (0 differences, bar a few uninitialized stack bytes that the details list). The play build runs the IOP without its processor: no instruction of your disc's IOP modules runs, and the pad and memory card modules, which nothing talks to, are never started. The full build keeps the processor as the reference, and runs the remaining modules as C++ translated ahead of time from your disc ([details](docs/IOP.md), [sound](docs/IOP_SOUND.md)) |
| Native renderer | Done, and the default (`renderer = emulated` in settings.ini, or `MMPC_RENDERER=emulated`, brings back the emulated PS2 graphics chip): the whole picture drawn natively at any multiple of 640x448 (by default the largest that fits the window) as one progressive picture per frame, so without fields or interlace jitter. All 13 of the game's VU1 programs run as native code that matches the original programs' output on the captured runs, and the emulated graphics hardware is skipped: the explore autoplay holds 60 frames a second with every frame drawn (the emulated picture draws about 15 to 25), and the game state stays byte for byte the same. Models and terrain are worked out on the graphics card, bit for bit as the processor would (`geometry` in the settings). Frames are paced evenly for variable refresh displays, textures get up to 16x anisotropic filtering (the PS2 had no mipmaps, so its distant ground shimmers), text and the HUD can be enlarged sharp, smooth or as the PS2 drew them, and `pipeline.py play` starts the game with it ([details](docs/RENDERER.md), [settings](docs/SETTINGS.md)) |
| Widescreen | Opt-in with the native renderer (`widescreen = 16:9` in settings.ini, or `21:9` and so on): the city's view opens wider at the same height, and the HUD keeps its proportions, while the town runs exactly as at 4:3; checked against 4:3 across the city, menus, night, rain and scene changes ([details](docs/RENDERER.md#widescreen-n6)) |
| View distance | Opt-in with the native renderer (`view_distance = 2` in settings.ini): the city drawn farther than the PS2 draws it, with the fog moved out as far. What the longer view adds is drawn with the game's own drawing code and then undone, so the town runs exactly as on the PS2: its memory stays the same, byte for byte, with the setting on and off ([details](docs/RENDERER.md#view-distance-and-the-extras-pass-n6)) |
| Any frame rate | On by default with the native renderer (`frame_rate` in settings.ini: `auto`, `60` for the game's own frames, or a number up to 300): the camera, the people, the cars, the water, the rain and the snow move smoothly between the game's frames, while the game itself keeps the PS2's 59.94 Hz. `auto` finds out whether the monitor has adaptive sync (FreeSync, G-Sync) and stays just under its rate, 141 on a 144 Hz monitor ([details](docs/RENDERER.md#any-frame-rate)) |
| Mouse, keyboard and controllers | Mouse look in the city (`mouse_look` in settings.ini; by default while the right button is held): sideways turns the player and the camera behind them, up and down swing the camera over the player, the wheel zooms. The view follows the mouse in every picture, not only in the game's 60 frames. With the mouse still, the game runs exactly as without it. Xbox, PlayStation, Switch and other controllers work as they are and can be plugged in while playing; keys and controller buttons can be rebound for every PS2 button ([details](docs/SETTINGS.md)) |
| Launcher | An optional window (`launcher.exe`, built beside the game) that edits settings.ini, binds keys and controller buttons by pressing them, and starts the game; it also sets the game up from the player's own disc image, and `save_folder` puts the memory card folder anywhere ([details](docs/SETTINGS.md)) |
| Linux | The play build compiles with gcc and with clang, checked by the CI on every push ([docs/BUILDING.md](docs/BUILDING.md)); not played on Linux yet |

## How it works

The starting point is a static recompilation made with [PS2Recomp](https://github.com/ran-j/PS2Recomp): the game's MIPS R5900 code is translated to C++ from your disc and linked against PS2Recomp's runtime, which provides memory, the kernel, graphics, VU1, DMA and an IOP that runs the game's original IOP modules (sound, pad, memory card). That machine-translated code was the scaffolding that kept the game running while the readable port in `src/port/` replaced it function by function. Every function of the game is replaced now: the play build leaves the translated code out altogether, and the full build keeps it only as the reference the differential tests compare against.

- `tools/extract_disc.py` reads the files straight from your BIN/CUE or ISO.
- Ghidra (with the Emotion Engine extension) finds the functions in the stripped executable and applies the names, types and prototypes from `config/`.
- Game-specific fixes live in `config/` and `src/overrides/`; changes to PS2Recomp itself live in `patches/`.

## Documentation

- [docs/STATUS.md](docs/STATUS.md): what works, milestone by milestone, with dates.
- [docs/map](docs/map/README.md): every subsystem and every function, with notes.
- [docs/GAME_NOTES.md](docs/GAME_NOTES.md): the disc, the data files and their formats, and the stories behind the events.
- [docs/RENDER_PIPELINE.md](docs/RENDER_PIPELINE.md): how the city is drawn, from the game's draw calls down to each VU1 microcode program.
- [docs/RENDERER.md](docs/RENDERER.md): the native renderer built on that map (design, widescreen, view distance, high refresh, graphics API).
- [docs/SETTINGS.md](docs/SETTINGS.md): the settings file `pipeline.py play` reads (renderer, resolution, widescreen, fullscreen, sound, controls) and the launcher that edits it.
- [docs/VU1_PROGRAMS.md](docs/VU1_PROGRAMS.md): the VU1 programs run natively and compiled to C++.
- [docs/IOP.md](docs/IOP.md) and [docs/IOP_SOUND.md](docs/IOP_SOUND.md): the sound driver, the IOP modules and their readable versions.
- [docs/PLATFORM_FINDINGS.md](docs/PLATFORM_FINDINGS.md): what rewriting the SDK layer found out about the runtime and the recompiler.
- [docs/PORT_STATUS.md](docs/PORT_STATUS.md): progress per subsystem.
- [docs/RESEARCH.md](docs/RESEARCH.md): background research and prior work on the game.
- [docs/BUILDING.md](docs/BUILDING.md): building on Linux.
- [src/port/README.md](src/port/README.md): how the readable port and its tests work.

## Download (Windows)

The [Releases](https://github.com/koaque/Metropolismania-PC/releases) page has a build that runs without the build tools. Unzip it somewhere you can write to (not Program Files), start `Metropolismania PC.exe` and choose your own disc image (a .cue with its .bin, or an .iso); the launcher copies the game's files from it once, then Launch starts the game. It needs Windows 10 (version 1903) or later, a 64-bit processor with AVX2 and a graphics card with Direct3D 12 or Vulkan. No game files are included. If the game crashes, it leaves a report in its `logs` folder (`crash-<date-time>.txt`); please attach that to an [issue](https://github.com/koaque/Metropolismania-PC/issues).

## Requirements (Windows; for Linux see [docs/BUILDING.md](docs/BUILDING.md))

- Your own Metropolismania disc dump (USA, SLUS-20377, disc VER 1.02), as BIN/CUE or ISO.
- Visual Studio 2022 with the C++ x64 workload (MSVC, CMake and Ninja come with it).
- CMake 3.21 or newer, Python 3.11 or newer, Git.
- Only to re-analyse the executable (`analyze`, `pointers`, `map`; every build uses the analysis kept in `config/`): Ghidra 12.1.4 with JDK 21, plus the [ghidra-emotionengine-reloaded](https://github.com/chaoticgd/ghidra-emotionengine-reloaded) extension (v2.1.38, Ghidra 12.1.4 build).

## Building

```sh
git clone --recurse-submodules https://github.com/koaque/Metropolismania-PC.git
cd Metropolismania-PC
```

### To play

The play build is the game from the readable port alone, with none of the recompiled code, and needs no Ghidra:

```sh
python tools/pipeline.py doctor                          # checks the prerequisites and says what is missing
python tools/pipeline.py bootstrap                       # pinned PS2Recomp + patches/ -> work/PS2Recomp
python tools/pipeline.py extract path/to/your/game.cue   # your disc -> original/ (stops unless it is SLUS-20377 v1.02)
python tools/pipeline.py stage --play-only               # src/port + src/overrides -> the play runner
python tools/pipeline.py build --play                    # build/play: the game and its launcher
python tools/pipeline.py play                            # play, with the settings in settings.ini
```

For a build to hand to others, stage with `stage --play-only --release` (it leaves out the VU1 programs compiled from your
disc) and build again; `python tools/pipeline.py package --zip` then makes a folder that runs on a PC without the build tools (`dist/`): the game,
its launcher as `Metropolismania PC.exe`, the libraries and their licences, and no game files. On first start the launcher
asks for the player's own disc image (.cue, .bin or .iso) and copies the game's files from it.

### To work on the port

The full build (the recompiled code beside the port, and the tests that compare the two) needs no Ghidra either. To re-analyse the executable, tell the pipeline where Ghidra lives by creating `work/local.json`:

```json
{ "ghidra_install_dir": "C:/path/to/ghidra_12.1.4_PUBLIC" }
```

Then run the steps one by one, or bootstrap to build in one go with `python tools/pipeline.py all path/to/your/game.cue` (without Ghidra it leaves out `symbols`, `analyze` and `pointers`):

```sh
python tools/pipeline.py doctor             # checks the prerequisites and says what is missing
python tools/pipeline.py bootstrap          # pinned PS2Recomp + patches/ -> work/PS2Recomp
python tools/pipeline.py tools              # build ps2_analyzer and ps2_recomp
python tools/pipeline.py extract path/to/your/game.cue   # -> original/ (stops unless the disc is SLUS-20377 v1.02)
python tools/pipeline.py symbols            # SDK names from PS2Recomp's signature scan -> config/symbols.csv
python tools/pipeline.py analyze            # Ghidra headless -> config/funcmap.csv
python tools/pipeline.py pointers           # functions reached only through pointers, re-analyzed until stable
python tools/pipeline.py recompile          # -> generated/
python tools/pipeline.py iop-aot            # the IOP sound and memory card modules -> C++ in work/iop_aot/
python tools/pipeline.py stage              # generated code + overrides + src/port + work/iop_aot -> runtime tree
python tools/pipeline.py build              # ps2EntryRunner
python tools/pipeline.py build --play       # the same game from the readable port alone (build/play; run --play)
python tools/pipeline.py run                # timed run, log in logs/
python tools/pipeline.py play               # play, with the settings in settings.ini
```

`play` starts the game with no time limit (the play build when only that one is built), set up by `settings.ini` in the repository, which the first `play` writes with the defaults: the native renderer, the resolution from the window, 4:3. The file holds the display, widescreen, fullscreen, sound and movie options, one `key = value` a line ([docs/SETTINGS.md](docs/SETTINGS.md)).

To copy your saves over from PCSX2: `python tools/mc_extract.py path/to/Mcd001.ps2`. The port's own tests (`capture`, `difftest`) are described in [src/port/README.md](src/port/README.md).

Saves are kept in `original/mc0`, one folder a save as on a memory card. `play` copies that folder to `original/mc0-backups/<date-time>/` before it starts (the newest ten are kept), and test runs (`run`, `capture`, `difftest`) work on a copy in `work/cards/`, so they never change a save. Each play session's log is `logs/play-<date-time>.log`. To report a bug, [open an issue](https://github.com/koaque/Metropolismania-PC/issues/new?template=bug_report.yml) and attach that log; never attach files from the disc.

The city's VU1 programs run faster as compiled C++, which is made from your disc's microcode and so is not in the repository. After a first build, with a save copied over, `python tools/pipeline.py vu1-capture` records the programs a city run uses, `vu1-emit` writes them as C++ into `work/vu1_aot/gen/`, and `stage` and `build` build them in ([docs/VU1_PROGRAMS.md](docs/VU1_PROGRAMS.md)). Without them the same programs run in the slower executor.

## Proposed patches

These are the changes the port was started to make possible, and most of them are in. Higher resolution and the display options come with the native renderer (the default); widescreen, view distance and high refresh are settings; mouse look, rebinding and the launcher are done too. The Linux build compiles but has not been played yet.

- **Widescreen.** True 16:9 and wider, with the field of view and the HUD corrected. Done (opt-in): with the native renderer, `widescreen = 16:9` in settings.ini (or any `W:H`) opens the city's view wider at the same height and keeps the HUD at its proportions ([docs/RENDERER.md](docs/RENDERER.md#widescreen-n6)).
- **View distance.** The city drawn farther than the PS2 could, with the game's logic unchanged. Done (opt-in): with the native renderer, `view_distance = 2` in settings.ini ([docs/RENDERER.md](docs/RENDERER.md#view-distance-and-the-extras-pass-n6)).
- **High refresh rates.** The game logic steps once per frame at the PS2's field rate (59.94 Hz), so it must stay at that rate to keep its speed; the pictures between its frames are drawn without changing the logic. Done: `frame_rate` with the native renderer shows up to 300 pictures a second, with adaptive sync where the monitor has it ([docs/RENDERER.md](docs/RENDERER.md#any-frame-rate)).
- **Higher resolution.** Render the city at a multiple of the PS2's 640x448 instead of the fixed output size. Done: the native renderer (the default) draws the whole picture at any multiple, 4K and above, with optional MSAA ([docs/RENDERER.md](docs/RENDERER.md)).
- **Native PC controls.** Keyboard and mouse, any gamepad, and rebinding, instead of a mapped PS2 pad. Rebinding done: the keys and the controller buttons for every PS2 button in settings.ini's `[controls]`, and the common controllers as they are, the rest by the community's layouts ([docs/SETTINGS.md](docs/SETTINGS.md)). Mouse look done: in the city the mouse turns the player and swings the camera, and the wheel zooms (`mouse_look`).
- **And more:** a Linux build (it compiles, [docs/BUILDING.md](docs/BUILDING.md); not played on Linux yet), and fixes for any rendering glitches still found. Saves are already a normal folder (one folder a save; `save_folder` in settings.ini puts it anywhere), and the display options (borderless fullscreen, window size, vsync, the graphics API) are in settings.ini already ([docs/SETTINGS.md](docs/SETTINGS.md)).

## Support the project

If this project is useful to you, you can support its development:

**[Donate with PayPal](https://www.paypal.com/ncp/payment/LV3M4HY3PJHU4)**

**Bitcoin**

```
3CUTagummxA2SMFrS2vxGKyLj4gtQ9mrbW
```

**Ethereum and any ERC-20 token**

```
0xabcdec4cf4c515e266876ae2e4323ff30bda36e9
```

## Credits

- [PS2Recomp](https://github.com/ran-j/PS2Recomp) by ran-j and contributors, the recompiler and runtime this project starts from.
- PS2Recomp pull requests carried in `patches/` on top of the pinned version: VU0/VU1, VIF and GIF fixes by @VariableDeclared, @yanm1103, @Fiztba, @luisbraganca and @drakolordx7 (see each patch header).
- [psx-spx](https://psx-spx.consoledev.net/) (SPU voice pipeline, envelope and interpolation details) for the SPU2 emulation.
- [ghidra-emotionengine-reloaded](https://github.com/chaoticgd/ghidra-emotionengine-reloaded) by chaoticgd.
- [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) (zlib): the community's controller layouts, downloaded by the build.
- [SMAA](https://github.com/iryoku/smaa) by Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez (MIT): its reference shader and precomputed tables, in `src/render/`, for the `smaa` setting.
- [PCSX2](https://github.com/PCSX2/pcsx2), the reference for how the hardware behaves, and Arapapa's widescreen patch for the known FOV addresses.
- [rootlm/metropolismaniaresearch](https://github.com/rootlm/metropolismaniaresearch) for early notes on the texture format.
- [OpenRCT2](https://github.com/OpenRCT2/OpenRCT2), whose function-by-function approach this port follows.

## License and disclaimer

The code in this repository is licensed under the [GNU GPL v3](LICENSE), the same license as PS2Recomp, whose runtime it links against.

This is a fan preservation project. It is not affiliated with or endorsed by Indi, Media Factory, Natsume, D3 Publisher or Sony Interactive Entertainment. "PlayStation" and "PS2" are trademarks of Sony Interactive Entertainment. Metropolismania is the property of its respective owners. Do not ask for or share game files.

---

## 日本語

**Metropolismania PC** は、Indiが開発したPlayStation 2の街づくりゲーム **街ingメーカー**(英語版タイトル *Metropolismania*、2001年)を、PC上でネイティブに動かすためのオープンソースの移植プロジェクトです(開発中)。ゲームの1,481関数すべてを読みやすいC++のソースコードとして書き直し済みで、書き直した関数は差分テストで元のコードと照合しています。

> [!IMPORTANT]
> このリポジトリには**ゲームのファイルは一切含まれていません**。ディスクイメージ、実行ファイル、IOPモジュール、ムービー、テクスチャ、BIOS、およびそれらから生成されたコードも含みません。PS2版のMetropolismania(北米版、SLUS-20377)を**ご自身でお持ちである必要があります**。

> [!WARNING]
> 実験的なプロジェクトです。テスト実行では全ステージとエンディングまで到達していますが、手で最後まで遊んだ確認はまだありません。Windows版は[Releases](https://github.com/koaque/Metropolismania-PC/releases)ページにあります。ご自身のディスクイメージが必要で、初回起動時にランチャーがそこからゲームのファイルをコピーします。詳しくは [docs/STATUS.md](docs/STATUS.md) を参照してください。

### このゲームについて

街ingメーカー(英語名 Metropolismania)は、Indiが開発し、日本ではメディアファクトリーが2001年に、北米とヨーロッパではNatsumeが2002年に発売した、自分の足で歩いて遊ぶ街づくりゲームです。プレイヤーは街の都市計画者として通りを歩き、住宅、店、オフィスを建て、そこに実際に住んで働いてくれるよう人々を説得します。住民が幸せでなければ街は育ちません。

ゲームを解析すると、この小さな前提の下に多くのシミュレーションがあることが分かります。

- **人口の数ではなく家族。** 住民は `FAMILY.BIN` の家族に属し、家、メンバー、仕事、一日のスケジュールを持ちます。家族ごとに友好度(0〜120)があり、親しい家族はタウンページに載って電話をかけられ、他の家族を紹介したり頼みを聞いてくれたりします。
- **意見を持つ建物。** 店や会社は要望が満たされないとクレームを出し、解決するまでクレームのメーターは上がり続けます。
- **カレンダーと気分。** ゲーム内の一日が一か月で、天気、祝日の月、-99から120までの街の支持率があります。118以上で街は人気者となり、引っ越しの問い合わせの電話が来ます。
- **96種類のイベント。** 給料日や送別会のほか、泥棒、物忘れのおばあさん、迷子、怪しい教団、原始人、宇宙人など、それぞれ専用の処理があります。
- **会話がゲームの中心。** 建物を訪ねたり路上で人を呼び止めたりすると会話画面が開き、会話は `WORDS*.BIN` に格納されたゲーム独自の小さなスクリプト言語で動いています。
- **街ごとのミッション目標。** ステージごとに人口の目標と、テーマの比率(高級、ビジネス、レジャー、漁業、農業、工業)が決まっています。

全体像はサブシステムごとに [docs/map](docs/map/README.md) にまとめてあります。ディスク構成、データ形式、物語イベントの内容は [docs/GAME_NOTES.md](docs/GAME_NOTES.md) にあります。

### 目標

このゲームはPCSX2で既に問題なく動くので、このプロジェクトの目的はゲームを遊べるようにすることではありません。ゲームを完全に理解し、修正、改造、拡張できる、ネイティブで読みやすいコードベースを作ることです。ワイドスクリーン、高解像度、エミュレータなしでの他のプラットフォーム対応などを目指します。

方法はOpenRCT2がRollerCoaster Tycoon 2で使ったものと同じです。常にゲームを動かしたまま、コードを少しずつ置き換えていきます。

1. **すべてを把握する。** ゲームの全関数に名前を付け、サブシステムに分類し、完全なCのプロトタイプ(`config/signatures.txt`)を付けています。構造体は `config/types/` にあります。ゲームの1,481関数すべてについて完了しています。
2. **手で書き直す。** [src/port](src/port/README.md) にゲームのコードを、サブシステム(街、家族、イベント、会話、WORDSスクリプト、セーブ、サウンド、UI)ごとに読みやすいC++として置いています。書き直した関数は、元の関数のアドレスで元の関数に代わって動きます。1,481関数すべてが完了し、ゲームをこれだけでビルドできます。
3. **一致を証明する。** 書き直した関数はすべて、差分テストで元のものと照合されます。実行中のゲームから記録した呼び出しを両方のバージョンで再生し、メモリ、レジスタ、結果がすべて一致して初めて完了となります。
4. **理解する。** 全関数を書き直したうえで、コードをもう一度見直し、本物のソースコードにあるような名前を付けています。生のメモリオフセットの代わりに構造体のフィールド名と型付きのテーブル(この作業を始めた時点で約2,700行、現在は数十行。残りはパケットのワード、文字列のバイト、SDKの構造体です)、生のアドレスの代わりにゲームのグローバル変数、テーブル、文字列の名前、仮の名前だった関数や構造体の本当の名前、関数の引数と戻り値では単なる数値の代わりにポインタ型、ゲームのデータや状態に使われる数値の名前(フラグのビット、建物の種類、スケジュール、メニューの状態)、1クラス1ファイルの構成、ゲーム自身の会話スクリプトから読み取った物語イベントの登場人物と展開([docs/GAME_NOTES.md](docs/GAME_NOTES.md))、そして街がどのように描画されるかをVU1マイクロコードの各プログラムまで追った解析([docs/RENDER_PIPELINE.md](docs/RENDER_PIPELINE.md))です。エミュレートしているグラフィックハードウェアを置き換えるネイティブのレンダラーは、この上に作られています([docs/RENDERER.md](docs/RENDERER.md))。

サブシステムごとの進捗は [docs/PORT_STATUS.md](docs/PORT_STATUS.md) にあります。調べた限り、このゲームの逆コンパイルまたは再コンパイルのプロジェクトはこれが最初です([調査メモ](docs/RESEARCH.md))。

### 現状

| 項目 | 状態 |
|---|---|
| 起動、ロゴ、タイトル画面、メモリーカード確認 | 動作 |
| 入力 | 動作(キーボード、マウス、コントローラー、スクリプト) |
| 街 | 動作。ネイティブレンダラー(既定)では毎秒60フレームをすべて描画します。エミュレートしたPS2のグラフィックチップ(`renderer = emulated`、コンパイルしたVU1プログラムによるCPU描画)では、探索の自動操作の重い場面で平均約43 fps(最低約34 fps)、タイトルとメニューでは60 fps。フレームスキップにより、重い場面でもゲームは毎秒50〜58フレーム進み、本来の速度に近づきます(間に合わないフレームは描画を省きます。`PS2X_FRAMESKIP=0`で無効) |
| ムービー、音楽、効果音 | 再生可能(新しく作ったSPU2エミュレーションによる、リバーブ付き)。ムービーを最後まで見るとゲームが続きます(2026-11-12まではそこで止まっていました) |
| セーブ | メモリーカードの確認は通過。PCSX2のメモリーカードからのロードは動作 |
| ステージとエンディング | テスト実行で到達済み。ミッションボットが新規ゲームから全25ステージとエンディングまで進みます(各ステージはゲーム自身の開発用ボタン操作で終了)。読みやすい移植版は、すべてのステージを元のコードと同じフレームで、同じゲーム状態で始めます([詳細](src/port/README.md#the-whole-game-the-mission-bot-and-lockstep-runs))。手で最後まで遊んだ確認はまだです |
| マッピング(名前、型、プロトタイプ) | ゲームの全関数で完了 |
| 読みやすいソースへの移植 | 完了。1,481関数すべてを書き直し済み、うち1,476関数を元のコードとの照合で検証済み(99.7%)。ムービーデコーダーのスレッド関数4つは、代わりに実際の実行でデコードした全フレームを比較して確認しています。オープニングムービーの入口はプレイ中には到達できません([詳細](docs/PORT_STATUS.md))。`pipeline.py build --play` は再コンパイルしたコードを一切使わず、この移植だけでゲームをビルドします。完全なビルドと同じように動きます |
| リバースエンジニアリングの見直し | 完了。生のメモリオフセットを構造体のフィールド名に置き換え(約2,700行から数十行に。残りはパケットのワード、文字列のバイト、SDKの構造体です。名前のないフィールドは、ゲームがコピーまたは消去するだけのものです)、グローバル変数、テーブル、文字列にも名前を付け、仮の名前を本当の名前に変更、関数の引数と戻り値をポインタ型にし、物語イベントの登場人物と展開にもゲーム自身の会話スクリプトに基づく名前を付け、フラグのビット、種類、スケジュール、状態の数値にも `src/port/game_constants.h` で名前を付け、1クラスを1ファイルにまとめ、街の描画パイプラインを13個のVU1プログラムそれぞれまで解析済み([詳細](docs/RENDER_PIPELINE.md)) |
| プラットフォーム層(SDKとCランタイム) | 移植版が使う範囲は完了。768個のSDK関数のうち120個を `src/port/platform/` に素のC++で書き直し済み。88個はリプレイで、25個の数値関数(ソフトフロート、libm)はランダム入力との比較で検証済み、7個は未検証。移植済みコードから到達できる再コンパイル済みSDK関数はなく、探索と新規ゲームの実行でも再コンパイル済み関数は実行されません([詳細](docs/PLATFORM_FINDINGS.md)) |
| VU1マイクロコード | 街のプログラムはネイティブで動作し、インタプリタとの照合済み([詳細](docs/VU1_PROGRAMS.md)) |
| サウンドドライバ(IOP) | サウンド関連の6モジュールすべてを `src/port/iop/` の読みやすいC++で実行しています。ゲーム自身のドライバ(YYSOUND、114関数)と、その下で動くSony製の5モジュール(SPU2ライブラリとそのリモート呼び出し、MIDIシーケンサ、効果音入力、シンセサイザ)で、すべての関数を元のコードと呼び出しごとに照合しています。ゲームの曲と音色バンクでは通らない経路は、テスト用の曲とバンクで確認しています(差異は0件。初期化されていないスタックの数バイトを除く。詳細に記載)。プレイビルドはIOPをプロセッサなしで動かします。ディスクのIOPモジュールの命令は一切実行せず、何も通信しないパッドとメモリーカードのモジュールは起動しません。完全なビルドは参照としてプロセッサを残し、残りのモジュールをディスクから事前に変換したC++で実行します([詳細](docs/IOP.md)、[サウンド](docs/IOP_SOUND.md))|
| ネイティブレンダラー | 完了、既定で有効(settings.ini の `renderer = emulated` または `MMPC_RENDERER=emulated` で、エミュレートしたPS2のグラフィックチップに戻せます)。画面全体を640x448の任意の整数倍(既定はウィンドウに収まる最大の倍率)でネイティブに描画します。1フレームを1枚のプログレッシブ画像として描くので、フィールドもインターレースの揺れもありません。ゲームの13個のVU1プログラムはすべてネイティブコードで動き、記録した実行では元のプログラムと同じ出力になります。エミュレートしたグラフィックハードウェアは描画を省くので、探索の自動操作で毎秒60フレームをすべて描画します(エミュレートした画像では約15〜25)。ゲームの状態はバイト単位で同じままです。モデルと地形の計算はグラフィックカードで行い、結果はCPUで計算した場合とビット単位で同じです(設定の `geometry`)。可変リフレッシュレートのディスプレイ向けにフレームの間隔を均等にし、テクスチャには最大16倍の異方性フィルタリングをかけます(PS2版にはミップマップがなく、遠くの地面がちらつきます)。文字とHUDの拡大はシャープ、なめらか、PS2どおりから選べます。`pipeline.py play` でこのレンダラーを使って起動します([詳細](docs/RENDERER.md)、[設定](docs/SETTINGS.md)) |
| ワイドスクリーン | ネイティブレンダラーでオプトイン(settings.ini の `widescreen = 16:9`、`21:9` なども可)。街の視野を同じ高さのまま横に広げ、HUDは元の比率を保ちます。街の動きは4:3のときと同じです。街、メニュー、夜、雨、場面の切り替えで4:3と比べて確認済みです([詳細](docs/RENDERER.md#widescreen-n6)) |
| 描画距離 | ネイティブレンダラーでオプトイン(settings.ini の `view_distance = 2`)。街をPS2より遠くまで描画し、霧も同じだけ遠ざけます。増えた範囲はゲーム自身の描画コードで描いてから元に戻すので、街の動きはPS2とまったく同じです。設定のオンとオフでメモリはバイト単位で同じままです([詳細](docs/RENDERER.md#view-distance-and-the-extras-pass-n6)) |
| 任意のフレームレート | ネイティブレンダラーで既定で有効(settings.ini の `frame_rate`:`auto`、ゲーム本来のフレームだけの `60`、または300までの数値)。カメラ、人、車、水面、雨、雪がゲームのフレームの間もなめらかに動き、ゲーム自体はPS2の59.94 Hzのままです。`auto` はモニターが可変リフレッシュレート(FreeSync、G-Sync)に対応しているかを自動で調べ、リフレッシュレートのわずかに下(144 Hzなら141)に合わせます([詳細](docs/RENDERER.md#any-frame-rate)) |
| マウス、キーボード、コントローラー | 街でのマウスによる視点操作(settings.ini の `mouse_look`、既定では右ボタンを押している間)。左右でプレイヤーと後ろのカメラが向きを変え、上下でカメラがプレイヤーの上を回り、ホイールでズームします。視点はゲームの毎秒60フレームだけでなく、表示されるすべての画像でマウスに追従します。マウスを動かさなければ、ゲームはマウスなしのときとまったく同じに動きます。Xbox、PlayStation、Switchなどのコントローラーはそのまま使え、プレイ中の抜き差しもできます。PS2の各ボタンのキーとコントローラーのボタンは変更できます([詳細](docs/SETTINGS.md)) |
| ランチャー | 任意で使えるウィンドウ(ゲームと一緒にビルドされる `launcher.exe`)。settings.ini を編集し、キーやコントローラーのボタンを押して割り当て、ゲームを起動します。プレイヤー自身のディスクイメージからゲームを使える状態にもでき、`save_folder` でメモリーカードのフォルダを好きな場所に置けます([詳細](docs/SETTINGS.md)) |
| Linux | プレイビルドはgccとclangでコンパイルでき、プッシュのたびにCIで確認しています([docs/BUILDING.md](docs/BUILDING.md))。Linuxでのプレイはまだ確認していません |

### 仕組み

出発点は [PS2Recomp](https://github.com/ran-j/PS2Recomp) による静的再コンパイルです。ゲームのMIPS R5900コードをお持ちのディスクからC++に変換し、メモリ、カーネル、グラフィックス、VU1、DMA、そしてゲーム本来のIOPモジュール(サウンド、パッド、メモリーカード)を動かすIOPを提供するPS2Recompのランタイムとリンクします。この機械的に変換されたコードは、`src/port/` の読みやすい移植版が関数ごとに置き換えていく間、ゲームを動かし続けるための足場でした。今ではゲームの全関数が置き換わっています。プレイビルドは変換されたコードを一切含まず、完全なビルドは差分テストの比較対象としてだけ残しています。

- `tools/extract_disc.py` は、BIN/CUEまたはISOから直接ファイルを読み出します。
- 機能が削ぎ落とされた実行ファイルの関数は、Ghidra(Emotion Engine拡張付き)が見つけ、`config/` の名前、型、プロトタイプを適用します。
- ゲーム固有の修正は `config/` と `src/overrides/` に、PS2Recomp本体への変更は `patches/` にあります。

### ドキュメント

- [docs/STATUS.md](docs/STATUS.md): 何が動くか。マイルストーンごとに日付付きで(英語)。
- [docs/map](docs/map/README.md): すべてのサブシステムとすべての関数(説明付き)。
- [docs/GAME_NOTES.md](docs/GAME_NOTES.md): ディスク、データファイルとその形式、イベントの物語。
- [docs/RENDER_PIPELINE.md](docs/RENDER_PIPELINE.md): 街の描画の仕組み。ゲームの描画呼び出しからVU1マイクロコードの各プログラムまで。
- [docs/RENDERER.md](docs/RENDERER.md): その解析の上に作ったネイティブレンダラー(設計、ワイドスクリーン、描画距離、高リフレッシュレート、グラフィックスAPI)。
- [docs/SETTINGS.md](docs/SETTINGS.md): `pipeline.py play` が読む設定ファイル(レンダラー、解像度、ワイドスクリーン、フルスクリーン、サウンド、操作)と、それを編集するランチャー。
- [docs/VU1_PROGRAMS.md](docs/VU1_PROGRAMS.md): ネイティブで動かし、C++にコンパイルしたVU1プログラム。
- [docs/IOP.md](docs/IOP.md)、[docs/IOP_SOUND.md](docs/IOP_SOUND.md): サウンドドライバ、IOPモジュールと、その読みやすい版。
- [docs/PLATFORM_FINDINGS.md](docs/PLATFORM_FINDINGS.md): SDK層を書き直して分かった、ランタイムと再コンパイラの挙動。
- [docs/PORT_STATUS.md](docs/PORT_STATUS.md): サブシステムごとの進捗。
- [docs/RESEARCH.md](docs/RESEARCH.md): 事前調査とこのゲームに関する先行研究。
- [docs/BUILDING.md](docs/BUILDING.md): Linuxでのビルド方法(英語)。
- [src/port/README.md](src/port/README.md): 読みやすい移植版とそのテストの仕組み。

### ダウンロード(Windows)

[Releases](https://github.com/koaque/Metropolismania-PC/releases)ページに、ビルドツールなしで動く版があります。書き込みのできる場所(Program Files以外)に展開し、`Metropolismania PC.exe` を起動して、ご自身のディスクイメージ(.cueと.bin、または.iso)を選んでください。ランチャーが一度だけゲームのファイルをコピーし、Launchでゲームが始まります。Windows 10(バージョン1903)以降、AVX2対応の64ビットプロセッサ、Direct3D 12またはVulkan対応のグラフィックカードが必要です。ゲームのファイルは含まれていません。ゲームが異常終了すると、`logs`フォルダーに報告ファイル(`crash-<日時>.txt`)が残ります。[Issue](https://github.com/koaque/Metropolismania-PC/issues)に添付してお知らせください。

### 必要なもの(Windows。Linuxは [docs/BUILDING.md](docs/BUILDING.md))

- ご自身のMetropolismaniaのディスクダンプ(北米版、SLUS-20377、ディスクVER 1.02)。BIN/CUEまたはISO。
- C++ x64ワークロード入りのVisual Studio 2022(MSVC、CMake、Ninjaが付属)。
- CMake 3.21以降、Python 3.11以降、Git。
- 実行ファイルを再解析する場合のみ(`analyze`、`pointers`、`map`。どのビルドも `config/` にある解析結果を使います):Ghidra 12.1.4とJDK 21、および [ghidra-emotionengine-reloaded](https://github.com/chaoticgd/ghidra-emotionengine-reloaded) 拡張(v2.1.38、Ghidra 12.1.4用ビルド)。

### ビルド方法

```sh
git clone --recurse-submodules https://github.com/koaque/Metropolismania-PC.git
cd Metropolismania-PC
```

### 遊ぶには

プレイビルドは、読みやすい移植だけから作ったゲームです。再コンパイルしたコードを含まず、Ghidraも不要です。

```sh
python tools/pipeline.py doctor                          # checks the prerequisites and says what is missing
python tools/pipeline.py bootstrap                       # pinned PS2Recomp + patches/ -> work/PS2Recomp
python tools/pipeline.py extract path/to/your/game.cue   # your disc -> original/ (stops unless it is SLUS-20377 v1.02)
python tools/pipeline.py stage --play-only               # src/port + src/overrides -> the play runner
python tools/pipeline.py build --play                    # build/play: the game and its launcher
python tools/pipeline.py play                            # play, with the settings in settings.ini
```

他の人に渡すビルドは、`stage --play-only --release`(ディスクからコンパイルしたVU1プログラムを含めません)でステージしてビルドし直します。続けて `python tools/pipeline.py package --zip` を実行すると、ビルドツールのないPCでも動くフォルダ(`dist/`)ができます。ゲーム、`Metropolismania PC.exe` という名前のランチャー、ライブラリとそのライセンスが入り、ゲームのファイルは含みません。初回起動時にランチャーがプレイヤー自身のディスクイメージ(.cue、.bin、.iso)を求め、そこからゲームのファイルをコピーします。

### 移植版の開発には

完全なビルド(移植版と並ぶ再コンパイルしたコードと、両者を比べるテスト)にもGhidraは不要です。実行ファイルを再解析する場合は、Ghidraの場所を `work/local.json` に書いて知らせます。

```json
{ "ghidra_install_dir": "C:/path/to/ghidra_12.1.4_PUBLIC" }
```

続けて各ステップを実行します。`python tools/pipeline.py all path/to/your/game.cue` で bootstrap から build までを一括実行することもできます(Ghidraがない場合は `symbols`、`analyze`、`pointers` を省きます)。

```sh
python tools/pipeline.py doctor             # checks the prerequisites and says what is missing
python tools/pipeline.py bootstrap          # pinned PS2Recomp + patches/ -> work/PS2Recomp
python tools/pipeline.py tools              # build ps2_analyzer and ps2_recomp
python tools/pipeline.py extract path/to/your/game.cue   # -> original/ (stops unless the disc is SLUS-20377 v1.02)
python tools/pipeline.py symbols            # SDK names from PS2Recomp's signature scan -> config/symbols.csv
python tools/pipeline.py analyze            # Ghidra headless -> config/funcmap.csv
python tools/pipeline.py pointers           # functions reached only through pointers, re-analyzed until stable
python tools/pipeline.py recompile          # -> generated/
python tools/pipeline.py iop-aot            # the IOP sound and memory card modules -> C++ in work/iop_aot/
python tools/pipeline.py stage              # generated code + overrides + src/port + work/iop_aot -> runtime tree
python tools/pipeline.py build              # ps2EntryRunner
python tools/pipeline.py build --play       # 読みやすい移植だけで同じゲームをビルド(build/play、run --play で実行)
python tools/pipeline.py run                # timed run, log in logs/
python tools/pipeline.py play               # play, with the settings in settings.ini
```

`play` は時間制限なしでゲームを起動し(プレイビルドだけがビルドされている場合はそれを使います)、リポジトリの `settings.ini` の設定を使います。最初の `play` が既定値(ネイティブレンダラー、ウィンドウに合わせた解像度、4:3)でこのファイルを書き出します。画面、ワイドスクリーン、フルスクリーン、サウンド、ムービーの設定を1行に1つ `key = value` で書きます([docs/SETTINGS.md](docs/SETTINGS.md))。

PCSX2からセーブデータをコピーするには `python tools/mc_extract.py path/to/Mcd001.ps2` を使います。移植版のテスト(`capture`、`difftest`)は [src/port/README.md](src/port/README.md) に説明があります。

セーブデータは `original/mc0` に、メモリーカードと同じく1件ずつフォルダで保存されます。`play` は起動前にこのフォルダを `original/mc0-backups/<日時>/` にコピーし(新しい10件を保持)、テスト実行(`run`、`capture`、`difftest`)は `work/cards/` のコピーを使うため、セーブデータを書き換えることはありません。プレイごとのログは `logs/play-<日時>.log` です。不具合は[Issueのフォーム](https://github.com/koaque/Metropolismania-PC/issues/new?template=bug_report.yml)から、このログを添えて報告してください。ディスクのファイルは添付しないでください。

街のVU1プログラムは、C++にコンパイルしたものを使うと速く動きます。これはお持ちのディスクのマイクロコードから作るため、リポジトリには含まれていません。一度ビルドしてセーブデータをコピーした後、`python tools/pipeline.py vu1-capture` で街の実行に使われるプログラムを記録し、`vu1-emit` でそれをC++として `work/vu1_aot/gen/` に書き出し、`stage` と `build` で組み込みます([docs/VU1_PROGRAMS.md](docs/VU1_PROGRAMS.md))。これがない場合、同じプログラムはより遅い実行器で動きます。

### 構想中のパッチ

この移植は、これらの変更を可能にするために始めたもので、大半は実現済みです。高解像度と表示オプションはネイティブレンダラー(既定)で、ワイドスクリーン、描画距離、高リフレッシュレートは設定で使えます。マウス操作、ボタンの割り当て変更、ランチャーも実現済みです。Linux版はコンパイルできますが、プレイはまだ確認していません。

- **ワイドスクリーン。** 16:9以上の本物のワイドスクリーン。視野角とHUDも補正します。実現済み(オプトイン):ネイティブレンダラーで settings.ini の `widescreen = 16:9`(または任意の `W:H`)にすると、街の視野を同じ高さのまま横に広げ、HUDは元の比率を保ちます([docs/RENDERER.md](docs/RENDERER.md#widescreen-n6))。
- **描画距離。** PS2版より遠くまで街を描画します。ゲームのロジックは変わりません。実現済み(オプトイン):ネイティブレンダラーで settings.ini の `view_distance = 2`([docs/RENDERER.md](docs/RENDERER.md#view-distance-and-the-extras-pass-n6))。
- **高リフレッシュレート。** ゲームのロジックはPS2のフィールドレート(59.94 Hz)で1フレームごとに進むため、速度を保つにはこのレートのままにする必要があります。そこで、ロジックを変えずにフレームの間の画面を描きます。実現済み:ネイティブレンダラーの `frame_rate` で毎秒300枚まで表示でき、モニターが対応していれば可変リフレッシュレートも使います([docs/RENDERER.md](docs/RENDERER.md#any-frame-rate))。
- **高解像度。** 固定の出力サイズではなく、PS2の640x448の整数倍で街を描画します。実現済み:ネイティブレンダラー(既定)は画面全体を任意の整数倍(4K以上も可)で描画し、MSAAも使えます([docs/RENDERER.md](docs/RENDERER.md))。
- **PCネイティブの操作。** PS2パッドに割り当てる方式ではなく、キーボードとマウス、あらゆるゲームパッド、キー割り当ての変更に対応します。割り当ての変更は完了:settings.iniの `[controls]` でPS2の各ボタンのキーとコントローラーのボタンを変更でき、主なコントローラーはそのまま、その他はコミュニティの配置リストで使えます([docs/SETTINGS.md](docs/SETTINGS.md))。マウスによる視点操作も完了:街ではマウスでプレイヤーの向きとカメラを動かし、ホイールでズームします(`mouse_look`)。
- **その他:** Linux版(コンパイルは可能、[docs/BUILDING.md](docs/BUILDING.md)。Linuxでのプレイは未確認)と、まだ見つかる描画の不具合の修正。セーブは既に通常のフォルダです(セーブごとに1フォルダ。settings.ini の `save_folder` で好きな場所に置けます)。表示オプション(ボーダーレスのフルスクリーン、ウィンドウサイズ、垂直同期、グラフィックスAPI)は既に settings.ini にあります([docs/SETTINGS.md](docs/SETTINGS.md))。

### プロジェクトを支援する

このプロジェクトが役に立った場合は、開発を支援していただけます。

**[PayPalで寄付する](https://www.paypal.com/ncp/payment/LV3M4HY3PJHU4)**

**Bitcoin**

```
3CUTagummxA2SMFrS2vxGKyLj4gtQ9mrbW
```

**Ethereum と ERC-20 トークン全般**

```
0xabcdec4cf4c515e266876ae2e4323ff30bda36e9
```

### クレジット

- [PS2Recomp](https://github.com/ran-j/PS2Recomp)(ran-jと貢献者の皆さん)。このプロジェクトの出発点となった再コンパイラとランタイム。
- 固定したバージョンの上に `patches/` で取り込んでいるPS2Recompのプルリクエスト。@VariableDeclared、@yanm1103、@Fiztba、@luisbraganca、@drakolordx7 によるVU0/VU1、VIF、GIFの修正(各パッチのヘッダを参照)。
- [psx-spx](https://psx-spx.consoledev.net/)(SPUのボイスパイプライン、エンベロープ、補間の詳細)。SPU2エミュレーションに使用。
- [ghidra-emotionengine-reloaded](https://github.com/chaoticgd/ghidra-emotionengine-reloaded)(chaoticgd)。
- [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB)(zlib)。コミュニティによるコントローラーの配置リスト(ビルド時にダウンロード)。
- [SMAA](https://github.com/iryoku/smaa)(Jorge Jimenez、Jose I. Echevarria、Belen Masia、Fernando Navarro、Diego Gutierrez、MIT)。`smaa` 設定のための参照シェーダーと事前計算テーブル(`src/render/`)。
- [PCSX2](https://github.com/PCSX2/pcsx2)。ハードウェアの挙動の基準。また、既知の視野角アドレスについてはArapapaさんのワイドスクリーンパッチ。
- [rootlm/metropolismaniaresearch](https://github.com/rootlm/metropolismaniaresearch)。テクスチャ形式についての初期のメモ。
- [OpenRCT2](https://github.com/OpenRCT2/OpenRCT2)。この移植が従っている、関数ごとのアプローチの手本。

### ライセンスと免責事項

このリポジトリのコードは [GNU GPL v3](LICENSE) でライセンスされています。リンクしているランタイムのPS2Recompと同じライセンスです。

これはファンによる保存プロジェクトです。Indi、メディアファクトリー、Natsume、D3 Publisher、Sony Interactive Entertainmentとは提携しておらず、承認も受けていません。「PlayStation」と「PS2」はSony Interactive Entertainmentの商標です。Metropolismaniaはそれぞれの権利者の所有物です。ゲームファイルを求めたり共有したりしないでください。

---

## Summary, FAQ and search keywords

Last updated: 2026-12-21.

**At a glance**

- **What it is:** Metropolismania PC, an open-source native PC port (a source port) of the PlayStation 2 game Metropolismania, in progress. It is not an emulator: the game's own code runs on the PC as C++.
- **The game:** Metropolismania (Japanese title 街ingメーカー, *Machi-ing Maker*), a city-building game played on foot, developed by Indi. Published by Media Factory in Japan (27 September 2001) and by Natsume in North America (17 October 2002) and Europe (8 November 2002).
- **Supported version:** the USA disc only (SLUS-20377, disc VER 1.02). Every address in the project is specific to that build.
- **How:** a static recompilation made with PS2Recomp kept the game running while a hand-written, readable C++ port replaced it function by function. Differential tests check the rewritten functions against the original, and the build meant for playing is the port alone.
- **State:** boots, plays its movies, music and sound, loads saves and runs the city at 60 frames a second with its native renderer; all 1,481 game functions are rewritten and 1,476 of them verified. Every stage and the ending have been reached in test runs (with the game's own developer stage skip), running the same as the original code; nobody has played it through by hand yet.
- **Platform and license:** Windows (MSVC), with a ready-to-run build on the [Releases](https://github.com/koaque/Metropolismania-PC/releases) page; the play build also compiles on Linux (gcc, clang), not played there yet; GNU GPL v3. No game files are included: you need your own disc.

### What is Metropolismania?

Metropolismania is a 2001 PlayStation 2 city builder by Indi, released in Japan as 街ingメーカー (*Machi-ing Maker*). You play the town planner on foot: you put up homes, shops and offices, then talk families into moving in and working there, and the town grows only while its residents are happy.

### Can I play Metropolismania on PC?

Yes, with your own disc: download the Windows build from the [Releases](https://github.com/koaque/Metropolismania-PC/releases) page, or build the port from source. It runs natively on Windows at 60 frames a second, and test runs have reached all 25 stages and the ending. It is still experimental, though. Nobody has played it through by hand yet, so for a dependable playthrough the PCSX2 emulator, which runs the game well, is the safer choice for now.

### Is Metropolismania PC an emulator?

No. The game's own code has been rewritten by hand as readable C++ and runs directly on the PC; the build meant for playing contains none of the recompiled code. The picture is drawn by a native renderer instead of an emulated graphics chip (the emulated one can still be switched on for comparison). Some of the PS2 around the game is still emulated by the runtime underneath, such as the sound chip and the DMA controller.

### Does the repository contain the game, an ISO or a ROM?

No. It holds only the project's own code, configuration and documentation. You extract the files from your own disc with `tools/extract_disc.py`, and the code generated from them stays on your machine.

### Which versions of the game are supported?

Only the North American release, SLUS-20377, disc VER 1.02. The European release (SLES-51162) and the Japanese 街ingメーカー would each need their own map of addresses.

### Does it support Metropolismania 2?

No. Metropolismania 2 (*Machi-ing Maker 2: Zoku Boku no Machi Zukuri*, 2006 in Japan, 2007 in North America) is a different game with different code.

### How is it different from PCSX2?

PCSX2 emulates the whole console and runs the original disc. Metropolismania PC turns the game's own code into C++ source that can be read, fixed and changed, which is what widescreen, higher resolutions, high refresh rates, native controls and other platforms need.

### What is static recompilation?

Translating a program's machine code into source code for another platform ahead of time, instead of interpreting it while it runs. This project started from PS2Recomp, which translates PS2 (MIPS R5900) code into C++, and then rewrote the game's code by hand, function by function, as OpenRCT2 did for RollerCoaster Tycoon 2.

### Is there a widescreen or HD version?

Yes, in this port (a Windows build is on the [Releases](https://github.com/koaque/Metropolismania-PC/releases) page; it needs your own disc). Its native renderer, the default, draws the whole game at any multiple of 640x448 (4K and above), without interlacing, at a steady 59.94 frames a second. Widescreen (16:9 or wider, with the HUD kept at its proportions), a longer view distance and a higher frame rate (up to 300 pictures a second, with adaptive sync, FreeSync or G-Sync, where the monitor has it) are settings, and so are mouse look and the keys and controller buttons ([docs/SETTINGS.md](docs/SETTINGS.md), [docs/RENDERER.md](docs/RENDERER.md)). For PCSX2 there is a 16:9 patch for the game.

### Who made Metropolismania?

Indi developed it (Indi Software, as its title screen credits it). Media Factory published it in Japan and Natsume in North America and Europe. The sequel, Metropolismania 2, was published by D3 Publisher in Japan and by Natsume in North America and Europe.

**Keywords:** Metropolismania PC, Metropolismania PC port, Metropolismania for Windows, Metropolis Mania, Metropolismania PS2, Metropolismania decompilation, Metropolismania recompilation, Machi-ing Maker, 街ingメーカー, Natsume, Media Factory, Indi, PlayStation 2 city builder, PS2 city-building game, PS2 static recompilation, PS2Recomp, PS2 decompilation, PS2 source port, native PC port, SLUS-20377, reverse engineering, game preservation.

### 日本語: 概要、よくある質問、検索キーワード

**概要**

- **これは何か:** PlayStation 2のゲーム「街ingメーカー」(英語版 Metropolismania)をPCでネイティブに動かす、開発中のオープンソースの移植(ソースポート)です。エミュレータではなく、ゲーム自身のコードがC++としてPC上で動きます。
- **ゲーム:** 街ingメーカー(英語版 Metropolismania)。Indiが開発した、自分の足で歩いて遊ぶ街づくりゲームです。日本ではメディアファクトリーが2001年9月27日に、北米とヨーロッパではNatsumeが2002年(北米10月17日、ヨーロッパ11月8日)に発売しました。
- **対応バージョン:** 北米版のディスクのみ(SLUS-20377、ディスクVER 1.02)。プロジェクト内のアドレスはすべてこのビルド専用です。
- **方法:** PS2Recompによる静的再コンパイルでゲームを動かし続けながら、手で書いた読みやすいC++の移植で関数ごとに置き換えました。書き直した関数は差分テストで元のコードと照合し、遊ぶためのビルドはこの移植だけでできています。
- **現状:** 起動し、ムービー、音楽、効果音を再生し、セーブデータを読み込み、ネイティブレンダラーで街を毎秒60フレームで動かします。ゲームの1,481関数すべてを書き直し、うち1,476関数を検証済みです。テスト実行では(ゲーム自身の開発用ステージスキップを使って)すべてのステージとエンディングまで進み、元のコードと同じに動いています。手で最後まで遊んだ確認はまだです。
- **対応環境とライセンス:** Windows(MSVC)。すぐに動くWindows版を[Releases](https://github.com/koaque/Metropolismania-PC/releases)ページで配布しています。プレイビルドはLinux(gcc、clang)でもコンパイルできます(Linuxでのプレイは未確認)。GNU GPL v3。ゲームのファイルは含まれていません。ご自身のディスクが必要です。

#### 街ingメーカーとはどんなゲームですか?

Indiが開発し、2001年にPlayStation 2で発売された街づくりゲームで、英語版のタイトルはMetropolismaniaです。プレイヤーは街の都市計画者として街を歩き、住宅、店、オフィスを建て、家族を説得して住んだり働いたりしてもらいます。住民が幸せでなければ街は育ちません。

#### 街ingメーカーをPCで遊べますか?

はい。ご自身の北米版ディスクがあれば、[Releases](https://github.com/koaque/Metropolismania-PC/releases)ページのWindows版をダウンロードするか、ソースからビルドして遊べます。Windowsでネイティブに毎秒60フレームで動き、テスト実行では全25ステージとエンディングまで到達しています。ただし、まだ実験的な段階です。手で最後まで遊んだ確認はないため、安定して最後まで遊びたい場合は、今のところ問題なく動作するエミュレータのPCSX2が確実です。

#### エミュレータですか?

いいえ。ゲーム自身のコードを読みやすいC++として手で書き直してあり、PC上で直接動きます。遊ぶためのビルドには、再コンパイルしたコードは一切含まれません。画面はエミュレートしたグラフィックチップではなく、ネイティブレンダラーが描画します(比較用にエミュレート版へ切り替えることもできます)。サウンドチップやDMAコントローラーなど、ゲームの周りにあるPS2の機能の一部は、今も下のランタイムがエミュレートしています。

#### ゲーム本体、ISO、ROMは含まれていますか?

いいえ。含まれているのはプロジェクト自身のコード、設定、ドキュメントだけです。ファイルはご自身のディスクから `tools/extract_disc.py` で取り出し、そこから生成されたコードはお使いのPCの中だけに置かれます。

#### 日本版の街ingメーカーに対応していますか?

いいえ。対応しているのは北米版(SLUS-20377、ディスクVER 1.02)だけです。日本版とヨーロッパ版(SLES-51162)には、それぞれ専用のアドレスの対応表が必要です。

#### 街ingメーカー2に対応していますか?

いいえ。街ingメーカー2(英語版 Metropolismania 2)は、コードの異なる別のゲームです。

#### PCSX2との違いは?

PCSX2はゲーム機全体をエミュレートし、元のディスクをそのまま動かします。Metropolismania PCは、ゲーム自身のコードを、読んで直して変更できるC++のソースにします。ワイドスクリーン、高解像度、高リフレッシュレート、PC向けの操作、他のプラットフォームへの対応には、これが必要です。

#### 静的再コンパイルとは?

プログラムの機械語を、実行中に解釈するのではなく、事前に別のプラットフォーム向けのソースコードへ変換することです。このプロジェクトはPS2(MIPS R5900)のコードをC++に変換するPS2Recompから出発し、ゲームのコードを関数ごとに手で書き直しました。OpenRCT2がRollerCoaster Tycoon 2で行ったのと同じ方法です。

#### ワイドスクリーンやHD版はありますか?

はい。この移植で使えます(Windows版は[Releases](https://github.com/koaque/Metropolismania-PC/releases)ページにあります。ご自身のディスクが必要です)。既定のネイティブレンダラーは、ゲーム全体を640x448の任意の整数倍(4K以上も可)で、インターレースなしで、毎秒59.94フレームで安定して描画します。ワイドスクリーン(16:9以上、HUDは元の比率のまま)、PS2より遠くまでの描画、より高いフレームレート(毎秒300枚まで、対応モニターではFreeSyncやG-Syncの可変リフレッシュレートも利用)は設定で選べます。マウスによる視点操作、キーとコントローラーのボタンの割り当ても設定できます([docs/SETTINGS.md](docs/SETTINGS.md)、[docs/RENDERER.md](docs/RENDERER.md))。PCSX2にも、このゲーム用の16:9パッチがあります。

#### 誰が作ったゲームですか?

開発はIndi(タイトル画面の表記はIndi Software)です。日本ではメディアファクトリー、北米とヨーロッパではNatsumeが発売しました。続編の街ingメーカー2は、日本ではD3パブリッシャー、北米とヨーロッパではNatsumeが発売しました。

**検索キーワード:** 街ingメーカー, 街ingメーカー PC, 街ingメーカー PC版, 街ingメーカー 移植, Machi-ing Maker, Metropolismania, Metropolismania PC, PS2 街づくりゲーム, PS2 静的再コンパイル, PS2 逆コンパイル, PS2Recomp, ソースポート, ネイティブ移植, リバースエンジニアリング, ゲーム保存, メディアファクトリー, Natsume, SLUS-20377.
