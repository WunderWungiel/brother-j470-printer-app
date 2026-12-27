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

STATUSES = ("exact", "except-4Y", "dots", "todo", "unsupported", "observational")
DRIVER = "Brother MFC-J470DW Printer 1.1.0.0, Windows 11 26H2, no head data"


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

HALFTONE = "halftone, geometry and header are still the Linux filter's"
DRAFT = "Draft has a kernel of its own"
FINE = "Photographic and photo papers have a kernel of their own"
JPEG = "speed-mode JPEG stream"

# suite -> {name: (request, status, reason)}. Request keys: see matrix.cs.
CASES = {
    "matrix": {
        "plain-normal-c": ("q=2", "todo", HALFTONE),
        "plain-normal-g": ("q=2 color=1", "todo", HALFTONE),
        "plain-normal-long-c": ("q=2 duplex=2 pages=2", "todo", HALFTONE),
        "plain-normal-short-c": ("q=2 duplex=3 pages=2", "todo", HALFTONE),
        "plain-normal-long-g": ("q=2 duplex=2 pages=2 color=1", "todo", HALFTONE),
        "plain-normal-c5": ("q=2 paper=28", "todo", HALFTONE),
        "plain-normal-text": ("q=2 mode=text", "observational", "GDI text"),
        "plain-normal-scale": ("q=2 mode=scale", "observational", "GDI scaling"),
        "plain-draft-c": ("q=1 res=300", "todo", DRAFT),
        "plain-draft-g": ("q=1 res=300 color=1", "todo", DRAFT),
        "plain-draft-long-c": ("q=1 res=300 duplex=2 pages=2", "todo", DRAFT),
        "plain-draft-short-c": ("q=1 res=300 duplex=3 pages=2", "todo", DRAFT),
        "plain-draft-long-g": ("q=1 res=300 duplex=2 pages=2 color=1", "todo", DRAFT),
        "plain-draft-c5": ("q=1 res=300 paper=28", "todo", DRAFT),
        "plain-draft-text": ("q=1 res=300 mode=text", "observational", "GDI text"),
        "plain-draft-scale": ("q=1 res=300 mode=scale", "observational", "GDI scaling"),
        "plain-photo-c": ("q=4 p181=00", "unsupported", FINE),
        "plain-photo-g": ("q=4 p181=00 color=1", "unsupported", FINE),
        "plain-photo-long-c": ("q=4 p181=00 duplex=2 pages=2", "unsupported", FINE),
        "plain-photo-short-c": ("q=4 p181=00 duplex=3 pages=2", "unsupported", FINE),
        "plain-photo-long-g": ("q=4 p181=00 duplex=2 pages=2 color=1", "unsupported", FINE),
        "plain-photo-c5": ("q=4 p181=00 paper=28", "unsupported", FINE),
        "plain-photo-text": ("q=4 p181=00 mode=text", "observational", "GDI text"),
        "plain-photo-scale": ("q=4 p181=00 mode=scale", "observational", "GDI scaling"),
        "plain-c5-g": ("paper=28 color=1", "todo", HALFTONE),
        "plain-text-g": ("mode=text color=1", "observational", "GDI text"),
        "plain-opt-natural": ("p22c=03 p239=03", "unsupported", "natural colour"),
        "plain-opt-nomatch": ("p22c=00", "unsupported", "no colour matching"),
        "plain-opt-slowdry": ("p15e=01", "unsupported", "slow-drying paper"),
        "plain-opt-slowdryg": ("p15e=01 color=1", "unsupported", "slow-drying paper"),
        "plain-opt-inksave": ("p6cc=01", "todo", "ink save is ours, not Brother's"),
        "plain-opt-inksavetext": ("p6cc=01 mode=text", "observational", "GDI text"),
        "plain-opt-inksavescale": ("p6cc=01 mode=scale", "observational", "GDI scaling"),
        "plain-opt-xferq": ("p80c=01", "todo", HALFTONE),
        "plain-opt-xfers": ("p80c=02", "todo", HALFTONE),
        "plain-opt-oneway": ("p181=00", "unsupported", "bidirectional off"),
        "plain-opt-pattern": ("p178=01", "unsupported", "pattern correction"),
        "plain-opt-density": ("p238=01 p32a=01", "unsupported", "colour enhancement"),
        "plain-opt-dither": ("p23a=01", "unsupported", "dither"),
        "plain-opt-ditherg": ("p23a=01 color=1", "unsupported", "dither"),
        "plain-opt-dup1": ("p6d9=01 duplex=2 pages=2", "unsupported", "two-sided mode 1"),
        "plain-opt-dup2": ("p6d9=02 duplex=2 pages=2", "unsupported", "two-sided mode 2"),
        "plain-opt-dup2g": ("p6d9=02 duplex=2 pages=2 color=1", "unsupported",
                            "two-sided mode 2"),
        "plain-opt-slowdup": ("p15e=01 duplex=2 pages=2", "unsupported", "slow-drying paper"),
        "plain-opt-draftnatural": ("p22c=03 p239=03 q=1 res=300", "unsupported",
                                   "natural colour"),
        "plain-opt-draftslow": ("p15e=01 q=1 res=300", "unsupported", "slow-drying paper"),
        "inkjet-q4-c": ("media=0x105 q=4" + PHOTO, "unsupported", FINE),
        "inkjet-q2-c": ("media=0x105 q=2" + PHOTO, "unsupported", FINE),
        "inkjet-g": ("media=0x105 q=4 p181=01 color=1 p22c=03 p239=03", "unsupported", FINE),
        "bp60-q4-c": ("media=0x114 q=4" + PHOTO, "unsupported", FINE),
        "bp60-q2-c": ("media=0x114 q=2" + PHOTO, "unsupported", FINE),
        "bp60-g": ("media=0x114 q=4 p181=01 color=1 p22c=03 p239=03", "unsupported", FINE),
        "glossy-q4-c": ("media=0x107 q=4" + PHOTO, "unsupported", FINE),
        "glossy-q3-c": ("media=0x107 q=3" + PHOTO, "todo", FINE),
        "glossy-q2-c": ("media=0x107 q=2" + PHOTO, "unsupported", FINE),
        "glossy-g": ("media=0x107 q=3 p181=01 color=1 p22c=03 p239=03", "todo", FINE),
        "bp71-q4-c": ("media=0x10f q=4" + PHOTO, "unsupported", FINE),
        "bp71-q3-c": ("media=0x10f q=3" + PHOTO, "todo", FINE),
        "bp71-q2-c": ("media=0x10f q=2" + PHOTO, "unsupported", FINE),
        "bp71-g": ("media=0x10f q=3 p181=01 color=1 p22c=03 p239=03", "todo", FINE),
        "transp-q4-c": ("media=0x2 q=4" + PHOTO, "unsupported", FINE),
        "transp-g": ("media=0x2 q=4 p181=01 color=1 p22c=03 p239=03", "unsupported", FINE),
        "glossy-vivid": ("media=0x107 q=3 p181=01", "unsupported", "vivid on photo paper"),
        "glossy-bidir": ("media=0x107 q=3" + PHOTO3, "unsupported",
                         "bidirectional on photo paper"),
        "inkjet-dither": ("media=0x105 q=4 p181=01 p23b=01 p22c=03 p239=03", "unsupported",
                          "dither"),
        "size-photo46": ("paper=265", "todo", HALFTONE),
        "size-a5": ("paper=11", "todo", HALFTONE),
        "size-a6": ("paper=70", "todo", HALFTONE),
        "size-letter": ("paper=1", "todo", HALFTONE),
        "size-legal": ("paper=5", "unsupported", "Legal"),
        "size-exec": ("paper=7", "todo", HALFTONE),
        "size-a3": ("paper=8", "unsupported", "scaled onto A4"),
        "size-ledger": ("paper=3", "unsupported", "scaled onto A4"),
        "size-p57": ("paper=273", "todo", HALFTONE),
        "size-i58": ("paper=266", "todo", HALFTONE),
        "size-photol": ("paper=272", "todo", HALFTONE),
        "size-com10": ("paper=20", "todo", HALFTONE),
        "size-dl": ("paper=27", "todo", HALFTONE),
        "size-monarch": ("paper=37", "todo", HALFTONE),
        "size-custom100x150": ("paper=256 w=1000 l=1500", "unsupported", "custom paper"),
        "bl-a4": ("paper=274", "todo", HALFTONE),
        "bl-photo46": ("paper=280", "todo", HALFTONE),
        "bl-a6": ("paper=276", "todo", HALFTONE),
        "bl-letter": ("paper=275", "todo", HALFTONE),
        "bl-photol": ("paper=278", "todo", HALFTONE),
        "bl-p57": ("paper=279", "todo", HALFTONE),
        "bl-i58": ("paper=281", "todo", HALFTONE),
    },
    "review": {
        "r-blank2": ("q=2 pages=3 mode=blank2", "todo", HALFTONE),
        "r-copies2": ("q=2 pages=2 p56=02", "todo", HALFTONE),
        "r-dtest": ("q=2 mode=dtest", "todo", HALFTONE),
        "r-dtestslow": ("q=2 mode=dtest p15e=01", "unsupported", "slow-drying paper"),
        "r-dup3": ("q=2 duplex=2 pages=3", "todo", HALFTONE),
        "r-dupblank": ("q=2 duplex=2 pages=3 mode=blank2", "todo", HALFTONE),
        "r-gap": ("q=2 mode=gap pages=2", "todo", HALFTONE),
        "r-gapd": ("q=2 mode=gapd", "todo", HALFTONE),
        "r-gapdslow": ("q=2 mode=gapd p15e=01", "unsupported", "slow-drying paper"),
        "r-land": ("q=2 p4c=02", "todo", HALFTONE),
        "r-pages3": ("q=2 pages=3", "todo", HALFTONE),
        "r-pat": ("q=2", "todo", HALFTONE),
    },
    "audit470": {
        "base": ("q=2", "todo", HALFTONE),
        "c1": ("paper=256 w=1000 l=1500", "unsupported", "custom paper"),
        "c2": ("paper=256 w=1100 l=1500", "unsupported", "custom paper"),
        "c3": ("paper=256 w=1000 l=1600", "unsupported", "custom paper"),
        "c4": ("paper=256 w=1053 l=1571", "unsupported", "custom paper"),
        "c5": ("paper=256 w=1001 l=1500", "unsupported", "custom paper"),
        "c6": ("paper=256 w=1002 l=1500", "unsupported", "custom paper"),
        "coll": ("q=2 p56=02 pages=3 duplex=2 p64=01", "unsupported", "collation"),
        "draft": ("q=1 res=300 p23a=01", "unsupported", "dither"),
        "four": ("q=2 p56=02 pages=4 duplex=3", "todo", HALFTONE),
        "one": ("q=2 p56=02", "todo", HALFTONE),
        "photo": ("q=4 p23a=01", "unsupported", FINE),
        "photo0": ("q=4 p181=00 p23a=01", "unsupported", FINE),
        "photo1": ("q=4", "unsupported", FINE),
        "three": ("q=2 p56=02 pages=3 duplex=2", "todo", HALFTONE),
        "two": ("q=2 p56=02 pages=2", "todo", HALFTONE),
    },
    "verify470": {
        "draft0": ("q=1 res=300", "todo", DRAFT),
        "photo00": ("q=4 p181=00", "unsupported", FINE),
        "photo3": ("q=4 p181=03", "unsupported", FINE),
        "photo3d": ("q=4 p181=03 p23a=01", "unsupported", FINE),
        "short4": ("q=2 pages=4 duplex=3", "todo", HALFTONE),
    },
    "transfer470": {
        "a5": ("q=2 paper=11 pages=2 duplex=2", "todo", HALFTONE),
        "letter": ("q=2 paper=1 pages=2 duplex=2", "todo", HALFTONE),
        "gloss0": ("media=0x107 q=3" + PHOTO + " p80c=00", "todo", FINE),
        "gloss1": ("media=0x107 q=3" + PHOTO + " p80c=01", "todo", FINE),
        "gloss2": ("media=0x107 q=3" + PHOTO + " p80c=02", "unsupported", JPEG),
        "ink0": ("media=0x105 q=4" + PHOTO + " p80c=00", "unsupported", FINE),
        "ink1": ("media=0x105 q=4" + PHOTO + " p80c=01", "unsupported", FINE),
        "ink2": ("media=0x105 q=4" + PHOTO + " p80c=02", "unsupported", JPEG),
        "photo0": ("q=4 p181=00 p80c=00", "unsupported", FINE),
        "photo1": ("q=4 p181=00 p80c=01", "unsupported", FINE),
        "photo2": ("q=4 p181=00 p80c=02", "unsupported", JPEG),
    },
}

