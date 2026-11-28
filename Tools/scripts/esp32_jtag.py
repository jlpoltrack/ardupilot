#!/usr/bin/env python3
"""ESP32-S3 measurements over the built-in USB JTAG (OpenOCD), while the firmware runs.

  profile:  statistical PC sampling. Halts both cores repeatedly, maps PCs to functions and tasks, and
            ranks code running from flash/PSRAM (XIP) by samples per byte: the benefit of moving it to IRAM.
  perfmon:  Xtensa performance counters, no halting. The S3 core has no cache of its own, so flash/PSRAM
            cache misses show up as instruction-fetch (I_STALL) and data (D_STALL) stall cycles. Two counters
            per core, so two passes: (instructions, I_STALL) then (WAITI idle, D_STALL).

  esp32_jtag.py profile --board esp32s3plane --samples 2000 --csv prof.csv
  esp32_jtag.py perfmon --window 20

OpenOCD is started for the run unless --attach is given (then it must already be running).
Boards with hot code in IRAM must be built with CONFIG_ESP_SYSTEM_MEMPROT=n, or the first halt panics them
(docs/esp32s3-idf6-findings.md section 12).

AP_FLAKE8_CLEAN
"""

import argparse
import bisect
import collections
import csv
import re
import signal
import subprocess
import sys
import time

import esp32_env

# perfmon (select, mask), from components/xtensa/include/xtensa/xt_perf_consts.h
INSN = (2, 0x8DFF)
I_STALL = (4, 0x01FF)
D_STALL = (3, 0x01FE)
WAITI = (6, 0x0100)


def region(addr):
    if 0x42000000 <= addr < 0x44000000:
        return "xip"      # cached flash or PSRAM (instruction bus)
    if 0x40370000 <= addr < 0x403E0000:
        return "iram"
    if 0x40000000 <= addr < 0x40060000:
        return "rom"
    return "other"


def load_symbols(nm, elf):
    """Sorted (start, size, name) for code symbols, including ROM functions (absolute, sized by the gap)."""
    out = subprocess.run([nm, "-S", "-C", "--defined-only", elf], check=True, capture_output=True, text=True).stdout
    syms = []
    for line in out.splitlines():
        parts = line.split(None, 3)
        if len(parts) == 4 and parts[2] in "tTwW":
            syms.append((int(parts[0], 16), int(parts[1], 16), parts[3]))
        elif len(parts) == 3 and parts[1] == "A" and region(int(parts[0], 16)) == "rom":
            syms.append((int(parts[0], 16), 0, parts[2]))
    syms.sort()
    for i, (start, size, name) in enumerate(syms):
        if size == 0 and region(start) == "rom" and i + 1 < len(syms):
            syms[i] = (start, min(syms[i + 1][0] - start, 4096), name)
    return syms


