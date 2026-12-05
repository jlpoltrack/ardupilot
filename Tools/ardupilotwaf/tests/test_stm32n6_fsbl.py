# AP_FLAKE8_CLEAN
"""Tests for the STM32N6 boot ROM (FSBL) header writer.

test_matches_st_image compares with ST's own image pair, which is vendor material and not
in the tree: set STM32N6_FSBL_REF to ST's .bin (e.g. OpenBootloader_STM32N6570-DK.bin), with
its -trusted.stm32 next to it. The test is skipped without them.
"""

import importlib
import os
import struct

from pathlib import Path

import pytest


def load_fsbl(monkeypatch):
    root = Path(__file__).resolve().parents[3]
    monkeypatch.syspath_prepend(str(root / "Tools/ardupilotwaf"))
    return importlib.import_module("stm32n6_fsbl")


def make_payload(size, entry=0x34180461):
    payload = bytearray(range(256)) * (size // 256 + 1)
    payload = payload[:size]
    struct.pack_into('<II', payload, 0, 0x30000600, entry)
    return bytes(payload)


def test_header_fields(monkeypatch):
    fsbl = load_fsbl(monkeypatch)
    payload = make_payload(1000, entry=0x34180460)
    image = fsbl.fsbl_image(payload)

    assert len(image) == 0x400 + 1024
    assert image[0x400:0x400 + len(payload)] == payload
    assert image[0x400 + len(payload):] == bytes(24)
    assert image[0:4] == b'STM2'
    assert image[4:0x64] == bytes(0x60)
    (checksum, version, length, entry, reserved1, load, reserved2, number, flags, post_length,
     binary_type) = struct.unpack_from('<11I', image, 0x64)
    assert checksum == sum(image[0x240:])
    assert version == 0x00020300
    assert length == len(image) - 0x240
    assert entry == 0x34180461
    assert (reserved1, reserved2, number, binary_type) == (0, 0, 0, 0)
    assert load == 0xFFFFFFFF
    assert flags == 0x80000000
    assert post_length == 0x1A0
    assert image[0x90:0xA0] == bytes(16)
    assert image[0xA0:0xA8] == b'ST\xff\xff' + struct.pack('<I', 0x1A0)
    assert image[0xA8:0x400] == bytes(0x400 - 0xA8)


def test_aligned_payload_not_padded(monkeypatch):
    fsbl = load_fsbl(monkeypatch)
    image = fsbl.fsbl_image(make_payload(4096))
    assert len(image) == 0x400 + 4096


def test_size_limit(monkeypatch):
    fsbl = load_fsbl(monkeypatch)
    fsbl.fsbl_image(make_payload(255 * 1024))
    with pytest.raises(ValueError):
        fsbl.fsbl_image(make_payload(255 * 1024 + 1))


def test_entry_outside_image(monkeypatch):
    fsbl = load_fsbl(monkeypatch)
    with pytest.raises(ValueError):
        fsbl.fsbl_image(make_payload(1024, entry=0x08000101))


def test_matches_st_image(monkeypatch):
    ref = os.environ.get('STM32N6_FSBL_REF')
    if not ref:
        pytest.skip("STM32N6_FSBL_REF not set (ST's FSBL .bin with its -trusted.stm32)")
    ref = Path(ref)
    trusted = ref.with_name(ref.stem + '-trusted.stm32')
    if not ref.is_file() or not trusted.is_file():
        pytest.skip("ST image pair not found: %s, %s" % (ref, trusted))
    fsbl = load_fsbl(monkeypatch)

    image = fsbl.fsbl_image(ref.read_bytes())
    expected = trusted.read_bytes()

    assert len(image) == len(expected)
    # ST fills the padding extension (0xA8-0x23F) with random bytes, outside the checksum
    assert image[:0xA8] == expected[:0xA8]
    assert image[0x240:] == expected[0x240:]
