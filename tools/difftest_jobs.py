"""The difftest in several processes (pipeline.py difftest --jobs N).

The replay of a record is bound by one core, and a record is a whole memory image that depends on no other, so the ported
functions are split over N runs of the runner (MMPC_DIFFTEST_ONLY), the largest record sets first. Each run gets its own copy
of the memory cards (replays of the save code write to the card) and its own TMP folder (the functions replayed in child
processes hand their outcomes over through it), both in a folder of this run's that is deleted at the end.

The functions of one source file in TOGETHER stay in one run, in their usual order: the movie decoder's hardware and the MPEG
library's host state carry over from one replay to the next, and Movie_ReadAndDemux fails a record when it runs without the rest
of its group (src/port/README.md, "the movie decoder's hardware").

The result is only clean when every registered function has exactly one result, every record was exact and every run ended
by itself: a run that stops at a record that hangs leaves the functions after it without a result, which counts as a failure.
"""
from __future__ import annotations

import collections
import json
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

TOGETHER = ("movie.cpp", "libmpeg.cpp")
EXACT = re.compile(r"\[difftest\] (\w+): (\d+)/(\d+) exact")
NO_RECORDS = re.compile(r"\[difftest\] (\w+): no records")
TROUBLE = re.compile(r"\[difftest\].*(FAIL|HANG)|\[port\].*fault")


def registered(port: Path) -> dict[str, str]:
    """The names the port registers (PORT_FN), src/port and its platform layer, each with its source file's name."""
    names: list[tuple[str, str]] = []
    for source in sorted(port.glob("*.cpp")) + sorted((port / "platform").glob("*.cpp")):
        names += [(name, source.name) for name in re.findall(r"^\s*PORT_FN\((\w+)\);", source.read_text(encoding="utf-8"), re.M)]
    twice = [name for name, count in collections.Counter(name for name, _ in names).items() if count > 1]
    if twice:
        raise SystemExit(f"registered more than once: {', '.join(twice)}")
    return dict(names)


def split(names: list[str], sources: dict[str, str], records: Path, jobs: int) -> list[list[str]]:
    """The names over `jobs` lists of about the same work: the size of each function's records and a share per record."""
    def work(name: str) -> float:
        folder = records / name
        return 1.0 + (sum(8.0 + entry.stat().st_size / 1e6 for entry in os.scandir(folder)) if folder.is_dir() else 0.0)
    kept = [name for name in names if sources.get(name) in TOGETHER]
    units = [[name] for name in names if name not in set(kept)] + ([kept] if kept else [])
    shards: list[list[str]] = [[] for _ in range(jobs)]
    loads = [0.0] * jobs
    for load, unit in sorted(((sum(map(work, unit)), unit) for unit in units), reverse=True):
        lightest = loads.index(min(loads))
        shards[lightest] += unit
        loads[lightest] += load
    return [shard for shard in shards if shard]


def read_results(log: Path) -> dict[str, tuple[int, int]]:
    """Per function the records that were exact and the records replayed, (0, 0) without any."""
    results: dict[str, tuple[int, int]] = {}
    for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
        for match in EXACT.finditer(line):
            results[match[1]] = (int(match[2]), int(match[3]))
        for match in NO_RECORDS.finditer(line):
            results[match[1]] = (0, 0)
    return results


def run(exe: Path, elf: Path, port: Path, records: Path, cards: list[Path], env: dict[str, str], jobs: int, only: str,
        log_stem: Path) -> int:
    """Replays the functions named in `only` (all the registered ones when empty); 0 when all of it was exact. `cards` are the
    folders of the two card slots."""
    sources = registered(port)
    names = [name for name in only.split(",") if name] if only else list(sources)
    work = Path(tempfile.mkdtemp(prefix="mmpc_difftest_jobs_"))
    runs = []
    try:
        for index, shard in enumerate(split(names, sources, records, jobs)):
            card, temp = work / f"card{index}", work / f"tmp{index}"
            for source, copy in zip(cards, (card, card.with_name(card.name + "_slot1"))):
                if source.is_dir():
                    shutil.copytree(source, copy)
            card.mkdir(exist_ok=True)
            temp.mkdir()
            log = log_stem.with_name(f"{log_stem.name}-{index}.log")
            own = dict(env, MMPC_DIFFTEST_ONLY=",".join(shard), MMPC_CARD_DIR=str(card), TMP=str(temp), TEMP=str(temp), TMPDIR=str(temp))
            with log.open("wb") as out:
                runs.append((log, shard, subprocess.Popen([str(exe), str(elf)], cwd=exe.parent, env=own, stdout=out, stderr=subprocess.STDOUT)))
        results: dict[str, tuple[int, int]] = {}
        clean = True
        for log, shard, process in runs:
            code = process.wait()
            found = read_results(log)
            results.update({name: found[name] for name in shard if name in found})
            print(f"[difftest] {log.name}: exit code {code}, {len(found)} of {len(shard)} functions")
            for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
                if TROUBLE.search(line):
                    print(f"    {line[:240]}")
            clean &= code == 0
    finally:
        for _, _, process in runs:
            if process.poll() is None:
                process.kill()
                process.wait()
        shutil.rmtree(work, ignore_errors=True)
    missing = [name for name in names if name not in results]
    wrong = [name for name, (exact, replayed) in results.items() if exact != replayed]
    without = sum(replayed == 0 for _, replayed in results.values())
    print(f"[difftest] {len(results) - without} function(s) tested, {without} without records; "
          f"{sum(replayed for _, replayed in results.values())} record(s), {sum(b - a for a, b in results.values())} failed")
    if missing:
        print(f"[difftest] without a result (a run ended early): {', '.join(missing)}")
    if wrong:
        print(f"[difftest] not exact: {', '.join(wrong)}")
    if not only and not missing:
        write_results(records / "results.json", results)
    return 0 if clean and not missing and not wrong else 1


def write_results(path: Path, results: dict[str, tuple[int, int]]) -> None:
    """results.json as a whole run in one process writes it (tools/port_status.py reads it)."""
    addresses = {}
    if path.exists():
        addresses = {entry["name"]: address for address, entry in json.loads(path.read_text(encoding="utf-8")).items()}
    unknown = [name for name, (_, replayed) in results.items() if replayed and name not in addresses]
    if unknown:  # a function's first records: the addresses come from a run in one process
        print(f"[difftest] results.json left as it was; run without --jobs once for: {', '.join(unknown)}")
        return
    lines = [f'  "{addresses[name]}": {{"name": "{name}", "records": {replayed}, "failed": {replayed - exact}, '
             f'"pass": {"true" if exact == replayed else "false"}}}' for name, (exact, replayed) in results.items() if name in addresses]
    path.write_bytes(("{\n" + ",\n".join(lines) + "\n}\n").encode("utf-8"))
