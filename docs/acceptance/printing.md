# Printing acceptance (native HBP)

Live results from the Phase 2 native-printing work (2026-11-28), with the
Phase 6 follow-up at the end. Open checks are listed in the
[acceptance index](README.md#outstanding-hardware-checks).

Device: MFC-J470DW at `BRWxxxxxxxxxxxx.local`. Service installed with
`meson install -C build` (prefix `~/.local`), `systemctl --user restart
brother-j470`. Every job was approved by the owner before it was sent.
Before each job the stream was produced with `brj hbp`, checked with
`hbpdump.py --strict`, and its `--summary` compared with the nearest
Brother capture.

## Step 1 — read-only IPP check (2026-11-28): PASS

`ipptool` Get-Printer-Attributes on `ipp://localhost:8631/ipp/print/MFC-J470DW`:
`printer-resolution-supported` 300dpi,600dpi; `print-quality-supported`
draft,normal,high (3,4,5); 7 `media-type-supported`;
`brother-quality-supported` standard,photographic;
`brother-ink-save-supported` off,on; `brother-rendering-supported`
native,printer (default native at the time; Step 5 later changed the
shipped default to `printer`). `printer-resolution-default` reads
300dpi: the owner's Phase 1 `state.conf` keeps its saved default.

## Step 2 — A4 plain `cmyk-patches`: PASS (third attempt)

| attempt | build | result |
|---|---|---|
| 1 | first native build (`1110725`) | Printed. Dashed cyan streaks from the bottom of the cyan patch across the gap into the magenta patch. |
| 2 | + ink limits (`e800432`) | Same streaks in the same place, plus a magenta line along the top of the yellow patch. |
| 3 | + Brother-exact row encoding (`fdae07b`) | Owner: "it's good now". |

- **Attempt 1 diagnosis (partly wrong).** Our v1 pipeline put down
  1.6–1.8× Brother's ink on plain paper and 4–5× on HQ media. I blamed the
  streaks on the head rubbing cockled paper and added per-media ink limits
  measured from the captures (`hbp.md` §7.6). The limits stay: they match
  Brother's levels.
- **Attempt 2 showed the real cause.** The defect was identical with 40 %
  less ink, so it was not mechanical. Our encoder ended each row at its
  last inked byte; Brother always writes rows to the full width. The
  device does not pad a short row. It reads the missing tail from the
  bytes that follow, which printed garbage to the right of each short row
  (`hbp.md` §4.3). The encoder now reproduces every captured Brother row
  byte for byte, and `hbpdump.py --strict` rejects short rows.

## Step 3 — feature jobs

| job | nearest capture | pre-print check | owner's verdict |
|---|---|---|---|
| 1. 600 dpi `text-10pt`, mono (A4 plain) | `mono-text` | strict PASS; header + geometry identical | PASS: "looks good" (lines 000–055 complete, even black, no band breaks) |
| 2. draft `cmyk-patches` (A4 plain) | `base` | strict PASS; header + geometry identical | PASS: "looks good, just lighter, like less ink" (ink ×0.8). Magenta reads slightly salmon (yellow component, as Brother); faint horizontal texture in the black patch. |
| 3. high (unidirectional) `cmyk-patches` (A4 plain) | `bidir-off` | strict PASS; header + geometry identical | PASS: "it's good i think" |
| 4. glossy, photographic, 4×6 borderless `photo-like` | `blp-4x6-glossy` / `bl-4x6-glossy` | strict PASS; header identical; every Brother pass on our grid, first/last pass identical | DEFERRED: no glossy paper on hand |
| 4b. HQ substitute: `cmyk-patches`, media type inkjet, on A4 **plain** (1200×2400, bordered) | `md-inkjet-normal` | strict PASS; header + geometry identical; same 54 pass positions | PASS: "looks really good … very sharp and colorful", slower as expected for HQ. HQ borderless still untested (job 4). |
| 5a. duplex long edge `duplex-4p` (2 A4 plain sheets) | `duplex-long` | strict PASS; header + geometry identical, 4 pages | PASS: pages in order, arrows upright on both sides, no smudging |
| 5b. duplex short edge `duplex-4p` (2 A4 plain sheets) | `duplex-short` | strict PASS; header + geometry identical, 4 pages | PASS: pages in order, arrows upright after a short-edge flip, no smudging |
| 6. ink-save `cmyk-patches` (A4 plain) | `base` | strict PASS; header + geometry identical | PASS: "i think it's good" (ink ×0.7) |
| 7. DL envelope `cmyk-patches` | `sz-dl` | strict PASS; header + geometry identical | DEFERRED: no DL envelope on hand |

Deferred jobs (4 and 7) need paper the owner did not have. Run them when
glossy 4×6 and DL envelopes are on hand. Their streams are prepared and
checked; HQ mode itself passed on plain paper (4b).

## Step 4 — exit criterion: native WORSE

The design's exit criterion: side-by-side prints of the same chart, native
HBP against pass-through at 300 dpi normal quality; native must not look
worse.

Chart: `pages.py exit-chart` (photo-like gradients on the top 60 %, the
21-step grey ramp below), A4 plain, 300 dpi, normal quality, the same PWG
raster twice. Job 15 went native (`Native HBP to …:9100`); job 16 went with
`brother-rendering=printer` (`Passing through to ipp://…:631/ipp/print`).

Owner, comparing them side by side: native "looks much worse".

- **Colour is badly desaturated.** The orange-to-blue gradient prints as
  greyish mauve and the green sphere is pale. The printer's rendering
  shows saturated orange, blue and green.
- **The grey ramp is fine in both.** It is neutral and all 21 steps are
  distinguishable.
- Cause: colour pipeline v1 is a naive sRGB → CMYK with 100 % GCR. Under
  the measured ink limits (§7.6: colour planes capped at about 0.57, K at
  0.94), mid-tone colours get too little colour ink and too much K. Brother
  uses real colour tables. This is Phase 6 calibration work: per-plane tone
  curves, less GCR in saturated colours, and a gamut map.

## Step 5 — default switched to `printer`

Per the design's anti-goal (HBP output must not look worse than
pass-through at equal settings; ship pass-through until it is fixed), `brother-rendering` now defaults to
`printer` (`src/driver.c`). Native stays one switch away: the web UI's
"Printing Defaults", or `brother-rendering=native` per job. It printed
correctly for text, draft, high, HQ, duplex and ink-save above. With the
default at `printer`, those features (600 dpi, draft ink scaling, ink-save,
the extra media types) apply only when native is selected. A Phase 1 install
keeps printing exactly as before. Switch the default back to `native` once
Phase 6 calibration passes this same exit check.

