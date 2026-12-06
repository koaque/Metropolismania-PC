#!/usr/bin/env python3
"""Writes the game's talk scripts (the WORDS files) as readable listings, from your disc's files: work/words/ (game text,
never committed). The format is the one the port's interpreter reads (src/port/words.cpp: mm_Words_StepImpl and
mm_Words_ExpandLine, mm_Words_Init for the banks); the callbacks are named from the ELF's three member-function tables
(conditions 0x1B9100, text getters 0x1B9570, actions 0x1B9630, filled at start-up from a template) and
config/port_status.csv.

Files written:
  scripts.txt      WORDS.BIN: one script block per character type (bank 0 is the block's own text)
  events.txt       WORDSEVE.BIN: per event kind, the script words it gives in place of a block's own (bank 3 its text)
  common.txt       WORDSCOM.BIN (bank 1): the lines, menus and answers every script can use
  types.txt        WORDSTEN.BIN (bank 2): the lines, menus and answers that depend on the building type of the talk
  callbacks.txt    the condition, text getter and action tables with their functions

usage: words_dump.py [--out DIR]
"""
from __future__ import annotations

import argparse
import csv
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ORIGINAL = ROOT / "original"
BIN = ORIGINAL / "DATA" / "BIN"
ELF = ORIGINAL / "SLUS_203.77"
TABLES = {"cond": 0x1B9100, "text": 0x1B9570, "act": 0x1B9630}
TEMPLATE = 0x1B1B48
EVENT_TABLE = ROOT / "work" / "events" / "event_table.csv"


def u16(data, off):
    return struct.unpack_from("<H", data, off)[0]


def s16(data, off):
    return struct.unpack_from("<h", data, off)[0]


def u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def text_of(raw: bytes) -> str:
    raw = raw.split(b"\0", 1)[0]
    return raw.decode("shift_jis", "replace").replace("\n", "\\n")


# ---------------------------------------------------------------- the ELF's callback tables

def elf_words():
    data = ELF.read_bytes()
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
                return struct.unpack_from("<i", data, offset + address - vaddr)[0]
        return None

    return word


def function_names():
    names = {}
    with (ROOT / "config" / "port_status.csv").open(encoding="utf-8") as fh:
        for row in csv.DictReader(fh):
            names[int(row["address"], 16)] = row["name"]
    return names


def callback_tables():
    """The 147 callbacks, member function pointers (12 bytes: this delta, vtable slot or -1, the function), which the
    game copies at start-up (mm_StaticInit_WordsTable) from a template at 0x1B1B48, 16 bytes apart: conditions #0 to
    #93, text getters #94 to #109, actions #110 to #146."""
    word, names = elf_words(), function_names()
    entries = []
    for i in range(147):
        at = TEMPLATE + 16 * i
        slot, target = word(at + 4), word(at + 8) & 0xFFFFFFFF
        if slot < 0:
            entries.append(names.get(target, f"fn_{target:06x}").removeprefix("mm_"))
        else:
            entries.append(f"virtual+{slot:#x}")
    return {"cond": entries[:94], "text": entries[94:110], "act": entries[110:]}


# ---------------------------------------------------------------- banks

