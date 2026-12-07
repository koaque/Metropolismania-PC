# Building on Linux

The play build (the game from the readable port in `src/port`, with none of the recompiled code) builds on Linux with gcc
or clang. The repository's CI ([.github/workflows/linux.yml](../.github/workflows/linux.yml)) builds it with both on every
push, without any game files. Windows is the main platform; the [README](../README.md#building) has its steps.

## What you need

- Your own Metropolismania disc dump (USA, SLUS-20377, disc VER 1.02), as BIN/CUE or ISO, to play.
- A 64-bit x86 CPU with AVX2 (as for the Windows build) and a GPU with Vulkan for the native renderer.
- Python 3.11 or newer, Git, CMake 3.21 or newer, Ninja, and gcc or clang.
- On Debian or Ubuntu, the packages the CI installs:

```sh
sudo apt-get install ninja-build cmake pkg-config clang \
  libgl-dev libegl-dev libvulkan-dev libx11-dev libxext-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev \
  libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libasound2-dev \
  libpulse-dev libudev-dev libdbus-1-dev \
  libavcodec-dev libavformat-dev libavutil-dev libswresample-dev libswscale-dev
```

SDL3, Dear ImGui and the other libraries the runtime uses are downloaded and built by CMake. The shader compiler (DXC) is
downloaded by `pipeline.py` the first time, checked against its SHA-256.

## Steps

```sh
git clone --recurse-submodules https://github.com/koaque/Metropolismania-PC.git
cd Metropolismania-PC
python3 tools/pipeline.py doctor                      # checks the prerequisites and says what is missing
python3 tools/pipeline.py bootstrap                   # pinned PS2Recomp + patches/ -> work/PS2Recomp
python3 tools/pipeline.py extract path/to/game.cue    # your disc -> original/ (stops unless it is SLUS-20377 v1.02)
python3 tools/pipeline.py stage --play-only           # src/port + src/overrides -> the play runner
python3 tools/pipeline.py build --play                # build/play/ps2xRuntime/ps2EntryRunner and launcher
python3 tools/pipeline.py play                        # play, with the settings in settings.ini
```

`CC=clang CXX=clang++` before `build --play` picks clang. The settings file and the launcher are the same as on Windows
([SETTINGS.md](SETTINGS.md)).

The Linux build is compiled by the CI but has not been played on Linux yet. If you try it, a [bug
report](https://github.com/koaque/Metropolismania-PC/issues/new?template=bug_report.yml) with the log from `logs/` helps.

The other steps (Ghidra analysis, the recompiler, the full build with the recompiled code, the tests that compare the two)
are for working on the port and have only been run on Windows.
