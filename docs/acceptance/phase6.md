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

## Task 2 — native colour calibration (offline work, 2026-12-06)

### Model and data

The measured reference is not expressible as per-plane tone curves plus a
grey-component-replacement curve: at the same grey level the filter's K
differs by hue (dark yellow K .196, dark blue K .324) and secondary inks
are attenuated differently (red Y is .487 of full while yellow is .586).
The Phase 6 conversion is therefore a small measured table, which the
design allows ("colour tables measured from Brother's filter output",
spec §7.8). No Brother file is loaded or shipped.

- Nodes: 11 neutral steps plus 6 hues × 6 saturations × 5 values
  (0.1, 0.2, 0.3, 0.6, 1.0). The three lighter values come from
  `phase6-stationery.json`; the dark page
  (`calibration-dark`, 72 patches) supplies 0.1 and 0.2 in
  `phase6-stationery-dark.json`.
- Interpolation is trilinear in HSV (hue periodic at 60° nodes). The
  neutral axis uses its own 11-step table; below saturation 0.05 the
  result blends linearly into it, so near-neutral tints stay neutral.
  Values outside 0.1–1.0 clamp to the nearest measured level.
- Measured coverages are normalised by the plain-media limits from
  `hbp.md` §7.6 and clamped at 1.0. RGB magenta measures M .595, above
  the .572 limit, so it prints about 6/255 lower; the anti-cockling limit
  wins.
- Only plain colour (`use_k`) uses the table. HQ keeps the Phase 2
  composite path and plain mono keeps the luma path, both unchanged.
- The table covers **stationery only**. Other plain media use the same
  conversion under their own ink limits; their conversion was not
  separately measured.

`libbrj/color_calibration.h` is generated by
`tools/rig/print/gen-color-table.py` from the two JSON files. Conversion
happens in `libbrj/color.c` (`brj_color_rgb_to_cmyk`, shared by CLI and
service) and the limits/quality scaling still run afterwards.

### Offline verification

- `meson test -C build color halftone hbp_settings hbp_writer hbp_job
  hbp-encoder --print-errorlogs`: **6/6 suites passed**. `color` pins 15
  measured patches to ±1 count, the neutral ramp's direction changes, the
  16³ sRGB grid's per-plane and total caps, and draft (.8) / ink-save (.7)
  scaling; HQ composite black and plain mono tests are unchanged.
- The exit chart re-encodes with identical geometry to the Task 1
  baseline: 13 passes, 2404-byte rows, `feed_total` 291 440, margins
  `[63, 74, 70, 11]`, same plane order. Only ink coverage changed.
- Our encoded `calibration-patches` page was decoded with the same
  measurer and compared to Brother's reference: RMS error 0.5/0.8/0.5/0.7
  counts for C/M/Y/K, maximum 1.9/5.8/2.2/1.9. The single 5.8 is the
  magenta patch held at the media limit; every other patch is within 2.2
  counts of the reference.
- `test_hbp_encoder.py` now includes this comparison as
  `TestCalibrationCoverage` (3-count tolerance against the capped
  reference), so the end-to-end pipeline is guarded.

### Live comparison round 1 (2026-12-06): native still worse

Two A4 plain `exit-chart` jobs were printed from the same 300 dpi PWG
file with the candidate build (`e5544ae` + this table):

| job | path | log line | duration |
|---|---|---|---|
| 17 | native | `Native HBP to BRW2C337A54A224.local:9100 (plain, 600x300)` | 64 s |
| 18 | pass-through | `Passing through to ipp://BRW2C337A54A224.local:631/ipp/print` | 4 s |

Owner, comparing the sheets: the later (printer) sheet "looks more vivid,
better detail, overall better". **FAIL** against the Phase 2 criterion.

Both sheets were scanned at 300 dpi colour through the ADF (native first)
to quantify the gap:

| measure | native | printer |
|---|---|---|
| photo-region mean chroma | 90.3 | 110.7 (+23 %) |
| photo-region detail (`|dx|` mean) | 4.21 | 6.01 |
| grey ramp steps 1–8 | darker | lighter by 4–8 levels |
| grey ramp steps 13–18 | lighter | darker by 9–18 levels |