def symbol_address(nm, elf, name):
    out = subprocess.run([nm, elf], check=True, capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == name:
            return int(parts[0], 16)
    raise SystemExit(f"symbol {name} not found")


def read_word(ocd, addr):
    return int(ocd.cmd(f"mdw 0x{addr:08x}").split(":")[1].split()[0], 16)


def read_pc(ocd, core):
    ocd.cmd(f"targets esp32s3.cpu{core}")
    return int(ocd.cmd("reg pc").split(":")[-1].strip(), 16)


def read_task(ocd, tcb_ptrs, core, name_offset):
    tcb = read_word(ocd, tcb_ptrs + 4 * core)
    if tcb == 0:
        return "?"
    raw = b"".join(read_word(ocd, tcb + name_offset + 4 * i).to_bytes(4, "little") for i in range(4))
    return raw.split(b"\0")[0].decode(errors="replace") or "?"


def core_stalled(ocd):
    # A panic under OpenOCD does not reboot: it stalls the other core through RTC_CNTL, which also stops
    # the systimer, so every later sample would show an idle, dead system. Target must be halted.
    c0 = read_word(ocd, 0x60008000)   # RTC_CNTL_OPTIONS0: SW_STALL_APPCPU_C0 [1:0], PROCPU_C0 [3:2]
    c1 = read_word(ocd, 0x600080BC)   # RTC_CNTL_SW_CPU_STALL: SW_STALL_APPCPU_C1 [25:20], PROCPU_C1 [31:26]
    app = (c0 & 0x3) == 2 and ((c1 >> 20) & 0x3F) == 0x21
    pro = ((c0 >> 2) & 0x3) == 2 and ((c1 >> 26) & 0x3F) == 0x21
    return app or pro


def profile(ocd, args):
    elf = args.elf or esp32_env.elf(args.board)
    nm = esp32_env.tool("esp32s3", "nm")
    syms = load_symbols(nm, elf)
    starts = [s[0] for s in syms]
    tcb_ptrs = symbol_address(nm, elf, "pxCurrentTCBs")

    def lookup(pc):
        i = bisect.bisect_right(starts, pc) - 1
        if i >= 0:
            start, size, name = syms[i]
            if pc < start + max(size, 1):
                return name, size
        return f"<0x{pc:08x}>", 0

    hits = {0: collections.Counter(), 1: collections.Counter()}
    tasks = {0: collections.Counter(), 1: collections.Counter()}
    sizes, regions = {}, {}
    rom_callers = collections.Counter()
    t0 = time.time()
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))  # so a kill also runs the resume below
    try:
        for i in range(args.samples):
            ocd.cmd("halt")
            for core in (0, 1):
                pc = read_pc(ocd, core)
                name, size = lookup(pc)
                hits[core][name] += 1
                sizes[name] = size
                regions[name] = region(pc)
                if core == 0 and regions[name] == "rom":
                    # ROM helpers (__divsf3, soft doubles) are windowed calls: a0 holds the caller's return
                    # address with the window increment in bits 31:30, which are 01 for IRAM and XIP alike
                    a0 = int(ocd.cmd("reg a0").split(":")[-1].strip(), 16)
                    rom_callers[lookup((a0 & 0x3FFFFFFF) | 0x40000000)[0]] += 1
                tasks[core][read_task(ocd, tcb_ptrs, core, args.name_offset)] += 1
            ocd.cmd("targets esp32s3.cpu0")
            if (i < 3 or i % 100 == 0) and core_stalled(ocd):
                raise SystemExit(f"sample {i}: the firmware panicked and a core is stalled (it will not reboot while "
                                 "OpenOCD is attached). Reset the board; see docs/esp32s3-idf6-findings.md section 12")
            ocd.cmd("resume")
            time.sleep(0.002)
    finally:
        # never leave the target halted, also when interrupted
        ocd.cmd("targets esp32s3.cpu0")
        ocd.cmd("resume")
    elapsed = time.time() - t0

    print(f"{args.samples} samples in {elapsed:.0f} s")
    for core in (0, 1):
        total = sum(hits[core].values())
        print(f"\n== core {core}: tasks ==")
        for task, n in tasks[core].most_common(8):
            print(f"  {task:20s} {100.0 * n / total:5.1f} %")
        by_region = collections.Counter()
        for name, n in hits[core].items():
            by_region[regions[name]] += n
        print("  by region: " + ", ".join(f"{r} {100.0 * n / total:.1f} %" for r, n in by_region.most_common()))

    core0 = hits[0]
    total0 = sum(core0.values())
    rom = sorted(((n, name) for name, n in core0.items() if regions[name] == "rom"), reverse=True)
    print("\n== core 0: ROM functions ==")
    for n, name in rom[:15]:
        print(f"{100.0 * n / total0:6.2f}  {name[:110]}")
    print(f"\n== core 0: callers of ROM code ({100.0 * sum(rom_callers.values()) / total0:.1f} % of samples) ==")
    for name, n in rom_callers.most_common(25):
        print(f"{100.0 * n / total0:6.2f}  {name[:110]}")
    xip = [(n, name) for name, n in core0.items() if regions[name] == "xip"]
    xip.sort(key=lambda t: (-t[0] / max(sizes[t[1]], 1), -t[0]))
    print(f"\n== core 0: XIP functions by samples per KB (top {args.top}) ==")
    print(f"{'%time':>6} {'cum%':>6} {'bytes':>6} {'cumKB':>6}  function")
    cum_n = cum_b = 0
    rows = []
    for n, name in xip:
        cum_n += n
        cum_b += sizes[name]
        rows.append((name, sizes[name], n, 100.0 * n / total0, 100.0 * cum_n / total0, cum_b))
    for name, size, n, pct, cum, cumb in rows[:args.top]:
        print(f"{pct:6.2f} {cum:6.1f} {size:6d} {cumb / 1024:6.1f}  {name[:110]}")
    for budget in (16, 32, 64, 96, 128):
        covered = max((r[4] for r in rows if r[5] <= budget * 1024), default=0.0)
        print(f"moving the densest {budget:3d} KB of XIP code covers {covered:5.1f} % of core-0 samples")
    if args.csv:
        if args.all_regions:
            # every core-0 function wherever it runs: input for re-planning a whole IRAM list (e.g. another chip)
            every = sorted(((n, name) for name, n in core0.items() if regions[name] != "rom" and sizes[name]),
                           key=lambda t: (-t[0] / sizes[t[1]], -t[0]))
            rows, cum_n, cum_b = [], 0, 0
            for n, name in every:
                cum_n += n
                cum_b += sizes[name]
                rows.append((name, sizes[name], n, 100.0 * n / total0, 100.0 * cum_n / total0, cum_b))
        with open(args.csv, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["function", "bytes", "core0_samples", "pct", "cum_pct", "cum_bytes"])
            w.writerows(rows)


