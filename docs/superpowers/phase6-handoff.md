# Phase 6 handoff — 2026-12-06 evening

Plan: `docs/superpowers/plans/2026-12-06-phase6-polish.md`
Ledger: `.superpowers/sdd/2026-12-06-phase6-polish/progress.md` (gitignored,
still present)
Branch: `main`, work in place. Resume with the executing-plans flow:
read the plan, the ledger, then `task-start` for the next open task.

## Done

- **Task 1** — baseline and calibration preparation: committed as
  `d02bc7c`. `calibration-patches` (119 patches), `calibration-dark` (72),
  `measure.py`, fixed exit-chart SHA
  `2963cbf2034590be720bbafece97dc3b4095ce9403bfe8c4dc8f5f3b3e04327b`.
- **Task 2** — plain-colour calibration: committed as `e5544ae`,
  `b206350`, `83244e2`. Measured HSV table generated from
  `docs/calibration/phase6-stationery*.json`, with a 1.18 per-channel
  contrast pre-compensation measured through Brother's filter. Native was
  retested (job 20) and the owner accepted it: "much closer … still
  slightly less vivid but okay." The shipped default stays `printer`.
- **Task 3 (partly)** — offline recovery tests are in and green. Live
  paper-out passed (job 21: held, resumed once, one impression). The real
  jam (job 19) and clean reprint (job 20) are recorded. The live
  mid-send cancel test is deferred (owner choice) because a truncated
  stream can leave the device waiting.

## Open work

1. **Live mid-send cancel + follow-up** (Task 3, deferred). Procedure
   sketched in `docs/acceptance/phase6.md`: submit a multi-page native
   job, cancel it during the raw send, wait for the device to settle,
   record what the panel does, then print an approved follow-up. If the
   truncated stream leaves the device waiting, investigate cancelling at
   a valid page/sheet boundary with the HBP epilogue and test that stream
   with `fake9100.py` before repeating live.
2. **Task 4** — scanner and button recovery: ADF page then mid-next-page
   drop, partial spool/lock cleanup, eSCL queued complete page, registrar
   recovery, empty-ADF eSCL response; run `scan scan-cli escl_core
   escl-service buttons button_action buttons-service`; repeat live
   empty-then-loaded ADF and a panel File scan.
3. **Task 5** — close media checks (native 4×6 glossy borderless and DL
   envelope, pass-through borderless/media mapping), Phase 1 evidence
   (four ink markers, pass-through duplex), repeat Scan to E-mail if an
   attachment-capable handler exists, update `docs/usage.md`, then run the
   full `meson test -C build --print-errorlogs` and `git diff --check`.
4. **Default decision** — keep `printer` until Task 5's media and
   regression checks pass; Task 2's promotion checks were explicitly
   deferred there (see the ledger's pre-flight ruling).

## Environment at handoff

- The systemd user service is installed from this build and active; the
  device is idle. Ink: BK 13 % (low), C 19 %, M 42 %, Y 24 %.
- A4 plain paper is in the tray. CUPS queue: `MFC-J470DW`, service URI
  `ipp://localhost:8631/ipp/print/MFC-J470DW`.
- The fixed exit-chart PWG lives in the gitignored workspace under
  `.superpowers/sdd/2026-12-06-phase6-polish/calibration/`; regenerate it
  with the command in `docs/acceptance/phase6.md` if the workspace is
  cleaned.

## Decisions to remember

- Native is accepted but still marginally less vivid than pass-through;
  the original Windows driver is available if a later round wants to
  close that gap.
- Colour table: measured, not Brother data; RGB magenta is clipped at the
  M 0.572 media limit (about 6/255 low).
- HQ and plain mono keep the Phase 2 path; only plain colour uses the
  calibrated table.
- Never resubmit a job that may have started. Paper-out/jam waits are
  bounded by the 30-minute native I/O timeout and the cancel callback.

## Commands

```sh
meson test -C build --print-errorlogs          # full suite
meson test -C build net status hbp_job passthru service-smoke
meson install -C build && systemctl --user restart brother-j470
ipptool -T 180 -tv -f "$work/exit-chart.pwg" \
  -d uri=ipp://localhost:8631/ipp/print/MFC-J470DW \
  -d rendering=native -d filename="$work/exit-chart.pwg" \
  .superpowers/sdd/2026-12-06-phase6-polish/exit-chart.test
build/brj status --host BRW2C337A54A224.local
```