So the printer's own rendering is not just more chromatic; it has more
contrast (lighter highlights, deeper shadows) than the filter path. The
grey ramp's mid/dark steps are the clearest defect: the native ramp is
compressed near black.

### Iteration — contrast pre-compensation

The fit now measures the filter's response to contrast-expanded patches
instead of the original ones. `pages.py calibration-precomp` (and the
dark variant) print `128 + (v - 128) × 1.18` per channel, clamped; the
resulting measurements are stored against the **original** RGB node, so
`brj_color_rgb_to_cmyk` applies the compensation through the same table
without extra per-pixel work. Mid grey, black and white are unchanged;
highlights get lighter and shadows denser.

- References regenerated from the pre-compensated pages; the table was
  regenerated from them.
- Pinned colour tests updated (dark neutrals move most, e.g. 76 grey K
  100 → 121); neutral ramp still has one direction change per CMY plane
  and monotonic K. Caps still hold: worst grid exceed 0.31 count, maximum
  sum 1.471.
- End-to-end encoder check now matches the pre-compensated reference
  within 4 counts.

A new native sheet was printed (job 20, 60 s, same PWG) and compared with
job 18. Owner: "much closer I think? still slightly less vivid but okay."
**PASS with caveat**: native is accepted for the Phase 2 criterion; the
printer path is still marginally more vivid. The owner points out the
original Windows driver is available if a later round wants to close that
last gap. The shipped default remains `printer` until the Task 5 media and
regression checks.

### Jam during the retest

Job 19 (the first native retest) hit a paper jam. The service logged the
job as completed (`job-impressions-completed=1`) and did not resubmit;
after the owner cleared the jam the device reported `state: idle` with
only low-ink warnings. A fresh approved job 20 printed cleanly. No
automatic resubmission occurred, which is the required behaviour when a
submitted job's outcome is unknown; the jammed sheet was discarded.

## Task 3 — print recovery (2026-12-06)

### Offline recovery tests

- `hbp_job`: a temporary pre-submit outage now retries and delivers one
  stream; a stalled raw write that resumes completes over one connection;
  cancel during the retry wait returns in under 1.2 s (the retry sleep is
  now sliced and checks cancellation). The existing partial-send no-retry,
  cancel-during-send and cancel-while-stalled tests stay.
- `passthru`: a new bare HTTP fake receives the Print-Job body and drops
  the link before replying. The job is not retried and reports "document
  sent but no IPP response; check the printout (not retried)". Pass-through
  retry waits now take a cancel callback (`brj_passthru_cfg_t.canceled`),
  sleep in slices, and return as a cancel; `driver.c` passes
  `job_canceled`.
- `service-smoke`: with the raw 9100 fake down, a native job fails after
  its three attempts; the scanner still accepts a complete eSCL job
  afterwards; restarting the 9100 fake on the same port lets a fresh
  native job print and strictly decode. The scan-wait case is now
  deterministic (wait for the scan to reach the device; 400 fake rows at
  50 ms).
- `meson test -C build net status hbp_job passthru service-smoke`: **5/5
  passed** (service-smoke 134 s).

### Live paper-out recovery: PASS

Job 21 was submitted native with the paper tray removed (no sheet moving
when the tray was touched). The service stayed in `processing` and did not
report completion. The tray was reinserted and Start pressed when the LCD
prompted; the job then completed exactly once
(`job-impressions-completed=1`), printed one clean sheet, and the device
returned to `idle` with only low-ink reasons. No automatic resubmission.

### Live jam (observed during the colour retest)

Job 19 jammed; the service logged it completed and did not resubmit. After
the owner cleared the jam the device reported `idle`; the approved job 20
printed cleanly. The jammed sheet was discarded.

### Live mid-send cancel: deferred

The owner deferred the live cancel test for the next session: a truncated
HBP stream can leave the device waiting and may need a power cycle. The
fake tests cover cancel during send, during a stall and during the retry
wait; the live panel behaviour and follow-up job still need a check.
