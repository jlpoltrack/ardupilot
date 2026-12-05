#!/usr/bin/env python3
# AP_FLAKE8_CLEAN
'''
STM32N6 boot ROM image header v2.3 for a first-stage loader (FSBL), unsigned.

Layout from UM3234 4.1 (Tables 35 and 39), checked against ST's own image pair (the
STM32N6570-DK OpenBootloader .bin and its -trusted.stm32) in
Tools/ardupilotwaf/tests/test_stm32n6_fsbl.py. A device that is not closed-locked
runs it without a signature (UM3234 2.1.4, 5.1).

usage: stm32n6_fsbl.py IN.bin OUT.bin
'''

import struct
import sys

# the ROM copies the header to 0x34180000 and the code after it to 0x34180400 (UM3234 3.4)
HEADER_SIZE = 0x400
CODE_ADDRESS = 0x34180400
# the checksum and the image length start after the base and padding extension headers
CHECKSUM_START = 0x240
# FSBL1 slot: the ROM looks for the FSBL2 copy at NOR offset 0x40000
MAX_IMAGE_SIZE = 256 * 1024

MAGIC = b'STM2'
HEADER_VERSION = 0x00020300
LOAD_ADDRESS_NONE = 0xFFFFFFFF
EXT_FLAG_PADDING = 0x80000000
PADDING_EXT_TYPE = b'ST\xff\xff'
PADDING_EXT_LENGTH = 0x1A0


def fsbl_image(payload, max_size=MAX_IMAGE_SIZE):
    '''return the FSBL image: header, then payload (linked at CODE_ADDRESS) padded to 32 bytes'''
    if len(payload) < 8:
        raise ValueError("payload too short for a vector table")
    entry = struct.unpack_from('<I', payload, 4)[0] | 1
    if not CODE_ADDRESS <= (entry & ~1) < CODE_ADDRESS + len(payload):
        raise ValueError("reset vector 0x%08x is outside the image at 0x%08x" % (entry, CODE_ADDRESS))
    # start and end of the image must be 32-byte aligned (UM3234 3.4)
    image = bytearray(HEADER_SIZE) + payload + bytes(-len(payload) % 32)
    if len(image) > max_size:
        raise ValueError("FSBL image is %u bytes, the limit is %u" % (len(image), max_size))

    image[0x00:0x04] = MAGIC
    # 0x04 signature: zero (unsigned)
    struct.pack_into('<IIIIIIIIII', image, 0x68,
                     HEADER_VERSION,
                     len(image) - CHECKSUM_START,  # image length
                     entry,
                     0,                    # reserved1
                     LOAD_ADDRESS_NONE,    # load address
                     0,                    # reserved2
                     0,                    # version number (anti-rollback, closed-locked only)
                     EXT_FLAG_PADDING,     # extension flags: padding extension only
                     PADDING_EXT_LENGTH,   # post header length
                     0)                    # binary type
    # padding extension header at 0xA0, its padding bytes zero
    image[0xA0:0xA4] = PADDING_EXT_TYPE
    struct.pack_into('<I', image, 0xA4, PADDING_EXT_LENGTH)
    struct.pack_into('<I', image, 0x64, sum(image[CHECKSUM_START:]) & 0xFFFFFFFF)
    return bytes(image)


def main(argv):
    if len(argv) != 3:
        print("usage: stm32n6_fsbl.py IN.bin OUT.bin")
        return 1
    with open(argv[1], 'rb') as f:
        payload = f.read()
    image = fsbl_image(payload)
    with open(argv[2], 'wb') as f:
        f.write(image)
    print("%s: %u bytes, entry 0x%08x" % (argv[2], len(image), struct.unpack_from('<I', image, 0x70)[0]))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