_GLOSSY_SIZES = {"photo46": (265, 280), "a6": (70, 276), "letter": (1, 275), "p57": (273, 279),
                 "i58": (266, 281), "photol": (272, 278)}
for _size, (_std, _bl) in _GLOSSY_SIZES.items():
    CASES["matrix"]["gsize-" + _size] = (f"paper={_std} media=0x107 q=3" + PHOTO, "todo", FINE)
    CASES["matrix"]["gbl-" + _size] = (f"paper={_bl} media=0x107 q=3" + PHOTO, "todo", FINE)
CASES["matrix"]["gbl-a4"] = ("paper=274 media=0x107 q=3" + PHOTO, "todo", FINE)
for _name, _q in (("gfast", 2), ("gbest", 4)):
    for _size, _id in (("photo46", 265), ("photol", 272), ("bl46", 280), ("blphotol", 278)):
        CASES["matrix"][f"{_name}-{_size}"] = (f"paper={_id} media=0x107 q={_q}" + PHOTO,
                                               "unsupported", FINE)

# These were first captured without their settings, then captured again with
# them (suite "recap470"). Review keeps the old files; the request is confirmed
# where both files are identical, which the test checks.
RECAPTURED = {
    "x-bp60q1": ("media=0x114 q=1" + PHOTO, "unsupported", FINE),
    "x-bp60q2": ("media=0x114 q=2" + PHOTO, "unsupported", FINE),
    "x-bp60q3": ("media=0x114 q=3" + PHOTO3, "unsupported", FINE),
    "x-glq1": ("media=0x107 q=1" + PHOTO, "unsupported", FINE),
    "x-inkq1": ("media=0x105 q=1" + PHOTO, "unsupported", FINE),
    "x-inkq2": ("media=0x105 q=2" + PHOTO, "unsupported", FINE),
    "x-inkq3": ("media=0x105 q=3" + PHOTO3, "unsupported", FINE),
    "x-trq2": ("media=0x2 q=2" + PHOTO, "unsupported", FINE),
    "x-trq3": ("media=0x2 q=3" + PHOTO, "todo", FINE),
    "y-draft3": ("q=1 res=300 pages=3", "todo", DRAFT),
    "y-draftc": ("q=1 res=300", "todo", DRAFT),
    "y-draftland": ("q=1 res=300 p4c=02", "todo", DRAFT),
    "y-inksavebl": ("q=2 paper=274 p6cc=01", "todo", "ink save is ours, not Brother's"),
    "y-inksaveg": ("q=2 p6cc=01 color=1", "todo", "ink save is ours, not Brother's"),
    "y-land2": ("q=2 p4c=02 duplex=2 pages=2", "todo", HALFTONE),
    "y-pat": ("q=2", "todo", HALFTONE),
}
CASES["review"].update(RECAPTURED)
# Byte-identical to jobs printed again with these settings (or, for x-coll and
# x-photobi1, to other captures), but the VM lost the new request files.
CASES["review"].update({
    "x-coll": ("q=2 pages=2 p56=02", "todo", HALFTONE),
    "y-coll": ("q=2 pages=2 p56=02 p64=01", "unsupported", "collation"),
    "x-dup2short": ("q=2 p6d9=02 duplex=3 pages=2", "unsupported", "two-sided mode 2"),
    "x-dupcop": ("q=2 duplex=2 pages=2 p56=02", "todo", HALFTONE),
    "x-high": ("q=3", "todo", HALFTONE),
    "x-photobi": ("q=4 p181=01", "unsupported", FINE),
    "x-photobi1": ("q=4 p181=02", "unsupported", FINE),
    "x-slow15f": ("q=2 p15e=01 duplex=2 pages=2 color=1", "unsupported", "slow-drying paper"),
})
CASES["review"]["x-heavy"] = ("", "observational", "settings not recorded")
CASES["recap470"] = {
    "base": ("q=2", "todo", HALFTONE),
    "c-form-q2": ("q=2 p56=02 p64=01 pages=3", "unsupported", "collation"),
}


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


