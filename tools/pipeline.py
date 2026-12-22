#!/usr/bin/env python3
"""Metropolismania PC build pipeline (Windows with MSVC; Linux with gcc or clang for bootstrap, stage --play-only and
build --play, see docs/BUILDING.md).

Steps, in order:
  doctor      check the prerequisites (Visual Studio, CMake, Ninja, the disc, disk space); changes nothing
  bootstrap   sync the pinned PS2Recomp submodule (+ patches/) into work/PS2Recomp
  tools       build ps2_analyzer and ps2_recomp
  extract     pull SLUS_203.77, SYSTEM.CNF and SYS/ from your disc image into original/
  symbols     merge ps2_analyzer's SDK signature names into config/symbols.csv
  analyze     Ghidra headless: import + analyze, apply config/symbols.csv, config/types/ and
              config/signatures.txt, export config/funcmap.csv
  map         analyze, then export the call graph (work/map/graph.json) and decompile every
              function (work/decomp/), then status
  status      rebuild the per-function inventory: config/port_status.csv, docs/PORT_STATUS.md, docs/map/
  pointers    add functions reached only through pointers (vtables, ctor/callback tables), re-analyze
  script      run one Ghidra script from tools/ghidra against the project (read-only by default)
  recompile   render config/metropolismania.template.toml and run ps2_recomp into generated/
  stage       copy generated code, src/overrides and src/port (after tools/port_gen.py), work/iop_aot and work/vu1_aot/gen into
              the runtime tree; also the play runner (the same without generated code, its table from config/play_bindings.csv)
  iop-aot    translate the IOP modules in original/SYS into work/iop_aot (tools/iop_aot.py, plan P5.3); then stage and build
  build       build ps2EntryRunner; --play builds the play build (build/play): the ported game with no generated code
  play        play the game, set up by settings.ini (written with the defaults the first time); --play with the play build
  run         start the runner with a timeout and capture a log in logs/; --play runs the play build
  capture     visible run that records calls of chosen functions into work/difftest/
  difftest    replay those records through ported and generated code, headless
  vu1-capture visible run that records VU1 program runs (PS2X_VU1_CAPTURE) into work/vu1_aot/records/
  vu1-test    replay those VU1 runs through the interpreter and compare, headless (plan P4); --aot runs them
              through the pre-timed programs (run), checks their timing model (timing) or fuzzes their ops (fuzz)
  vu1-emit    write the VU1 programs those runs use as C++ into work/vu1_aot/gen (compiled programs); then stage and build
  all        bootstrap, tools, extract, analyze, recompile, stage, build

Everything under original/, generated/, work/, build/ and logs/ is git-ignored.
"""

from __future__ import annotations

import argparse
import datetime as dt
import filecmp
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
UPSTREAM = ROOT / "ext" / "PS2Recomp"
WORK = ROOT / "work"
STAGE = WORK / "stage"
RUNTIME_TREE = WORK / "PS2Recomp"
BUILD = ROOT / "build" / "ps2recomp"
# The play build: the ported game alone, no generated code (its runner folder and build tree; plan Z-A1).
BUILD_PLAY = ROOT / "build" / "play"
PLAY_RUNNER = RUNTIME_TREE / "ps2xRuntime" / "src" / "runner_play"
PLAY_BINDINGS = ROOT / "config" / "play_bindings.csv"
ORIGINAL = ROOT / "original"
GENERATED = ROOT / "generated"
LOGS = ROOT / "logs"
CONFIG = ROOT / "config"
ELF_NAME = "SLUS_203.77"
GHIDRA_PROJECT = WORK / "ghidra"
GHIDRA_PROJECT_NAME = "metropolismania"
GHIDRA_LANGUAGE = "r5900:LE:32:default"
GHIDRA_EXPORT_TOML = WORK / "ghidra_export.toml"
RENDERED_TOML = WORK / "metropolismania.toml"
TYPES_DIR = CONFIG / "types"
SIGNATURES = CONFIG / "signatures.txt"
THIS_TYPES = CONFIG / "this_types.txt"
GRAPH_JSON = WORK / "map" / "graph.json"
DECOMP_DIR = WORK / "decomp"
BUILD_TYPE = "RelWithDebInfo"
# Windows builds with MSVC; Linux with gcc or clang (CC and CXX), as far as the play build goes (docs/BUILDING.md).
WINDOWS = os.name == "nt"
EXE = ".exe" if WINDOWS else ""


def log(msg: str) -> None:
    print(f"[pipeline] {msg}", flush=True)


def run(cmd: list[str], env: dict[str, str] | None = None, cwd: Path | None = None) -> None:
    log("$ " + " ".join(f'"{c}"' if " " in c else c for c in cmd))
    subprocess.run(cmd, env=env, cwd=cwd, check=True)


# ---------------------------------------------------------------- local settings

def settings() -> dict:
    """Machine-specific paths live in work/local.json (git-ignored). Missing keys are
    auto-detected where possible."""
    path = WORK / "local.json"
    data = json.loads(path.read_text()) if path.exists() else {}
    return data


def ghidra_dir() -> Path:
    value = settings().get("ghidra_install_dir") or os.environ.get("GHIDRA_INSTALL_DIR")
    if not value:
        sys.exit("Set ghidra_install_dir in work/local.json or GHIDRA_INSTALL_DIR")
    return Path(value)


def find_visual_studio() -> str | None:
    """The installation folder of the newest Visual Studio with the C++ x64 tools, or None."""
    vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
    if not vswhere.exists():
        return None
    install = subprocess.run(
        [str(vswhere), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
         "-property", "installationPath"], capture_output=True, text=True).stdout.strip()
    return install or None


def msvc_env() -> dict[str, str]:
    """The compiler's environment. On Windows a vcvars64 shell's, so cl.exe, the Windows SDK and Ninja are on PATH; elsewhere
    the current one (gcc or clang from CC and CXX, CMake and Ninja on PATH)."""
    if not WINDOWS:
        return dict(os.environ)
    install = find_visual_studio()
    if not install:
        sys.exit("Visual Studio with the C++ x64 tools was not found")
    vcvars = Path(install) / "VC/Auxiliary/Build/vcvars64.bat"
    out = subprocess.run(f'cmd /d /c ""{vcvars}" >nul && set"', capture_output=True, text=True, shell=True, check=True).stdout
    env = dict(os.environ)
    for line in out.splitlines():
        key, sep, value = line.partition("=")
        if sep:
            env[key] = value
    return env


# ---------------------------------------------------------------- bootstrap

def upstream_lock() -> dict:
    return json.loads((ROOT / "upstream.lock.json").read_text())


def sync_tree(src: Path, dst: Path, keep: set[str] | None = None) -> int:
    """Make dst match src, touching only files whose bytes differ so incremental builds stay incremental.
    Paths under a `keep` prefix (relative, posix) are owned by another step: never copied, never deleted."""
    keep = keep or set()
    changed = 0
    src_files = {p.relative_to(src).as_posix() for p in src.rglob("*") if p.is_file() and ".git" not in p.parts}
    src_files = {rel for rel in src_files if not any(rel.startswith(k) for k in keep)}
    for rel in sorted(src_files):
        s, d = src / rel, dst / rel
        if not d.exists() or not filecmp.cmp(s, d, shallow=False):
            d.parent.mkdir(parents=True, exist_ok=True)
            # copyfile, not copy2: a changed file must get a fresh mtime or Ninja may skip it
            # (files from git archive carry the old commit time).
            shutil.copyfile(s, d)
            changed += 1
    if dst.exists():
        for p in dst.rglob("*"):
            rel = p.relative_to(dst).as_posix()
            if p.is_file() and rel not in src_files and not any(rel.startswith(k) for k in keep):
                p.unlink()
                changed += 1
    return changed


def cmd_bootstrap(_: argparse.Namespace) -> None:
    lock = upstream_lock()
    head = subprocess.run(["git", "-C", str(UPSTREAM), "rev-parse", "HEAD"], capture_output=True, text=True, check=True).stdout.strip()
    if head != lock["commit"]:
        sys.exit(f"ext/PS2Recomp is at {head}, upstream.lock.json pins {lock['commit']}. Run: git submodule update --init")
    if STAGE.exists():
        shutil.rmtree(STAGE)
    # Stage the exact committed bytes (git archive), not the working tree: on Windows checkouts
    # core.autocrlf rewrites line endings, and patches/ are made against the committed files.
    import io
    import tarfile

    # core.autocrlf=false: git archive would otherwise convert line endings too.
    archive = subprocess.run(["git", "-c", "core.autocrlf=false", "-C", str(UPSTREAM), "archive", "--format=tar",
                              lock["commit"]], capture_output=True, check=True).stdout
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        tar.extractall(STAGE, filter="data")
    patches = sorted((ROOT / "patches").glob("*.patch"))
    stage_rel = STAGE.relative_to(ROOT).as_posix()
    for patch in patches:
        # work/stage lives inside this repository, and git apply resolves patch paths from the
        # repository root, so point it at the stage explicitly. --check first: fail loudly.
        cmd = ["git", "apply", "--whitespace=nowarn", f"--directory={stage_rel}", str(patch)]
        run(cmd[:2] + ["--check"] + cmd[2:], cwd=ROOT)
        run(cmd, cwd=ROOT)
    # Generated code and overrides are owned by the stage step; keep them.
    changed = sync_tree(STAGE, RUNTIME_TREE, keep={"ps2xRuntime/src/runner/", "ps2xRuntime/src/runner_play/",
                                                   "ps2xRuntime/include/ps2_recompiled_"})
    shutil.rmtree(STAGE)
    log(f"upstream {head[:8]} + {len(patches)} patch(es) -> {RUNTIME_TREE} ({changed} file(s) changed)")


# ---------------------------------------------------------------- build helpers

# RelWithDebInfo with full inlining and AVX2. Not /GL (link-time codegen over ~14k generated
# functions is very slow) and not /fp:fast (the runtime emulates exact PS2 float semantics).
MSVC_FLAGS = "/Zi /O2 /Ob2 /Oi /DNDEBUG /arch:AVX2"
# gcc and clang (Linux): the same optimisation and AVX2, and contraction off, so a multiply and an add are never fused into
# one instruction (MSVC does not fuse them either, and the game's floats must round as the PS2's do).
GNU_FLAGS = "-g -O2 -DNDEBUG -mavx2 -mfma -ffp-contract=off"
CXX_FLAGS = MSVC_FLAGS if WINDOWS else GNU_FLAGS


