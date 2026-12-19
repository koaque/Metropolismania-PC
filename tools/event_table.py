"""event_table.py [--out DIR]: what starts each of the game's 96 event types, read from your own disc files.

Reads original/DATA/BIN/EVENT.BIN (the EventType records, config/types/05_classes.h), STRTYPE.BIN (building type names)
and the ELF's event handler table (0x1AF0D0, EventHandler), and writes work/events/event_table.md and .csv: each type's
title, group, queue level, start window, the conditions mm_Event_CheckCondition tests (population, laptop modules, the
person's character type, gender, friendship, home claim meter, home type, where the person stands, the score and approval
tiers), the population ranks it runs at, how long it runs and waits, and its handler's slots by name (config/port_status.csv).
The output is derived from the disc, so it stays in work/ (git-ignored). The mission bot reads the CSV to steer toward
events that have not fired yet.
"""
import argparse
import csv
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ORIGINAL = ROOT / "original"
ELF = ORIGINAL / "SLUS_203.77"
EVENT_BIN = ORIGINAL / "DATA" / "BIN" / "EVENT.BIN"
STRTYPE_BIN = ORIGINAL / "DATA" / "BIN" / "STRTYPE.BIN"
HANDLER_TABLE = 0x1AF0D0
EVENT_SIZE = 0x4C
STRTYPE_SIZE = 0x9C

GROUPS = {1: "residents' requests", 2: "visitors and incidents", 3: "farewell party", 4: "city news and trends",
          5: "pastimes and gossip", 6: "the game's own"}
# How a type starts, by its level (mm_Event_Update, mm_Event_TryStart, mm_Event_StartFromScript): due entries of levels 0
# to 2 go to their own bucket, the rest to bucket 3; bucket 0 fills the second talk slot on the hour, bucket 1 the first
# at the turn of a day, bucket 2 waits for a talk script, bucket 3 for a talk with a person who fits.
LEVELS = {0: "on the hour (2nd talk slot)", 1: "at a new day (1st talk slot, any hour)", 2: "started by a talk script",
          3: "talking to a fitting person (starts at once)", 4: "talking to a fitting person",
          5: "once its population rank comes (any hour)"}
PLACES = {1: "in its home", 2: "at its target (open)", 3: "between two buildings", 4: "outside its home, 8+ from its middle"}
RANK_LIMITS = ["<100", "100-299", "300-499", "500-999", "1000-1499", "1500-1999", "2000-2499", "2500+"]
APPROVAL_TIERS = ["below 0", "0-50", "51-100", "101+"]
SCORE_TIERS = ["below 200", "200-299", "300+"]
SLOTS = ["check", "start", "update", "end", "text", "answer"]

# Event ids the game triggers from code by id (mm_Event_Trigger callers in src/port): id -> where.
CODE_TRIGGERS = {0x206: "city.cpp (CityScene)", 3: "event_kinds.cpp", 6: "laptop.cpp", 0x106: "ui.cpp"}


def elf_reader(path):
    data = path.read_bytes()
    if data[:4] != b"\x7fELF":
        sys.exit(f"{path}: not an ELF")
    phoff, = struct.unpack_from("<I", data, 0x1C)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x2A)
    segments = []
    for i in range(phnum):
        p_type, p_offset, p_vaddr, _, p_filesz = struct.unpack_from("<IIIII", data, phoff + i * phentsize)
        if p_type == 1:
            segments.append((p_vaddr, p_offset, p_filesz))

    def word(address):
        for vaddr, offset, size in segments:
            if vaddr <= address and address + 4 <= vaddr + size:
                return struct.unpack_from("<I", data, offset + address - vaddr)[0]
        return None

    return word


def c_string(raw):
    return raw.split(b"\0", 1)[0].decode("latin-1").strip()


def function_names():
    names = {}
    with (ROOT / "config" / "port_status.csv").open(encoding="utf-8") as fh:
        for row in csv.DictReader(fh):
            names[int(row["address"], 16)] = row["name"]
    return names