class Bank:
    """A text bank: six tables at the given offsets of `data` (line offsets, line codes, choice ranges, answers,
    string offsets, strings)."""

    def __init__(self, data: bytes, offsets: list[int], name: str):
        self.data, self.name = data, name
        self.lineOffsets, self.lineCodes, self.choiceRanges, self.answers, self.stringOffsets, self.strings = offsets
        # The line codes run up to the choice ranges; each line up to the next line's start (conditions inside a line
        # jump over columns, so a line can hold several ends).
        self.codes_end = max(0, (self.choiceRanges - self.lineCodes) // 2)
        count = max(0, (self.lineCodes - self.lineOffsets) // 2)
        self.starts = sorted({u16(data, self.lineOffsets + 2 * i) for i in range(count)})

    def line_end(self, start: int) -> int:
        later = [s for s in self.starts if s > start]
        return min(later) if later else self.codes_end

    def string(self, index: int) -> str:
        off = u16(self.data, self.stringOffsets + 2 * index)
        return text_of(self.data[self.strings + off:self.strings + off + 400])

    def line_start(self, index: int) -> int:
        return u16(self.data, self.lineOffsets + 2 * index)

    def code(self, column: int) -> int:
        return s16(self.data, self.lineCodes + 2 * column)

    def choice_range(self, index: int) -> tuple[int, int]:
        return u16(self.data, self.choiceRanges + 2 * index), u16(self.data, self.choiceRanges + 2 * index + 2)

    def answer(self, index: int) -> tuple[int, int, int]:
        mode, first = struct.unpack_from("<hH", self.data, self.answers + 4 * index)
        nxt = u16(self.data, self.answers + 4 * index + 6)
        return mode, first, nxt


def bank_at(data: bytes, base: int, header: int, name: str) -> Bank:
    return Bank(data, [base + u32(data, header + 4 * i) for i in range(6)], name)


def count_between(start: int, offsets: list[int], end: int, size: int) -> int:
    later = [o for o in offsets if o > start]
    return ((min(later) if later else end) - start) // size


class Dumper:
    def __init__(self, tables):
        self.tables = tables
        common = (BIN / "WORDSCOM.BIN").read_bytes()
        self.bank1 = bank_at(common, 0, 0, "common")
        self.common = common
        ten = (BIN / "WORDSTEN.BIN").read_bytes()
        self.ten = ten
        self.remaps = [u32(ten, 4 * i) for i in range(5)]  # typeBases, lineRemap, choiceRemap, answerRemap, stringRemap
        self.bank2 = Bank(ten, [u32(ten, 4 * i) for i in range(5, 11)], "type")
        # Bank 2 has no line offsets of its own: the line remap holds each line's start in its line codes.
        self.bank2.starts = sorted({u16(ten, self.remaps[1] + 2 * i) for i in range((self.remaps[2] - self.remaps[1]) // 2)})

    # A callback by kind and number, with its argument when the word set one.
    def call(self, kind: str, number: int, arg=None) -> str:
        entries = self.tables[kind]
        name = entries[number] if 0 <= number < len(entries) else f"{kind}#{number}"
        return f"{name}({'' if arg is None else arg})"

    def cond_word(self, token: int) -> tuple[str, int | None]:
        """A condition word (-9010 to -8001): its call text."""
        if token >= -8900:
            return self.call("cond", token + 8927), None
        if token >= -8960:
            rel = token + 8960
            return self.call("cond", rel % 26 + 1, rel // 26), rel // 26
        return self.call("cond", 0, token + 9000), token + 9000

    def text_word(self, token: int) -> str:
        if token >= -7900:
            return self.call("text", token + 7907)
        if token >= -7960:
            rel = token + 7960
            return self.call("text", rel % 6 + 1, rel // 6)
        return self.call("text", 0, token + 8000)

    def bank(self, number: int, own: Bank | None, event: Bank | None) -> Bank | None:
        return {0: own, 1: self.bank1, 2: self.bank2, 3: event}.get(number)

    def bank2_index(self, remap: int, index: int, type_index: int | None) -> int | None:
        if type_index is None:
            return None
        base = u16(self.ten, self.remaps[0] + 8 * type_index + 2 * (remap - 1))
        return u16(self.ten, self.remaps[remap] + 2 * (index + base))

    def menu(self, code: int, own: Bank | None, event: Bank | None, type_index: int | None) -> str:
        """A result code, as the talk window takes it (mm_TalkConv_Active): below -6000 the line waits for a button (-6007
        ends the talk), -6000 to -2001 a menu, -2000 and up a name entry."""
        special = {-6007: "end of the talk", -2005: "main talk menu (bank 1 menu 0, entries hidden by age and friendship)",
                   -2004: "event menu", -2003: "wants menu", -2002: "food menu", -2001: "shop goods and the money panel"}
        if code in special:
            return special[code]
        if code < -6000:
            return "wait for a button"
        if -6000 <= code < -2005:
            number, index = (code + 6000) // 1000, (code + 6000) % 1000
            b = self.bank(number, own, event)
            if b is None:
                return f"menu {number}.{index}"
            if number == 2:
                index = self.bank2_index(2, index, type_index)
                if index is None:
                    return f"menu {number}.{(code + 6000) % 1000} (by building type)"
            first, end = b.choice_range(index)
            return "menu: " + " | ".join(b.string(i) for i in range(first, end))
        if -2000 <= code <= -1:
            return f"name entry {code}"
        return f"result {code}"

    def line(self, code: int, own: Bank | None, event: Bank | None, type_index: int | None) -> str:
        """A line of text (bank * 1000 + line), word by word."""
        number, index = code // 1000, code % 1000
        b = self.bank(number, own, event)
        if b is None:
            return f"<line {number}.{index}: no bank>"
        if number == 2:
            start = self.bank2_index(1, index, type_index)
            if start is None:
                return f"<line 2.{index}: by building type>"
        else:
            start = b.line_start(index)
        parts = []
        for column in range(b.line_end(start) - start):
            token = b.code(start + column)
            parts.append(f"{column}:")
            if -6009 <= token <= -6001:
                parts.append("[END: end of the talk]" if token == -6007 else "[END: wait for a button]")
                continue
            if token >= 10000:
                sb, n = (token - 10000) // 1000, (token - 10000) % 1000
                sbank = self.bank(sb, own, event)
                if sb == 2:
                    off = self.bank2_index(4, n, type_index)
                    parts.append(f"\"{text_of(self.ten[self.bank2.strings + off:self.bank2.strings + off + 400])}\""
                                 if off is not None else f"<string 2.{n}>")
                else:
                    parts.append(f"\"{sbank.string(n)}\"" if sbank else f"<string {sb}.{n}>")
            elif token >= 5000:
                ab, n = (token - 5000) // 1000, (token - 5000) % 1000
                abank = self.bank(ab, own, event)
                if ab == 2:
                    n = self.bank2_index(3, n, type_index)
                if abank is None or n is None:
                    parts.append(f"<answer {token}>")
                    continue
                mode, first, nxt = abank.answer(n)
                choices = " / ".join(abank.string(i) for i in range(first, nxt))
                if mode < -9000:
                    how = "random"
                elif mode >= -8900:
                    how = self.call("cond", mode + 8927)
                elif mode >= -8960:
                    rel = mode + 8960
                    how = self.call("cond", rel % 26 + 1, rel // 26)
                else:
                    how = self.call("cond", 0, mode + 9000)
                parts.append(f"{{{how}: {choices}}}")
            elif token < -9010:
                parts.append(f"[arg {token + 10000}]")
            elif token < -8000:
                parts.append(f"[if {self.cond_word(token)[0]} skip]")
            elif token < -7000:
                parts.append(f"{{{self.text_word(token)}}}")
            elif token < -6010:
                parts.append(f"[do {self.call('act', token + 7000)}]")
            elif token < 0:
                parts.append(f"[STOP: {self.menu(token, own, event, type_index)}]")
            else:
                parts.append(f"[goto col {token}]")
        return " ".join(parts)

    def script(self, data: bytes, start: int, end: int, own: Bank | None, event: Bank | None, out: list[str],
               type_index: int | None = None, first: int = 0) -> None:
        """Script words from `start` (bytes) to `end`, one per row: position, then what the interpreter does with it."""
        count = (end - start) // 2
        for pos in range(first, count):
            token = s16(data, start + 2 * pos)
            if token < -9010:
                what = f"arg = {token + 10000}"
            elif token < -8000:
                what = f"if {self.cond_word(token)[0]}: skip that many"
            elif token >= 5000:
                what = f"say {token - 5000}: {self.line(token - 5000, own, event, type_index)}"
            elif token >= 0:
                what = f"goto {token}"
            elif token >= -6010:
                what = f"stop: {self.menu(token, own, event, type_index)}"
            elif token == -6011:
                what = "restart"
            else:
                what = f"do {self.call('act', token + 7000)}"
            out.append(f"  {pos:4d}  {what}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--out", default=str(ROOT / "work" / "words"))
    args = parser.parse_args()
    for name in ("WORDS.BIN", "WORDSEVE.BIN", "WORDSCOM.BIN", "WORDSTEN.BIN"):
        if not (BIN / name).exists():
            sys.exit(f"{BIN / name} missing; run: pipeline.py extract")
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    tables = callback_tables()
    d = Dumper(tables)

    lines = []
    for kind, entries in tables.items():
        lines.append(f"== {kind} table at {TABLES[kind]:#x}: {len(entries)} entries")
        lines += [f"  {i:3d}  {name}" for i, name in enumerate(entries)]
    (out_dir / "callbacks.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    # WORDS.BIN: the block size, then blocks of that size (block n holds character type n's script).
    words = (BIN / "WORDS.BIN").read_bytes()
    size = u32(words, 0)
    lines = [f"WORDS.BIN: {(len(words) - 4) // size} blocks of {size:#x} bytes (block n: character type n)"]
    for n in range(1, (len(words) - 4) // size + 1):
        base = 4 + (n - 1) * size
        block = words[base:base + size]
        offsets = [u32(block, 4 * i) for i in range(7)]
        if offsets[0] == 0 or offsets[0] >= size:
            continue
        own = bank_at(block, 0, 4, f"block {n}")
        lines.append(f"\n== block {n}")
        end = min([o for o in offsets if o > offsets[0]] or [size])
        d.script(block, offsets[0], end, own, None, lines)
    (out_dir / "scripts.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    # WORDSEVE.BIN: per event kind a block: an entry per script block number (the first of its words, below 0 the block's
    # own), the words, then bank 3.
    titles = {}
    if EVENT_TABLE.exists():
        with EVENT_TABLE.open(encoding="utf-8") as fh:
            for row in csv.DictReader(fh):
                titles[int(row["index"])] = row["title"]
    eve = (BIN / "WORDSEVE.BIN").read_bytes()
    esize = u32(eve, 0)
    lines = [f"WORDSEVE.BIN: {(len(eve) - 4) // esize} blocks of {esize:#x} bytes (block k: event kind k)"]
    for k in range(1, (len(eve) - 4) // esize + 1):
        base = 4 + (k - 1) * esize
        block = eve[base:base + esize]
        entries_off, words_off = u32(block, 0), u32(block, 4)
        if entries_off == 0 and words_off == 0:
            continue
        event_bank = bank_at(block, 0, 8, f"event {k}")
        offsets = [u32(block, 4 * i) for i in range(8)]
        words_end = min([o for o in offsets if o > words_off] or [esize])
        entry_count = count_between(entries_off, offsets, esize, 2)
        lines.append(f"\n== event kind {k} {titles.get(k, '')}".rstrip())
        starts = sorted({s16(block, entries_off + 2 * i) for i in range(entry_count) if s16(block, entries_off + 2 * i) >= 0})
        users = {}
        for i in range(entry_count):
            first = s16(block, entries_off + 2 * i)
            if first >= 0:
                users.setdefault(first, []).append(i)
        for first in starts:
            nxt = [s for s in starts if s > first]
            lines.append(f"  -- for script blocks {', '.join(map(str, users[first]))} (from word {first}; bank 0 as block "
                         f"{users[first][0]})")
            stop = words_off + 2 * (nxt[0] if nxt else (words_end - words_off) // 2)
            d.script(block, words_off, stop, word_bank(words, size, users[first][0]), event_bank, lines, first=first)
    (out_dir / "events.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    # Bank 1 on its own: every line and menu.
    b1 = d.bank1
    offs = [b1.lineOffsets, b1.lineCodes, b1.choiceRanges, b1.answers, b1.stringOffsets, b1.strings]
    n_lines = count_between(b1.lineOffsets, offs, len(b1.data), 2)
    n_menus = count_between(b1.choiceRanges, offs, len(b1.data), 2) - 1
    lines = [f"WORDSCOM.BIN (bank 1): {n_lines} lines, {n_menus} menus"]
    lines += [f"  line {i}: {d.line(1000 + i, None, None, None)}" for i in range(n_lines)]
    for i in range(max(n_menus, 0)):
        first, end = b1.choice_range(i)
        lines.append(f"  menu {i} (code {i - 5000}): " + " | ".join(b1.string(j) for j in range(first, end)))
    (out_dir / "common.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    # Bank 2 by building type (STRTYPE.BIN's order): each type's bases into the four remaps; types that share all four
    # say the same, so they are listed together. A type's lines and menus run up to the next type's base.
    ten, rm = d.ten, d.remaps
    names = type_names()
    n_types = (rm[1] - rm[0]) // 8
    bases = [tuple(u16(ten, rm[0] + 8 * t + 2 * k) for k in range(4)) for t in range(n_types)]
    remap_len = [(rm[1 + k + 1] if k < 3 else d.bank2.lineOffsets) - rm[1 + k] for k in range(4)]
    groups = {}
    for t, b in enumerate(bases):
        groups.setdefault(b, []).append(t)
    lines = [f"WORDSTEN.BIN (bank 2): {n_types} building types, {len(groups)} different sets of text"]
    for b, types in sorted(groups.items(), key=lambda kv: kv[1][0]):
        lines.append("\n== " + ", ".join(f"{t} {names.get(t, '')}".strip() for t in types))
        later = [o[0] for o in groups if o[0] > b[0]]
        count = (min(later) if later else remap_len[0] // 2) - b[0]
        lines += [f"  line {i}: {d.line(2000 + i, None, None, types[0])}" for i in range(count)]
        later = [o[1] for o in groups if o[1] > b[1]]
        count = (min(later) if later else remap_len[1] // 2) - b[1]
        for i in range(count):
            index = d.bank2_index(2, i, types[0])
            first, end = d.bank2.choice_range(index)
            lines.append(f"  menu {i} (code {i - 4000}): " + " | ".join(d.bank2.string(j) for j in range(first, end)))
    (out_dir / "types.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"written to {out_dir}: scripts.txt, events.txt, common.txt, types.txt, callbacks.txt")


def word_bank(words: bytes, size: int, n: int) -> Bank | None:
    """Bank 0 of WORDS.BIN block n (character type n), or None when the file has no such block."""
    base = 4 + (n - 1) * size
    if n < 1 or base + size > len(words):
        return None
    return bank_at(words[base:base + size], 0, 4, f"block {n}")


def type_names() -> dict[int, str]:
    """Building type names from STRTYPE.BIN (0x9C bytes a type, the name first)."""
    data = (BIN / "STRTYPE.BIN").read_bytes()
    return {i: data[i * 0x9C:i * 0x9C + 0x20].split(b"\0")[0].decode("ascii", "replace") for i in range(len(data) // 0x9C)}


if __name__ == "__main__":
    main()
