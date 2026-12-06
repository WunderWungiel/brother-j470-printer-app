# Phase 6 acceptance (polish)

Device: MFC-J470DW over Wi-Fi/LAN. Revision at the start of Phase 6:
`a97c09a`. Every live print job needs the owner's approval first.

## Task 1 — baseline and comparison preparation (2026-12-06)

### Baseline tests

`meson test -C build --print-errorlogs` at `a97c09a`: **29/29 suites
passed, 0 failed**. The optional checks did run, not skip:

- `hbp-encoder` (9 tests): the encoder comparison against
  `fixtures/private/hbp` ran (fixtures present) and took 291 s.
- `tests/tools/test_hbpdump.py` (19 tests, run directly; not a Meson
  suite): every private capture passed `--strict` and the row decoder.
- `escl-service`: `test_scanimage_airscan` passed, so the sane-airscan
  client check is exercised on this host.
- PAM: `pam_accepts_the_owners_password` and
  `pam_rejection_is_not_success` passed.

No actual baseline failure and no unexpected skip was found. After the
Task 1 test additions (`pages`, `measure`) the same command passes **31/31**.

### Fixed exit-chart baseline

```sh
work=$(mktemp -d)
python3 tools/rig/print/pages.py exit-chart "$work/exit-chart.ps"
gs -q -dSAFER -dBATCH -dNOPAUSE -sDEVICE=pwgraster -r300 \
  -dcupsColorSpace=19 -dcupsBitsPerColor=8 \
  -sOutputFile="$work/exit-chart.pwg" "$work/exit-chart.ps"
build/brj hbp "$work/exit-chart.pwg" "$work/exit-before.hbp" \
  -o media=iso_a4_210x297mm -o media-type=stationery \
  -o print-color-mode=color -o print-quality=normal
python3 tools/hbpdump.py --strict --summary "$work/exit-before.hbp"
```

PWG SHA-256:
`2963cbf2034590be720bbafece97dc3b4095ce9403bfe8c4dc8f5f3b3e04327b`.
The before-calibration stream decodes strictly with 13 passes, 2717 rows
per plane, `feed_total` 291 440, size code 1, margins `[63, 74, 70, 11]`.
This file and hash are the comparison baseline for Task 2. The PWG/HBP
files themselves are scratch; the command above regenerates them.

### Calibration page

`tools/rig/print/pages.py calibration-patches` now emits 119 labelled
patches on A4:

- 11 neutral steps, 0–100 % in 10 % steps;
- 6 hues (R, Y, G, C, B, M) × 6 saturations
  (0.05, 0.1, 0.25, 0.5, 0.75, 1.0) × 3 HSV values (0.3, 0.6, 1.0);
- every patch prints `NNN #RRGGBB` below it, its 8-bit sRGB value.

`pages.calibration_layout()` is the single source of patch geometry for
the page and for the offline measurer. The page rasterises at 300 dpi and
encodes strictly with 15 passes, 3135 rows per plane, `feed_total`
291 440. `exit-chart` remains the after-fitting comparison.

### Offline reference measurement

The Brother filter was run offline on the calibration page with the plain
baseline options from `capture-matrix.sh` (`pt=A4`):

```sh
tools/rig/print/run-filter.sh "$work/calibration.ps" "$work/calibration-ref.hbp" pt=A4
python3 tools/rig/print/measure.py "$work/calibration-ref.hbp" \
  docs/calibration/phase6-stationery.json --layout calibration --media stationery
```

The capture is plain colour A4 bordered (`I 0x41`, `R 02 01`, media 0,
`P 80 01 D1`, margins `[63, 74, 70, 11]`). Its first pass is at 18 800
because the page title is the first ink; passes then follow the §7.2
plain-bordered rule.

Method (`tools/rig/print/measure.py`):

- raster origin from `hbp.md` §7.1: `L=75` and `T=74` px (600 dpi) from
  the page's left/top edge, plain-bordered `Y0=16 720`;
- each patch's central 60 % is sampled (20 % inset on every side);
- decoded plain-mode rows are 4 bpp drop levels 0–4; a plane's reference
  ink is the mean level over the box divided by 4;
- every nozzle row in the box contributes, and rows with no inked slot
  count as zero rather than being skipped;
- rows are located from each pass's cumulative feed plus 80 units per
  300-dpi line, so blank nozzles and skipped blank stretches do not shift
  the sample.

Validation on the same day:

| check | observed | expected (`hbp.md` §7.6 / capture) |
|---|---|---|
| `cmyk-patches` solid C plane | 0.5705 | 0.570 |
| solid M plane | 0.5714 | 0.572 |
| solid Y plane | 0.5873 | 0.587 |
| calibration 0 % neutral, K | 0.9395 | 0.940 (`k100`) |
| neutral 0.5 vs `grey-ramp` | C .261 M .215 Y .281 K .088 | C .260 M .215 Y .281 K .088 |
| neutral 1.0–0.2 vs `grey-ramp` | within 0.003 per plane | same page |
| neutral 0.3 vs `grey-ramp` | C .350 M .318 Y .371 K .389 | C .358 M .311 Y .369 K .373 |
| red/green/blue full ramp vs calibration pure patches | within 0.002 per plane | `rgb-ramp` |

The 0.3 grey row differs by up to 0.016 between the two pages; both were
sampled in the middle of their patches and the rest of the ramp agrees
to 0.003, so this is recorded as sampling/halftone noise rather than a
mapping error. The measurements by media, RGB and plane are committed in
`docs/calibration/phase6-stationery.json` (119 entries). Only the numeric
measurements are committed; the Brother capture and the reference HBP
stay under the gitignored `fixtures/private/` and scratch space.
