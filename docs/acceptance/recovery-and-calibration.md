# Recovery and calibration acceptance

Detailed results from the Phase 6 polish work (2026-12-06/07): the native
colour calibration, print, scanner and button recovery, the media checks,
and the review follow-ups. Open checks are listed in the
[acceptance index](README.md#outstanding-hardware-checks).

Device: MFC-J470DW over Wi-Fi/LAN. Revision at the start of Phase 6:
`a97c09a`. Every live print job needs the owner's approval first.

## Baseline and comparison preparation (2026-12-06)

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
test additions for this work (`pages`, `measure`) the same command passes **31/31**.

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
This file and hash are the comparison baseline for the colour calibration below. The PWG/HBP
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
  "$work/calibration-measurements.json" --layout calibration --media stationery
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
`docs/calibration/stationery.json` (119 entries). Only the numeric
measurements are committed; the Brother capture and the reference HBP
stay under the gitignored `fixtures/private/` and scratch space.

## Native colour calibration (2026-12-06)

The fit itself was offline work; the live comparisons follow it.

### Model and data

The measured reference is not expressible as per-plane tone curves plus a
grey-component-replacement curve: at the same grey level the filter's K
differs by hue (dark yellow K .196, dark blue K .324) and secondary inks
are attenuated differently (red Y is .487 of full while yellow is .586).
The Phase 6 conversion is therefore a small measured table, which the
project's rules allow (colour tables measured from Brother's filter
output are our own data; no Brother table is shipped or loaded). No Brother file is loaded or shipped.

- Nodes: 11 neutral steps plus 6 hues × 6 saturations × 5 values
  (0.1, 0.2, 0.3, 0.6, 1.0). The three lighter values come from
  `stationery.json`; the dark page
  (`calibration-dark`, 72 patches) supplies 0.1 and 0.2 in
  `stationery-dark.json`.
