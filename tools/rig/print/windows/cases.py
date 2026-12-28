#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The Windows driver captures and what is expected of our encoder for each.

usage: cases.py CAPTURES_DIR   write CAPTURES_DIR/manifest.json

Captures are private (fixtures/private/win-vm/captures, one directory per
suite); this file only names them and the settings they were printed with.

Statuses, strongest first:
  exact          the whole file is identical
  except-4Y      identical once Windows' login name field (4Y) is removed
  dots           every dot and pass position is identical, the stream is not
  todo           measured to differ, for the reason given
  unsupported    our encoder has no such setting yet, or refuses it
  observational  the page Windows printed is not reproducible here
"""
import hashlib
import json
import os
import sys
from dataclasses import dataclass

# Signed 16-bit values of the colour enhancement in the driver's settings.
ENHANCEMENT = {"brightness": 0x31E, "contrast": 0x320, "red": 0x322, "green": 0x324,
               "blue": 0x326, "density": 0x32A, "white-balance": 0x32C}
STATUSES = ("exact", "except-4Y", "dots", "todo", "unsupported", "observational")
DRIVER = "Brother MFC-J470DW Printer 1.1.0.0, Windows 11 26H2"


@dataclass(frozen=True)
class Paper:
    media: str
    page: tuple        # the page our encoder is fed, 600 dpi
    area: tuple        # W, H, x, y of the driver's printable area on it
    borderless: bool = False


def _paper(media, page, w, h, x=68, y=68):
    return Paper(media, page, (w, h, x, y))


def _bleed(media, page, w, h, x=44, y=44):
    return Paper(media, page, (w, h, x, y), True)


# By DEVMODE paper size.
PAPERS = {
    1: _paper("na_letter_8.5x11in", (5100, 6600), 4960, 6460),
    5: _paper("na_legal_8.5x14in", (5100, 8400), 4960, 8260),
    7: _paper("na_executive_7.25x10.5in", (4350, 6300), 4212, 6160),
    9: _paper("iso_a4_210x297mm", (4960, 7016), 4820, 6876),
    11: _paper("iso_a5_148x210mm", (3496, 4960), 3356, 4820),
    20: _paper("na_number-10_4.125x9.5in", (2475, 5700), 2336, 4664, 68, 516),
    27: _paper("iso_dl_110x220mm", (2598, 5197), 2460, 4160, 68, 516),
    28: _paper("iso_c5_162x229mm", (3827, 5409), 3688, 4372, 68, 516),
    37: _paper("na_monarch_3.875x7.5in", (2325, 4500), 2184, 3464, 68, 516),
    70: _paper("iso_a6_105x148mm", (2480, 3496), 2340, 3356),
    265: _paper("na_index-4x6_4x6in", (2400, 3600), 2260, 3460),
    266: _paper("na_index-5x8_5x8in", (3000, 4800), 2860, 4660),
    272: _paper("oe_photo-l_3.5x5in", (2100, 3000), 1960, 2860),
    273: _paper("na_5x7_5x7in", (3000, 4200), 2860, 4060),
    # Borderless: Windows' enlarged page.
    274: _bleed("iso_a4_210x297mm", (5172, 7228), 5080, 7136),
    275: _bleed("na_letter_8.5x11in", (5312, 6812), 5172, 6720, 68),
    276: _bleed("iso_a6_105x148mm", (2692, 3708), 2600, 3616),
    278: _bleed("oe_photo-l_3.5x5in", (2312, 3212), 2220, 3120),
    279: _bleed("na_5x7_5x7in", (3212, 4412), 3120, 4320),
    280: _bleed("na_index-4x6_4x6in", (2612, 3812), 2520, 3720),
    281: _bleed("na_index-5x8_5x8in", (3212, 5012), 3120, 4920),
}



def custom_paper(s):
    """Custom paper of w x l tenths of a millimetre, hbp.md §7.0. Windows takes
    the nearest size it allows; brj refuses the others."""
    s = {**s, "w": min(max(s["w"], 889), 2159), "l": min(max(s["l"], 1270), 3556)}
    def px(um):
        return int(um * 150 / 25400 + 0.05) * 4
    w, h = s["w"] * 100, s["l"] * 100
    top, bottom = (21963, 21925) if s.get("p14a") == 2 else (2963, 2964)
    return _paper(f"custom_win_{s['w'] / 10:g}x{s['l'] / 10:g}mm", (px(w), px(h)),
                  px(w - 2964) - px(2963), px(h - bottom) - px(top), px(2963), px(top))


def paper_of(s):
    code = s.get("paper", 9)
    return custom_paper(s) if code == 256 else PAPERS.get(code)


MEDIA = {
    0x001: "stationery",
    0x002: "transparency",
    0x105: "stationery-inkjet",
    0x107: "photographic-glossy",
    0x10F: "photographic-high-gloss",
    0x114: "photographic-matte",
}

PHOTO = " p181=01 p22c=03 p239=03"      # what the dialog sets on photo papers
PHOTO3 = " p181=03 p22c=03 p239=03"

# suite -> {name: (request, status, reason)}. Request keys: see matrix.cs.
CASES = {
    "matrix": {
        "plain-normal-c": ("q=2", "except-4Y", ""),
        "plain-normal-g": ("q=2 color=1", "except-4Y", ""),
        "plain-normal-long-c": ("q=2 duplex=2 pages=2", "except-4Y", ""),
        "plain-normal-short-c": ("q=2 duplex=3 pages=2", "except-4Y", ""),
        "plain-normal-long-g": ("q=2 duplex=2 pages=2 color=1", "except-4Y", ""),
        "plain-normal-c5": ("q=2 paper=28", "except-4Y", ""),
        "plain-normal-text": ("q=2 mode=text", "except-4Y", "GDI text"),
        "plain-normal-scale": ("q=2 mode=scale", "except-4Y", "GDI scaling"),
        "plain-draft-c": ("q=1 res=300", "except-4Y", ""),
        "plain-draft-g": ("q=1 res=300 color=1", "except-4Y", ""),
        "plain-draft-long-c": ("q=1 res=300 duplex=2 pages=2", "except-4Y", ""),
        "plain-draft-short-c": ("q=1 res=300 duplex=3 pages=2", "except-4Y", ""),
        "plain-draft-long-g": ("q=1 res=300 duplex=2 pages=2 color=1", "except-4Y", ""),
        "plain-draft-c5": ("q=1 res=300 paper=28", "except-4Y", ""),
        "plain-draft-text": ("q=1 res=300 mode=text", "except-4Y", "GDI text"),
        "plain-draft-scale": ("q=1 res=300 mode=scale", "except-4Y", "GDI scaling"),
        "plain-photo-c": ("q=4 p181=00", "except-4Y", ""),
        "plain-photo-g": ("q=4 p181=00 color=1", "except-4Y", ""),
        "plain-photo-long-c": ("q=4 p181=00 duplex=2 pages=2", "except-4Y", ""),
        "plain-photo-short-c": ("q=4 p181=00 duplex=3 pages=2", "except-4Y", ""),
        "plain-photo-long-g": ("q=4 p181=00 duplex=2 pages=2 color=1", "except-4Y", ""),
        "plain-photo-c5": ("q=4 p181=00 paper=28", "except-4Y", ""),
        "plain-photo-text": ("q=4 p181=00 mode=text", "except-4Y", "GDI text"),
        "plain-photo-scale": ("q=4 p181=00 mode=scale", "except-4Y", "GDI scaling"),
        "plain-c5-g": ("paper=28 color=1", "except-4Y", ""),
        "plain-text-g": ("mode=text color=1", "except-4Y", "GDI text"),
        "plain-opt-natural": ("p22c=03 p239=03", "except-4Y", ""),
        "plain-opt-nomatch": ("p22c=00", "except-4Y", ""),
        "plain-opt-slowdry": ("p15e=01", "except-4Y", ""),
        "plain-opt-slowdryg": ("p15e=01 color=1", "except-4Y", ""),
        "plain-opt-inksave": ("p6cc=01", "except-4Y", ""),
        "plain-opt-inksavetext": ("p6cc=01 mode=text", "except-4Y", "GDI text"),
        "plain-opt-inksavescale": ("p6cc=01 mode=scale", "except-4Y", "GDI scaling"),
        "plain-opt-xferq": ("p80c=01", "except-4Y", ""),
        "plain-opt-xfers": ("p80c=02", "except-4Y", ""),
        "plain-opt-oneway": ("p181=00", "except-4Y", ""),
        "plain-opt-pattern": ("p178=01", "except-4Y", ""),
        "plain-opt-density": ("p238=01 p32a=01", "except-4Y", ""),
        "plain-opt-dither": ("p23a=01", "except-4Y", ""),
        "plain-opt-ditherg": ("p23a=01 color=1", "except-4Y", ""),
        "plain-opt-dup1": ("p6d9=01 duplex=2 pages=2", "except-4Y", ""),
        "plain-opt-dup2": ("p6d9=02 duplex=2 pages=2", "except-4Y", ""),
        "plain-opt-dup2g": ("p6d9=02 duplex=2 pages=2 color=1", "except-4Y", ""),
        "plain-opt-slowdup": ("p15e=01 duplex=2 pages=2", "except-4Y", ""),
        "plain-opt-draftnatural": ("p22c=03 p239=03 q=1 res=300", "except-4Y", ""),
        "plain-opt-draftslow": ("p15e=01 q=1 res=300", "except-4Y", ""),
        "inkjet-q4-c": ("media=0x105 q=4" + PHOTO, "except-4Y", ""),
        "inkjet-q2-c": ("media=0x105 q=2" + PHOTO, "except-4Y", ""),
        "inkjet-g": ("media=0x105 q=4 p181=01 color=1 p22c=03 p239=03", "except-4Y", ""),
        "bp60-q4-c": ("media=0x114 q=4" + PHOTO, "except-4Y", ""),
        "bp60-q2-c": ("media=0x114 q=2" + PHOTO, "except-4Y", ""),
        "bp60-g": ("media=0x114 q=4 p181=01 color=1 p22c=03 p239=03", "except-4Y", ""),
        "glossy-q4-c": ("media=0x107 q=4" + PHOTO, "except-4Y", ""),
        "glossy-q3-c": ("media=0x107 q=3" + PHOTO, "except-4Y", ""),
        "glossy-q2-c": ("media=0x107 q=2" + PHOTO, "except-4Y", ""),
        "glossy-g": ("media=0x107 q=3 p181=01 color=1 p22c=03 p239=03", "except-4Y", ""),
        "bp71-q4-c": ("media=0x10f q=4" + PHOTO, "except-4Y", ""),
        "bp71-q3-c": ("media=0x10f q=3" + PHOTO, "except-4Y", ""),
        "bp71-q2-c": ("media=0x10f q=2" + PHOTO, "except-4Y", ""),
        "bp71-g": ("media=0x10f q=3 p181=01 color=1 p22c=03 p239=03", "except-4Y", ""),
        "transp-q4-c": ("media=0x2 q=4" + PHOTO, "except-4Y", ""),
        "transp-g": ("media=0x2 q=4 p181=01 color=1 p22c=03 p239=03", "except-4Y", ""),
        "glossy-vivid": ("media=0x107 q=3 p181=01", "except-4Y", ""),
        "glossy-bidir": ("media=0x107 q=3" + PHOTO3, "except-4Y", ""),
        "inkjet-dither": ("media=0x105 q=4 p181=01 p23b=01 p22c=03 p239=03", "except-4Y", ""),
        "size-photo46": ("paper=265", "except-4Y", ""),
        "size-a5": ("paper=11", "except-4Y", ""),
        "size-a6": ("paper=70", "except-4Y", ""),
        "size-letter": ("paper=1", "except-4Y", ""),
        "size-legal": ("paper=5", "except-4Y", ""),
        "size-exec": ("paper=7", "except-4Y", ""),
        "size-a3": ("paper=8", "unsupported", "scaled onto A4"),
        "size-ledger": ("paper=3", "unsupported", "scaled onto A4"),
        "size-p57": ("paper=273", "except-4Y", ""),
        "size-i58": ("paper=266", "except-4Y", ""),
        "size-photol": ("paper=272", "except-4Y", ""),
        "size-com10": ("paper=20", "except-4Y", ""),
        "size-dl": ("paper=27", "except-4Y", ""),
        "size-monarch": ("paper=37", "except-4Y", ""),
        "size-custom100x150": ("paper=256 w=1000 l=1500", "except-4Y", ""),
        "bl-a4": ("paper=274", "except-4Y", ""),
        "bl-photo46": ("paper=280", "except-4Y", ""),
        "bl-a6": ("paper=276", "except-4Y", ""),
        "bl-letter": ("paper=275", "except-4Y", ""),
        "bl-photol": ("paper=278", "except-4Y", ""),
        "bl-p57": ("paper=279", "except-4Y", ""),
        "bl-i58": ("paper=281", "except-4Y", ""),
    },
    "review": {
        "r-blank2": ("q=2 pages=3 mode=blank2", "except-4Y", ""),
        "r-copies2": ("q=2 pages=2 p56=02", "except-4Y", ""),
        "r-dtest": ("q=2 mode=dtest", "except-4Y", ""),
        "r-dtestslow": ("q=2 mode=dtest p15e=01", "except-4Y", ""),
        "r-dup3": ("q=2 duplex=2 pages=3", "except-4Y", ""),
        "r-dupblank": ("q=2 duplex=2 pages=3 mode=blank2", "except-4Y", ""),
        "r-gap": ("q=2 mode=gap pages=2", "except-4Y", ""),
        "r-gapd": ("q=2 mode=gapd", "except-4Y", ""),
        "r-gapdslow": ("q=2 mode=gapd p15e=01", "except-4Y", ""),
        "r-land": ("q=2 p4c=02", "except-4Y", ""),
        "r-pages3": ("q=2 pages=3", "except-4Y", ""),
        "r-pat": ("q=2", "except-4Y", ""),
    },
    "audit470": {
        "base": ("q=2", "except-4Y", ""),
        "c1": ("paper=256 w=1000 l=1500", "except-4Y", ""),
        "c2": ("paper=256 w=1100 l=1500", "except-4Y", ""),
        "c3": ("paper=256 w=1000 l=1600", "except-4Y", ""),
        "c4": ("paper=256 w=1053 l=1571", "except-4Y", ""),
        "c5": ("paper=256 w=1001 l=1500", "except-4Y", ""),
        "c6": ("paper=256 w=1002 l=1500", "except-4Y", ""),
        "coll": ("q=2 p56=02 pages=3 duplex=2 p64=01", "except-4Y", ""),
        "draft": ("q=1 res=300 p23a=01", "except-4Y", ""),
        "four": ("q=2 p56=02 pages=4 duplex=3", "except-4Y", ""),
        "one": ("q=2 p56=02", "except-4Y", ""),
        "photo": ("q=4 p23a=01", "except-4Y", ""),
        "photo0": ("q=4 p181=00 p23a=01", "except-4Y", ""),
        "photo1": ("q=4", "except-4Y", ""),
        "three": ("q=2 p56=02 pages=3 duplex=2", "except-4Y", ""),
        "two": ("q=2 p56=02 pages=2", "except-4Y", ""),
    },
    "verify470": {
        "draft0": ("q=1 res=300", "except-4Y", ""),
        "photo00": ("q=4 p181=00", "except-4Y", ""),
        "photo3": ("q=4 p181=03", "except-4Y", ""),
        "photo3d": ("q=4 p181=03 p23a=01", "except-4Y", ""),
        "short4": ("q=2 pages=4 duplex=3", "except-4Y", ""),
    },
    "transfer470": {
        "a5": ("q=2 paper=11 pages=2 duplex=2", "except-4Y", ""),
        "letter": ("q=2 paper=1 pages=2 duplex=2", "except-4Y", ""),
        "gloss0": ("media=0x107 q=3" + PHOTO + " p80c=00", "except-4Y", ""),
        "gloss1": ("media=0x107 q=3" + PHOTO + " p80c=01", "except-4Y", ""),
        "gloss2": ("media=0x107 q=3" + PHOTO + " p80c=02", "except-4Y", ""),
        "ink0": ("media=0x105 q=4" + PHOTO + " p80c=00", "except-4Y", ""),
        "ink1": ("media=0x105 q=4" + PHOTO + " p80c=01", "except-4Y", ""),
        "ink2": ("media=0x105 q=4" + PHOTO + " p80c=02", "except-4Y", ""),
        "photo0": ("q=4 p181=00 p80c=00", "except-4Y", ""),
        "photo1": ("q=4 p181=00 p80c=01", "except-4Y", ""),
        "photo2": ("q=4 p181=00 p80c=02", "except-4Y", ""),
    },
}

_GLOSSY_SIZES = {"photo46": (265, 280), "a6": (70, 276), "letter": (1, 275), "p57": (273, 279),
                 "i58": (266, 281), "photol": (272, 278)}
for _size, (_std, _bl) in _GLOSSY_SIZES.items():
    CASES["matrix"]["gsize-" + _size] = (f"paper={_std} media=0x107 q=3" + PHOTO, "except-4Y", "")
    CASES["matrix"]["gbl-" + _size] = (f"paper={_bl} media=0x107 q=3" + PHOTO, "except-4Y", "")
CASES["matrix"]["gbl-a4"] = ("paper=274 media=0x107 q=3" + PHOTO, "except-4Y", "")
for _name, _q in (("gfast", 2), ("gbest", 4)):
    for _size, _id in (("photo46", 265), ("photol", 272), ("bl46", 280), ("blphotol", 278)):
        CASES["matrix"][f"{_name}-{_size}"] = (f"paper={_id} media=0x107 q={_q}" + PHOTO,
                                               "except-4Y", "")

# These were first captured without their settings, then captured again with
# them (suite "recap470"). Review keeps the old files; the request is confirmed
# where both files are identical, which the test checks.
RECAPTURED = {
    "x-bp60q1": ("media=0x114 q=1" + PHOTO, "observational",
                 "a 300 dpi page, which the dialog never asks for on this paper"),
    "x-bp60q2": ("media=0x114 q=2" + PHOTO, "except-4Y", ""),
    "x-bp60q3": ("media=0x114 q=3" + PHOTO3, "except-4Y", ""),
    "x-glq1": ("media=0x107 q=1" + PHOTO, "dots",
               "one way; Fast in the dialog is q=2, which always prints both ways"),
    "x-inkq1": ("media=0x105 q=1" + PHOTO, "except-4Y", ""),
    "x-inkq2": ("media=0x105 q=2" + PHOTO, "except-4Y", ""),
    "x-inkq3": ("media=0x105 q=3" + PHOTO3, "except-4Y", ""),
    "x-trq2": ("media=0x2 q=2" + PHOTO, "except-4Y", ""),
    "x-trq3": ("media=0x2 q=3" + PHOTO, "except-4Y", ""),
    "y-draft3": ("q=1 res=300 pages=3", "except-4Y", ""),
    "y-draftc": ("q=1 res=300", "except-4Y", ""),
    "y-draftland": ("q=1 res=300 p4c=02", "except-4Y", ""),
    "y-inksavebl": ("q=2 paper=274 p6cc=01", "except-4Y", ""),
    "y-inksaveg": ("q=2 p6cc=01 color=1", "except-4Y", ""),
    "y-land2": ("q=2 p4c=02 duplex=2 pages=2", "except-4Y", ""),
    "y-pat": ("q=2", "except-4Y", ""),
}
CASES["review"].update(RECAPTURED)
# Byte-identical to jobs printed again with these settings (or, for x-coll and
# x-photobi1, to other captures), but the VM lost the new request files.
CASES["review"].update({
    "x-coll": ("q=2 pages=2 p56=02", "except-4Y", ""),
    "y-coll": ("q=2 pages=2 p56=02 p64=01", "except-4Y", ""),
    "x-dup2short": ("q=2 p6d9=02 duplex=3 pages=2", "except-4Y", ""),
    "x-dupcop": ("q=2 duplex=2 pages=2 p56=02", "except-4Y", ""),
    "x-high": ("q=3", "except-4Y", ""),
    "x-photobi": ("q=4 p181=01", "except-4Y", ""),
    "x-photobi1": ("q=4 p181=02", "except-4Y", ""),
    "x-slow15f": ("q=2 p15e=01 duplex=2 pages=2 color=1", "except-4Y", ""),
})
CASES["review"]["x-heavy"] = ("", "observational", "settings not recorded")
CASES["recap470"] = {
    "base": ("q=2", "except-4Y", ""),
    "c-form-q2": ("q=2 p56=02 p64=01 pages=3", "except-4Y", ""),
}
# Colour enhancement: both ends of each setting, and pages by first pixel.
CASES["enhance470"] = {
    "e-zero": ("p238=01", "except-4Y", ""),
    "e-first1a": ("p238=01 mode=x1a1a1a", "except-4Y", ""),
    "e-firstwhite": ("p238=01 mode=xffffff", "except-4Y", ""),
    "e-first80": ("p238=01 mode=x808080", "except-4Y", ""),
    "e-firstrgb": ("p238=01 mode=xf0e0d8", "except-4Y", ""),
    "e-firstnear": ("p238=01 mode=xe8f0fa", "except-4Y", ""),
    "e-bright-lo": ("p238=01 p31e=ec p31f=ff", "except-4Y", ""),
    "e-bright-hi": ("p238=01 p31e=14 p31f=00", "except-4Y", ""),
    "e-contrast-lo": ("p238=01 p320=ec p321=ff", "except-4Y", ""),
    "e-contrast-hi": ("p238=01 p320=14 p321=00", "except-4Y", ""),
    "e-red-lo": ("p238=01 p322=ec p323=ff", "except-4Y", ""),
    "e-red-hi": ("p238=01 p322=14 p323=00", "except-4Y", ""),
    "e-green-lo": ("p238=01 p324=ec p325=ff", "except-4Y", ""),
    "e-green-hi": ("p238=01 p324=14 p325=00", "except-4Y", ""),
    "e-blue-lo": ("p238=01 p326=ec p327=ff", "except-4Y", ""),
    "e-blue-hi": ("p238=01 p326=14 p327=00", "except-4Y", ""),
    "e-bright-far": ("p238=01 p31e=3c p31f=00", "unsupported", "beyond the slider range"),
    "e-density-lo": ("p238=01 p32a=fe p32b=ff", "except-4Y", ""),
    "e-density-lo1": ("p238=01 p32a=ff p32b=ff", "except-4Y", ""),
    "e-density-hi": ("p238=01 p32a=02 p32b=00", "except-4Y", ""),
    "e-white-lo": ("p238=01 p32c=fe p32d=ff", "except-4Y", ""),
    "e-white-hi": ("p238=01 p32c=02 p32d=00", "except-4Y", ""),
    "e-white-near": ("p238=01 p32c=02 p32d=00 mode=xe8f0fa", "except-4Y", ""),
    "e-grey": ("p238=01 color=1", "except-4Y", ""),
    "e-save": ("p238=01 p6cc=01", "except-4Y", ""),
    "e-glossy": ("media=0x107 q=3 p181=00 p238=01 p32a=01 p32b=00", "except-4Y", ""),
    "e-draft": ("q=1 res=300 p238=01 p32a=01 p32b=00", "except-4Y", ""),
    "e-two": ("p238=01 p32a=01 p32b=00 duplex=2 pages=2", "except-4Y", ""),
    "e-bl": ("p238=01 paper=274", "except-4Y", ""),
    "e-mix": ("p238=01 p31e=0a p31f=00 p320=f8 p321=ff p322=07 p323=00 p32a=01 p32b=00 p32c=01 p32d=00 mode=xd8e0f4",
        "except-4Y", ""),
}
# Speed transfer (JPEG) with every other choice, and pattern correction on
# fine lines, where it changes nothing either.
CASES["transfer471"] = {
    "l-off": ("q=2 mode=lines", "except-4Y", ""),
    "l-on": ("q=2 p178=01 mode=lines", "except-4Y", ""),
    "l-draft-on": ("q=1 res=300 p178=01 mode=lines", "except-4Y", ""),
    "l-draft-off": ("q=1 res=300 mode=lines", "except-4Y", ""),
    "l-photo-on": ("q=4 p178=01 mode=lines", "except-4Y", ""),
    "l-photo-off": ("q=4 mode=lines", "except-4Y", ""),
    "l-grey-on": ("q=2 p178=01 color=1 mode=lines", "except-4Y", ""),
    "j-pages2": ("q=4 p181=00 p80c=02 pages=2", "except-4Y", ""),
    "j-copies2": ("q=4 p181=00 p80c=02 pages=2 p56=02", "except-4Y", ""),
    "j-grey": ("q=4 p181=00 p80c=02 color=1", "except-4Y", ""),
    "j-bl": ("q=4 p181=00 p80c=02 paper=274", "except-4Y", ""),
    "j-lines": ("q=4 p181=00 p80c=02 mode=lines", "except-4Y", ""),
    "j-duplex": ("q=4 p181=00 p80c=02 duplex=2 pages=2", "except-4Y", ""),
    "j-blank2": ("q=4 p181=00 p80c=02 mode=blank2 pages=3", "except-4Y", ""),
    "j-land": ("q=4 p181=00 p80c=02 p4c=02", "except-4Y", ""),
    "j-save": ("q=4 p181=00 p80c=02 p6cc=01", "except-4Y", ""),
    "j-glossbest": ("media=0x107 q=4 p181=01 p22c=03 p239=03 p80c=02", "except-4Y", ""),
    "j-glossfast": ("media=0x107 q=2 p181=01 p22c=03 p239=03 p80c=02", "except-4Y", ""),
    "j-glossbl46": ("media=0x107 q=3 paper=280 p181=01 p22c=03 p239=03 p80c=02", "except-4Y", ""),
    "j-glossgrey": ("media=0x107 q=3 p181=01 p22c=03 p239=03 p80c=02 color=1", "except-4Y", ""),
    "j-ink2": ("media=0x105 q=2 p181=01 p22c=03 p239=03 p80c=02", "except-4Y", ""),
    "j-matte": ("media=0x114 q=3 p181=01 p22c=03 p239=03 p80c=02", "except-4Y", ""),
    "j-trans": ("media=0x2 q=3 p181=01 p22c=03 p239=03 p80c=02", "except-4Y", ""),
}
# Speed transfer (JPEG): the header follows paper, quality and colour mode.
CASES["transfer472"] = {
    "j00": ("q=4 p181=00 p22c=00 p80c=02 mode=f11", "except-4Y", ""),
    "j01": ("q=4 p181=00 p22c=03 p239=03 p80c=02 mode=f12", "except-4Y", ""),
    "j02": ("q=4 p181=00 p22c=04 p239=04 p80c=02 mode=f13", "except-4Y", ""),
    "j03": ("q=4 p181=00 p15e=01 p80c=02 mode=f14", "except-4Y", ""),
    "j04": ("q=4 p181=00 p15e=01 p22c=00 p80c=02 mode=f15", "except-4Y", ""),
    "j05": ("media=0x105 q=4 p181=01 p80c=02 mode=f16", "except-4Y", ""),
    "j06": ("media=0x105 q=4 p181=01 p22c=00 p80c=02 mode=f17", "except-4Y", ""),
    "j07": ("media=0x105 q=4 p181=01 p22c=03 p239=03 p15e=01 p80c=02 mode=f18", "unsupported",
            "slow-drying is for plain paper only here; Windows sets its bit"),
    "j08": ("media=0x107 q=3 p181=01 p80c=02 mode=f19", "except-4Y", ""),
    "j09": ("media=0x107 q=3 p181=01 p22c=00 p80c=02 color=1 mode=f20", "except-4Y", ""),
    "j10": ("media=0x107 q=2 p181=01 p22c=03 p239=03 paper=265 p80c=02 mode=f21", "except-4Y", ""),
    "j11": ("media=0x10f q=2 p181=01 p22c=03 p239=03 paper=280 p80c=02 mode=f22", "except-4Y", ""),
    "j12": ("media=0x10f q=2 p181=01 p22c=03 p239=03 paper=272 p80c=02 color=1 mode=f23", "except-4Y", ""),
    "j13": ("media=0x107 q=3 p181=01 p22c=03 p239=03 paper=265 p80c=02 mode=f24", "except-4Y", ""),
    "j14": ("media=0x107 q=2 p181=01 p22c=03 p239=03 paper=70 p80c=02 mode=f25", "except-4Y", ""),
    "j15": ("media=0x114 q=2 p181=01 p80c=02 mode=f26", "except-4Y", ""),
    "j16": ("q=4 p181=00 p15e=01 p80c=02 color=1 mode=f27", "except-4Y", ""),
}
# Custom paper: limits, turned, thickness, other qualities and papers.
CASES["custom470"] = {
    "k-min": ("q=2 paper=256 w=889 l=1270", "except-4Y", ""),
    "k-max": ("q=2 paper=256 w=2159 l=3556", "except-4Y", ""),
    "k-over": ("q=2 paper=256 w=2170 l=3570", "except-4Y", ""),
    "k-under": ("q=2 paper=256 w=700 l=1000", "except-4Y", ""),
    "k-land": ("q=2 paper=256 w=1000 l=1500 p4c=02", "except-4Y", ""),
    "k-thick1": ("q=2 paper=256 w=1000 l=1500 p14a=01", "except-4Y", ""),
    "k-thick2": ("q=2 paper=256 w=1000 l=1500 p14a=02", "except-4Y", ""),
    "k-draft": ("q=1 res=300 paper=256 w=1053 l=1571", "except-4Y", ""),
    "k-gloss": ("paper=256 w=1000 l=1500 media=0x107 q=3 p181=01 p22c=03 p239=03",
        "except-4Y", ""),
    "k-duplex": ("q=2 paper=256 w=1500 l=2100 duplex=2 pages=2", "except-4Y", ""),
    "k-wide": ("q=2 paper=256 w=2100 l=1300", "except-4Y", ""),
}


# M0 file queue. p740 disables nozzle adjustment only. Each private PJL
# file encodes the effective calibration, including the driver's defaults
# when a queue value is absent. A baseline has no calibration at all.
_HEAD_MODES = {"normal": "q=2", "draft": "q=1 res=300", "photo": "q=4 p181=00",
               "gloss": "media=0x107 q=3" + PHOTO}
_HEAD_REQUESTS = {
    "h-best": "media=0x107 q=4" + PHOTO,
    "h-fast": "media=0x107 q=2" + PHOTO + " paper=265",
    "h-grey": "q=2 color=1",
    "h-duplex": "q=2 duplex=2 pages=2",
    "h-env": "q=2 paper=28",
    "h-bl": "paper=276",
    "h-ink": "media=0x105 q=4" + PHOTO,
    "h-matte": "media=0x114 q=4" + PHOTO,
    "h-high": "media=0x10f q=4" + PHOTO,
    "h-trans": "media=0x2 q=4" + PHOTO,
    "h-gap": "q=2 mode=gap pages=2",
    "h-probe": "q=2",
    "restored": "q=2",
}
for _mode, _req in _HEAD_MODES.items():
    _HEAD_REQUESTS["h-" + _mode] = _HEAD_REQUESTS["baseline-" + _mode] = _req
    _HEAD_REQUESTS["off-" + _mode] = _req + " p740=00"
    _HEAD_REQUESTS["h-lines" if _mode == "normal" else f"h-{_mode}-lines"] = _req + " mode=lines"
for _key in ("N0", "N1", "N2", "W", "DC"):
    _HEAD_REQUESTS["missing-" + _key] = "q=2"
CASES["head470"] = {name: (request, "except-4Y", "") for name, request in _HEAD_REQUESTS.items()}


# Random settings and pages (mode fSEED), and jobs that isolate what they found:
# s thick paper, t envelope heights, v and x page ends, w and x landscape
# enhancement, y copies.
CASES["random470"] = {
    "s_1": ("q=2 p14a=01 mode=f801", "except-4Y", ""),
    "s_2": ("q=2 p14a=01 duplex=2 pages=2 mode=f802", "except-4Y", ""),
    "s_3": ("q=2 p14a=01 paper=11 mode=f803", "except-4Y", ""),
    "s_4": ("q=2 p14a=01 paper=1 color=1 mode=f804", "except-4Y", ""),
    "s_5": ("q=4 p181=00 p14a=01 paper=274 mode=f805", "except-4Y", ""),
    "s_6": ("q=2 p14a=01 paper=256 w=1000 l=1500 mode=f806", "except-4Y", ""),
    "t_1401": ("q=2 color=1 paper=256 w=1000 l=1401 p14a=02 mode=f1401", "except-4Y", ""),
    "t_1430": ("q=2 color=1 paper=256 w=1000 l=1430 p14a=02 mode=f1430", "except-4Y", ""),
    "t_1433": ("q=2 color=1 paper=256 w=1000 l=1433 p14a=02 mode=f1433", "except-4Y", ""),
    "t_1438": ("q=2 color=1 paper=256 w=1000 l=1438 p14a=02 mode=f1438", "except-4Y", ""),
    "t_1464": ("q=2 color=1 paper=256 w=1000 l=1464 p14a=02 mode=f1464", "except-4Y", ""),
    "t_1469": ("q=2 color=1 paper=256 w=1000 l=1469 p14a=02 mode=f1469", "except-4Y", ""),
    "t_1508": ("q=2 color=1 paper=256 w=1000 l=1508 p14a=02 mode=f1508", "except-4Y", ""),
    "t_1523": ("q=2 color=1 paper=256 w=1000 l=1523 p14a=02 mode=f1523", "except-4Y", ""),
    "t_2026": ("q=2 color=1 paper=256 w=1000 l=2026 p14a=02 mode=f2026", "except-4Y", ""),
    "t_2063": ("q=2 color=1 paper=256 w=1000 l=2063 p14a=02 mode=f2063", "except-4Y", ""),
    "u7_004": ("media=0x105 q=3 p181=01 p22c=00 paper=70 color=1 mode=f11890", "except-4Y", ""),
    "u7_007": ("q=3 paper=256 w=2036 l=2010 mode=f70869", "except-4Y", ""),
    "u7_016": ("q=3 paper=256 w=2106 l=3304 color=1 p14a=02 mode=f41124", "except-4Y", ""),
    "u7_034": ("q=2 paper=256 w=1987 l=1685 p14a=01 mode=f13420", "except-4Y", ""),
    "u7_043": ("q=2 paper=256 w=1617 l=2182 color=1 p14a=02 mode=f34225", "except-4Y", ""),
    "u7_049": ("media=0x105 q=3 p181=01 p22c=00 paper=1 mode=f47794", "except-4Y", ""),
    "v_1": ("media=0x2 q=2 p181=01 pages=2 mode=f901", "except-4Y", ""),
    "v_10": ("q=2 p56=03 p15e=01 p4c=02 mode=pat", "except-4Y", ""),
    "v_11": ("q=1 res=300 paper=274 mode=f911", "except-4Y", ""),
    "v_12": ("q=1 res=300 paper=276 mode=f912", "except-4Y", ""),
    "v_13": ("media=0x105 q=3 p181=03 p22c=03 p239=03 mode=f913", "except-4Y", ""),
    "v_14": ("q=1 res=300 paper=281 mode=f914", "except-4Y", ""),
    "v_15": ("q=1 res=300 paper=281 p4c=02 mode=f915", "except-4Y", ""),
    "v_16": ("q=1 res=300 paper=281 color=1 p22c=03 p239=03 mode=f916", "except-4Y", ""),
    "v_2": ("media=0x2 q=3 p181=01 p56=02 mode=f902", "except-4Y", ""),
    "v_3": ("q=3 pages=2 mode=f903", "except-4Y", ""),
    "v_4": ("q=4 p181=00 p56=02 mode=f904", "except-4Y", ""),
    "v_5": ("q=1 res=300 pages=3 p56=02 mode=f905", "except-4Y", ""),
    "v_6": ("media=0x10f q=2 p181=01 pages=2 mode=f906", "except-4Y", ""),
    "v_7": ("q=1 res=300 paper=1 color=1 pages=2 mode=pat", "except-4Y", ""),
    "v_8": ("q=2 paper=1 p56=02 mode=pat", "except-4Y", ""),
    "v_9": ("q=2 paper=5 p56=02 mode=pat", "except-4Y", ""),
    "w_1": ("q=2 color=1 p238=01 pages=3 p4c=02 mode=f82677", "except-4Y", ""),
    "w_2": ("q=2 p238=01 pages=2 p4c=02 mode=f82677", "except-4Y", ""),
    "w_3": ("q=2 color=1 p238=01 pages=2 paper=11 mode=f4242", "except-4Y", ""),
    "w_4": ("q=2 color=1 p238=01 pages=2 paper=256 w=931 l=2193 mode=f82677", "except-4Y", ""),
    "w_5": ("q=2 color=1 p238=01 pages=2 paper=256 w=931 l=2193 p4c=02 mode=f4242", "except-4Y", ""),
    "w_6": ("q=2 color=1 p238=01 paper=256 w=931 l=2193 p4c=02 mode=f82678", "except-4Y", ""),
    "x_e1": ("q=2 color=1 p238=01 mode=f82677", "except-4Y", ""),
    "x_e2": ("q=2 color=1 p238=01 pages=2 mode=f82677", "except-4Y", ""),
    "x_e3": ("q=2 color=1 p238=01 pages=2 paper=256 w=931 l=2193 p4c=02 mode=f82677", "except-4Y", ""),
    "x_e4": ("q=2 p238=01 pages=2 paper=256 w=931 l=2193 mode=f82677", "except-4Y", ""),
    "x_f5b": ("q=2 p56=02 mode=f7", "except-4Y", ""),
    "x_gap": ("q=2 p56=02 mode=gap", "except-4Y", ""),
    "x_one": ("q=2 p56=02", "except-4Y", ""),
    "x_two": ("q=2 p56=02 pages=2", "except-4Y", ""),
    "y_a": ("q=2 color=1 p22c=00 paper=256 w=931 l=2193 p4c=02 p238=01 p320=0c p321=00 p324=07 p325=00 p32a=02 p32b=00 pages=1 mode=f82677", "except-4Y", ""),
    "y_b": ("q=2 color=1 p22c=00 paper=256 w=931 l=2193 p4c=02 pages=2 mode=f82677", "except-4Y", ""),
    "y_c": ("q=2 color=1 p238=01 p320=0c p321=00 p324=07 p325=00 p32a=02 p32b=00 pages=2 mode=f82677", "except-4Y", ""),
    "y_d": ("q=2 color=1 p238=01 pages=2 mode=f82677", "except-4Y", ""),
    "y_e": ("q=2 p238=01 pages=2 mode=f82677", "except-4Y", ""),
    "y_f": ("q=2 color=1 pages=2 mode=f82677", "except-4Y", ""),
    "y_g": ("q=2 p56=02 mode=f5", "except-4Y", ""),
    "y_h": ("q=2 p56=02 p15e=01 mode=f5", "except-4Y", ""),
    "y_i": ("q=2 p56=02 p23a=01 mode=f5", "except-4Y", ""),
    "y_j": ("q=2 p56=02 p22c=00 mode=f5", "except-4Y", ""),
    "y_k": ("q=1 res=300 p56=02 mode=f5", "except-4Y", ""),
    "y_l": ("q=2 paper=1 p56=02 mode=f5", "except-4Y", ""),
    "y_m": ("q=2 color=1 p56=02 mode=f5", "except-4Y", ""),
    "y_n": ("q=2 p56=02 p64=01 mode=f5", "except-4Y", ""),
    "y_o": ("q=2 p56=02 pages=2 mode=f5", "except-4Y", ""),
    "z1_003": ("q=3 p6cc=01 paper=70 p238=01 p326=f1 p327=ff p322=08 p323=00 p32a=02 p32b=00 p56=02 p64=01 pages=2 mode=f51545", "except-4Y", ""),
    "z1_009": ("q=2 color=1 p22c=00 paper=256 w=931 l=2193 p4c=02 p238=01 p320=0c p321=00 p324=07 p325=00 p32a=02 p32b=00 pages=2 mode=f82677", "except-4Y", ""),
    "z1_011": ("q=2 p22c=00 p15e=01 p23a=01 p56=02 mode=f92278", "except-4Y", ""),
    "z1_013": ("q=1 res=300 p22c=03 p239=03 paper=256 w=1583 l=3028 pages=3 mode=f71779", "except-4Y", ""),
    "z1_016": ("q=1 res=300 p23a=01 p4c=02 p238=01 p322=13 p323=00 p31e=ec p31f=ff p32a=fe p32b=ff pages=3 mode=f5246", "except-4Y", ""),
    "z1_019": ("media=0x107 q=3 p181=01 p22c=03 p239=03 p4c=02 pages=3 mode=f58708", "except-4Y", ""),
    "z1_021": ("q=4 color=1 p181=00 paper=20 p56=02 mode=f22708", "except-4Y", ""),
    "z1_049": ("q=1 res=300 p22c=03 p239=03 paper=281 p4c=02 p56=02 p64=01 mode=f87066", "except-4Y", ""),
    "z1_055": ("media=0x105 q=3 p181=01 p22c=03 p239=03 pages=3 mode=f44388", "except-4Y", ""),
    "z1_057": ("media=0x105 q=3 p181=01 p22c=03 p239=03 paper=265 pages=2 mode=f22724", "except-4Y", ""),
}


CASES["dither470"] = {
    "d-bl": ("paper=276 p23a=01", "except-4Y", ""),
    "d-draft-duplex": ("q=1 res=300 duplex=2 pages=2 p23a=01", "except-4Y", ""),
    "d-draft-lines": ("q=1 res=300 mode=lines p23a=01", "except-4Y", ""),
    "d-draft2": ("q=1 res=300 pages=2 p23a=01", "except-4Y", ""),
    "d-duplex": ("q=2 duplex=2 pages=2 p23a=01", "except-4Y", ""),
    "d-envelope": ("q=2 paper=28 p23a=01", "except-4Y", ""),
    "d-gap": ("q=2 mode=gap pages=2 p23a=01", "except-4Y", ""),
    "d-gloss": ("media=0x107 q=3 p181=01 p22c=03 p239=03 p23b=01", "except-4Y", ""),
    "d-grey": ("q=1 res=300 p23a=01 color=1", "except-4Y", ""),
    "d-lines": ("q=2 mode=lines p23a=01", "except-4Y", ""),
    "d-photo-g": ("q=4 p181=00 color=1 p23a=01", "except-4Y", ""),
    "d-reset": ("q=2 p23a=01", "except-4Y", ""),
    "d-restored": ("q=2 p23a=01", "except-4Y", ""),
    "d-slow": ("q=2 p15e=01 p23a=01", "except-4Y", ""),
    "dh-draft-off": ("q=1 res=300 p23a=01 p740=00", "except-4Y", ""),
    "dh-draft": ("q=1 res=300 p23a=01", "except-4Y", ""),
    "dh-gloss": ("media=0x107 q=3 p181=01 p22c=03 p239=03 p23b=01", "except-4Y", ""),
    "dh-grey": ("q=2 color=1 p23a=01", "except-4Y", ""),
    "dh-lines": ("q=2 mode=lines p23a=01", "except-4Y", ""),
    "dh-normal": ("q=2 p23a=01", "except-4Y", ""),
    "dh-off": ("q=2 p23a=01 p740=00", "except-4Y", ""),
    "dh-photo": ("q=4 p181=00 p23a=01", "except-4Y", ""),
}


# Separate complete PJL inputs describe the driver's effective calibration
# when individual binary queue values are missing.
_DITHER_HEAD = {"probe": "probe", "N0": "neutral", "N1": "neutral",
                "N2": "noN2", "W": "noW", "DC": "noDC"}
for _key in _DITHER_HEAD:
    CASES["dither470"]["dh-" + _key] = ("q=2 p23a=01", "except-4Y", "")


def head_file(suite, name):
    if suite == "dither470" and name.startswith("dh-"):
        if name.endswith("-off"):
            return "neutral.pjl"
        return _DITHER_HEAD.get(name[3:], "real") + ".pjl"
    if suite != "head470" or name.startswith("baseline-") or name == "restored":
        return None
    if name.startswith("off-") or name in ("missing-N0", "missing-N1"):
        return "neutral.pjl"
    if name.startswith("missing-"):
        return "no" + name.split("-")[1] + ".pjl"
    return "probe.pjl" if name == "h-probe" else "real.pjl"


def settings(request):
    """'q=2 paper=1' -> {'q': 2, 'paper': 1}; pOFF values are hex bytes."""
    out = {}
    for item in request.split():
        key, value = item.split("=")
        if key[0] == "p" and key not in ("paper", "pages"):
            out[key] = int(value, 16)
        else:
            out[key] = value if key == "mode" else int(value, 0)
    return out


def gdi_page(request):
    """Private PWG reconstruction of the GDI drawing, before encoding."""
    s = settings(request)
    if s.get("mode") in ("text", "scale"):
        return f"{s['mode']}{s.get('res', 600)}.pwg"
    return None


def generator_args(request):
    """genpwg arguments that draw the page Windows was given, or None."""
    s = settings(request)
    paper = paper_of(s)
    if not paper or s.get("mode") in ("text", "scale"):
        return None
    # The driver prints borderless Draft as Normal, on a 600 dpi page.
    div = 1 if paper.borderless else 600 // s.get("res", 600)
    args = [*paper.page, *paper.area]
    return ([str(v // div) for v in args] + [str(div), s.get("mode", "pat"),
            str(s.get("pages", 1)), "turn" if s.get("p4c") == 2 else "upright"])


def encoder_options(request):
    """brj hbp options for a request; ones brj lacks are listed too."""
    s = settings(request)
    media = s.get("media", 1)
    plain = media == 1
    paper = paper_of(s)
    o = {"media": paper.media if paper else "unknown",
         "media-type": MEDIA[media]}
    if paper and paper.borderless:
        o["borderless"] = "true"
    q = s.get("q", 2)
    if plain:
        if q == 1:
            o["print-quality"] = "draft"
        elif q == 3:
            o["print-quality"] = "high"
        elif q == 4:
            o["brother-quality"] = "photographic"
    else:
        # Codes below 3 are Fast. Inkjet paper and transparencies have one mode.
        o["print-quality"] = {1: "draft", 2: "draft", 3: "normal", 4: "high"}[q]
    if s.get("p14a"):
        o["media-type"] = {1: "stationery-heavyweight", 2: "envelope"}[s["p14a"]]
    if s.get("p4c") == 2:
        o["landscape"] = "true"
    if s.get("color") == 1:
        o["print-color-mode"] = "monochrome"
    if s.get("duplex", 1) > 1 and s.get("paper") != 256:  # Windows drops it there
        o["sides"] = {2: "two-sided-long-edge", 3: "two-sided-short-edge"}[s["duplex"]]
    if s.get("p56", 1) > 1:
        o["copies"] = str(s["p56"])
        if s.get("p64"):
            o["collate"] = "true"
    if "p22c" in s or not plain:
        mode = {0: "none", 3: "natural", 4: "vivid"}[s.get("p22c", 4)]
        if plain or mode != "natural":
            o["brother-color-mode"] = mode
    if s.get("p15e"):
        o["brother-slow-drying"] = "on"
    if s.get("p6cc"):
        o["brother-ink-save"] = "on"
    if s.get("p6d9"):
        o["brother-two-sided-mode"] = str(s["p6d9"])
    if "p181" in s:
        bit = 1 if plain else 2
        both = bool(s["p181"] & bit)
        if not plain:
            o["brother-bidirectional"] = "on" if both else "off"
        elif both != (q != 4):
            o["brother-bidirectional"] = "on" if both else "off"
    elif plain and q == 4:
        o["brother-bidirectional"] = "on"
    if s.get("p238"):
        o["brother-color-enhancement"] = "on"
        for name, byte in ENHANCEMENT.items():
            value = s.get(f"p{byte:x}", 0) | s.get(f"p{byte + 1:x}", 0) << 8
            if value:
                o["brother-" + name] = str(value - (value >> 15 << 16))
    if s.get("p23a") or s.get("p23b"):
        o["brother-halftone"] = "dither"
    if s.get("p80c") == 2 and (not plain or q == 4):
        o["brother-transfer"] = "speed"
    return [f"{k}={v}" for k, v in o.items()]


def all_cases():
    """Yields (suite, name, request, status, reason)."""
    for suite, cases in CASES.items():
        for name, (request, status, reason) in cases.items():
            yield suite, name, request, status, reason


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while block := f.read(1 << 20):
            h.update(block)
    return h.hexdigest()


def build_manifest(root):
    """Everything known about each capture, with hashes of its files."""
    jobs = {}
    for suite, name, request, status, reason in all_cases():
        base = os.path.join(root, suite, name)
        if not os.path.exists(base + ".prn"):
            continue
        job = {"request": request, "status": status, "reason": reason,
               "generator": generator_args(request) if request or suite != "review" else None,
               "files": {e: sha256(base + e) for e in (".prn", ".dm", ".txt")
                         if os.path.exists(base + e)}}
        page = gdi_page(request)
        if page and os.path.exists(os.path.join(root, "gdi470", page)):
            job["raster"] = page
            job["raster_sha256"] = sha256(os.path.join(root, "gdi470", page))
        head = head_file(suite, name)
        if head:
            job["head"] = head
            job["head_sha256"] = sha256(os.path.join(root, suite, head))
        if os.path.exists(base + ".txt"):
            with open(base + ".txt", encoding="utf-8") as f:
                job["recorded"] = f.read().splitlines()
        jobs[f"{suite}/{name}"] = job
    here = os.path.dirname(os.path.abspath(__file__))
    tools = {f: sha256(os.path.join(here, f)) for f in ("genpwg.c", "cmp.c", "matrix.cs")}
    return {"driver": DRIVER, "tools": tools, "jobs": jobs}


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with open(os.path.join(sys.argv[1], "manifest.json"), "w", encoding="utf-8") as out:
        json.dump(build_manifest(sys.argv[1]), out, indent=1, sort_keys=True)
