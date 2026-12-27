#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate libbrj/plain_tables.c from Brother's Windows driver.

usage: gen-plain-tables.py breni13a.dll brpri13ah.bcm > libbrj/plain_tables.c

The numbers are Brother's, copied unchanged (docs/protocol/hbp.md §7.7). The
Linux filter for this model carries the same bytes. The clamp table is a plain
formula. So are the interpolation weights, except that Brother's generator
rounded some of them down by one; brj_plain_weight_fix marks those. The .bcm
file, from the same driver package, holds the colour tables of two-sided pages.
"""
import hashlib
import struct
import sys

SHA256 = "c7d4cc1cb15f9449d845a4ec7b398bdf2e48e9e5cf05b4151526e843f07b1be3"
BCM_SHA256 = "88fc53f0dd4395894aef49269701a15b85250d8f26e271eea1a1204e7bf7708e"
# name, virtual address, element format, count, C declaration
TABLES = [
    ("brj_plain_grid", 0x4B7EF0, "H", 17 ** 3 * 4, "const uint16_t brj_plain_grid[4913][4]"),
    ("brj_plain_curve_cmy", 0x470370, "H", 256, "const uint16_t brj_plain_curve_cmy[256]"),
    ("brj_plain_curve_k", 0x470370 + 0x600, "H", 256, "const uint16_t brj_plain_curve_k[256]"),
    ("brj_plain_curve_mono", 0x470370 + 0x1000, "H", 256, "const uint16_t brj_plain_curve_mono[256]"),
    ("brj_plain_noise", 0x5426E0, "h", 65536, "const int16_t brj_plain_noise[65536]"),
    ("brj_plain_seed", 0x5416E0, "h", 256, "const int16_t brj_plain_seed[256]"),
    ("brj_pass_noise", 0x5A9E80, "h", 1024, "const int16_t brj_pass_noise[1024]"),
]


def reader(pe):
    """Return read(va, size) for a PE image."""
    nt = struct.unpack_from("<I", pe, 0x3C)[0]
    count, opt_size = struct.unpack_from("<H", pe, nt + 6)[0], struct.unpack_from("<H", pe, nt + 20)[0]
    opt = nt + 24
    plus = struct.unpack_from("<H", pe, opt)[0] == 0x20B
    base = struct.unpack_from("<Q", pe, opt + 24)[0] if plus else struct.unpack_from("<I", pe, opt + 28)[0]
    sections = [struct.unpack_from("<4I", pe, opt + opt_size + 40 * i + 8) for i in range(count)]

    def read(va, size):
        for _, rva, raw_size, raw in sections:
            if rva <= va - base and va - base + size <= rva + raw_size:
                return pe[raw + va - base - rva:][:size]
        raise SystemExit(f"address {va:#x} is not in the file")
    return read


def bcm_block(bcm, tag, size):
    """(header, data) of one tagged block of a .bcm file."""
    for i in range(struct.unpack_from(">I", bcm, 0x80)[0]):
        t, off, length = struct.unpack_from(">3I", bcm, 0x84 + 12 * i)
        if t == tag:
            if length != 0x20 + size:
                raise SystemExit(f"unexpected size of block {tag:#x}")
            return bcm[off:off + 0x20], bcm[off + 0x20:off + length]
    raise SystemExit(f"no block {tag:#x}")


def duplex_tables(bcm):
    """[(declaration, values)] for two-sided pages: VividText colour and grey."""
    out = []
    for tag, name in ((0x8811, "duplex"), (0x8801, "duplex_grey")):
        _, data = bcm_block(bcm, tag, 17 ** 3 * 8)
        out.append((f"const uint16_t brj_plain_grid_{name}[4913][4]", struct.unpack("<19652H", data)))
    head, curves = bcm_block(bcm, 0xC811, 0x1200)
    grey_head, grey_curves = bcm_block(bcm, 0xC801, 0x1200)
    # plain.c counts on these: one curve set, nothing added per grey component,
    # and a total ink limit of 868.
    if (curves[:0x1000] != grey_curves[:0x1000] or any(curves[0x800:0x1000])
            or not curves[:0x200] == curves[0x200:0x400] == curves[0x400:0x600]
            or {struct.unpack_from("<H", h, 12)[0] for h in (head, grey_head)} != {868}):
        raise SystemExit("unexpected two-sided ink curves")
    out.append(("const uint16_t brj_plain_curve_duplex_cmy[256]", struct.unpack_from("<256H", curves)))
    out.append(("const uint16_t brj_plain_curve_duplex_k[256]", struct.unpack_from("<256H", curves, 0x600)))
    return out


def emit(decl, v):
    print(f"\n{decl} = {{")
    for i in range(0, len(v), 16):
        if "[4]" in decl:
            print("  " + " ".join("{%d,%d,%d,%d}," % v[j:j + 4] for j in range(i, min(i + 16, len(v)), 4)))
        else:
            print("  " + ",".join(map(str, v[i:i + 16])) + ",")
    print("};")


def weight_fix(read):
    """Per (b, g, r) cell position: bit k set when weight k is one low."""
    out = []
    for b in range(17):
        cells = struct.unpack("<2601H", read(0x4044E0 + 0x1460 * b, 5202))
        for g in range(17):
            for r in range(17):
                entry = cells[(g * 17 + r) * 9:][:9]
                want, hi, corner = [0] * 8, 16, 0
                for v, bit in sorted(((r, 4), (g, 1), (b, 2)), key=lambda t: -t[0]) + [(0, 0)]:
                    want[corner] += (hi - v) * 8192 // 3
                    hi, corner = v, corner | bit
                low = [w - e for w, e in zip(want, entry[1:])]
                if set(low) - {0, 1} or sum(entry[1:]) != entry[0]:
                    raise SystemExit("unexpected interpolation weights")
                out.append(sum(d << k for k, d in enumerate(low)))
    return out


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    with open(sys.argv[1], "rb") as f:
        pe = f.read()
    with open(sys.argv[2], "rb") as f:
        bcm = f.read()
    if hashlib.sha256(pe).hexdigest() != SHA256:
        raise SystemExit("not the breni13a.dll these addresses belong to")
    if hashlib.sha256(bcm).hexdigest() != BCM_SHA256:
        raise SystemExit("not the brpri13ah.bcm this was written for")
    read = reader(pe)
    print("// Generated by tools/rig/print/gen-plain-tables.py; do not edit.\n"
          "// These numbers are data from Brother's MFC-J470DW driver, reproduced so that\n"
          "// plain-paper prints use its colours. They are Brother's work, not this\n"
          "// project's, and the project's GPL licence makes no claim over them.\n"
          '#include "plain_tables.h"')
    for _, va, fmt, n, decl in TABLES:
        emit(decl, struct.unpack(f"<{n}{fmt}", read(va, 2 * n)))
    for decl, v in duplex_tables(bcm):
        emit(decl, v)
    fix = weight_fix(read)
    print("\nconst uint8_t brj_plain_weight_fix[4913] = {")
    for i in range(0, len(fix), 32):
        print("  " + ",".join(map(str, fix[i:i + 32])) + ",")
    print("};")


if __name__ == "__main__":
    main()