def configure(env: dict[str, str], play: bool = False) -> None:
    build = BUILD_PLAY if play else BUILD
    cache = build / "CMakeCache.txt"
    text = cache.read_text(errors="replace") if cache.exists() else ""
    # The play build reads its runner sources from runner_play (patches/0166): the same game without the generated code.
    runner_dir = [f"-DPS2X_RUNNER_SOURCE_DIR={PLAY_RUNNER.as_posix()}"] if play else []
    # The launcher (src/launcher, patches/0167): a separate program built beside the runner.
    launcher = (ROOT / "src" / "launcher").as_posix()
    if (f"CMAKE_CXX_FLAGS_RELWITHDEBINFO:STRING={CXX_FLAGS}" in text
            and "PS2X_ENABLE_AGRESSIVE_LOGS:BOOL=OFF" in text
            and f"PS2X_GAME_LAUNCHER_DIR:PATH={launcher}" in text
            and (not play or f"PS2X_RUNNER_SOURCE_DIR:PATH={PLAY_RUNNER.as_posix()}" in text)):
        return
    # The runtime's "aggressive" logs write several lines per frame and add a log hook to every
    # generated function; profiling showed ~20% of the game thread in NtWriteFile. Keep the normal
    # runtime log, drop the aggressive one and the per-RPC trace.
    run(["cmake", "-S", str(RUNTIME_TREE), "-B", str(build), "-G", "Ninja", f"-DCMAKE_BUILD_TYPE={BUILD_TYPE}",
         "-DPS2X_BUILD_TEST=OFF", "-DPS2X_BUILD_STUDIO=OFF",
         "-DPS2X_ENABLE_AGRESSIVE_LOGS=OFF", "-DPS2X_ENABLE_IOP_RPC_TRACE=OFF", *runner_dir,
         f"-DPS2X_GAME_LAUNCHER_DIR={launcher}",
         f"-DCMAKE_CXX_FLAGS_RELWITHDEBINFO={CXX_FLAGS}", f"-DCMAKE_C_FLAGS_RELWITHDEBINFO={CXX_FLAGS}"], env=env)


def build_targets(targets: list[str], play: bool = False) -> None:
    env = msvc_env()
    configure(env, play)
    run(["cmake", "--build", str(BUILD_PLAY if play else BUILD), "--target", *targets], env=env)


def tool(name: str, play: bool = False) -> Path:
    build = BUILD_PLAY if play else BUILD
    for sub in (f"ps2xRecomp/{name}{EXE}", f"ps2xAnalyzer/{name}{EXE}", f"ps2xRuntime/{name}{EXE}"):
        if (build / sub).exists():
            return build / sub
    step = "build --play" if play else "build" if name == "ps2EntryRunner" else "tools"
    sys.exit(f"{name}{EXE} not built yet; run: pipeline.py {step}")


def cmd_tools(_: argparse.Namespace) -> None:
    build_targets(["ps2_analyzer", "ps2_recomp"])


# ---------------------------------------------------------------- extract / analyze

def default_image() -> Path:
    cues = sorted(ROOT.glob("*.cue")) + sorted(ROOT.glob("*.iso"))
    if not cues:
        sys.exit("No disc image given and none found in the repo root (pass a .cue, .bin or .iso)")
    return cues[0]


def cmd_extract(args: argparse.Namespace) -> None:
    image = Path(args.image) if args.image else default_image()
    # The runtime's cdrom0: root defaults to the ELF's folder, so the game needs the whole disc
    # (DATA/...) next to SLUS_203.77 to run. --boot-only skips the data for analysis-only setups.
    extra = [] if getattr(args, "boot_only", False) else ["--all"]
    run([sys.executable, "-I", str(ROOT / "tools/extract_disc.py"), str(image), "-o", str(ORIGINAL), *extra])


def cmd_analyze(args: argparse.Namespace) -> None:
    elf = ORIGINAL / ELF_NAME
    if not elf.exists():
        sys.exit("original/SLUS_203.77 missing; run: pipeline.py extract")
    GHIDRA_PROJECT.mkdir(parents=True, exist_ok=True)
    headless = ghidra_dir() / "support" / ("analyzeHeadless.bat" if WINDOWS else "analyzeHeadless")
    script_path = ";".join(str(p) for p in (ROOT / "tools/ghidra", RUNTIME_TREE / "ps2xRecomp/tools/ghidra"))
    imported = (GHIDRA_PROJECT / f"{GHIDRA_PROJECT_NAME}.rep").exists() and not args.reimport
    cmd = [str(headless), str(GHIDRA_PROJECT), GHIDRA_PROJECT_NAME]
    if imported:
        cmd += ["-process", ELF_NAME, "-noanalysis"]
    else:
        cmd += ["-import", str(elf), "-overwrite", "-processor", GHIDRA_LANGUAGE, "-cspec", "default"]
    cmd += ["-scriptPath", script_path,
            "-postScript", "ApplySymbols.java", str(CONFIG / "symbols.csv"),
            "-postScript", "ApplyTypes.java", str(TYPES_DIR), str(SIGNATURES), str(THIS_TYPES),
            "-postScript", "ExportPS2Functions.java", str(GHIDRA_EXPORT_TOML), str(CONFIG / "funcmap.csv")]
    if getattr(args, "map", False):
        GRAPH_JSON.parent.mkdir(parents=True, exist_ok=True)
        cmd += ["-postScript", "ExportGraph.java", str(GRAPH_JSON),
                "-postScript", "DecompileAll.java", str(DECOMP_DIR)]
    run(cmd)
    filter_function_map()
    save_export_stubs()


# The stub lists of Ghidra's export (the SDK functions bound to runtime handlers, and the untracked ones), kept in config/ so
# a clone builds without Ghidra: recompile uses work/ghidra_export.toml when an analysis made one, else this copy, which
# analyze rewrites. Names and addresses only, like config/funcmap.csv (the export also holds this machine's paths).
EXPORT_STUBS_TOML = CONFIG / "ghidra_stubs.toml"


def save_export_stubs() -> None:
    if not GHIDRA_EXPORT_TOML.exists():
        return
    export = tomllib.loads(GHIDRA_EXPORT_TOML.read_text()).get("general", {})
    lines = ["# Written by tools/pipeline.py analyze from Ghidra's export (ExportPS2Functions.java); recompile merges these",
             "# into [general] when work/ghidra_export.toml is absent (a build without Ghidra). Do not edit by hand.", "",
             "[general]"]
    for key in ("stubs", "untracked_stubs"):
        lines.append(f"{key} = [")
        lines += [f'    "{name}",' for name in export.get(key, [])]
        lines.append("]")
    EXPORT_STUBS_TOML.write_bytes(("\n".join(lines) + "\n").encode("utf-8"))


def export_stub_lists() -> dict | None:
    """[general] stubs and untracked_stubs from the analysis: work/ghidra_export.toml, or config/ghidra_stubs.toml without one
    (None when there is neither)."""
    for path in (GHIDRA_EXPORT_TOML, EXPORT_STUBS_TOML):
        if path.exists():
            return tomllib.loads(path.read_text()).get("general", {})
    return None


def cmd_map(args: argparse.Namespace) -> None:
    """analyze plus the call graph and a fresh decompilation of every function, then status.
    work/decomp/ is overwritten in place (files are named by address), so it stays readable meanwhile."""
    cmd_analyze(argparse.Namespace(reimport=False, map=True))
    cmd_status(args)


def cmd_status(_: argparse.Namespace) -> None:
    """Rebuild config/port_status.csv, docs/PORT_STATUS.md (tools/port_status.py) and docs/map/ (tools/map_docs.py)."""
    run([sys.executable, "-I", str(ROOT / "tools/port_status.py"), "--root", str(ROOT)])
    run([sys.executable, "-I", str(ROOT / "tools/map_docs.py"), "--root", str(ROOT)])


def filter_function_map() -> None:
    """Drop function-map rows that config/layout.toml marks as data (see that file for why)."""
    layout = tomllib.loads((CONFIG / "layout.toml").read_text())
    ranges = [(int(s, 16), int(e, 16)) for s, e in layout.get("data_ranges", [])]
    excluded = {int(a, 16) for a in layout.get("exclude_entries", [])}
    path = CONFIG / "funcmap.csv"
    lines = path.read_text().splitlines()
    kept, dropped = [lines[0]], []
    for line in lines[1:]:
        start = int(line.split(",")[1], 16)
        if start in excluded or any(s <= start < e for s, e in ranges):
            dropped.append(line.split(",")[0])
        else:
            kept.append(line)
    path.write_text("\n".join(kept) + "\n", encoding="utf-8", newline="\n")
    log(f"config/funcmap.csv: {len(kept) - 1} entries ({len(dropped)} dropped by config/layout.toml: {', '.join(dropped) or 'none'})")


def cmd_symbols(_: argparse.Namespace) -> None:
    """Run ps2_analyzer's SDK signature scan and merge its names into config/symbols.csv.
    Rows with source 'manual' are kept and win over analyzer rows at the same address."""
    import csv
    import re

    elf = ORIGINAL / ELF_NAME
    out = WORK / "analyzer.toml"
    result = subprocess.run([str(tool("ps2_analyzer")), str(elf), str(out)], check=True, capture_output=True, text=True)
    # The analyzer also decodes data blobs (VU microcode, tables) as EE code; those show up as
    # "Unknown MMI function" lines and are expected noise.
    noise = sum(1 for line in result.stderr.splitlines() + result.stdout.splitlines() if "Unknown MMI function" in line)
    log(f"ps2_analyzer done ({noise} 'Unknown MMI function' lines from data decoded as code)")
    general = tomllib.loads(out.read_text()).get("general", {})
    detected: dict[int, str] = {}
    for key in ("stubs", "entry_points"):
        for selector in general.get(key, []):
            match = re.match(r"(.+)@(0x[0-9A-Fa-f]+)$", selector)
            if match and not match.group(1).startswith("sub_"):
                detected[int(match.group(2), 16)] = match.group(1)

    merge_symbols("ps2_analyzer", detected)


# Higher wins when two sources name the same address.
SYMBOL_PRIORITY = {"manual": 3, "ps2_analyzer": 2, "pointer_sweep": 1}


def merge_symbols(source: str, names: dict[int, str]) -> None:
    """Replace all rows of `source` in config/symbols.csv with `names`, keeping higher-priority rows."""
    import csv

    path = CONFIG / "symbols.csv"
    text = path.read_text().splitlines()
    header = [line for line in text if line.startswith("#")]
    rows: dict[int, list[str]] = {}
    for row in csv.reader(line for line in text if line and not line.startswith("#")):
        if row[0].lower() == "address":
            continue
        row_source = row[3] if len(row) > 3 else "manual"
        if row_source != source:
            rows[int(row[0], 16)] = row[:3] + [row_source]
    for addr, name in names.items():
        existing = rows.get(addr)
        if existing is None or SYMBOL_PRIORITY.get(existing[3], 0) < SYMBOL_PRIORITY.get(source, 0):
            rows[addr] = [f"0x{addr:08X}", name, "func", source]
    lines = header + ["address,name,kind,source"] + [",".join(rows[a]) for a in sorted(rows)]
    path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    counts: dict[str, int] = {}
    for row in rows.values():
        counts[row[3]] = counts.get(row[3], 0) + 1
    log("config/symbols.csv: " + ", ".join(f"{n} {s}" for s, n in sorted(counts.items())))


