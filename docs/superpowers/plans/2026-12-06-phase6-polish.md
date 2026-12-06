# Phase 6 Polish Implementation Plan

**Goal** — Calibrate native HBP colour, verify recovery from common print and scan failures, and bring the usage guide and live acceptance records up to date.

**Architecture** — Keep the PAPPL service, PWG pass-through, HBP pipeline, eSCL endpoint, and panel-button listener. Calibrate at the existing sRGB-to-CMYK conversion point. Exercise recovery at the existing transport and service boundaries with fake devices, then verify device-dependent behaviour on the J470DW.

**Tech stack** — C17, Meson, PAPPL, libcups, Python 3, Ghostscript, and the optional offline Brother filter rig.

**Spec** — [Printer app design §§5, 7.2 and 8](../specs/2026-11-27-mfc-j470dw-printer-app-design.md) and [Phase 4 eSCL design](../specs/2026-12-05-phase4-escl-design.md).

## Phase 1–5 status at the start of Phase 6

| Phase | Result | Remaining evidence |
|---|---|---|
| 1 — Skeleton service | Implemented. The service smoke test covers saved Phase 1 state and IPP pass-through. Phase 4 records a successful live CUPS pass-through job. | The original plan's checkboxes are still open and there is no dedicated Phase 1 acceptance log. Confirm desktop ink display and corrected pass-through duplex if no prior result can be recovered. [Phase 0–1 plan](2026-11-27-phase0-1-recon-and-skeleton.md) · [Phase 4 acceptance](../../acceptance/phase4.md) |
| 2 — Native HBP | Implemented and live-tested on plain paper. Native failed the 300 dpi normal colour comparison. The shipped default is `printer`. | Repeat the colour comparison. Live checks remain for native glossy borderless, DL envelopes, mid-send cancellation and paper-out recovery, and for pass-through borderless and media mapping. [Phase 2 acceptance](../../acceptance/phase2.md) |
| 3 — Scan core | All 11 checks recorded as passing. | The busy check used a second network scan. A panel copy remains unchecked. Feeder output includes 2–5 mm of white rows supplied by the device. [Phase 3 acceptance](../../acceptance/phase3.md) |
| 4 — eSCL | All 12 checks recorded as passing, including direct eSCL for line art and mid-page cancellation. | sane-airscan did not expose line art on the test machine. Simple Scan waited for its current page before issuing cancel. Keep those client behaviours visible in the usage guide. [Phase 4 acceptance](../../acceptance/phase4.md) |
| 5 — Scan buttons | Registration, saved scans, OCR, settings, and owner login passed live. | E-mail saved the scan and launched a compose window, but this desktop's browser handler dropped the attachment. The other-user 403 and listener-side busy outcomes have automated coverage. The staging and bind-error fixes landed after the live run. [Phase 5 acceptance](../../acceptance/phase5.md) |

Use the implementation, tests, and live results as the status record. Historical plan checkboxes were updated unevenly.

## Constraints and review focus

- Target the owner's Arch Linux machine and one MFC-J470DW over Wi-Fi/LAN. Keep the existing systemd user service and build from source.
- Keep Brother binaries, LUTs, and captures out of runtime. Store private capture and calibration inputs under `fixtures/private/`. Record how any project-owned coefficients were measured or fitted.
- Get the owner's approval before each live print job. The owner operates the panel and loads the media. Use synthetic fault tests for jams and network drops first. Record live faults if they occur during an approved check.
- Preserve existing `brj-ipp://` queues, saved preferences, per-job rendering selection, and the IPP fallback. Avoid automatic resubmission once a print might have started.
- Review near-neutral colour transitions, HQ composite black, lost acknowledgements after submission, partial scans after one complete page, and job/lock cleanup after cancel. Tasks 2–4 own the corresponding tests.

### Task 1 — Establish the baseline and prepare the comparison

**Files and entry points** — `tools/rig/print/pages.py`, `tools/rig/print/run-filter.sh`, `tools/hbpdump.py`, `brj hbp`, and a new `docs/acceptance/phase6.md` for results.

- [ ] Run `meson test -C build --print-errorlogs` on a host with loopback sockets and PAM available. Inspect the logs for optional skips, especially the private capture comparison and the sane-airscan client check. Record the revision and any actual baseline failures.
- [ ] Generate the existing A4 `exit-chart` and encode it offline. Save the PWG file and its SHA-256 for all calibration comparisons. Run from the repository root with the usual `build` directory.

  ```sh
  work=$(mktemp -d)
  python3 tools/rig/print/pages.py exit-chart "$work/exit-chart.ps"
  gs -q -dSAFER -dBATCH -dNOPAUSE -sDEVICE=pwgraster -r300 \
    -dcupsColorSpace=19 -dcupsBitsPerColor=8 \
    -sOutputFile="$work/exit-chart.pwg" "$work/exit-chart.ps"
  sha256sum "$work/exit-chart.pwg"
  build/brj hbp "$work/exit-chart.pwg" "$work/exit-before.hbp" \
    -o media=iso_a4_210x297mm -o media-type=stationery \
    -o print-color-mode=color -o print-quality=normal
  python3 tools/hbpdump.py --strict --summary "$work/exit-before.hbp"
  ```

