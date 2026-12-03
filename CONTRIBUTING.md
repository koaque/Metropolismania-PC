# Contributing

Thanks for looking. This is a preservation project for an obscure game, so the rules below are mostly about keeping the
repository legal to host and the port provably faithful to the original.

## Never commit

- **Game data.** No disc image, ELF, IRX, IOPRP image, movies, textures, BIOS, memory cards, save states or anything
  extracted from the disc. `original/` is git-ignored for this reason.
- **Generated code.** `generated/` and `work/` are produced locally from your own disc, and so is anything made from the
  game's VU1 microcode or IOP modules (`work/vu1_aot/`, `work/iop_aot/`) and the captures in `work/difftest/`.
- **Raw decompiler output** (`work/decomp/`). It is a reading aid only; never paste it into `src/port/` unedited.
- **Sony SDK documents**, or anything copied from them.

## Where a change goes

- Every address in `config/`, `src/overrides/` and `src/port/` is for SLUS_203.77 with file CRC32 `4FA3F727` (disc VER
  1.02). Other regions and revisions need maps of their own.
- Generated output is never edited. In order of preference, fixes go in `config/metropolismania.template.toml` (stubs,
  entry points, instruction patches), `config/symbols.csv` (names), `src/overrides/` (per-game C++), or `patches/`
  (changes to PS2Recomp itself; keep them small and general enough to send upstream).
- `ext/PS2Recomp` is a submodule pinned in `upstream.lock.json`. Bump both together, on purpose.
- `src/port/game_types.h` and `src/port/game_functions.h` are generated from `config/types/` and `config/signatures.txt`;
  change those instead.

## The readable port

A function in `src/port/` replaces its generated counterpart by address and counts as done only when it matches the
original on the differential tests (`pipeline.py capture`, then `pipeline.py difftest`). How that works is in
[src/port/README.md](src/port/README.md). Renderer changes are checked the same way, frame by frame
([docs/RENDERER.md](docs/RENDERER.md)).

## Style

No em dashes in docs, comments or commit messages.

## Bugs

Use the [bug report form](https://github.com/koaque/Metropolismania-PC/issues/new?template=bug_report.yml) with the play
log from `logs/`. Never attach files from the disc.