def cmd_pointers(args: argparse.Namespace) -> None:
    """Find functions reached only through pointers (tools/find_code_pointers.py) and add them to
    config/symbols.csv so Ghidra creates them. Repeats analyze until no new targets appear."""
    import csv

    for round_no in range(1, args.rounds + 1):
        out = WORK / "pointer_candidates.csv"
        run([sys.executable, "-I", str(ROOT / "tools/find_code_pointers.py"), str(ORIGINAL / ELF_NAME),
             str(CONFIG / "funcmap.csv"), "--layout", str(CONFIG / "layout.toml"), "--write", str(out)])
        found = {int(r["address"], 16) for r in csv.DictReader(line for line in out.read_text().splitlines() if not line.startswith("#"))}
        previous = set()
        for row in csv.reader(line for line in (CONFIG / "symbols.csv").read_text().splitlines() if line and not line.startswith("#")):
            if len(row) > 3 and row[3] == "pointer_sweep":
                previous.add(int(row[0], 16))
        new = found - previous
        log(f"pointer sweep round {round_no}: {len(found)} candidate(s), {len(new)} new")
        if not new:
            break
        merge_symbols("pointer_sweep", {a: f"fn_{a:08X}" for a in previous | found})
        cmd_analyze(argparse.Namespace(reimport=False))


def cmd_script(args: argparse.Namespace) -> None:
    """Run one Ghidra script from tools/ghidra against the analyzed project (read-only unless --write)."""
    headless = ghidra_dir() / "support" / ("analyzeHeadless.bat" if WINDOWS else "analyzeHeadless")
    script_path = ";".join(str(p) for p in (ROOT / "tools/ghidra", RUNTIME_TREE / "ps2xRecomp/tools/ghidra"))
    cmd = [str(headless), str(GHIDRA_PROJECT), GHIDRA_PROJECT_NAME, "-process", ELF_NAME, "-noanalysis"]
    if not args.write:
        cmd.append("-readOnly")
    cmd += ["-scriptPath", script_path, "-postScript", args.name, *args.script_args]
    run(cmd)


# ---------------------------------------------------------------- recompile

def toml_value(value) -> str:
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, int):
        return str(value)
    if isinstance(value, str):
        return json.dumps(value)
    if isinstance(value, list):
        if not value:
            return "[]"
        return "[\n" + "".join(f"  {toml_value(v)},\n" for v in value) + "]"
    if isinstance(value, dict):
        return "{ " + ", ".join(f"{k} = {toml_value(v)}" for k, v in value.items()) + " }"
    raise TypeError(f"unsupported TOML value: {value!r}")


def todo_handlers() -> set[str]:
    """Runtime stub names whose handler is still TODO_NAMED in the pinned PS2Recomp runtime."""
    import re

    names: set[str] = set()
    for path in (RUNTIME_TREE / "ps2xRuntime/src/lib").rglob("*.cpp"):
        names.update(re.findall(r'TODO_NAMED\("([A-Za-z0-9_]+)"', path.read_text(errors="replace")))
    return names


def render_config() -> None:
    text = (CONFIG / "metropolismania.template.toml").read_text()
    for key, path in {"@ELF@": ORIGINAL / ELF_NAME, "@MAP@": CONFIG / "funcmap.csv", "@OUT@": GENERATED}.items():
        text = text.replace(key, path.as_posix())
    data = tomllib.loads(text)
    options = data.pop("pipeline", {})
    general = data.setdefault("general", {})
    export = export_stub_lists()
    if export is not None:
        for key in ("stubs", "untracked_stubs"):
            general[key] = list(dict.fromkeys(general.get(key, []) + export.get(key, [])))
    # Prefer the game's own (recompiled) SDK code over runtime handlers that are still TODO:
    # a TODO handler only logs and returns -1, while the original code at least does the real work
    # against the emulated hardware. [pipeline].keep_todo_stubs forces a binding anyway.
    # [pipeline].force_recompile (fnmatch patterns) also keeps matching SDK functions as recompiled
    # code even when the runtime has a working handler, e.g. to compare an HLE library with the original.
    import fnmatch

    todo = todo_handlers()
    keep = set(options.get("keep_todo_stubs", []))
    forced = options.get("force_recompile", [])

    def unbind(name: str) -> bool:
        if any(fnmatch.fnmatchcase(name, pattern) for pattern in forced):
            return True
        return name in todo and name not in keep

    unbound = [s for s in general.get("stubs", []) if unbind(s.split("@")[0])]
    general["stubs"] = [s for s in general.get("stubs", []) if s not in unbound]
    # ps2_recomp also binds a function to a runtime handler whenever its *name* matches one, so
    # dropping it from [general].stubs is not enough: render a copy of the function map in which
    # those functions get an "_lle" suffix (original code, low-level).
    unbound_names = {s.split("@")[0] for s in unbound}
    unbound_addrs = {int(s.split("@")[1], 16) for s in unbound if "@" in s}
    # A function the analyzer named with a leading underscore (an SDK internal) is bound by the same
    # name match without being listed in [general].stubs: _sceVu0ecossin (0x104E88, the sin/cos step inside
    # sceVu0RotMatrixX/Y/Z, which hands its result back in vf4 and vf5) was bound to the runtime's unrelated
    # public sceVu0ecossin(dst, angle), so every rotation matrix was built from stale registers.
    hidden = set()
    for line in (CONFIG / "funcmap.csv").read_text().splitlines()[1:]:
        name, start, _ = line.split(",", 2)
        if name.startswith("_") and any(fnmatch.fnmatchcase(name.lstrip("_"), pattern) for pattern in forced):
            hidden.add((name, int(start, 16)))
    unbound_addrs |= {addr for _, addr in hidden}
    rendered_map = WORK / "funcmap.rendered.csv"
    map_lines = (CONFIG / "funcmap.csv").read_text().splitlines()
    out_lines = [map_lines[0]]
    for line in map_lines[1:]:
        name, start, rest = line.split(",", 2)
        if (name in unbound_names and int(start, 16) in unbound_addrs) or (name, int(start, 16)) in hidden:
            name = f"{name}_lle"
        out_lines.append(f"{name},{start},{rest}")
    rendered_map.write_text("\n".join(out_lines) + "\n")
    general["ghidra_output"] = rendered_map.as_posix()
    general["entry_points"] = list(dict.fromkeys(general.get("entry_points", []) + [f"0x{a:08X}" for a in sorted(unbound_addrs)]))
    if unbound:
        log(f"left {len(unbound)} SDK function(s) as recompiled code (TODO handler or force_recompile): "
            + ", ".join(s.split("@")[0] for s in unbound))
    lines = ["# Rendered by tools/pipeline.py from config/metropolismania.template.toml. Do not edit.", ""]
    for section, table in data.items():
        scalars = {k: v for k, v in table.items() if not (isinstance(v, list) and v and isinstance(v[0], dict))}
        lines.append(f"[{section}]")
        lines += [f"{k} = {toml_value(v)}" for k, v in scalars.items()]
        lines.append("")
        for k, v in table.items():
            if k not in scalars:
                for item in v:
                    lines.append(f"[[{section}.{k}]]")
                    lines += [f"{ik} = {toml_value(iv)}" for ik, iv in item.items()]
                    lines.append("")
    RENDERED_TOML.parent.mkdir(parents=True, exist_ok=True)
    RENDERED_TOML.write_text("\n".join(lines))


def cmd_recompile(_: argparse.Namespace) -> None:
    render_config()
    GENERATED.mkdir(exist_ok=True)
    # ps2_recomp names files after the functions, so a rename leaves the old file behind; stale files then
    # reference functions the new header no longer declares. Start from an empty output set.
    for old in list(GENERATED.glob("*.cpp")) + list(GENERATED.glob("*.h")):
        old.unlink()
    run([str(tool("ps2_recomp")), str(RENDERED_TOML)])
    cpp = len(list(GENERATED.rglob("*.cpp")))
    log(f"generated/: {cpp} .cpp file(s)")


# ---------------------------------------------------------------- stage / build / run

# The shader compiler for the native renderer: DXC from Microsoft's release, pinned by version and SHA-256, downloaded into
# work/tools/dxc the first time. It writes DXIL (Direct3D 12) and SPIR-V (Vulkan) from the same HLSL.
DXC_URL = "https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.9.2609/dxc_2026_09_29.zip"
DXC_SHA256 = "ad31b1fc8443175d204f77a611fdb3ef2ec42759bdc2f1167368de24a4a7e7f1"


# The same release's Linux build (x86-64): bin/dxc and its library in lib/.
DXC_LINUX_URL = "https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.9.2609/linux_dxc_2026_09_28.x86_x64.tar.gz"
DXC_LINUX_SHA256 = "96faadc7f5c282d2ffda49804beb4c3ee38127bc252b723234e3c5cdf7aa39a1"


def dxc_path() -> Path:
    import hashlib
    import tarfile
    import zipfile

    home = WORK / "tools/dxc"
    exe = home / ("bin/x64/dxc.exe" if WINDOWS else "bin/dxc")
    if exe.exists():
        return exe
    home.mkdir(parents=True, exist_ok=True)
    url, sha256 = (DXC_URL, DXC_SHA256) if WINDOWS else (DXC_LINUX_URL, DXC_LINUX_SHA256)
    archive = home / ("dxc.zip" if WINDOWS else "dxc.tar.gz")
    log(f"downloading DXC: {url}")
    # curl (part of Windows 10 and later) checks the certificate against the system store, which Python's urllib may not.
    run(["curl", "-L", "--fail", "-sS", "-o", str(archive), url])
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != sha256:
        archive.unlink()
        sys.exit(f"DXC download has SHA-256 {digest}, expected {sha256}")
    if WINDOWS:
        with zipfile.ZipFile(archive) as zf:
            zf.extractall(home)
    else:
        with tarfile.open(archive) as tar:
            tar.extractall(home, filter="data")
    archive.unlink()
    if not exe.exists():
        found = [p for p in home.rglob("dxc") if p.is_file()]
        if not found:
            sys.exit(f"DXC archive has no {exe.relative_to(home)}")
        exe = found[0]
    if not WINDOWS:
        exe.chmod(exe.stat().st_mode | 0o111)
    return exe


def dxc_env(dxc: Path) -> dict[str, str] | None:
    """On Linux, DXC finds its library (libdxcompiler.so) in the lib folder beside its bin folder."""
    if WINDOWS:
        return None
    lib = dxc.parent.parent / "lib"
    return dict(os.environ, LD_LIBRARY_PATH=f"{lib}:{os.environ.get('LD_LIBRARY_PATH', '')}".rstrip(":"))