- [ ] Add a `calibration-patches` page to `pages.py` with labelled sRGB values, neutral steps, and hue sweeps through primary and secondary colours at several lightness and saturation levels. Use existing `rgb-ramp` and `grey-ramp` to cross-check samples. Keep `exit-chart` as the comparison after fitting.
- [ ] For an offline reference, run `tools/rig/print/run-filter.sh` with the plain baseline options from `capture-matrix.sh`. Use `hbpdump.parse(..., keep_rows=True)` and the existing row decoder to sample patch interiors. Map slots to page coordinates using the pass and nozzle layout in `docs/protocol/hbp.md` so blank nozzles, crop offsets, and repeated HQ passes do not bias averages. Sanity-check the calculation against the solid patches in §7.6. Store measurements by media, RGB and plane. A controlled photo or visual assessment of approved reference prints can guide fitting when decoded data is unavailable.

### Task 2 — Calibrate native colour and retest the Phase 2 criterion

**Files and interface** — `libbrj/color.c`, `libbrj/color.h`, `tests/test_color.c`, `tests/tools/test_hbp_encoder.py`, and `docs/protocol/hbp.md`. Keep `brj_color_rgb_to_cmyk(const brj_hbp_settings_t *s, uint8_t r, uint8_t g, uint8_t b, uint8_t out[4])` as the shared conversion for the CLI and service.

- [ ] Add colour tests for a measured set of chromatic patches and near-neutral neighbours, zero ink on white, a monotonic neutral ramp, and unaffected plain mono and HQ composite black. Pin the fitted patch values with a one-count rounding tolerance and use a representative RGB grid to check the model's per-plane and total caps, allowing final 8-bit rounding. Test draft and ink-save on the same input pixel. A chromatic mid-tone regression should fail against the Phase 2 conversion.
- [ ] Start with `stationery` colour. Fit monotonic per-plane tone curves and reduce grey component replacement as saturation rises. Preserve the existing neutral response as the starting point. Use a smooth transition around neutral. Apply the existing per-media ink limits and quality/ink-save scaling after conversion. Add a hue-dependent correction only if repeatable patch or chart results justify it. Apply the same process to any additional media enabled by default and record the coverage by media and quality.
- [ ] Run `meson test -C build color halftone hbp_settings hbp_writer hbp_job hbp-encoder --print-errorlogs`. Keep the capture suite's solid ink level and geometry checks. Regenerate the offline chart with the candidate build and check both streams with `hbpdump.py --strict --summary`. Verify layout, plane order, feed extent, and row widths. Ink coverage can change which passes contain ink.
- [ ] With approval for each job, use the same PWG file for both jobs. Use a local `ipptool` `Print-Job` test with the job attributes below. Run it once per approval with `-f "$work/exit-chart.pwg" -d rendering=native` or `-d rendering=printer` against the service's printer URI. Confirm the paths in the job log. Ask the owner to compare gradient smoothness, hue and saturation, all 21 grey steps, and any banding or smearing once dry. Record verdict, settings, media and revision. Iterate if native still looks worse.

  ```text
  {
    OPERATION Print-Job
    GROUP operation-attributes-tag
    ATTR charset attributes-charset utf-8
    ATTR language attributes-natural-language en
    ATTR uri printer-uri $uri
    ATTR mimeMediaType document-format image/pwg-raster
    GROUP job-attributes-tag
    ATTR collection media-col {
      MEMBER collection media-size {
        MEMBER integer x-dimension 21000
        MEMBER integer y-dimension 29700
      }
      MEMBER keyword media-type stationery
      MEMBER integer media-top-margin 300
      MEMBER integer media-bottom-margin 300
      MEMBER integer media-left-margin 300
      MEMBER integer media-right-margin 300
    }
    ATTR resolution printer-resolution 300dpi
    ATTR enum print-quality 4
    ATTR keyword print-color-mode color
    ATTR keyword sides one-sided
    ATTR keyword brother-ink-save off
    ATTR keyword brother-rendering $rendering
    FILE $filename
    STATUS successful-ok
  }
  ```
- [ ] Run an approved text and duplex regression and the media checks in Task 5 before promoting the default. Change the shipped default in `src/driver.c` only after the owner accepts the matched pair and the affected default jobs pass their checks, including the fresh queue's advertised resolution. Update `tests/integration/service-smoke.sh` to assert both transport selections and default routing for fresh state and the Phase 1 fixture. Verify that an explicitly saved rendering preference survives restart. If the evidence covers only a subset of modes, retain `printer` as the global default and record where native passed.

### Task 3 — Verify print recovery and improve job errors

**Files and interfaces** — `libbrj/hbp_job.c`, `libbrj/net.c`, `libbrj/passthru.{c,h}`, `src/driver.c`, `tests/test_hbp_job.c`, `tests/test_passthru.c`, and `tests/integration/service-smoke.sh`. Keep the job-finish APIs responsible for spool cleanup and `rendjob` responsible for releasing the shared device lock.

