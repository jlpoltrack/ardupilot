#!/usr/bin/env python3
"""List direct callers of chosen functions in an ESP32 (Xtensa) ELF, optionally weighted by a PC profile.

  callers: esp32_callers.py --board esp32s3plane callers powf atan2f
  doubles: esp32_callers.py --board esp32s3plane doubles   (functions calling soft double-precision helpers)
  --profile profile.csv adds each caller's share of core-0 samples (from esp32_jtag.py profile --csv).

AP_FLAKE8_CLEAN
"""

import argparse
import collections
import csv
import re
import subprocess

import esp32_env

# libgcc soft-float double helpers, and the double libm entry points
DOUBLE_HELPERS = {
    "__adddf3", "__subdf3", "__muldf3", "__divdf3", "__negdf2", "__extendsfdf2", "__truncdfsf2",
    "__fixdfsi", "__fixunsdfsi", "__fixdfdi", "__floatsidf", "__floatunsidf", "__floatdidf", "__floatundidf",
    "__eqdf2", "__nedf2", "__ltdf2", "__ledf2", "__gtdf2", "__gedf2", "__unorddf2",
    "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "sqrt", "pow", "exp", "log", "fmod", "floor", "ceil",
}


def memory_words(args):
    """Return {address: 32-bit word} for allocated sections, from objdump -s."""
    heads = subprocess.run([args.objdump, "-h", args.elf], check=True, capture_output=True, text=True).stdout
    names = re.findall(r"^\s*\d+\s+(\S+)\s+[0-9a-f]+\s+[0-9a-f]+", heads, re.M)
    names = [n for n in names if not n.startswith(".debug") and n not in (".comment", ".xtensa.info")]
    cmd = [args.objdump, "-s"] + [a for n in names for a in ("-j", n)] + [args.elf]
    dump = subprocess.run(cmd, check=True, capture_output=True, text=True).stdout
    words = {}
    for m in re.finditer(r"^ ([0-9a-f]{8}) ((?:[0-9a-f]{8} ?){1,4})", dump, re.M):
        base = int(m.group(1), 16)
        for i, w in enumerate(m.group(2).split()):
            if len(w) == 8:
                words[base + 4 * i] = int.from_bytes(bytes.fromhex(w), "little")
    return words


def rom_symbols(args):
    out = subprocess.run([args.nm, args.elf], check=True, capture_output=True, text=True).stdout
    return {int(a, 16): n for a, t, n in (line.split() for line in out.splitlines() if len(line.split()) == 3)
            if t == "A" and 0x40000000 <= int(a, 16) < 0x40060000}


def call_graph(args):
    """Return {callee: Counter(caller -> call sites)} from objdump -d -C.

    Calls into ROM are made by loading the address with l32r and then callx, so an l32r
    whose literal is a ROM function's address counts as a call to it."""
    out = subprocess.run([args.objdump, "-d", "-C", "--no-show-raw-insn", args.elf], check=True,
                         capture_output=True, text=True).stdout
    words, rom = memory_words(args), rom_symbols(args)
    graph = collections.defaultdict(collections.Counter)
    func = None
    head = re.compile(r"^[0-9a-f]+ <(.+)>:$")
    call = re.compile(r"\bcall(?:0|4|8|12)\s+[0-9a-f]+ <([^+>]+)>")
    l32r = re.compile(r"\bl32r\s+a\d+, ([0-9a-f]+)")
    for line in out.splitlines():
        m = head.match(line)
        if m:
            func = m.group(1)
            continue
        if not func:
            continue
        m = call.search(line)
        if m:
            graph[m.group(1)][func] += 1
            continue
        m = l32r.search(line)
        if m and words.get(int(m.group(1), 16)) in rom:
            graph[rom[words[int(m.group(1), 16)]]][func] += 1
    return graph


def load_profile(path):
    if not path:
        return {}
    return {r["function"]: float(r["pct"]) for r in csv.DictReader(open(path))}


def report(rows, prof):
    rows = sorted(rows, key=lambda r: (-prof.get(r[0], 0), r[0]))
    for caller, detail in rows:
        pct = f"{prof[caller]:5.2f}%" if caller in prof else "     -"
        print(f"  {pct}  {caller[:110]}  [{detail}]")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--board", help="built board whose ELF and toolchain to use")
    ap.add_argument("--elf", help="ELF path (instead of --board)")
    ap.add_argument("--objdump", help="default: from the board's chip")
    ap.add_argument("--nm", help="default: from the board's chip")
    ap.add_argument("--profile", help="CSV from esp32_jtag.py profile; adds the caller's own sample share")
    ap.add_argument("mode", choices=["callers", "doubles"])
    ap.add_argument("names", nargs="*")
    args = ap.parse_args()
    if not (args.board or args.elf):
        ap.error("give --board or --elf")
    chip_name = esp32_env.chip(args.board) if args.board else "esp32s3"
    args.elf = args.elf or esp32_env.elf(args.board)
    args.objdump = args.objdump or esp32_env.tool(chip_name, "objdump")
    args.nm = args.nm or esp32_env.tool(chip_name, "nm")
    graph = call_graph(args)
    prof = load_profile(args.profile)
    if args.mode == "callers":
        for name in args.names:
            print(f"{name}: {sum(graph[name].values())} call sites")
            report([(c, f"{n}x") for c, n in graph[name].items()], prof)
    else:
        users = collections.defaultdict(set)
        for helper in DOUBLE_HELPERS:
            for caller in graph.get(helper, {}):
                users[caller].add(helper)
        print(f"{len(users)} functions call double-precision helpers")
        report([(c, ",".join(sorted(h))) for c, h in users.items()], prof)


if __name__ == "__main__":
    main()