def compile_render_shaders(header: Path) -> None:
    """Compiles src/render/shaders/*.hlsl to DXIL and SPIR-V and writes them as byte arrays: a file with VSMain and PSMain as
    kDrawVsDxil, kDrawPsSpirv, ... (k + the file's name after render_, capitalised, + Vs/Ps + Dxil/Spirv); a compute file
    (CSMain) once for each variant its line "// variants: Name DEFINE=VALUE, ..." lists (one unnamed when it has none), as
    k + name + variant + Cs + Dxil/Spirv, e.g. kFloatCheckFastCsDxil."""
    shaders = sorted((ROOT / "src/render/shaders").glob("*.hlsl"))
    lines = ["// Generated by tools/pipeline.py stage from src/render/shaders/*.hlsl. Do not edit.", "#pragma once", ""]
    if shaders:
        dxc = dxc_path()
        out_dir = WORK / "render_shaders"
        out_dir.mkdir(parents=True, exist_ok=True)
        for hlsl in shaders:
            base = "".join(part.capitalize() for part in hlsl.stem.removeprefix("render_").split("_"))
            text = hlsl.read_text(encoding="utf-8")
            builds = []  # (array name suffix, profile, entry point, defines)
            if "CSMain" in text:
                listed = re.search(r"^// variants: (.+)$", text, re.MULTILINE)
                variants = [v.split() for v in listed.group(1).split(",")] if listed else [[""]]
                for name, *defines in variants:
                    builds.append((f"{name}Cs", "cs_6_0", "CSMain", [f"-D{d}" for d in defines]))
            else:
                builds += [("Vs", "vs_6_0", "VSMain", []), ("Ps", "ps_6_0", "PSMain", [])]
            for stage, profile, entry, defines in builds:
                for kind, extra in (("Dxil", []), ("Spirv", ["-spirv", "-fspv-target-env=vulkan1.0"])):
                    out = out_dir / f"{hlsl.stem}_{stage}.{kind.lower()}"
                    run([str(dxc), "-nologo", "-T", profile, "-E", entry, *defines, *extra, "-Fo", str(out), str(hlsl)],
                        env=dxc_env(dxc))
                    data = out.read_bytes()
                    lines.append(f"static const unsigned char k{base}{stage}{kind}[] = {{")
                    for i in range(0, len(data), 24):
                        lines.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 24]) + ",")
                    lines.append("};")
    header.write_text("\n".join(lines) + "\n", encoding="utf-8")


def write_play_bindings(path: Path) -> None:
    """The play build's function table, from config/play_bindings.csv (tools/play_bindings.py): the runtime's own handlers at
    their game addresses, each setting pc to ra and calling its handler as the recompiler's bindings do. The ported functions
    put themselves into the table at startup (src/port/port.cpp, install)."""
    lines = PLAY_BINDINGS.read_text(encoding="utf-8").splitlines()
    table = next((re.match(r"# table (0x[0-9a-f]+) (0x[0-9a-f]+) (\d+)$", line) for line in lines if line.startswith("# table")), None)
    if table is None:
        sys.exit(f"{PLAY_BINDINGS.relative_to(ROOT)} has no '# table <base> <end> <slots>' line")
    base, end, slots = int(table.group(1), 16), int(table.group(2), 16), int(table.group(3))
    rows = [line.split(",") for line in lines if line.startswith("0x")]
    out = ["// Written by tools/pipeline.py stage from config/play_bindings.csv. Do not edit.",
           "// The play build's function table: the runtime's own handlers at their game addresses. The ported functions put",
           "// themselves into it at startup (src/port/port.cpp, install).",
           '#include "ps2_runtime.h"', '#include "ps2_stubs.h"', '#include "ps2_syscalls.h"', "#include <cstdlib>", "",
           f"extern const uint32_t g_ps2RecompiledFunctionTableBase = 0x{base:x}u;",
           f"extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0x{end:x}u;",
           f"extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = {slots}u;",
           f"PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[{slots}u] = {{}};", "", "namespace", "{"]
    for address, name, handler in rows:
        out += [f"    void bind_{address}_{name}(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)", "    {",
                "        ctx->pc = getRegU32(ctx, 31);", f"        {handler}(rdram, ctx, runtime);", "    }"]
    # The play build runs the IOP without its processor (plan A6, docs/IOP_SOUND.md): PS2X_IOP_NATIVE_ONLY=1 unless set.
    out += ["", "    struct PlayDefaults", "    {", "        PlayDefaults()", "        {",
            '            if (std::getenv("PS2X_IOP_NATIVE_ONLY") == nullptr)', "#ifdef _WIN32",
            '                _putenv_s("PS2X_IOP_NATIVE_ONLY", "1");', "#else", '                setenv("PS2X_IOP_NATIVE_ONLY", "1", 0);', "#endif",
            "        }", "    };", "    const PlayDefaults g_playDefaults;"]
    out += ["", "    struct PlayBindings", "    {", "        PlayBindings()", "        {"]
    for address, name, _ in rows:
        slot = (int(address, 16) - base) // 4
        if not 0 <= slot < slots or base + 4 * slot != int(address, 16):
            sys.exit(f"{PLAY_BINDINGS.relative_to(ROOT)}: {address} is outside the table or not word aligned")
        out.append(f"            g_ps2RecompiledFunctionTable[{slot}] = bind_{address}_{name};")
    out += ["        }", "    };", "    const PlayBindings g_playBindings;", "}"]
    path.write_bytes(("\n".join(out) + "\n").encode("utf-8"))


def build_commit() -> str:
    """The commit the working tree is at, with "+changes" when tracked files differ from it; "unknown" outside a clone."""
    def git(*what: str) -> str | None:
        try:
            done = subprocess.run(["git", "-C", str(ROOT), *what], capture_output=True, text=True)
        except OSError:
            return None
        return done.stdout.strip() if done.returncode == 0 else None

    commit = git("rev-parse", "--short=12", "HEAD")
    if not commit:
        return "unknown"
    return commit + ("+changes" if git("status", "--porcelain", "--untracked-files=no") else "")


def cmd_stage(args: argparse.Namespace) -> None:
    # --play-only: stage the play build alone, without generated/ (a checkout with no recompile, e.g. a CI compile).
    play_only = getattr(args, "play_only", False)
    # --release: without the VU1 programs compiled from the disc's microcode (work/vu1_aot/gen), so the build can be handed
    # to others (package); the native renderer does not use them, the emulated one runs the same programs in the executor.
    release = getattr(args, "release", False)
    runner = RUNTIME_TREE / "ps2xRuntime/src/runner"
    include = RUNTIME_TREE / "ps2xRuntime/include"
    staging = WORK / "runner_stage"
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir(parents=True)
    generated_names = set()
    for cpp in ([] if play_only else GENERATED.rglob("*.cpp")):
        shutil.copy2(cpp, staging / cpp.name)
        generated_names.add(cpp.name)
    for src in (ROOT / "src/overrides").glob("*"):
        if src.name == "crash_report.cpp":
            shutil.copy2(src, staging / f"zz_port_{src.name}")  # outside the unity batches: it includes windows.h
        elif src.suffix == ".cpp":
            shutil.copy2(src, staging / f"game_{src.name}")
        elif src.suffix == ".h":
            shutil.copy2(src, staging / src.name)
    # The commit the build is made from, for crash reports (src/overrides/crash_report.cpp).
    (staging / "mmpc_build.h").write_text(f'#pragma once\n#define MMPC_BUILD_COMMIT "{build_commit()}"\n', encoding="utf-8", newline="\n")
    # The readable port: headers regenerated from config/, sources named to sort after the generated
    # files (unity batches stay put) and built outside unity batches (patches/0131).
    run([sys.executable, "-I", str(ROOT / "tools/port_gen.py")])
    for src in (ROOT / "src/port").glob("*"):
        if src.suffix == ".cpp":
            shutil.copy2(src, staging / f"zz_port_{src.name}")
        elif src.suffix == ".h":
            shutil.copy2(src, staging / src.name)
    # The platform layer (SDK and runtime library functions, plan P7) is in its own folder.
    for src in (ROOT / "src/port/platform").glob("*.cpp"):
        shutil.copy2(src, staging / f"zz_port_platform_{src.name}")
    # The IOP port (plan P5): its sources, and the headers generated from the modules' debug info (tools/irx_inspect.py export).
    for src in (ROOT / "src/port/iop").glob("*"):
        if src.suffix == ".cpp":
            shutil.copy2(src, staging / f"zz_port_iop_{src.name}")
        elif src.suffix == ".h":
            shutil.copy2(src, staging / src.name)
    for header in (ROOT / "config/iop").glob("*.h"):
        shutil.copy2(header, staging / header.name)
    # The translated IOP modules (plan P5.3): tools/iop_aot.py writes them; machine-translated game code that is never committed.
    for src in (WORK / "iop_aot").glob("*.cpp"):
        shutil.copy2(src, staging / f"zz_port_iop_aot_{src.name}")
    # The compiled VU1 programs (src/port/vu1aot_compiled.h): pipeline.py vu1-emit writes them from the game's microcode.
    for src in ([] if release else VU1_GEN.glob("*.cpp")):
        shutil.copy2(src, staging / f"zz_port_vu1aot_gen_{src.name}")
    # The native renderer (plan N, docs/RENDERER.md): its sources, and its shaders compiled into render_shaders.h.
    for src in (ROOT / "src/render").glob("*"):
        if src.suffix == ".cpp":
            shutil.copy2(src, staging / f"zz_port_render_{src.name}")
        elif src.suffix == ".h":
            shutil.copy2(src, staging / src.name)
    compile_render_shaders(staging / "render_shaders.h")
    # The play build (build --play): the same sources without the generated code, its table from config/play_bindings.csv,
    # and without the translated IOP modules (it runs the IOP without its processor, plan A6).
    play_staging = WORK / "runner_play_stage"
    if play_staging.exists():
        shutil.rmtree(play_staging)
    shutil.copytree(staging, play_staging,
                    ignore=lambda _, names: [n for n in names if n in generated_names or n.startswith("zz_port_iop_aot_")])
    write_play_bindings(play_staging / "play_bindings.cpp")
    changed_play = sync_tree(play_staging, PLAY_RUNNER)
    shutil.rmtree(play_staging)
    if play_only:
        shutil.rmtree(staging)
        log(f"play runner staged ({changed_play} file(s) changed)")
        return
    if not (staging / "register_functions.cpp").exists():
        sys.exit("generated/register_functions.cpp missing; run: pipeline.py recompile")
    changed = sync_tree(staging, runner)
    shutil.rmtree(staging)
    for header in GENERATED.rglob("*.h"):
        dest = include / header.name
        if not dest.exists() or not filecmp.cmp(header, dest, shallow=False):
            shutil.copy2(header, dest)
            changed += 1
    log(f"runtime tree staged ({changed} file(s) changed; play runner {changed_play})")