- [ ] Extend the existing fake receivers with a temporary pre-submit outage, a stalled raw write that resumes, and an IPP response lost after receipt of the body. Assert successful recovery from a temporary outage, one stream or document after submission starts, and an empty spool after failure. Keep the existing raw partial-write and cancel tests. Add a pass-through retry-wait cancel test if cancellation currently waits through the retry delay.
- [ ] Bound connect, I/O and retry waits and check local cancellation in the paths demonstrated by the tests. Keep native retry on failed connection and pass-through retry on known refusal. Report possible partial output when a submitted job's outcome is unknown. Use existing IPP polling for observed paper-empty and jam reasons, and verify those reasons clear after recovery.
- [ ] With the owner, check a job from standby and paper-out recovery on the native path. Capture whether data is still queued in the device and whether it resumes exactly once after paper is loaded. Also cancel a native job during a confirmed raw send and, once the device settles, submit a separately approved follow-up. Record what the panel did and whether the follow-up printed correctly. If a truncated stream leaves the device waiting, investigate cancellation at a valid page or sheet boundary with the existing HBP epilogue, and test that stream with the fake before repeating live.
- [ ] Run `meson test -C build net status hbp_job passthru service-smoke --print-errorlogs`. At the service boundary verify that a scan can start after a print failure and a fresh print succeeds after connectivity returns. Record the actual commands and observed recovery, including any device-dependent limitation.

### Task 4 — Verify scanner and button recovery

**Files and interfaces** — `libbrj/scan.c`, `src/escl.c`, `src/buttons.c`, `src/button_action.c`, `tests/test_scan.c`, and `tests/integration/{fake54921,test_escl,test_buttons}.py`. Preserve the existing scan result contract, eSCL job and feeder statuses, and the saved-page action interface.

- [ ] Reuse the scan core tests for empty ADF, stall, disconnect after a completed page, and a device status byte. Add a synthetic integration case that sends one complete ADF page, drops mid-next-page, and then accepts a fresh scan. Check that CLI and panel outputs retain only complete pages, the panel post-scan hook does not run for the failed batch, and eSCL serves a queued complete page before ending the failed job. Check that no partial spool remains, the lock releases, and offline/busy/feeder state refreshes on recovery.
- [ ] Add a registrar recovery case with a device that stops replying and then replies again. Check `/buttons` reports registration again and a fresh press saves one clean scan. For an empty ADF, check that eSCL returns its existing feeder-empty response, creates no job, and accepts a new job after reloading without restarting the service.
- [ ] Fix gaps shown by those tests. Use an observed device code to label a jam specifically. If the device only supplies a generic failure or timeout, surface that result and document the panel check. Never restart a scan that may have moved paper or emitted a page.
- [ ] Run `meson test -C build scan scan-cli escl_core escl-service buttons button_action buttons-service --print-errorlogs`. Repeat live empty-then-loaded ADF and a panel File scan on the current build. Recheck the panel-copy busy case only with the owner and record client-specific cancellation and output behaviour in the acceptance log.

### Task 5 — Close the media checks and update the usage guide

**Files** — `docs/acceptance/phase6.md`, `docs/acceptance/phase2.md`, `docs/usage.md`, and `docs/protocol/hbp.md`.

- [ ] With the appropriate supplies and the owner's approval per job, prepare and strictly decode the native 4×6 glossy photographic borderless chart and DL envelope chart before printing. Verify photo edge coverage, finish and feed, and envelope orientation, margins and feed. For pass-through, verify that a supported borderless job reaches the edge and the mapped media type reaches the device and prints on the selected stock. Record any cases deferred for supplies.
- [ ] Close the remaining Phase 1 evidence gaps. Check that the normal desktop queue shows all four ink markers. Use the existing Phase 4 CUPS PDF result as the ordinary pass-through print evidence. If there is no recorded live result after the Phase 1 duplex correction, submit an approved pass-through duplex job and verify both sides are upright for the selected binding.
- [ ] If an attachment-capable desktop mail handler is available, repeat Scan to E-mail and verify the compose window contains the saved scan. Keep the historical browser-handler result in the Phase 5 record. Keep the other-user 403 as an automated verification unless a second local account is available for a live check.
- [ ] Update the usage guide with the actual rendering default, validated calibration modes, per-job overrides, offline and paper-out recovery, checking for partial output before resubmitting, ADF recovery, Simple Scan cancellation behaviour, and mail attachment requirements. Record calibration inputs, fitted scope and results in the protocol and acceptance docs. Link from the Phase 2 record to the new verdicts while preserving its historical results.
- [ ] Run `meson test -C build --print-errorlogs` and `git diff --check`. In `docs/acceptance/phase6.md`, record each live check as passed, failed, or deferred with the reason, revision, effective settings, and observed result. Phase 6 closes when the owner accepts the colour comparison, recovery tests pass, and the owner has reviewed any remaining live deferrals. Keep the default on `printer` until Task 2's promotion checks pass.
