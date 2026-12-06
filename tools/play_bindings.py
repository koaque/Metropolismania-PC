#!/usr/bin/env python3
"""Writes config/play_bindings.csv: the game addresses the runtime serves with its own handlers (the SDK and kernel
functions ps2_recomp binds to ps2_stubs:: or ps2_syscalls::), and the bounds of the runtime's function table. The play
build (pipeline.py build --play) has no generated code, so pipeline.py stage writes these bindings into it from the list.
The list holds names and addresses only, no code.
usage: play_bindings.py        (after pipeline.py recompile; reads generated/)
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GENERATED = ROOT / "generated"
OUT = ROOT / "config" / "play_bindings.csv"


def main() -> None:
    stubs_header = GENERATED / "ps2_recompiled_stubs.h"
    register = GENERATED / "register_functions.cpp"
    if not stubs_header.exists() or not register.exists():
        sys.exit("generated/ has no ps2_recompiled_stubs.h or register_functions.cpp; run: pipeline.py recompile")
    table = register.read_text(encoding="utf-8")
    bounds = {}
    for key in ("Base", "End", "SlotCount"):
        m = re.search(rf"g_ps2RecompiledFunctionTable{key} = (0x[0-9a-f]+|\d+)u;", table)
        if not m:
            sys.exit(f"register_functions.cpp has no g_ps2RecompiledFunctionTable{key}")
        bounds[key] = int(m.group(1), 0)
    slots = {m.group(2): int(m.group(1)) for m in re.finditer(r"g_ps2RecompiledFunctionTable\[(\d+)\] = (\w+);", table)}

    rows = []
    for m in re.finditer(r"^void (\w+)_0x([0-9a-f]+)\(", stubs_header.read_text(encoding="utf-8"), re.M):
        name, address = m.group(1), int(m.group(2), 16)
        symbol = f"{name}_0x{m.group(2)}"
        body = (GENERATED / f"{symbol}.cpp").read_text(encoding="utf-8")
        calls = re.findall(r"^\s+(ps2_(?:stubs|syscalls)::\w+)\(rdram, ctx, runtime\);", body, re.M)
        if len(calls) != 1 or "ctx->pc = getRegU32(ctx, 31);" not in body:
            sys.exit(f"{symbol}.cpp is not a plain handler binding (set pc to ra, call one handler)")
        slot = slots.get(symbol)
        if slot is None or bounds["Base"] + 4 * slot != address:
            sys.exit(f"{symbol} is not in the function table at its own address")
        rows.append((address, name, calls[0]))

    lines = ["# Runtime handlers bound at game addresses, for the play build without generated code. Written by",
             "# tools/play_bindings.py from a recompile (generated/); pipeline.py stage turns it into the play build's table.",
             f"# table 0x{bounds['Base']:x} 0x{bounds['End']:x} {bounds['SlotCount']}",
             "address,name,handler"]
    lines += [f"0x{address:x},{name},{handler}" for address, name, handler in sorted(rows)]
    OUT.write_bytes(("\n".join(lines) + "\n").encode("utf-8"))
    print(f"{OUT.relative_to(ROOT)}: {len(rows)} binding(s), table 0x{bounds['Base']:x} to 0x{bounds['End']:x}")


if __name__ == "__main__":
    main()
