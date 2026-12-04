#!/usr/bin/env python3
"""Test vectors for src/aerovault_fmt.h, built the way vault2.py builds sectors.

Writer._program in ChrisAerosense/aeronode scripts/vault2/vault2.py (450cc88):
    hdr = HDR.pack(SYNC, self.seq, int(round(base * 1e6)), self.open_first)   # HDR = struct "<2sIqH"
    data = hdr + body(492)
    data += struct.pack("<I", zlib.crc32(data) & 0xFFFFFFFF)
and sector_header() accepts a sector only if sync and that CRC hold. These two
lines are reproduced here, not imported: vault2.py is not in this repo.

Usage: gen_vectors.py OUT_DIR  -> sectors.bin (n x 512), expected.txt, pages.bin, pages_expected.txt
"""
import os
import random
import struct
import sys
import zlib

HDR = struct.Struct("<2sIqH")
SYNC = b"\xEB\x90"
rng = random.Random(20261204)


def sector(seq, base_us, first, body=None):
    body = body if body is not None else bytes(rng.randrange(256) for _ in range(492))
    data = HDR.pack(SYNC, seq, base_us, first) + body
    return data + struct.pack("<I", zlib.crc32(data) & 0xFFFFFFFF)


cases = []  # (bytes, kind, seq, base, first)
for seq, base, first in [(0, 0, 0), (1, 1_234_567, 17), (0xFFFFFFFF, -5_000_000, 0xFFFF),
                         (2135, 2**40 + 7, 491), (113488, 3_000_000_000_123, 0)]:
    cases.append((sector(seq, base, first), "VALID", seq, base, first))
# a padded sector: record then 0xFF padding (Writer.flush)
pad_body = struct.pack("<BHh", 3, 4, 0) + b"abcd" + b"\xFF" * (492 - 9)
cases.append((sector(42, 99, 0, pad_body), "VALID", 42, 99, 0))
# one flipped bit in the body / in the header / in the crc
for pos in (100, 3, 509):
    s = bytearray(sector(7, 7, 7))
    s[pos] ^= 0x10
    cases.append((bytes(s), "BAD_CRC", 0, 0, 0))
# torn programs (SimNand.tear): a prefix lands, the rest stays 0xFF
for k in (2, 16, 300, 511):
    good = sector(9, 9, 9)
    cases.append((good[:k] + b"\xFF" * (512 - k), "BAD_CRC", 0, 0, 0))
cases.append((b"\xFF" * 512, "ERASED", 0, 0, 0))
cases.append((b"\x00" * 512, "OTHER", 0, 0, 0))
cases.append((b"\xEB" + b"\xFF" * 511, "OTHER", 0, 0, 0))          # half a sync is not a sync
cases.append((b"\x00" + bytes(rng.randrange(256) for _ in range(511)), "OTHER", 0, 0, 0))  # random, no sync

out = sys.argv[1]
with open(os.path.join(out, "sectors.bin"), "wb") as fb, open(os.path.join(out, "expected.txt"), "w") as ft:
    for b, kind, seq, base, first in cases:
        assert len(b) == 512
        fb.write(b)
        ft.write(f"{kind} {seq} {base} {first}\n")

# pages for survey(): erased / v2 / other, by vault2_service.survey's rule
E = b"\xFF" * 512
pages = [
    (E * 4, "ERASED"),
    (sector(1, 1, 0) + E * 3, "V2"),
    (E * 2 + sector(5, 5, 0) + E, "V2"),
    (E * 3 + b"\xEB\x90" + b"\x00" * 510, "V2"),      # sync alone counts for survey (CRC not checked there)
    (b"\x00" * 512 + E * 3, "OTHER"),
    (E * 3 + b"\xFF" * 511 + b"\xFE", "OTHER"),
]
with open(os.path.join(out, "pages.bin"), "wb") as fb, open(os.path.join(out, "pages_expected.txt"), "w") as ft:
    for p, kind in pages:
        assert len(p) == 2048
        fb.write(p)
        ft.write(kind + "\n")
print(f"{len(cases)} sectors, {len(pages)} pages")