def cmd_iop_aot(_: argparse.Namespace) -> None:
    run([sys.executable, "-I", str(ROOT / "tools/iop_aot.py")])


def cmd_build(args: argparse.Namespace) -> None:
    # The launcher (launcher.exe beside the runner) comes with both builds; it starts the runner beside it.
    build_targets(["ps2EntryRunner", "ps2xLauncher"], play=getattr(args, "play", False))


BUILD_TESTS = ROOT / "build" / "ps2recomp-tests"
# Unoptimized: MSVC 14.38 hits an internal compiler error on ps2_runtime_kernel_tests.cpp at /O2.
# The tests check results, not speed (the runtime keeps exact float semantics either way).
TEST_FLAGS = "/Zi /Od /DNDEBUG" if WINDOWS else "-g -O0 -DNDEBUG -mavx2 -mfma -ffp-contract=off"


def cmd_test(_: argparse.Namespace) -> None:
    """Build and run PS2Recomp's own test suite (ps2xTest) against the patched runtime, in a
    separate build directory so the game build keeps its settings."""
    env = msvc_env()
    if not (BUILD_TESTS / "CMakeCache.txt").exists():
        run(["cmake", "-S", str(RUNTIME_TREE), "-B", str(BUILD_TESTS), "-G", "Ninja", f"-DCMAKE_BUILD_TYPE={BUILD_TYPE}",
             "-DPS2X_BUILD_TEST=ON", "-DPS2X_BUILD_STUDIO=OFF",
             "-DPS2X_ENABLE_AGRESSIVE_LOGS=OFF", "-DPS2X_ENABLE_IOP_RPC_TRACE=OFF",
             f"-DCMAKE_CXX_FLAGS_RELWITHDEBINFO={TEST_FLAGS}", f"-DCMAKE_C_FLAGS_RELWITHDEBINFO={TEST_FLAGS}"], env=env)
    run(["cmake", "--build", str(BUILD_TESTS), "--target", "ps2x_tests"], env=env)
    exe = next(BUILD_TESTS.rglob(f"ps2x_tests{EXE}"))
    LOGS.mkdir(exist_ok=True)
    out = LOGS / f"tests-{dt.datetime.now():%Y%m%d-%H%M%S}.log"
    # The GS tests read the VRAM buffer directly right after drawing, which only works when the GS
    # rasterizes synchronously (the runtime itself always goes through the backend's sync points).
    test_env = dict(env, PS2X_GS_THREAD="0")
    with out.open("w", encoding="utf-8", errors="replace") as fh:
        code = subprocess.run([str(exe)], cwd=exe.parent, stdout=fh, stderr=subprocess.STDOUT, env=test_env).returncode
    log(f"ps2x_tests exit code {code}; log {out}")


# The memory card. The runtime keeps it as a folder, original/mc0 beside the ELF: the saves played with (and those
# tools/mc_extract.py copies from a PCSX2 card). Test runs never write there: each gets a copy in work/cards/ (MMPC_CARD_DIR,
# src/overrides/metropolismania_overrides.cpp), so a test that saves, or a replay of the game's save code, cannot change a
# save, and every test starts from the same card. `play` copies the card to original/mc0-backups/ before it starts.
CARD = ORIGINAL / "mc0"
# The card in the second slot (port 1): the runtime keeps it beside the first, as mc1 next to mc0 and as <folder>_slot1 next
# to any other folder (MemoryCard.cpp getMcRootPath), so a test copy's second card is <copy>_slot1.
CARD_SLOT1 = ORIGINAL / "mc1"
TEST_CARDS = WORK / "cards"
CARD_BACKUPS = ORIGINAL / "mc0-backups"


def keep_newest(folder: Path, count: int) -> None:
    """Deletes all but the `count` newest subfolders of `folder`, by when they were made (copytree gives a copy the
    source's modification time, so that cannot tell them apart), each with its second slot's <name>_slot1 folder."""
    if not folder.is_dir():
        return
    def made(p: Path) -> tuple:
        info = p.stat()
        return (getattr(info, "st_birthtime", info.st_ctime), p.name)
    for left in folder.glob("*.part"):  # a copy that never finished (back_up_card)
        shutil.rmtree(left, ignore_errors=True)
    cards = (p for p in folder.iterdir() if p.is_dir() and not p.name.endswith(("_slot1", ".part")))
    for old in sorted(cards, key=made)[:-count]:
        shutil.rmtree(old, ignore_errors=True)
        shutil.rmtree(old.with_name(old.name + "_slot1"), ignore_errors=True)


def new_folder_name(parent: Path, stem: str) -> Path:
    """parent/stem, or parent/stem-2, -3 ... when that is taken (two copies in the same second)."""
    path, n = parent / stem, 1
    while path.exists():
        n += 1
        path = parent / f"{stem}-{n}"
    return path


def test_card(kind: str, env: dict) -> None:
    """Points a test run at a fresh copy of the cards in both slots (unless the caller chose a card with MMPC_CARD_DIR)."""
    if env.get("MMPC_CARD_DIR"):
        return
    TEST_CARDS.mkdir(parents=True, exist_ok=True)
    keep_newest(TEST_CARDS, 7)
    copy = new_folder_name(TEST_CARDS, f"{dt.datetime.now():%Y%m%d-%H%M%S}-{kind}-{os.getpid()}")
    if CARD.is_dir():
        shutil.copytree(CARD, copy)
    else:
        copy.mkdir()
    if CARD_SLOT1.is_dir():
        shutil.copytree(CARD_SLOT1, copy.with_name(copy.name + "_slot1"), dirs_exist_ok=True)
    env["MMPC_CARD_DIR"] = str(copy)


def back_up_card() -> None:
    """A copy of the card (play_card: original/mc0, or save_folder in settings.ini) in original/mc0-backups/<date-time>/
    before a play session; the newest 10 are kept."""
    card = play_card()
    if not card.is_dir() or not any(card.iterdir()):
        return
    CARD_BACKUPS.mkdir(parents=True, exist_ok=True)
    backup = new_folder_name(CARD_BACKUPS, f"{dt.datetime.now():%Y%m%d-%H%M%S}")
    # copied under a working name and named a backup once whole: a failed copy (a full disk) is no backup and never counts
    # toward the ten kept
    part = backup.with_name(backup.name + ".part")
    shutil.rmtree(part, ignore_errors=True)
    try:
        shutil.copytree(card, part)
        part.rename(backup)
    except OSError:
        shutil.rmtree(part, ignore_errors=True)
        raise
    keep_newest(CARD_BACKUPS, 10)
    log(f"memory card backed up to {backup}")


def cmd_run(args: argparse.Namespace) -> None:
    """Run the game in a normal, visible window, capture its log, optionally take screenshots
    (--shots) and feed scripted pad input (--pad, see patches/0002-pad-scripted-input.patch).
    The game uses a copy of the memory card (work/cards/), never original/mc0."""
    import time

    LOGS.mkdir(exist_ok=True)
    stamp = f"{dt.datetime.now():%Y%m%d-%H%M%S}"
    log_path = LOGS / f"run-{stamp}.log"
    shot_dir = LOGS / "shots" / stamp
    exe = tool("ps2EntryRunner", play=getattr(args, "play", False))
    env = dict(os.environ)
    # Test runs leave the player's settings file out (src/overrides/settings.cpp), so captures and comparisons do not change
    # with it; --env MMPC_SETTINGS=<file> brings one in.
    env.setdefault("MMPC_SETTINGS", "none")
    # work/local.json "game_window_pos": [x, y] opens the game window there, unfocused (PS2X_WINDOW_POS).
    window_pos = settings().get("game_window_pos")
    if window_pos and "PS2X_WINDOW_POS" not in env:
        env["PS2X_WINDOW_POS"] = f"{int(window_pos[0])},{int(window_pos[1])}"
    # work/local.json "mute_audio": true keeps the SPU2 output off (PS2X_SPU2=0) for runs and captures.
    if settings().get("mute_audio") and "PS2X_SPU2" not in env:
        env["PS2X_SPU2"] = "0"
    if args.pad:
        env["PS2X_PAD_SCRIPT"] = str(Path(args.pad).resolve())
    for item in args.env or []:
        key, _, value = item.partition("=")
        env[key] = value
    test_card("run", env)
    log(f"running {exe.name} for up to {args.timeout}s, log: {log_path}")
    with log_path.open("w", encoding="utf-8", errors="replace") as fh:
        proc = subprocess.Popen([str(exe), str(ORIGINAL / ELF_NAME)], stdout=fh, stderr=subprocess.STDOUT,
                                cwd=exe.parent, env=env)
        start = time.monotonic()
        next_shot = args.shot_every
        shots = 0
        while proc.poll() is None:
            elapsed = time.monotonic() - start
            if elapsed >= args.timeout:
                break
            if shots < args.shots and elapsed >= next_shot:
                shots += 1
                next_shot += args.shot_every
                subprocess.run([sys.executable, "-I", str(ROOT / "tools/screenshot.py"),
                                str(shot_dir / f"t{int(elapsed):03d}s.png"), "--pid", str(proc.pid)],
                               capture_output=True)
            time.sleep(0.25)
        if proc.poll() is None:
            proc.kill()
        proc.wait()
    log(f"exit code {proc.returncode}; log {log_path}")
    if shots:
        log(f"screenshots: {shot_dir}")


DIFFTEST = WORK / "difftest"
VU1_RECORDS = WORK / "vu1_aot" / "records"
VU1_GEN = WORK / "vu1_aot" / "gen"


def autoplay_env(args: argparse.Namespace) -> list:
    """The autoplay mode for a capture: --script FILE loads the newest save and plays that button script in the city
    (MMPC_AUTOPLAY=script, the format in src/overrides/metropolismania_overrides.cpp), else --autoplay's mode."""
    if args.script:
        return ["MMPC_AUTOPLAY=script", f"MMPC_AUTOPLAY_SCRIPT={Path(args.script).resolve()}"]
    return [f"MMPC_AUTOPLAY={args.autoplay}"]


SETTINGS_FILE = ROOT / "settings.ini"
# The defaults, written to settings.ini by the first `play` (and by the launcher): one copy, in config/.
DEFAULT_SETTINGS_FILE = ROOT / "config" / "default_settings.ini"