def perfmon_pass(ocd, core, events, window):
    ocd.cmd(f"targets esp32s3.cpu{core}")
    for i, (select, mask) in enumerate(events):
        # leave kernelcnt/tracelevel at OpenOCD's defaults: passing them (e.g. 1 7) left counters at 0
        ocd.cmd(f"xtensa perfmon_enable {i} {select} {mask:#x}")
    t0 = time.time()
    time.sleep(window)
    out = ocd.cmd("xtensa perfmon_dump")
    elapsed = time.time() - t0
    # the dump lists every CPU ("CPU0:", "CPU1:"); keep the chosen core's section
    section = re.split(r"CPU(\d+):", out)
    body = dict(zip(section[1::2], section[2::2])).get(str(core), "")
    counts = {int(m.group(1)): int(m.group(2)) for m in re.finditer(r"Counter\s*(\d+):\s*(\d+)", body)}
    if len(counts) < len(events):
        raise SystemExit(f"could not parse perfmon_dump output: {out!r}")
    return [counts[i] for i in range(len(events))], elapsed


def perfmon(ocd, args):
    hz = args.mhz * 1e6
    (insn, istall), t1 = perfmon_pass(ocd, args.core, [INSN, I_STALL], args.window)
    (waiti, dstall), t2 = perfmon_pass(ocd, args.core, [WAITI, D_STALL], args.window)
    busy1 = t1 * hz - waiti * t1 / t2  # scale pass-2 idle to the pass-1 window
    busy2 = t2 * hz - waiti
    print(f"core {args.core}: idle {100 * waiti / (t2 * hz):.1f} % of cycles")
    print(f"  IPC (instructions per busy cycle)  {insn / busy1:.3f}")
    print(f"  instruction-fetch stall            {100 * istall / busy1:.1f} % of busy cycles")
    print(f"  data stall                         {100 * dstall / busy2:.1f} % of busy cycles")
    print(f"  raw: insn {insn} istall {istall} in {t1:.1f} s; waiti {waiti} dstall {dstall} in {t2:.1f} s")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--attach", action="store_true", help="use an OpenOCD that is already running")
    ap.add_argument("--host", default="localhost")
    ap.add_argument("--tcl-port", type=int, default=6666)
    ap.add_argument("--delay", type=float, default=0, help="seconds to wait before measuring")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("profile")
    p.add_argument("--board", help="built board whose ELF to use")
    p.add_argument("--elf", help="ELF path (instead of --board)")
    p.add_argument("--samples", type=int, default=2000)
    p.add_argument("--name-offset", type=int, default=52, help="offsetof(TCB_t, pcTaskName)")
    p.add_argument("--csv", help="write per-function XIP results here (input to esp32_iram_place.py)")
    p.add_argument("--top", type=int, default=40)
    p.add_argument("--all-regions", action="store_true", help="CSV lists IRAM functions too, not only XIP")
    q = sub.add_parser("perfmon")
    q.add_argument("--core", type=int, default=0)
    q.add_argument("--window", type=float, default=20, help="seconds per pass")
    q.add_argument("--mhz", type=float, default=240)
    args = ap.parse_args()
    if args.cmd == "profile" and not (args.board or args.elf):
        ap.error("profile needs --board or --elf")
    time.sleep(args.delay)
    with esp32_env.OpenOCD(args.host, args.tcl_port, start=not args.attach) as ocd:
        (profile if args.cmd == "profile" else perfmon)(ocd, args)


if __name__ == "__main__":
    main()
