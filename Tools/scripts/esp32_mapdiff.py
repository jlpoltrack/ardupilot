#!/usr/bin/env python3
'''
Compare the internal-RAM sections of two ESP32 builds, per object file:
  esp32_mapdiff.py <board_a> <board_b> [--min BYTES]
Reads build/<board>/esp-idf_build/ardupilot.map and prints what board_b adds or drops.

AP_FLAKE8_CLEAN
'''

import argparse
import collections
import os
import re

SECTIONS = ('.iram0.text', '.dram0.data', '.dram0.bss', '.ext_ram.bss')
ROOT = os.path.join(os.path.dirname(os.path.realpath(__file__)), '..', '..')


def read_map(board):
    '''return {section: {object: bytes}} and {section: total bytes}'''
    path = os.path.join(ROOT, 'build', board, 'esp-idf_build', 'ardupilot.map')
    sizes = {s: collections.Counter() for s in SECTIONS}
    totals = {}
    current = None
    in_memory_map = False
    with open(path) as f:
        for line in f:
            if line.startswith('Linker script and memory map'):
                in_memory_map = True
                continue
            if not in_memory_map:
                continue
            m = re.match(r'^(\.[\w.]+)\s+0x[0-9a-f]+\s+(0x[0-9a-f]+)', line)
            if m:
                current = m.group(1) if m.group(1) in SECTIONS else None
                if current:
                    totals[current] = int(m.group(2), 16)
                continue
            if line.startswith('.'):
                current = None
                continue
            if current is None:
                continue
            # an input section: " name addr size object", the name may sit alone on the line before
            m = re.search(r'0x[0-9a-f]+\s+(0x[0-9a-f]+)\s+(\S.*\.(?:o|obj)\)?)\s*$', line)
            if m:
                obj = m.group(2)
                m2 = re.search(r'([^/]+\.a)\((.*)\)$', obj)
                name = f"{m2.group(1)}:{m2.group(2)}" if m2 else os.path.basename(obj)
                sizes[current][name] += int(m.group(1), 16)
    return sizes, totals


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('board_a')
    parser.add_argument('board_b')
    parser.add_argument('--min', type=int, default=64, help='smallest per-object change to list (bytes)')
    args = parser.parse_args()

    sizes_a, totals_a = read_map(args.board_a)
    sizes_b, totals_b = read_map(args.board_b)
    for section in SECTIONS:
        a = totals_a.get(section, 0)
        b = totals_b.get(section, 0)
        print(f"{section}: {a} -> {b} ({b - a:+d})")
        changes = []
        for name in set(sizes_a[section]) | set(sizes_b[section]):
            delta = sizes_b[section][name] - sizes_a[section][name]
            if abs(delta) >= args.min:
                changes.append((delta, name))
        for (delta, name) in sorted(changes, reverse=True):
            print(f"  {delta:+7d}  {name}")


if __name__ == '__main__':
    main()