def settings_value(key: str) -> str | None:
    """A key's value in settings.ini as the game reads it (src/overrides/settings.cpp): the last `key = value` line,
    comments after # or ; dropped. None when the file or the key is missing."""
    if not SETTINGS_FILE.exists():
        return None
    found = None
    for line in SETTINGS_FILE.read_text(encoding="utf-8", errors="replace").splitlines():
        line = line.strip()
        if not line or line[0] in "#;[" or "=" not in line:
            continue
        name, _, value = line.partition("=")
        value = re.split(r"[#;]", value, maxsplit=1)[0].strip()
        if name.strip().lower() == key and value:
            found = value
    return found


def play_card() -> Path:
    """The memory card folder a play session uses: save_folder in settings.ini (relative to the file), else original/mc0."""
    folder = settings_value("save_folder")
    if folder is None:
        return CARD
    path = Path(folder)
    return path if path.is_absolute() else (SETTINGS_FILE.parent / path).resolve()


PACKAGE = ROOT / "dist" / "Metropolismania PC"


def pe_imports(path: Path) -> set[str]:
    """The DLLs a Windows program or library names in its import table, lower case."""
    import struct

    data = path.read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    sections, optional = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    table = [struct.unpack_from("<4I", data, pe + 24 + optional + 40 * i + 8) for i in range(sections)]

    def at(rva: int) -> int:
        for size, start, raw_size, raw in table:
            if start <= rva < start + max(size, raw_size):
                return raw + rva - start
        raise ValueError(f"{path}: address {rva:#x} is in no section")

    names = set()
    entry = struct.unpack_from("<I", data, pe + 24 + 112 + 8)[0]  # PE32+: the second data directory
    while entry:
        name = struct.unpack_from("<I", data, at(entry) + 12)[0]
        if name == 0:
            break
        start = at(name)
        names.add(data[start:data.index(b"\0", start)].decode("ascii").lower())
        entry += 20
    return names


def cmd_package(args: argparse.Namespace) -> None:
    """A folder that runs on a PC without the build tools: dist/Metropolismania PC/ from the play build, with the launcher as
    "Metropolismania PC.exe", the libraries the two programs need, the licences, and nothing of the game: the launcher asks
    for the player's own disc image. --zip packs it. Publishing it is a separate decision."""
    import zipfile

    if not WINDOWS:
        sys.exit("package makes the Windows folder; on Linux build from source (docs/BUILDING.md)")
    built = tool("ps2EntryRunner", play=True).parent
    runner, launcher = built / "ps2EntryRunner.exe", built / "launcher.exe"
    if not runner.exists() or not launcher.exists():
        sys.exit("the play build is missing; run: pipeline.py build --play")
    # nothing made from the disc may be in it either: the VU1 programs compiled from its microcode stay out (stage --release)
    from_disc = sorted(PLAY_RUNNER.glob("zz_port_vu1aot_gen_*.cpp"))
    if from_disc:
        sys.exit(f"the play build holds {len(from_disc)} VU1 programs compiled from the disc; run: pipeline.py stage --play-only "
                 "--release, then build --play")
    newest = max(f.stat().st_mtime for f in PLAY_RUNNER.rglob("*") if f.is_file())
    if runner.stat().st_mtime < newest:
        sys.exit("the play build is older than its staged sources; run: pipeline.py build --play")
    version = getattr(args, "version", "") or ""
    stamp = re.search(r'"(.*)"', (PLAY_RUNNER / "mmpc_build.h").read_text(encoding="utf-8")).group(1)
    if version and stamp != build_commit():
        sys.exit(f"the play build was staged at {stamp}, the working tree is at {build_commit()}: a release is built from the commit it "
                 "names; run: pipeline.py stage --play-only --release, then build --play")
    if version and stamp.endswith("+changes"):
        sys.exit("a release is built from a commit: commit the changes first")
    if PACKAGE.exists():
        if (PACKAGE / "original").exists():
            sys.exit(f"{PACKAGE} has been played from (it holds original/, with saves): move it away first")
        shutil.rmtree(PACKAGE)
    PACKAGE.mkdir(parents=True)
    shutil.copy2(runner, PACKAGE / runner.name)
    shutil.copy2(launcher, PACKAGE / "Metropolismania PC.exe")

    # the libraries: what the two programs import, and what those import, from the build's folder or the compiler's redistributables
    redist = sorted(Path(msvc_env()["VCINSTALLDIR"]).glob("Redist/MSVC/*/x64/Microsoft.VC*.CRT"))
    folders = [built, *redist[-1:]]
    todo, taken = pe_imports(runner) | pe_imports(launcher), {}
    while todo:
        name = todo.pop()
        source = next((f / name for f in folders if (f / name).exists()), None)
        if name in taken or source is None:
            if source is None and re.match(r"(vcruntime|msvcp|av|sw|jxl|web|libwebp|brotli)", name):
                sys.exit(f"{name} is needed and was not found")
            continue  # already there, or Windows' own
        taken[name] = source
        todo |= pe_imports(source)
    for name, source in sorted(taken.items()):
        shutil.copy2(source, PACKAGE / source.name)

    shutil.copy2(built / "gamecontrollerdb.txt", PACKAGE)
    (PACKAGE / "config").mkdir()
    shutil.copy2(ROOT / "config/default_settings.ini", PACKAGE / "config")
    licences = PACKAGE / "licenses"
    licences.mkdir()
    shutil.copy2(ROOT / "LICENSE", licences / "Metropolismania PC (GPL-3.0).txt")
    deps = BUILD_PLAY / "_deps"
    for name, source in (("SDL3 (zlib)", deps / "sdl3-src/LICENSE.txt"), ("Dear ImGui (MIT)", deps / "imgui-src/LICENSE.txt"),
                         ("miniz (MIT)", deps / "miniz-src/LICENSE")):
        shutil.copy2(source, licences / f"{name}.txt")
    smaa = (ROOT / "src/render/shaders/smaa.hlsli").read_text(encoding="utf-8")
    (licences / "SMAA (MIT).txt").write_text(smaa[:smaa.index("*/") + 2] + "\n", encoding="utf-8", newline="\n")
    for source in sorted((ROOT / "tools/package_licenses").glob("*.txt")):
        shutil.copy2(source, licences)
    commit = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "HEAD"], capture_output=True, text=True, check=True).stdout.strip()
    (PACKAGE / "README.txt").write_text(PACKAGE_README.format(commit=commit, version=f" {version}" if version else ""),
                                        encoding="utf-8", newline="\r\n")

    # nothing of the game may be in it: no file of the disc by name or by content
    if ORIGINAL.is_dir():
        disc = {p for p in ORIGINAL.rglob("*") if p.is_file() and not p.relative_to(ORIGINAL).parts[0].startswith("mc")}
        names, hashes = {p.name.lower() for p in disc}, {hashlib.sha256(p.read_bytes()).digest() for p in disc}
        for p in PACKAGE.rglob("*"):
            if p.is_file() and (p.name.lower() in names or hashlib.sha256(p.read_bytes()).digest() in hashes):
                sys.exit(f"{p} is a file of the disc: the package must not hold any")
    files = [p for p in sorted(PACKAGE.rglob("*")) if p.is_file()]
    log(f"{PACKAGE}: {len(files)} files, {sum(p.stat().st_size for p in files) / 1e6:.0f} MB, {len(taken)} libraries, no game files")
    if args.zip:
        # the system and processor in the name: launchers (Quiver) pick a release's file for a PC by it
        archive = PACKAGE.with_name(f"Metropolismania-PC-{version or commit[:7]}-windows-x64.zip")
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            for p in files:
                z.write(p, p.relative_to(PACKAGE.parent))
        log(f"{archive}: {archive.stat().st_size / 1e6:.0f} MB")
    if version:
        # kept here, never handed out: what tools/crash_lookup.py needs to read a crash report from this version
        symbols = PACKAGE.parent / "symbols" / version
        symbols.mkdir(parents=True, exist_ok=True)
        for name in ("ps2EntryRunner.exe", "ps2EntryRunner.pdb"):
            shutil.copy2(built / name, symbols)
        log(f"{symbols}: the program and its debug information, for crash reports")


PACKAGE_README = """Metropolismania PC{version}
https://github.com/koaque/Metropolismania-PC (source of this build: commit {commit})

You need your own Metropolismania disc, the North American release (SLUS-20377), as a disc image:
a .cue with its .bin, or an .iso. No game files are included.

1. Put this folder somewhere you can write to (not Program Files).
2. Start "Metropolismania PC.exe" and choose your disc image. It copies the game's files into
   the folder "original" (about 500 MB). This is needed once.
3. Press Launch.

Saves are in original\\mc0. Settings are in settings.ini, which the launcher edits.
To start the game straight from another launcher, add --launch: "Metropolismania PC.exe" --launch
If the game crashes, it writes logs\\crash-<date-time>.txt. Please attach it to a report at
https://github.com/koaque/Metropolismania-PC/issues
Windows 10 (version 1903) or later, a 64-bit processor with AVX2, and a graphics card with
Direct3D 12 or Vulkan.

The program is free software under the GNU GPL v3. The licenses folder has its licence and those
of the libraries it uses.
"""


def cmd_play(args: argparse.Namespace) -> None:
    """Play: the game in a window with no time limit, set up by settings.ini in the repository (written with the defaults
    the first time). The log goes to logs/; the window's own log lines are not shown. The saves are in original/mc0; a copy
    of them goes to original/mc0-backups/ first."""
    LOGS.mkdir(exist_ok=True)
    if not SETTINGS_FILE.exists():
        SETTINGS_FILE.write_bytes(DEFAULT_SETTINGS_FILE.read_bytes())
        log(f"wrote the default settings to {SETTINGS_FILE}")
    back_up_card()
    play = getattr(args, "play", False)
    runner = f"ps2xRuntime/ps2EntryRunner{EXE}"
    if not play and not (BUILD / runner).exists() and (BUILD_PLAY / runner).exists():
        play = True  # a checkout that only built the play build (README, "To play")
        log("playing the play build (build/play): the full build is not built")
    exe = tool("ps2EntryRunner", play=play)
    env = dict(os.environ)
    env.setdefault("MMPC_SETTINGS", str(SETTINGS_FILE))
    env.setdefault("MMPC_CRASH_DIR", str(LOGS))
    for item in args.env or []:
        key, _, value = item.partition("=")
        env[key] = value
    log_path = LOGS / f"play-{dt.datetime.now():%Y%m%d-%H%M%S}.log"
    log(f"playing with {env['MMPC_SETTINGS']}; log: {log_path}")
    with log_path.open("w", encoding="utf-8", errors="replace") as fh:
        code = subprocess.run([str(exe), str(ORIGINAL / ELF_NAME)], stdout=fh, stderr=subprocess.STDOUT, cwd=exe.parent,
                              env=env).returncode
    log(f"exit code {code}")