## Open items after the branch review (2026-11-28)

Not yet checked on the real printer. Each needs the owner's permission:

- **Cancel mid-send (native).** A cancel cuts the 9100 stream at a 64 KiB
  boundary, possibly inside a page, with no epilogue. Unknown whether the
  J470DW ejects the page, waits showing "data remaining", or reads the next
  job's bytes as the rest of this one. Test: one large native job,
  cancelled partway, then one normal job right after it. If it misbehaves,
  stop at the next page boundary and send the epilogue instead.
- **Pass-through changes from the review:** borderless now goes to the
  printer's IPP as zero margins (A4, Letter, A6, 4×6, 5×7, 5×8, Photo L),
  and media types are mapped to stationery, stationery-inkjet or
  photographic-glossy. The device advertises both, but neither has been
  printed.
- **Paper-out during a native job:** the service now waits up to 30 minutes
  for the device to resume reading. Not yet seen live.
- Deferred jobs 4 and 7 above.

## Phase 6 follow-up (2026-12-06/07)

This section updates the Phase 2 results without changing them.

- **Colour exit criterion (Step 4): now PASS with caveat.** Phase 6 measured
  Brother's own filter output and replaced the naive sRGB→CMYK conversion
  with a measured plain-colour table for `stationery`, plus a 1.18
  contrast pre-compensation. Job 17 (native) failed against job 18
  (printer): "printer is more vivid with better detail". After the
  pre-compensation, job 20 (native) was accepted: "much closer I think?
  still slightly less vivid but okay." Native is accepted for the Phase 2
  criterion; the `printer` path remains marginally more vivid. Details and
  measurements: [native colour calibration](recovery-and-calibration.md#native-colour-calibration-2026-12-06).
- **Default.** Still `printer`. The promotion check was deferred to the
  Phase 6 media checks; the media checks and default-job regression have
  not closed.
- **Paper-out and jam recovery.** Live paper-out passed in Phase 6 job 21
  (held, resumed once, one impression). Job 19 jammed; the service logged
  it completed and did not resubmit, and job 20 printed cleanly after the
  jam was cleared. This closes the basic recovery observations from the
  Phase 2 review; the live mid-send cancel remains deferred.
- **Deferred media jobs 4 and 7.** Still deferred for supplies. Phase 6
  prepared and strictly decoded the 4×6 glossy borderless and DL envelope
  streams; see [native media streams](recovery-and-calibration.md#native-media-streams-offline-preparation).
- **Pass-through duplex: PASS after a fix.** Job 22 exposed that the
  device trusts the PWG raster header's `Duplex` field over the IPP
  `sides` attribute, so pass-through duplex printed single-sided. Phase 6
  now stamps `Duplex`/`Tumble` from the job's sides; retries job 23/24
  printed one sheet, pages 1/2 upright. See
  [media checks](recovery-and-calibration.md#media-checks-and-usage-guide-2026-12-07).
- **Pass-through borderless and media mapping.** Still not printed on
  paper; the attributes are sent as described above. See
  [media checks](recovery-and-calibration.md#media-checks-and-usage-guide-2026-12-07).