def window(start, until):
    if start == 0 and until in (0, 1440):
        return "any time"
    return f"{start // 60:02}:{start % 60:02}-{until // 60:02}:{until % 60:02}" + (" (past midnight)" if until < start else "")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--out", default=str(ROOT / "work" / "events"))
    args = parser.parse_args()
    for path in (ELF, EVENT_BIN, STRTYPE_BIN):
        if not path.exists():
            sys.exit(f"missing {path} (run pipeline.py extract)")
    word = elf_reader(ELF)
    names = function_names()
    events = EVENT_BIN.read_bytes()
    buildings = STRTYPE_BIN.read_bytes()
    building_name = {i: c_string(buildings[i * STRTYPE_SIZE:i * STRTYPE_SIZE + 0x20])
                     for i in range(len(buildings) // STRTYPE_SIZE)}
    rows = []
    for index in range(len(events) // EVENT_SIZE):
        rec = events[index * EVENT_SIZE:(index + 1) * EVENT_SIZE]
        title = c_string(rec[:0x20])
        group, number, priority, level, handler, claim_list, mask, ranks, wait, days = struct.unpack_from("<BBbBBBBBbb", rec, 0x20)
        start, until, finish, population, modules = struct.unpack_from("<HHHHH", rec, 0x2A)
        approval, prosperity, conduct = struct.unpack_from("<BBB", rec, 0x34)
        char_types = [t for t in struct.unpack_from("<4H", rec, 0x38)]
        gender, claim_meter, friendship, place = struct.unpack_from("<BBBB", rec, 0x40)
        home_types = [t for t in struct.unpack_from("<4H", rec, 0x44)]
        listed_chars = []
        for t in char_types[:1 if level == 2 else 4]:
            if t == 0:
                break
            listed_chars.append(t)
        listed_homes = []
        for t in home_types:
            if t == 0:
                break
            listed_homes.append(f"{t} {building_name.get(t, '?')}")
        slots = {}
        if handler != 0:
            pointer = word(HANDLER_TABLE + handler * 4)
            if pointer:
                for i, slot in enumerate(SLOTS):
                    target = word(pointer + i * 4)
                    if target:
                        slots[slot] = names.get(target, f"0x{target:06X}")
        conditions = []
        if population:
            conditions.append(f"population >= {population}")
        if modules:
            conditions.append(f"laptop modules 0x{modules:X}")
        if listed_chars:
            conditions.append("character type " + "/".join(str(t) for t in listed_chars))
        if gender:
            conditions.append(f"gender {gender - 1}")
        if friendship:
            conditions.append("friendship band >= 1")
        if claim_meter:
            conditions.append("home claim meter at level 0")
        if listed_homes:
            conditions.append("home " + " / ".join(listed_homes))
        if place:
            conditions.append(PLACES.get(place, f"place {place}"))
        if prosperity:
            conditions.append(f"prosperity {SCORE_TIERS[prosperity - 1] if prosperity <= 3 else prosperity}")
        if conduct:
            conditions.append(f"conduct {SCORE_TIERS[conduct - 1] if conduct <= 3 else conduct}")
        if approval:
            conditions.append(f"approval {APPROVAL_TIERS[approval - 1] if approval <= 4 else approval}")
        if "check" in slots:
            conditions.append(f"{slots['check']}")
        id_ = group << 8 | number
        rank_list = [RANK_LIMITS[r] for r in range(8) if ranks >> r & 1]
        rows.append({
            "index": index, "id": f"0x{id_:03X}", "title": title, "group": f"{group} {GROUPS.get(group, '')}".strip(),
            "level": f"{level} {LEVELS.get(level, '')}".strip(), "priority": priority,
            "window": window(start, until) if level not in (1, 5) else "any time", "finish": window(finish, finish).split("-")[0],
            "ranks": ", ".join(rank_list) if len(rank_list) < 8 else "all",
            "conditions": "; ".join(conditions) or "none",
            "days": days, "wait": {0: "own level again", -1: "bucket 6", -2: "bucket 7 (never again)"}.get(wait, f"{wait} days"),
            "claims": claim_list - 1 if claim_list else "", "mask": f"0x{mask:02X}",
            "code_trigger": CODE_TRIGGERS.get(id_, ""),
            "handler": handler, **{f"slot_{s}": slots.get(s, "") for s in SLOTS},
        })
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    with (out / "event_table.csv").open("w", encoding="utf-8", newline="") as fh:
        writer = csv.DictWriter(fh, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)
    lines = ["# Event types and what starts them (from your disc; work/, not committed)", "",
             "| # | id | title | level | window | ranks | conditions | days | wait | slots |", "|---|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        slots = ", ".join(f"{s}" for s in SLOTS if r[f"slot_{s}"])
        trigger = f" **triggered by {r['code_trigger']}**" if r["code_trigger"] else ""
        lines.append(f"| {r['index']} | {r['id']} | {r['title']}{trigger} | {r['level']} | {r['window']} | {r['ranks']} | "
                     f"{r['conditions']} | {r['days']} | {r['wait']} | {slots} |")
    (out / "event_table.md").write_bytes(("\n".join(lines) + "\n").encode("utf-8"))
    print(f"{len(rows)} event types -> {out / 'event_table.md'} and event_table.csv")


if __name__ == "__main__":
    main()