def cmd_capture(args: argparse.Namespace) -> None:
    """A visible run to the city (a new game, or the newest save with --autoplay load) that records the
    entry state of chosen functions (MMPC_CAPTURE) into work/difftest/ for pipeline.py difftest.
    Ported functions stay unreplaced during a capture."""
    # The play build has no original code to record, so its captures keep the ports (records of the ported game).
    keep = ["MMPC_CAPTURE_KEEP_PORTS=1"] if getattr(args, "play", False) else []
    args.env = [f"MMPC_CAPTURE={args.functions}", f"MMPC_CAPTURE_DIR={DIFFTEST}", f"MMPC_CAPTURE_MAX={args.max}",
                f"MMPC_CAPTURE_EVERY={args.every}", "MMPC_SKIP_MOVIES=1", *keep] + autoplay_env(args) + (args.env or [])
    args.pad = None
    cmd_run(args)


def cmd_difftest(args: argparse.Namespace) -> None:
    """Replay the records in work/difftest/ through each ported function and its generated original,
    headless (src/port/difftest.cpp). Exits non-zero when any record differs. --fuzz N also replays each
    record N times with mutated float and integer arguments for the --fuzz-functions named. --changes lists
    what each record's original run changed, for the functions named. --jobs N splits the functions over N runs
    (tools/difftest_jobs.py)."""
    LOGS.mkdir(exist_ok=True)
    log_path = LOGS / f"difftest-{dt.datetime.now():%Y%m%d-%H%M%S}.log"
    exe = tool("ps2EntryRunner")
    env = dict(os.environ, MMPC_DIFFTEST=str(DIFFTEST), PS2X_HEADLESS="1", MMPC_SETTINGS="none")
    if args.fuzz:
        env["MMPC_DIFFTEST_FUZZ"] = str(args.fuzz)
        env["MMPC_DIFFTEST_FUZZ_FUNCTIONS"] = args.fuzz_functions or "all"
    if args.changes:
        env["MMPC_DIFFTEST_CHANGES"] = args.changes
    if args.only:
        env["MMPC_DIFFTEST_ONLY"] = args.only
    env.pop("PS2X_WINDOW_POS", None)
    if args.jobs > 1:
        sys.path.insert(0, str(ROOT / "tools"))
        import difftest_jobs
        code = difftest_jobs.run(exe, ORIGINAL / ELF_NAME, ROOT / "src/port", DIFFTEST, [CARD, CARD_SLOT1], env, args.jobs, args.only,
                                 log_path.with_suffix(""))
        log(f"difftest exit code {code}; logs {log_path.with_suffix('')}-*.log")
        if code != 0:
            sys.exit(code)
        return
    test_card("difftest", env)  # the replays of the game's save code write to the card
    with log_path.open("w", encoding="utf-8", errors="replace") as fh:
        code = subprocess.run([str(exe), str(ORIGINAL / ELF_NAME)], stdout=fh, stderr=subprocess.STDOUT, cwd=exe.parent,
                              env=env, timeout=int(os.environ.get("MMPC_DIFFTEST_TIMEOUT", "7200"))).returncode
    lines = [l for l in log_path.read_text(encoding="utf-8", errors="replace").splitlines()
             if l.startswith(("[difftest]", "    ", "[port]"))]
    print("\n".join(lines))
    log(f"difftest exit code {code}; log {log_path}")
    if code != 0:
        sys.exit(code)


def cmd_vu1_capture(args: argparse.Namespace) -> None:
    """A visible run to the city (autoplay) that writes whole VU1 program runs (MSCAL) to work/vu1_aot/records/, or to
    --out (PS2X_VU1_CAPTURE, patches/0132): up to --max files for each distinct (code, start PC)."""
    out = Path(args.out).resolve() if args.out else VU1_RECORDS
    args.env = [f"PS2X_VU1_CAPTURE={out}", f"PS2X_VU1_CAPTURE_MAX={args.max}", "MMPC_SKIP_MOVIES=1"] + \
        autoplay_env(args) + (args.env or [])
    args.pad = None
    cmd_run(args)


def cmd_vu1_test(args: argparse.Namespace) -> None:
    """Replay the VU1 runs in work/vu1_aot/records/ headless (src/port/vu1test.cpp): each through the interpreter,
    compared with what the game run recorded (state, data memory, cycles, XGKICK packets). Exits non-zero on any
    difference. Also prints the interpreter's speed on these runs."""
    LOGS.mkdir(exist_ok=True)
    log_path = LOGS / f"vu1test-{dt.datetime.now():%Y%m%d-%H%M%S}.log"
    exe = tool("ps2EntryRunner")
    env = dict(os.environ, MMPC_VU1_TEST=str(VU1_RECORDS), PS2X_HEADLESS="1", MMPC_SETTINGS="none")
    env.setdefault("MMPC_VU1_TEST_REPEAT", str(args.repeat))
    if args.aot:
        env["MMPC_VU1_AOT"] = args.aot
    if args.fuzz:
        env["MMPC_VU1_FUZZ"] = str(args.fuzz)
    env.pop("PS2X_WINDOW_POS", None)
    with log_path.open("w", encoding="utf-8", errors="replace") as fh:
        code = subprocess.run([str(exe), str(ORIGINAL / ELF_NAME)], stdout=fh, stderr=subprocess.STDOUT, cwd=exe.parent,
                              env=env, timeout=1800).returncode
    lines = [l for l in log_path.read_text(encoding="utf-8", errors="replace").splitlines()
             if l.startswith(("[vu1test]", "[vu1aot", "    "))]
    print("\n".join(lines))
    log(f"vu1-test exit code {code}; log {log_path}")
    if code != 0:
        sys.exit(code)


def cmd_vu1_emit(args: argparse.Namespace) -> None:
    """Write every VU1 program the records in work/vu1_aot/records/ run as C++ into work/vu1_aot/gen/ (MMPC_VU1_EMIT,
    src/port/vu1aot_emit.cpp): replays them once through the pre-timed programs, which writes each graph built. A game
    run with --env MMPC_VU1_EMIT=<that folder> adds the programs of other scenes. Then stage and build."""
    VU1_GEN.mkdir(parents=True, exist_ok=True)
    if args.clean:
        for old in VU1_GEN.glob("*.cpp"):
            old.unlink()
    LOGS.mkdir(exist_ok=True)
    log_path = LOGS / f"vu1emit-{dt.datetime.now():%Y%m%d-%H%M%S}.log"
    exe = tool("ps2EntryRunner")
    env = dict(os.environ, MMPC_VU1_TEST=str(VU1_RECORDS), PS2X_HEADLESS="1", MMPC_SETTINGS="none", MMPC_VU1_TEST_REPEAT="1", MMPC_VU1_AOT="run",
               MMPC_VU1_EMIT=str(VU1_GEN), MMPC_VU1_FUZZ="1")
    env.pop("PS2X_WINDOW_POS", None)
    with log_path.open("w", encoding="utf-8", errors="replace") as fh:
        code = subprocess.run([str(exe), str(ORIGINAL / ELF_NAME)], stdout=fh, stderr=subprocess.STDOUT, cwd=exe.parent,
                              env=env, timeout=1800).returncode
    files = sorted(VU1_GEN.glob("*.cpp"))
    log(f"vu1-emit exit code {code}; {len(files)} compiled program(s) in {VU1_GEN}; log {log_path}")
    if code != 0:
        sys.exit(code)


def cmd_doctor(_: argparse.Namespace) -> None:
    """Checks what a build and a first run need and names what is missing, before a long build fails half way. Changes
    nothing. Exits 1 when something required is missing."""
    import re
    import zlib

    missing = 0

    def report(ok: bool, what: str, fix: str = "", required: bool = True) -> None:
        nonlocal missing
        mark = "ok     " if ok else ("MISSING" if required else "note   ")
        print(f"[doctor] {mark} {what}" + (f": {fix}" if not ok and fix else ""))
        if not ok and required:
            missing += 1

    def version_of(command: list[str], env: dict | None = None) -> tuple[int, ...] | None:
        # Windows finds a program on this process's PATH, not the PATH in `env`: look it up there first.
        program = shutil.which(command[0], path=(env or os.environ).get("PATH"))
        if program is None:
            return None
        try:
            out = subprocess.run([program, *command[1:]], capture_output=True, text=True, env=env).stdout
        except OSError:
            return None
        found = re.search(r"(\d+)\.(\d+)(?:\.(\d+))?", out)
        return tuple(int(part) for part in found.groups() if part is not None) if found else None

    report(sys.version_info >= (3, 11), f"Python {sys.version.split()[0]} (3.11 or newer)", "install Python 3.11 or newer")
    report(shutil.which("git") is not None, "Git", "install Git for Windows" if WINDOWS else "install git")
    report((ROOT / "ext/PS2Recomp/ps2xRuntime").is_dir(), "the PS2Recomp submodule (ext/PS2Recomp)",
           "run: git submodule update --init")
    if WINDOWS:
        install = find_visual_studio()
        report(install is not None, "Visual Studio with the C++ x64 tools",
               "install Visual Studio 2022 (Community is fine) with the \"Desktop development with C++\" workload")
        tools_there = install is not None
        tools_fix = "it comes with Visual Studio's C++ workload"
    else:
        compiler = os.environ.get("CXX") or ("g++" if shutil.which("g++") else "clang++")
        report(shutil.which(compiler) is not None, f"a C++ compiler ({compiler}; CXX picks another)",
               "install g++ or clang++ (docs/BUILDING.md lists the packages)")
        tools_there = True
        tools_fix = "install it with your package manager (docs/BUILDING.md)"
    if tools_there:
        env = msvc_env()
        cmake = version_of(["cmake", "--version"], env)
        report(cmake is not None and cmake >= (3, 21), f"CMake {'.'.join(map(str, cmake)) if cmake else ''} (3.21 or newer)",
               f"{tools_fix}, or install CMake")
        report(version_of(["ninja", "--version"], env) is not None, "Ninja", tools_fix)
    free = shutil.disk_usage(ROOT).free / 2**30
    report(free >= 15, f"{free:.0f} GB free on the repository's drive (about 15 GB for the build and the disc's files)",
           "make room, or clone to another drive")
    elf = ORIGINAL / ELF_NAME
    if elf.exists():
        crc = zlib.crc32(elf.read_bytes()) & 0xFFFFFFFF
        report(crc == 0x4FA3F727, f"original/{ELF_NAME} (CRC32 {crc:08X})",
               "not the supported SLUS-20377 VER 1.02 build; extract your disc again (pipeline.py extract)")
    else:
        images = sorted(ROOT.glob("*.cue")) + sorted(ROOT.glob("*.iso"))
        if images:
            report(True, f"your disc image {images[0].name} (next: pipeline.py extract \"{images[0].name}\")")
        else:
            report(False, "the game's files from your disc (original/)",
                   "not extracted yet: run pipeline.py extract path/to/your/game.cue (or .iso)")
    have_ghidra = bool(settings().get("ghidra_install_dir") or os.environ.get("GHIDRA_INSTALL_DIR"))
    report(have_ghidra, "Ghidra (only for analyze, pointers and map: re-analysing the ELF)",
           "not set; the build uses the tracked analysis in config/", required=False)
    report(CARD.is_dir() and any(CARD.iterdir()), "saves in original/mc0",
           "none yet: a new game works; copy saves from PCSX2 with tools/mc_extract.py", required=False)
    print(f"[doctor] {'everything needed is there' if missing == 0 else f'{missing} thing(s) missing'}")
    if missing:
        sys.exit(1)