- Interpolation is trilinear in HSV (hue periodic at 60° nodes). The
  neutral axis uses its own 11-step table; below saturation 0.05 the
  result blends linearly into it, so near-neutral tints stay neutral.
  At the initial live comparison, chromatic values below 0.1 clamped
  to the darkest measured level.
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
- The exit chart re-encodes with identical geometry to the
  [baseline](#fixed-exit-chart-baseline): 13 passes, 2404-byte rows, `feed_total` 291 440, margins
  `[63, 74, 70, 11]`, same plane order. Only ink coverage changed.
- Before contrast pre-compensation, our encoded `calibration-patches` page
  was decoded with the same measurer and compared to Brother's reference.
  RMS error was 0.5/0.8/0.5/0.7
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
| 17 | native | `Native HBP to BRWxxxxxxxxxxxx.local:9100 (plain, 600x300)` | 64 s |
| 18 | pass-through | `Passing through to ipp://BRWxxxxxxxxxxxx.local:631/ipp/print` | 4 s |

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

The review follow-up interpolates from the common measured black point
below HSV value 0.1. On the rebuilt 119-patch chart, RMS error against
the uncapped reference was 0.58/0.92/0.71/0.67 counts for C/M/Y/K.
The maximum was 6.04 at the ink-limited magenta patch, and 3.44 against
the capped reference. The 72-patch dark chart was within 3.65 counts.

A new native sheet was printed (job 20, 60 s, same PWG) and compared with
job 18. Owner: "much closer I think? still slightly less vivid but okay."
**PASS with caveat**: native is accepted for the Phase 2 criterion; the
printer path is still marginally more vivid. The owner points out the
original Windows driver is available if a later round wants to close that
last gap. The shipped default remains `printer` until the media and
regression checks.

### Jam during the retest

Job 19 (the first native retest) hit a paper jam. The service logged the
job as completed (`job-impressions-completed=1`) and did not resubmit;
after the owner cleared the jam the device reported `state: idle` with
only low-ink warnings. A fresh approved job 20 printed cleanly. No
automatic resubmission occurred, which is the required behaviour when a
submitted job's outcome is unknown; the jammed sheet was discarded.

## Print recovery (2026-12-06)

### Offline recovery tests

- `hbp_job`: a temporary pre-submit outage now retries and delivers one
  stream; a stalled raw write that resumes completes over one connection;
  cancel during the retry wait returns in under 1.2 s (the retry sleep is
  now sliced and checks cancellation). The existing partial-send no-retry,
  cancel-during-send and cancel-while-stalled tests stay.
- `passthru`: a new bare HTTP fake receives the Print-Job body and drops
  the link before replying. The job reports uncertain delivery and tells
  the user to check the printout. Pass-through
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

The review follow-up added two transport regressions. With a print body
accepted and no IPP reply, local cancellation ends the wait, preserves the
uncertain-delivery error, and removes the spool. When the raw connection
stays open after the last write, the bounded close wait reports unconfirmed
delivery and removes the spool. Each test observes only one connection.

### Live paper-out recovery: PASS for job 21

Job 21 was submitted native with the paper tray removed (no sheet moving
when the tray was touched). The service stayed in `processing` and did not
report completion. The tray was reinserted and Start pressed when the LCD
prompted; the job then completed exactly once
(`job-impressions-completed=1`), printed one clean sheet, and the device
returned to `idle` with only low-ink reasons. No automatic resubmission.
The live run covers this job's resume sequence. The raw protocol can hand
off a buffered job before the device prints it, and the close wait
described above cannot establish that paper moved.

### Live jam (observed during the colour retest)

Job 19 jammed; the service logged it completed and did not resubmit. After
the owner cleared the jam the device reported `idle`; the approved job 20
printed cleanly. The jammed sheet was discarded.

### Live mid-send cancel: deferred

The owner deferred the live cancel test for the next session: a truncated
HBP stream can leave the device waiting and may need a power cycle. The
fake tests cover cancel during send, during a stall and during the retry
wait; the live panel behaviour and follow-up job still need a check.

## Scanner and button recovery (2026-12-07)

### Offline recovery tests

The scan core already had the synthetic recovery cases:
`scan_adf_empty_fails` (empty feeder), `scan_stall_times_out` (no data
within the data timeout), `scan_drop_mid_page_keeps_earlier` (connection
lost after one complete page) and `scan_device_status_byte` (an unknown
status byte is reported by value). The CLI test
`test_drop_leaves_no_partial_file` likewise keeps the complete first page
and leaves no partial output. These tests were re-run, not rewritten.

New end-to-end cases against `fake54921.py`:

- `escl-service` / `test_feeder_drop_mid_next_page_keeps_complete_page`:
  the fake sends one complete ADF page, drops mid-next-page, then accepts
  a fresh scan. The queued page is served (200) before the failed job
  ends (500). No page file or `.part` file remains in the spool, the
  status reads `Down` after the drop, and a fresh eSCL job on the same
  service succeeds without a restart; the status is no longer `Down`.
- `escl-service` / `test_feeder_empty` (extended): an empty feeder
  returns 409 `ScannerAdfEmpty` and creates no job. Reloading the fake
  feeder and submitting again returns 201, serves the page, and reports
  `ScannerAdfLoaded` without restarting the service.
- `buttons-service` / `test_adf_drop_mid_next_page_saves_complete_page_only`:
  an EMAIL press over the same drop saves only the complete page, logs
  the failure with `(1 page(s) saved)`, and does not run the per-batch
  post-scan command. The staging directory is left empty. A later FILE
  press scans normally, so the device lock was released.
- `buttons-service` / `test_registrar_recovers_after_no_reply`: the SNMP
  fake starts silent, `/buttons` shows `No reply`, the fake is restarted,
  the page reports `Registered` on the next retry, and a FILE press saves
  one clean scan. The unit test `ignores_reply_with_wrong_request_id`
  already covers the same recovery in the registrar state machine.

The eSCL and registrar unit suites already cover the remaining state
checks: `aborted_after_pages_gives_500` (queued page then aborted job),
`status_probe_busy_and_down` (busy, down and idle/loaded refresh on
recovery), and `status_probe_cached`. No production gap was found, so no
runtime code changed for scanner and button recovery.

`meson test -C build scan scan-cli escl_core escl-service buttons
button_action buttons-service --print-errorlogs`: **7/7 suites passed**
(`scan-cli` 7 s, `escl-service` 37 s, `buttons-service` 130 s).

### Scan jam and cover errors

No device status byte for a scan jam or an opened cover has been observed,
live or in the Phase 3/4 captures. Phase 6 therefore did not invent a
specific code or retry. An unknown byte is surfaced as
`device reported status 0xNN`, an I/O loss as `connection lost` (or the
more specific "the scanner closed the connection"), and a silent device
as a timeout. A scan is never restarted automatically because it may
already have moved paper or emitted a page; the panel must be checked
before retrying. This is recorded in `docs/protocol/scan.md` §7.

### Live checks

- Empty ADF on the current build: **PASS** (2026-12-07).
  `build/brj scan --host BRWxxxxxxxxxxxx.local --source adf --mode gray
  --resolution 300 -o empty.pgm` failed with `document feeder empty: the
  document feeder is empty`, exit 1, and wrote no file. The device stayed
  idle.
- Empty-then-loaded ADF and a panel File scan: **PASS** (2026-12-07).
  With the feeder empty, the direct scan above failed cleanly and wrote
  no file. The owner then loaded one page and pressed Scan → to PC →
  File → `<pc-name>` → Start. The service logged `Button file pressed`, then
  `Button file: 1 page(s) saved`; it wrote one 2480×3536, 300 dpi JPEG
  (`~/Pictures/Scans/file-2026-12-07-165628-1.jpg`). The eSCL
  loaded/empty status transition on reload is covered synthetically by
  `test_feeder_empty`.
- Panel-copy busy case: **deferred**; it needs the owner at the panel.
  The client-specific behaviour recorded in Phase 4 is unchanged:
  Simple Scan waits in `sane_read` and cancels only after its current
  page, while `scanimage`/sane-airscan retries a busy POST until the
  device is free. These observations come from the earlier client tests.
  A panel copy can occupy the hardware independently of the service lock.

## Media checks and usage guide (2026-12-07)

### Phase 1 evidence

- **Four ink markers on the desktop queue: PASS.** Querying the CUPS
  queue that points at the service,
  `ipptool -tv ipp://localhost:631/printers/MFC-J470DW-native
  /usr/share/cups/ipptool/get-printer-attributes.test`, returned
  `marker-colors = #FF00FF,#00FFFF,#FFFF00,#000000`,
  `marker-levels = 44,21,25,13`,
  `marker-names = Magenta Ink,Cyan Ink,Yellow Ink,Black Ink` and
  `marker-types = ink,ink,ink,ink`. That is all four markers, not the
  Phase 1 "marker levels are not reported" state.
- **Ordinary pass-through print:** the Phase 4 CUPS PDF job is the
  recorded evidence: a `lp -d MFC-J470DW-native test.pdf` job completed
  with one impression after the scan finished
  ([eSCL acceptance](escl.md), item 11). No new ordinary pass-through job
  was needed.
- **Pass-through duplex after the Phase 1 duplex correction: FAIL then
  PASS after a fix.** Job 22 (4-page `duplex-4p`, `sides=two-sided-long-edge`,
  `brother-rendering=printer`, 0.3 mm margins) completed with four
  impressions but printed four single-sided sheets. A direct device job
  (device job 1589, `media` + `sides=two-sided-long-edge`) also printed
  single-sided and the device's own `Get-Job-Attributes` reported
  `sides=one-sided`. The IPP request from the service did carry
  `sides=two-sided-long-edge` (verified against a fake IPP), so the cause
  was the PWG raster header: PAPPL's page header carries `Duplex=0`, and
  the device trusts the document header over the IPP attribute.
  `libbrj/passthru.c` now stamps `Duplex` and `Tumble` from the job's
  sides in `brj_passthru_start_page`. The `passthru` tests were made RED
  first by feeding a one-sided header into the two-sided job and asserting
  the saved PWG header, then passed after the fix. Live retries job 23
  and job 24 each printed as **one sheet with page 1 on the front and
  page 2 on the back, both upright** (owner-confirmed). Native duplex
  long/short-edge from Phase 2 remains the native-path evidence.

### Native media streams (offline preparation)

Both charts were prepared and strict-decoded; printing waits for the
media and the owner.

- **4×6 glossy photographic borderless.** `pages.py photo-like --size
  4x6`, 300 dpi PWG, then `brj hbp -o media=na_index-4x6_4x6in -o
  media-type=photographic-glossy -o print-color-mode=color -o
  print-quality=normal -o borderless=true`. Strict summary: 84 passes,
  812 slots per pass, 17 052 rows per plane, `feed_total` 159 320, size
  code 20, media 6, margins `[-12, -95, 12, -95]`, `P [128, 0, 202]`
  (HQ borderless), `US 00010053`, `R 0306`. These match the Phase 2
  `blp-4x6-glossy` / `bl-4x6-glossy` expectations and the model's
  borderless 4×6 layout.
- **DL envelope.** `pages.py cmyk-patches --size DL`, 300 dpi PWG, then
  `brj hbp -o media=iso_dl_110x220mm -o media-type=stationery -o
  print-color-mode=color -o print-quality=normal`. Strict summary: 6
  passes, 840 slots, 1260 rows per plane, `feed_total` 166 720, size code
  10, media 0, thickness 4, margins `[505, 517, 70, 11]`, `P [128, 0,
  209]`, `US 02010051`, `R 0201`. These match the `sz-dl` expectations
  in `hbp.md` §7.1/§7.2 and the model's DL envelope layout.
- **Live print of both charts: deferred.** No glossy 4×6 stock or DL
  envelope was confirmed on hand, and every print needs the owner's
  approval. Edge coverage, finish/feed and envelope orientation/margins
  therefore remain unverified on paper.
- **Pass-through borderless and media mapping: deferred on paper.** The
  mapping itself is guarded by `passthru_media_type_map` (all seven
  media types, including glossy → `photographic-glossy` and
  high-gloss → glossy) and the pass-through request builds zero margins
  for a borderless-capable size, but no live sheet has confirmed that the
  device reaches the edge or prints on the selected stock.

### Scan to E-mail

**Deferred:** this desktop's `mailto` handler is `firefox.desktop`, and
no attachment-capable client (`thunderbird`, `evolution`, `geary`) is
installed. The Phase 5 historical result stands: the browser compose
window opened without the attachment. Re-run when a handler that accepts
`--attach`/`attach=` is available. The other-user 403 remains covered by
`test_buttons_post_forbids_other_user`.

### Documentation

- `docs/usage.md` now states the actual default (`printer`), the
  calibrated native plain-colour scope, per-job native selection, print
  recovery (pre-submit retry, lost response, paper-out, jam, cancel and
  checking for partial output), feeder recovery, the panel check for an
  unknown scan status, partial button batches and the mail attachment
  requirement.
- `docs/protocol/hbp.md` §7.6 records the calibration inputs, fit,
  scope and result; the [printing record](printing.md#phase-6-follow-up-2026-12-0607) links its historical
  results to the Phase 6 verdict without rewriting them.

### Closing checks

- `meson test -C build --print-errorlogs` after the duplex fix at
  `b7e7645`: **31/31 suites passed**, 0 failed (`hbp-encoder` 295 s,
  `service-smoke` 144 s, `buttons-service` 130 s). The same suite passed
  at `faeb725` before the fix.
- The review follow-up also passed **31/31 suites** with 0 failures.
  A loopback printer that withheld its IPP reply received one request,
  and the sender returned an unconfirmed outcome after 30.03 seconds
  with an empty spool.
- `git diff --check`: clean.
- **Default decision: keep `printer`.** The smoke test checks the fresh
  queue's advertised 600 dpi default, default pass-through routing for
  fresh and Phase 1 state, per-job overrides in both directions, and the
  saved native preference after restart. The live text and duplex
  regression and media checks for default promotion remain open. Native
  remains selectable per job and as the saved default.
- **Phase 6 status: awaiting owner review of the deferrals.** The colour
  comparison is accepted, the recovery suites pass, and duplex with the
  fix is live-verified. The remaining live items are the mid-send
  cancel, panel-copy busy, native 4×6/DL prints, pass-through borderless
  and media mapping, and Scan to E-mail. The standby-print check and the
  service's paper-empty and jam reason transitions also lack a live
  record. The loaded-ADF/panel File scan is now PASS (2026-12-07).

### Second review follow-up (2026-12-07)

- Blocked TCP connection tests cover both native HBP and IPP pass-through.
  The original native implementation waited out the test's 2.5-second
  connection deadline. The original pass-through implementation outlasted
  the 30-second test timeout. Both revised paths return on cancellation
  within the tests' 1.2-second limit and remove their spools. The connection
  worker owns only the address and socket and cleans up an abandoned
  attempt when it returns.
- The service publishes the transport result in the queue's
  `job-state-message` when delivery is uncertain. A native cancel during
  transfer warns of possible partial output. A clean native handoff tells
  the client to check the device for physical completion. These messages
  do not change PAPPL's accounting of raster impressions.
- The service smoke test queries `Get-Job-Attributes` after a raw peer
  delays its close. It checks the aborted job's delivery warning, one
  complete HBP stream and an empty spool.
- The calibration measurer rejects a missing page terminator, unsupported
  geometry, invalid sample boxes and empty or invalid patch measurements
  before writing JSON. The fixture measurements and runtime table remain
  the sources used for the accepted plain-colour calibration.
- The clean build passed all 31 Meson suites, including the private HBP
  encoder comparison and the new service smoke checks.

## Matching the printer's own rendering (2026-12-25)

The Phase 6 table copied Brother's Linux filter, which is duller than the
printer's own rendering. This round used the printer itself as the target.
Every sheet was printed with the owner's approval on plain A4, normal quality.

### Method

- `pages.py scan-patches` and `scan-dark` print the 119 + 72 patches with
  registration marks; `inkchart.py` makes a chart of 83 known ink mixtures.
- Sheets were scanned on the glass at 600 dpi, brightness 30, contrast 50, and
  read with `scanread.py`. **300 dpi is not usable:** the scanner's
  one-colour-at-a-time lines beat with the print's rows and gave even
  black-only patches a colour cast of up to 11 (a*/b*); at 600 dpi it was 3.5.
- The scanner is not a colorimeter and it clips bare paper to white. It is
  used only to compare sheets made with the same inks and paper.
- `fit_scan.py` models ink to scanned colour and solves for the table.

### Results

ΔE is CIEDE2000 between native and the printer's rendering, over all 191
patches unless noted. Colour intensity is mean chroma over the 119 patches.

| Print | Ink limit C/M/Y | Mean ΔE | 95 % | Max | Colour intensity |
|---|---|---|---|---|---|
| Printer against itself (119 patches) | – | 1.0 | 2.8 | 3.9 | equal |
| Table of 2026-12-06 | 0.57–0.59 | 4.8 | 7.3 | 12.9 | −14.5 % |
| Fit 1 | 0.57–0.59 | 2.8 | 5.7 | 7.0 | −5.8 % |
| Fit 2 | 0.75 | 1.2 | 2.4 | 4.2 | −2.1 % |
| **Shipped table, predicted, not printed as patches** | 0.70 | 0.5 | 2.0 | 2.9 | −1.1 % |

Predictions run better than prints: fit 2 was predicted at a mean of 0.3.

- The old table's 1.18 contrast expansion turned very light colours (such as
  `#F2FFFF` and `#FFF2F2`) into bare paper. They print again, without black.
- **Ink limit.** Solid C, M and Y matched the printer at 0.72–0.75. Small
  patches at 0.75 did not ripple or smear. On large solid blocks the owner saw
  slightly more ripple and perhaps more smudging than on the printer's own
  print; once dry the ripple was the same. Amplified scans showed no drag
  marks on either. 0.70 was chosen as the margin.

### Blind comparison

One sheet, native and the printer's rendering on separate halves in an order
hidden from the owner: a flower photo, a dark game picture, two fades and two
lines of text, with the shipped table (0.70). Owner: flower photo undecided,
fades "quite similar", text "almost the same", white lines not noticed; the
dark picture and, tentatively, the overall choice went to the printer's half.
**PASS with caveat:** close to parity, with dark pictures slightly behind.
The native half was rescaled to 97.4 % to match the printer's page shrink,
which may soften its text a little.

### Still open

- **White lines.** Native shows fine white lines, mostly in cyan. They fall on
  the same nozzle rows in different passes (about 117, 120, 137 and 163), so a
  few nozzles fire weakly or off line although the nozzle check is clean. The
  printer's rendering hides them better: row-to-row variation in solid cyan
  was 5.7 against 22.6. Hiding them is halftoning work, not colour.
- Black was at 7–8 % and cyan reported 15–39 % during the round. Recheck a few
  patches after a head cleaning or a new cartridge.
- Photo and inkjet media, monochrome and heavyweight paper were not measured.
