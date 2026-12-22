#!/usr/bin/env python3
"""Reads a crash report (logs/crash-<date-time>.txt, src/overrides/crash_report.h) and names the functions and source lines
behind its addresses.

usage: crash_lookup.py REPORT [--symbols FOLDER]
  --symbols: the folder with the crashed version's ps2EntryRunner.exe and .pdb; default: the folder `pipeline.py package
             --version` kept for a release (dist/symbols/<version>) whose program was made from the report's commit, else the
             play build's own (build/play)

The addresses only mean something with the very build that crashed: the program and its .pdb must be the ones from that
build. Windows only (it asks Windows' dbghelp.dll)."""

from __future__ import annotations

import argparse
import ctypes
import re
import sys
from ctypes import wintypes
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROGRAM = "ps2EntryRunner.exe"
BASE = 0x1_4000_0000  # where the program is laid out for the lookup; any place does


class SymbolInfo(ctypes.Structure):
    _fields_ = [("SizeOfStruct", wintypes.ULONG), ("TypeIndex", wintypes.ULONG), ("Reserved", ctypes.c_uint64 * 2),
                ("Index", wintypes.ULONG), ("Size", wintypes.ULONG), ("ModBase", ctypes.c_uint64), ("Flags", wintypes.ULONG),
                ("Value", ctypes.c_uint64), ("Address", ctypes.c_uint64), ("Register", wintypes.ULONG), ("Scope", wintypes.ULONG),
                ("Tag", wintypes.ULONG), ("NameLen", wintypes.ULONG), ("MaxNameLen", wintypes.ULONG), ("Name", wintypes.WCHAR * 2048)]


class Line(ctypes.Structure):
    _fields_ = [("SizeOfStruct", wintypes.DWORD), ("Key", ctypes.c_void_p), ("LineNumber", wintypes.DWORD),
                ("FileName", wintypes.LPWSTR), ("Address", ctypes.c_uint64)]


class Symbols:
    """One program's .pdb, opened through dbghelp."""

    def __init__(self, folder: Path) -> None:
        self.help = ctypes.WinDLL("dbghelp.dll")
        self.process = wintypes.HANDLE(1)  # any number that names this session
        self.help.SymInitializeW.argtypes = [wintypes.HANDLE, wintypes.LPCWSTR, wintypes.BOOL]
        self.help.SymLoadModuleExW.argtypes = [wintypes.HANDLE, wintypes.HANDLE, wintypes.LPCWSTR, wintypes.LPCWSTR, ctypes.c_uint64,
                                               wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD]
        self.help.SymLoadModuleExW.restype = ctypes.c_uint64
        self.help.SymFromAddrW.argtypes = [wintypes.HANDLE, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(SymbolInfo)]
        self.help.SymGetLineFromAddrW64.argtypes = [wintypes.HANDLE, ctypes.c_uint64, ctypes.POINTER(wintypes.DWORD), ctypes.POINTER(Line)]
        self.help.SymSetOptions(0x2 | 0x10 | 0x80000)  # undecorated names, line numbers, only the matching .pdb
        if not self.help.SymInitializeW(self.process, str(folder), False):
            sys.exit("dbghelp could not start")
        if not self.help.SymLoadModuleExW(self.process, None, str(folder / PROGRAM), None, BASE, 0, None, 0):
            sys.exit(f"{folder / PROGRAM} could not be opened")

    def name(self, offset: int) -> str | None:
        info = SymbolInfo()
        info.SizeOfStruct = SymbolInfo.Name.offset + 4  # as the C structure's size, whose name is one character
        info.MaxNameLen = 2047
        past = ctypes.c_uint64()
        if not self.help.SymFromAddrW(self.process, BASE + offset, ctypes.byref(past), ctypes.byref(info)):
            return None
        text = f"{info.Name} + 0x{past.value:x}"
        line, column = Line(), wintypes.DWORD()
        line.SizeOfStruct = ctypes.sizeof(Line)
        if self.help.SymGetLineFromAddrW64(self.process, BASE + offset, ctypes.byref(column), ctypes.byref(line)):
            text += f"  ({Path(line.FileName).name}:{line.LineNumber})"
        return text


def symbols_for(commit: str) -> Path:
    """The folder whose program holds the commit's name (the report's build stamp is compiled into it)."""
    kept = sorted((ROOT / "dist" / "symbols").glob("*"), reverse=True)
    for folder in [*kept, ROOT / "build/play/ps2xRuntime"]:
        program = folder / PROGRAM
        if commit != "unknown" and program.exists() and commit.encode() in program.read_bytes():
            return folder
    sys.exit(f"no program from commit {commit} in dist/symbols or build/play: name its folder with --symbols")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("report", type=Path)
    parser.add_argument("--symbols", type=Path)
    args = parser.parse_args()
    if sys.platform != "win32":
        sys.exit("crash_lookup.py runs on Windows")
    text = args.report.read_text(encoding="utf-8", errors="replace")
    build = re.search(r"^Build:\s+(\S+)", text, re.MULTILINE)
    folder = (args.symbols or symbols_for(build.group(1) if build else "unknown")).resolve()
    print(f"symbols: {folder}\n")
    symbols = Symbols(folder)
    calls = False
    for line in text.splitlines():
        calls = line.startswith("Calls:") or (calls and line.startswith("  "))
        found = re.search(re.escape(PROGRAM) + r"\+0x([0-9a-fA-F]+)", line)
        if found:
            offset = int(found.group(1), 16)
            # a call's address is the one it returns to: the instruction before it is the call
            returns = calls and not re.match(r"\s+0\s", line)
            name = symbols.name(offset - 1 if returns else offset)
            line = f"{line}  {name}" if name else line
        print(line)


if __name__ == "__main__":
    main()