def cmd_all(args: argparse.Namespace) -> None:
    """Every step. Without Ghidra (no ghidra_install_dir in work/local.json, no GHIDRA_INSTALL_DIR) the analysis steps are
    left out and the build uses the tracked results of the last analysis: config/symbols.csv, config/funcmap.csv and
    config/ghidra_stubs.toml."""
    have_ghidra = bool(settings().get("ghidra_install_dir") or os.environ.get("GHIDRA_INSTALL_DIR"))
    analysis = (cmd_symbols, cmd_analyze, cmd_pointers) if have_ghidra else ()
    if not have_ghidra:
        log("no Ghidra configured: building from the tracked function map (config/funcmap.csv, config/ghidra_stubs.toml)")
    for step in (cmd_bootstrap, cmd_tools, cmd_extract, *analysis, cmd_recompile, cmd_iop_aot, cmd_stage, cmd_build):
        step(args)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("doctor", help="check what a build and a first run need (changes nothing)").set_defaults(func=cmd_doctor)
    sub.add_parser("bootstrap").set_defaults(func=cmd_bootstrap)
    sub.add_parser("tools").set_defaults(func=cmd_tools)
    p = sub.add_parser("extract")
    p.add_argument("image", nargs="?", help=".cue, .bin or .iso (default: first .cue/.iso in the repo root)")
    p.add_argument("--boot-only", action="store_true", help="only SYSTEM.CNF, the boot ELF and SYS/ (enough for analysis)")
    p.set_defaults(func=cmd_extract)
    p = sub.add_parser("analyze")
    p.add_argument("--reimport", action="store_true", help="re-import and re-analyze the ELF from scratch")
    p.set_defaults(func=cmd_analyze)
    sub.add_parser("symbols", help="merge ps2_analyzer SDK names into config/symbols.csv").set_defaults(func=cmd_symbols)
    sub.add_parser("map", help="analyze + call graph + decompile all + status").set_defaults(func=cmd_map)
    sub.add_parser("status", help="rebuild config/port_status.csv, docs/PORT_STATUS.md and docs/map/").set_defaults(func=cmd_status)
    p = sub.add_parser("pointers", help="add functions reached only through pointers, re-analyze until stable")
    p.add_argument("--rounds", type=int, default=4)
    p.set_defaults(func=cmd_pointers)
    p = sub.add_parser("script", help="run a Ghidra script from tools/ghidra on the project")
    p.add_argument("--write", action="store_true", help="save changes to the Ghidra project")
    p.add_argument("name")
    p.add_argument("script_args", nargs="*")
    p.set_defaults(func=cmd_script)
    sub.add_parser("recompile").set_defaults(func=cmd_recompile)
    p = sub.add_parser("stage")
    p.add_argument("--play-only", action="store_true", help="stage only the play build (no generated/ needed)")
    p.add_argument("--release", action="store_true",
                   help="leave out the VU1 programs compiled from the disc (work/vu1_aot/gen): a build to hand out (package)")
    p.set_defaults(func=cmd_stage)
    p = sub.add_parser("build")
    p.add_argument("--play", action="store_true", help="build the play build: the ported game without generated code (build/play)")
    p.set_defaults(func=cmd_build)
    sub.add_parser("test", help="build and run the PS2Recomp test suite").set_defaults(func=cmd_test)
    p = sub.add_parser("play", help="play the game with the settings in settings.ini (no time limit)")
    p.add_argument("--env", action="append", help="extra environment variable KEY=VALUE (repeatable)")
    p.add_argument("--play", action="store_true", help="use the play build (build --play)")
    p.set_defaults(func=cmd_play)
    p = sub.add_parser("run")
    p.add_argument("--play", action="store_true", help="run the play build (build --play)")
    p.add_argument("--timeout", type=int, default=20)
    p.add_argument("--shots", type=int, default=0, help="number of window screenshots to take")
    p.add_argument("--shot-every", type=float, default=5.0, help="seconds between screenshots")
    p.add_argument("--pad", help="scripted pad input file (PS2X_PAD_SCRIPT)")
    p.add_argument("--env", action="append", help="extra environment variable KEY=VALUE (repeatable), e.g. MMPC_TRACE=1")
    p.set_defaults(func=cmd_run)
    p = sub.add_parser("iop-aot", help="translate the IOP modules into work/iop_aot (plan P5.3)")
    p.set_defaults(func=cmd_iop_aot)
    p = sub.add_parser("capture", help="visible run that records function calls for difftest")
    p.add_argument("--functions", default="ported", help='comma-separated names or 0xADDRs, or "ported" (default)')
    p.add_argument("--max", type=int, default=8, help="records per function")
    p.add_argument("--every", default="1", help='record every Nth call, or "exp" for calls 1, 8, 64, 512 ... (spreads records over the run)')
    p.add_argument("--autoplay", default="city", choices=["city", "load", "explore"],
                   help="city: a new game; load: the newest save in original/mc0 (tools/mc_extract.py); "
                        "explore: that save, then random play in the city")
    p.add_argument("--script", help="a button script played in the city after loading the newest save (tools/autoplay/)")
    p.add_argument("--play", action="store_true", help="capture with the play build (build --play), ports kept")
    p.add_argument("--timeout", type=int, default=200)
    p.add_argument("--shots", type=int, default=0)
    p.add_argument("--shot-every", type=float, default=45.0)
    p.add_argument("--env", action="append", help="extra environment variable KEY=VALUE (repeatable)")
    p.set_defaults(func=cmd_capture)
    p = sub.add_parser("difftest", help="replay work/difftest records through ported and generated code")
    p.add_argument("--fuzz", type=int, default=0, help="also replay each record N times with mutated arguments")
    p.add_argument("--fuzz-functions", default="", help="comma-separated names to fuzz (default: all)")
    p.add_argument("--changes", default="", help="comma-separated names (or all) whose records list the RDRAM ranges "
                   "the original run changed")
    p.add_argument("--only", default="", help="comma-separated names: replay only these (results.json is left as it was)")
    p.add_argument("--jobs", type=int, default=1, help="split the functions over N runs at the same time (a run takes about one core "
                   "and 200 MB)")
    p.set_defaults(func=cmd_difftest)
    p = sub.add_parser("vu1-capture", help="visible run that records VU1 program runs for plan P4")
    p.add_argument("--max", type=int, default=12, help="files per distinct (code, start PC)")
    p.add_argument("--autoplay", default="explore", choices=["city", "load", "explore"],
                   help="city: a new game; load: the newest save in original/mc0; explore: that save, then random play")
    p.add_argument("--script", help="a button script played in the city after loading the newest save (tools/autoplay/)")
    p.add_argument("--out", help="the folder for the records (default work/vu1_aot/records)")
    p.add_argument("--timeout", type=int, default=200)
    p.add_argument("--shots", type=int, default=0)
    p.add_argument("--shot-every", type=float, default=45.0)
    p.add_argument("--env", action="append", help="extra environment variable KEY=VALUE (repeatable)")
    p.set_defaults(func=cmd_vu1_capture)
    p = sub.add_parser("package", help="a ready-to-run folder from the play build, without game files (dist/)")
    p.add_argument("--zip", action="store_true", help="also pack it as a zip")
    p.add_argument("--version", default="", help="a release's version (e.g. v0.1.0): in README.txt and the zip's name")
    p.set_defaults(func=cmd_package)
    p = sub.add_parser("vu1-test", help="replay work/vu1_aot/records through the VU1 interpreter and compare")
    p.add_argument("--repeat", type=int, default=20, help="runs of every record (only the first is compared), for a steadier speed figure")
    p.add_argument("--aot", choices=["run", "timing", "fuzz"],
                   help="run: replay through the pre-timed programs; timing: check their schedule against the interpreter's pair trace; "
                        "fuzz: random pairs through the native ops and the interpreter's own functions")
    p.add_argument("--fuzz", type=int, default=0, help="cases for the fuzz checks (default 200,000)")
    p.set_defaults(func=cmd_vu1_test)
    p = sub.add_parser("vu1-emit", help="write the VU1 programs the records run as C++ into work/vu1_aot/gen (then stage and build)")
    p.add_argument("--clean", action="store_true", help="delete the programs written before")
    p.set_defaults(func=cmd_vu1_emit)
    p = sub.add_parser("all")
    p.add_argument("image", nargs="?")
    p.add_argument("--reimport", action="store_true")
    p.add_argument("--rounds", type=int, default=4)
    p.set_defaults(func=cmd_all)
    args = parser.parse_args()
    if args.command in LOW_PRIORITY_COMMANDS:
        lower_priority()
    args.func(args)
    return 0


# Compiling, translating, analysing and the headless tests run below normal priority, so they do not take the machine from
# other work on it (on the owner's PC, a remote service that must stay responsive). On Windows the processes a below-normal
# process starts are below normal too, so CMake, Ninja, the compiler, DXC, Ghidra and the headless runner all follow. Game
# runs and captures keep normal priority: their timing is part of what they show. PIPELINE_PRIORITY=normal turns this off
# (for a timing measurement of a build or a test).
LOW_PRIORITY_COMMANDS = {"bootstrap", "tools", "analyze", "map", "pointers", "script", "symbols", "status", "recompile", "stage",
                         "build", "test", "iop-aot", "difftest", "vu1-test", "vu1-emit", "all"}


def lower_priority() -> None:
    if os.environ.get("PIPELINE_PRIORITY", "").lower() == "normal":
        return
    if os.name == "nt":
        import ctypes

        below_normal = 0x00004000  # BELOW_NORMAL_PRIORITY_CLASS
        kernel32 = ctypes.windll.kernel32
        # The process handle is pointer-sized: without these types ctypes passes it as a 32-bit int and the call fails.
        kernel32.GetCurrentProcess.restype = ctypes.c_void_p
        kernel32.SetPriorityClass.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
        kernel32.SetPriorityClass.restype = ctypes.c_int
        if not kernel32.SetPriorityClass(kernel32.GetCurrentProcess(), below_normal):
            log("could not lower the priority; going on at normal")
    else:
        os.nice(10)


if __name__ == "__main__":
    sys.exit(main())
