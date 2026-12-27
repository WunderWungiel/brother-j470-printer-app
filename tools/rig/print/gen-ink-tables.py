#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate libbrj/ink_tables.c from Brother's Windows driver.

usage: gen-ink-tables.py breni13a.dll brpri13a*.bcm > libbrj/ink_tables.c

The files are from the driver package. The numbers are Brother's, copied unchanged (docs/protocol/hbp.md
§7.7). The interpolation weights follow a plain formula, except that Brother's
generator rounded some of them down by one; brj_ink_weight_fix marks those.
"""
import hashlib
import os
import struct
import sys

SHA256 = {
    "breni13a.dll": "c7d4cc1cb15f9449d845a4ec7b398bdf2e48e9e5cf05b4151526e843f07b1be3",
    "brpri13aa.bcm": "1479e310b5a06e7d13a2586b55d0e2e0dc213eeae9c3a8b3559332c1e22d483c",
    "brpri13ad.bcm": "d488efaae0ef9c2085fb3e80947445bd4368dccbe143c43a19ce5ccf8e289ba5",
    "brpri13ae.bcm": "ecda48921ffed2246dead46589a166c370ffcd47c0300f9ef5fbcb9b8562aedc",
    "brpri13af.bcm": "6cd864360748b65c138fc3e22e31ba8d37fea2aa42051bb1aca3ee35dcd2458d",
    "brpri13ah.bcm": "88fc53f0dd4395894aef49269701a15b85250d8f26e271eea1a1204e7bf7708e",
    "brpri13ai.bcm": "1e2854a96a28137e9d95fd827585e1c1ce76849313fa3907f6722c26ed56132b",
}
GRID, CURVES = 17 ** 3 * 8, 0x1200
LEVEL_ROWS = 0x53FB40  # in the DLL, 0x68 bytes each, found by media and mode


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


def level(th, sub, blank_th, blank_sub):
    if blank_th:
        raise SystemExit("unexpected threshold for pixels without ink")
    return "{{%s}, {%s}, %d}" % (", ".join(map(str, th)), ", ".join(map(str, sub)), blank_sub)


class Tables:
    """Collects ink sets, and each distinct table once."""

    def __init__(self, files):
        self.read, self.files, self.names, self.out = reader(files["breni13a.dll"]), files, {}, []

    def table(self, kind, data):
        if data not in self.names:
            self.names[data] = f"{kind}_{sum(n.startswith(kind) for n in self.names.values())}"
            decl = "[4913][4]" if kind == "grid" else "[256]"
            self.out.append((f"static const uint16_t {self.names[data]}{decl}",
                             struct.unpack(f"<{len(data) // 2}H", data)))
        return self.names[data]

    def ink_set(self, grid, curves, limit, shift, levels):
        # ink.c counts on one curve for C, M and Y, and on nothing being added
        # per grey component.
        if not curves[:0x200] == curves[0x200:0x400] == curves[0x400:0x600] or any(curves[0x800:0x1000]):
            raise SystemExit("unexpected ink curves")
        names = [self.table("grid", grid)]
        names += [self.table("curve", curves[at:at + 0x200]) for at in (0, 0x600, 0x1000)]
        return "{%s, %d, %d,\n   {%s}}" % (", ".join(names), limit, shift, ",\n    ".join(levels))

    def built_in(self, grid, curves, limit, row):
        """A set the DLL carries itself."""
        levels = []
        for plane in range(4):
            h = struct.unpack("<10h", self.read(LEVEL_ROWS + row * 0x68 + 24 + 20 * plane, 20))
            levels.append(level((h[2], h[1], h[0], h[8]), (h[5], h[4], h[3], h[9]), h[6], h[7]))
        return self.ink_set(self.read(grid, GRID), self.read(curves, CURVES), limit, 3, levels)

    def from_file(self, name, tag):
        """A set of a .bcm file: blocks 8xxx, Cxxx and Exxx."""
        bcm = self.files[name]
        head, curves = bcm_block(bcm, 0xC000 + tag, CURVES)
        ehead, e = bcm_block(bcm, 0xE000 + tag, 0x100 - 0x20)
        levels = []
        for plane in range(4):
            a = struct.unpack_from("<8h", e, 0x60 + 16 * plane)
            b = struct.unpack_from("<8h", e, 0xA0 + 16 * plane)
            levels.append(level(a[:4], b[:4], a[7], b[7]))
        return self.ink_set(bcm_block(bcm, 0x8000 + tag, GRID)[1], curves,
                            struct.unpack_from("<H", head, 12)[0],
                            struct.unpack_from("<H", ehead, 0x14)[0], levels)


# Plain paper: draft, normal, photographic. Built in: lattices (natural, vivid,
# unmatched), curves, limit, and the level rows of one-sided pages and envelopes.
# Two-sided pages come from files, by the block of vivid colour; natural is 0x10
# above, unmatched 0x10 below.
PLAIN = [
    ((0x474B70, 0x47E530, 0x487EF0), 0x472770, 0xC00, (7, 21), 0x10),
    ((0x4AE560, 0x4B7EF0, 0x4C1880), 0x470370, 0x47C, (10, 24), 0x11),
    ((0x4E7EC0, 0x4F1850, 0x4FB1E0), 0x46BB70, 0x3FC, (13, 27), 0x13),
]
TWO_SIDED = [("brpri13ah.bcm", 0x800), ("brpri13ai.bcm", 0x900)]  # mode normal and 1, mode 2

# Other paper: inkjet, glossy, high gloss, transparency. File, then the block
# of natural colour for [small, fine, best]; vivid is 0x10 below, unmatched 0x20.
SPECIAL = [
    ("brpri13aa.bcm", (None, 0x124, None)),
    ("brpri13ad.bcm", (0x427, 0x424, 0x426)),
    ("brpri13ae.bcm", (0x527, 0x524, 0x526)),
    ("brpri13af.bcm", (None, 0x624, None)),
]


def braces(sets):
    return "{" + ",\n   ".join(sets) + "}"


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
    files = {}
    for path in sys.argv[1:]:
        with open(path, "rb") as f:
            files[os.path.basename(path).lower()] = f.read()
    for name, digest in SHA256.items():
        if name not in files:
            raise SystemExit(f"{name} is missing\n{__doc__}")
        if hashlib.sha256(files[name]).hexdigest() != digest:
            raise SystemExit(f"not the {name} this was written for")
    t = Tables(files)
    plain = [[braces(t.built_in(grid, curves, limit, row) for grid in grids) for row in rows] +
             [braces(t.from_file(name, base + tag + more) for more in (0x10, 0, -0x10))
              for name, base in TWO_SIDED] for grids, curves, limit, rows, tag in PLAIN]
    special = [[braces(t.from_file(name, tag - less) for less in (0, 0x10, 0x20))
                if tag else "{{0}}" for tag in tags] for name, tags in SPECIAL]
    print("// Generated by tools/rig/print/gen-ink-tables.py; do not edit.\n"
          "// These numbers are data from Brother's MFC-J470DW driver, reproduced so that\n"
          "// prints use its colours. They are Brother's work, not this project's, and the\n"
          "// project's GPL licence makes no claim over them.\n"
          '#include "ink_tables.h"')
    for decl, v in t.out:
        emit(decl, v)
    print("\nconst brj_ink_set_t brj_ink_plain[3][4][3] = {")
    for sets in plain:
        print(" {" + ",\n  ".join(sets) + "},")
    print("};")
    print("\nconst brj_ink_set_t brj_ink_special[4][3][3] = {")
    for sets in special:
        print(" {" + ",\n  ".join(sets) + "},")
    print("};")
    for name, va, n in (("brj_ink_noise", 0x5426E0, 65536), ("brj_ink_seed", 0x5416E0, 256),
                        ("brj_pass_noise", 0x5A9E80, 1024)):
        emit(f"const int16_t {name}[{n}]", struct.unpack(f"<{n}h", t.read(va, 2 * n)))
    for name, va in (("brj_ink_save_tone", 0x402BE0), ("brj_ink_save_light", 0x4028E0)):
        emit(f"const uint8_t {name}[256]", t.read(va, 256))
    emit("const uint8_t brj_dither_tile[16384]", t.read(0x5A26E0, 16384))
    print("\nconst brj_level_t brj_dither_levels[2][4] = {")
    for row, code in ((6, 0x4205), (7, 0x8201)):
        data = t.read(0x53F040 + 104 * row, 104)
        assert struct.unpack_from("<I", data)[0] == code
        print("  {")
        for plane in range(4):
            h = struct.unpack_from("<10h", data, 24 + 20 * plane)
            print("    " + level((h[2], h[1], h[0], h[8]), (h[5], h[4], h[3], h[9]), h[6], h[7]) + ",")
        print("  },")
    print("};")
    # 1 / (255 - i), but not correctly rounded.
    print("\nconst float brj_ink_save_part[256] = {")
    part = struct.unpack("<256f", t.read(0x402DE0, 1024))
    for i in range(0, 256, 8):
        print("  " + ",".join(f"{v:.9g}" + ("f" if "." in f"{v:.9g}" or "e" in f"{v:.9g}" else ".f")
                              for v in part[i:i + 8]) + ",")
    print("};")
    fix = weight_fix(t.read)
    print("\nconst uint8_t brj_ink_weight_fix[4913] = {")
    for i in range(0, len(fix), 32):
        print("  " + ",".join(map(str, fix[i:i + 32])) + ",")
    print("};")


if __name__ == "__main__":
    main()
