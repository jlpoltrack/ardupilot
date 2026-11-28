#!/usr/bin/env python3
"""Move chosen functions of a static library into ESP32 IRAM by renaming sections.

ArduPilot is built with -ffunction-sections, and the ESP-IDF linker script places
every .iram1.* input section in IRAM. Renaming .text.<fn> to .iram1.<fn> and
.literal.<fn> to .iram1.<fn>.literal therefore moves <fn> to IRAM without touching
the sources.

  place:   esp32_iram_place.py place --list hot.txt --in lib.a --out hot/lib.a
  profile: esp32_iram_place.py from-profile --csv profile.csv --budget-kb 96 > hot.txt

List format: one demangled function name per line ('#' comments); a line ending in
'*' matches every function whose demangled name starts with the text before it.
A line starting with 'bss:' names a zero-initialised variable to move to PSRAM instead
(.bss.<var> to .ext_ram.bss.<var>; needs CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY).

AP_FLAKE8_CLEAN
"""

import argparse
import csv
import os
import re
import subprocess
import sys
import tempfile


def tool(args, name):
    return os.path.join(args.toolchain, f"xtensa-esp32s3-elf-{name}") if args.toolchain else f"xtensa-esp32s3-elf-{name}"


def read_list(path):
    """Return (exact, prefixes) for functions and for bss variables."""
    funcs, bss = (set(), []), (set(), [])
    with open(path) as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            target = funcs
            if line.startswith("bss:"):
                target, line = bss, line[len("bss:"):].strip()
            if line.endswith("*"):
                target[1].append(line[:-1])
            else:
                target[0].add(line)
    return funcs, bss


def sections(args, out, kind):
    """Map mangled suffix -> size for sections named .<kind>.<suffix>, plus demangled names."""
    sizes = {}
    for m in re.finditer(r"^\s*\d+\s+\.%s\.(\S+)\s+([0-9a-f]+)" % kind, out, re.M):
        sizes[m.group(1)] = max(sizes.get(m.group(1), 0), int(m.group(2), 16))
    mangled = sorted(sizes)
    demangled = subprocess.run([tool(args, "c++filt")], input="\n".join(mangled), check=True,
                               capture_output=True, text=True).stdout.splitlines()
    return sizes, mangled, demangled


def matches(name, rule):
    exact, prefixes = rule
    return name in exact or any(name.startswith(p) for p in prefixes)


def place(args):
    funcs, bss = read_list(args.list)
    out = subprocess.run([tool(args, "objdump"), "-h", args.input], check=True,
                         capture_output=True, text=True).stdout
    sizes, mangled, demangled = sections(args, out, "text")
    chosen = [m for m, d in zip(mangled, demangled) if matches(d, funcs)]
    exact = funcs[0]
    bss_sizes, bss_mangled, bss_demangled = sections(args, out, "bss")
    bss_chosen = [m for m, d in zip(bss_mangled, bss_demangled) if matches(d, bss)]
    # literal sections normally share the function's suffix, but in a COMDAT group (e.g. C2/C5
    # constructors) they carry the group's name, so move every literal in a chosen function's group
    literals = {f".literal.{m}" for m in chosen}
    chosen_text = {f".text.{m}" for m in chosen}
    groups = subprocess.run([tool(args, "readelf"), "-gW", args.input], check=True,
                            capture_output=True, text=True).stdout
    for block in re.split(r"\n(?=COMDAT group section)", groups):
        names = re.findall(r"^\s*\[\s*\d+\]\s+(\S+)", block, re.M)
        if chosen_text.intersection(names):
            literals.update(n for n in names if n.startswith(".literal."))
            # the group's other functions use the same literals, so they must move too
            chosen_text.update(n for n in names if n.startswith(".text."))
    renames = []
    for text in sorted(chosen_text):
        renames += ["--rename-section", f"{text}={args.prefix}.{text[len('.text.'):]}"]
    for lit in sorted(literals):
        renames += ["--rename-section", f"{lit}={args.prefix}.{lit[len('.literal.'):]}.literal"]
    for m in bss_chosen:
        renames += ["--rename-section", f".bss.{m}=.ext_ram.bss.{m}"]
    if args.whole_text:
        # assembly objects (e.g. libgcc's __ieee754_sqrtf) use plain .text, and their symbols have no size, so
        # name matching misses them; move every plain .text (only what the link pulls in lands in IRAM)
        renames += ["--rename-section", f".text={args.prefix}.whole_text",
                    "--rename-section", f".literal={args.prefix}.whole_text.literal"]
    with tempfile.NamedTemporaryFile("w", suffix=".rsp", delete=False) as rsp:
        rsp.write("\n".join(f'"{a}"' for a in renames))
    try:
        os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
        subprocess.run([tool(args, "objcopy"), f"@{rsp.name}", args.input, args.output], check=True)
    finally:
        os.unlink(rsp.name)
    found = {d for m, d in zip(mangled, demangled) if m in set(chosen)}
    missing = [e for e in exact if e not in found]
    moved = [t[len(".text."):] for t in chosen_text]
    print(f"{os.path.basename(args.input)}: {len(moved)} functions, "
          f"{sum(sizes.get(m, 0) for m in moved) / 1024:.1f} KB moved to IRAM; "
          f"{len(bss_chosen)} variables, {sum(bss_sizes[m] for m in bss_chosen) / 1024:.1f} KB of bss to PSRAM; "
          f"{len(missing)} list entries not in this archive")


def from_profile(args):
    rows = list(csv.DictReader(open(args.csv)))
    skip = read_list(args.exclude)[0][0] if args.exclude else set()
    rows = [r for r in rows if int(r["bytes"]) > 0 and int(r["core0_samples"]) >= args.min_samples
            and r["function"] not in skip]
    rows.sort(key=lambda r: -int(r["core0_samples"]) / int(r["bytes"]))
    total = 0
    print(f"# generated from {os.path.basename(args.csv)}: densest functions with >= {args.min_samples} "
          f"core-0 samples, budget {args.budget_kb} KB")
    for r in rows:
        size = int(r["bytes"])
        if total + size > args.budget_kb * 1024:
            continue
        total += size
        print(r["function"])
    print(f"# total {total / 1024:.1f} KB", file=sys.stderr)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--toolchain", help="directory holding xtensa-esp32s3-elf-* (default: PATH)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("place")
    p.add_argument("--list", required=True)
    p.add_argument("--in", dest="input", required=True)
    p.add_argument("--out", dest="output", required=True)
    p.add_argument("--prefix", default=".iram1", help="section prefix for moved code (.iram1 is placed by IDF)")
    p.add_argument("--whole-text", action="store_true", help="also move every plain .text section (libgcc)")
    p.set_defaults(func=place)
    q = sub.add_parser("from-profile")
    q.add_argument("--csv", required=True)
    q.add_argument("--budget-kb", type=float, default=96)
    q.add_argument("--min-samples", type=int, default=2)
    q.add_argument("--exclude", help="existing list whose functions are left out")
    q.set_defaults(func=from_profile)
    args = ap.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