def generator_args(request):
    """genpwg arguments that draw the page Windows was given, or None."""
    s = settings(request)
    paper = PAPERS.get(s.get("paper", 9))
    if not paper or s.get("mode") in ("text", "scale"):
        return None
    div = 600 // s.get("res", 600)
    args = [*paper.page, *paper.area]
    return ([str(v // div) for v in args] + [str(div), s.get("mode", "pat"),
            str(s.get("pages", 1)), "turn" if s.get("p4c") == 2 else "upright"])


def encoder_options(request):
    """brj hbp options for a request; ones brj lacks are listed too."""
    s = settings(request)
    media = s.get("media", 1)
    plain = media == 1
    paper = PAPERS.get(s.get("paper", 9))
    o = {"media": paper.media if paper else f"custom_{s.get('w', 0)}x{s.get('l', 0)}",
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
        # Fast and Best are not ours yet; the mode we have is Photographic.
        o["brother-quality"] = {1: "fast", 2: "fast", 3: "photographic", 4: "best"}[q]
    if s.get("color") == 1:
        o["print-color-mode"] = "monochrome"
    if "duplex" in s and s["duplex"] > 1:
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
        if both != (plain and q != 4):
            o["brother-bidirectional"] = "on" if both else "off"
    elif plain and q == 4:
        o["brother-bidirectional"] = "on"
    if s.get("p178"):
        o["brother-pattern-correction"] = "on"
    if s.get("p238"):
        o["brother-density"] = str(s.get("p32a", 0))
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
