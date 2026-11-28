#!/usr/bin/env python3
"""
Model check of the bidirectional DShot reply decoder in AP_HAL_ESP32/RCOutput_dshot.cpp
(bdshot_decode_telemetry_packet and bdshot_decode_gcr_erpm): encodes every 12 bit telemetry
word the way an ESC does, turns it into the level runs RMT RX reports, with timing error,
and decodes it with a line-by-line port of the C++.

Usage: esp32_dshot_gcr_check.py

AP_FLAKE8_CLEAN
"""
import random
import sys

INVALID = 0xffff
GCR_ENCODE = [0x19, 0x1B, 0x12, 0x13, 0x1D, 0x15, 0x16, 0x17, 0x1A, 0x09, 0x0A, 0x0B, 0x1E, 0x0D, 0x0E, 0x0F]
GCR_DECODE = [0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 9, 10, 11, 0xff, 13, 14, 15,
              0xff, 0xff, 2, 3, 0xff, 5, 6, 7, 0xff, 0, 8, 1, 0xff, 4, 12, 0xff]


def esc_encode(word12):
    """the 21 line levels an ESC sends for a 12 bit telemetry word"""
    csum = ~(word12 ^ (word12 >> 4) ^ (word12 >> 8)) & 0xf
    word16 = (word12 << 4) | csum
    gcr = 0
    for shift in (12, 8, 4, 0):
        gcr = (gcr << 5) | GCR_ENCODE[(word16 >> shift) & 0xf]
    levels = [0]
    for i in range(19, -1, -1):
        levels.append(levels[-1] ^ ((gcr >> i) & 1))
    return levels


def rmt_runs(levels, bit_ticks, jitter, idle_as_zero):
    """(level, duration) pairs as RMT RX reports them; the line idles high after the reply"""
    runs = []
    for level in levels:
        if runs and runs[-1][0] == level:
            runs[-1][1] += 1
        else:
            runs.append([level, 1])
    out = []
    for level, n in runs:
        ticks = n * bit_ticks + random.randint(-jitter, jitter)
        out.append((level, ticks))
    if out[-1][0] == 1:
        # a high tail runs into the idle time
        out[-1] = (1, 0 if idle_as_zero else 6 * bit_ticks + out[-1][1])
    else:
        out.append((1, 0 if idle_as_zero else 6 * bit_ticks))
    return out


def decode_gcr(value):
    n = [GCR_DECODE[(value >> s) & 0x1f] for s in (0, 5, 10, 15)]
    if (n[0] | n[1] | n[2] | n[3]) > 0xf:
        return INVALID
    decoded = n[0] | (n[1] << 4) | (n[2] << 8) | (n[3] << 12)
    csum = decoded
    csum ^= csum >> 8
    csum ^= csum >> 4
    if (csum & 0xf) != 0xf:
        return INVALID
    return decoded >> 4


def decode_runs(runs, bit):
    value = 0
    bits = 0
    started = False
    for level, duration in runs:
        if bits >= 21:
            break
        if not started:
            if level:
                continue
            started = True
        if duration == 0:
            break
        length = (duration + bit // 2) // bit
        if length == 0:
            return INVALID
        if bits + length > 21:
            if not level:
                return INVALID
            break
        value = (value << length) | (1 << (length - 1))
        bits += length
    if not started:
        return INVALID
    if bits < 21:
        length = 21 - bits
        value = (value << length) | (1 << (length - 1))
    return decode_gcr(value & 0x1fffff)


def main():
    random.seed(1)
    failures = 0
    checks = 0
    # reply bit times of DShot150/300/600/1200 in 12.5 ns ticks
    for bit in (427, 213, 107, 53):
        # the ESC clock may be off by a few percent and edges jitter
        for scale in (0.96, 1.0, 1.04):
            for idle_as_zero in (True, False):
                for word in range(4096):
                    runs = rmt_runs(esc_encode(word), int(bit * scale), bit // 8, idle_as_zero)
                    checks += 1
                    if decode_runs(runs, bit) != word:
                        failures += 1
                        if failures < 10:
                            print("FAIL bit=%u scale=%.2f word=0x%03x runs=%s" % (bit, scale, word, runs))
    # corrupted replies must be rejected or decode to another checksum-valid word only rarely
    wrong = 0
    for word in range(4096):
        levels = esc_encode(word)
        levels[random.randint(1, 20)] ^= 1
        if decode_runs(rmt_runs(levels, 107, 0, True), 107) != INVALID:
            wrong += 1
    print("%u replies decoded, %u failures; single-bit errors accepted: %u of 4096" % (checks, failures, wrong))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
