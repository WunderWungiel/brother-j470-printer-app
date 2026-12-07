# Phase 6 handoff — 2026-12-07

The [Phase 6 acceptance record](../acceptance/phase6.md) has the live results
and remaining checks. The [implementation plan](plans/2026-12-06-phase6-polish.md)
defines the acceptance criteria. Its checkboxes reflect the original plan.

## Verified

- The owner accepted native A4 plain colour in the matched comparison
  (job 20), with slightly less vivid output than the printer's rendering.
  The measured table applies to plain colour. HQ and plain mono retain
  their Phase 2 conversion paths.
- Native paper-out recovery passed on job 21. Jammed job 19 was followed
  by one clean, separately submitted job. Both print paths stop holding
  the shared device lock when the job is canceled during connection setup.
  The local queue reports uncertain delivery and possible partial output
  in the IPP job message. A successful native handoff still leaves
  physical completion to the printer.
- Pass-through duplex passed on hardware after the PWG header fix. The
  desktop queue reported all four ink markers. The smoke test covers
  per-job rendering overrides in both directions and checks that a saved
  default survives a restart.
- The scanner and button recovery suites cover a drop after a complete
  ADF page, spool and lock cleanup, reloaded feeder recovery, and a
  registrar that starts replying again. The live empty-ADF check and
  subsequent panel File scan passed.

## Open hardware checks

1. Print from standby. Observe the queue's paper-empty and jam reasons
   through recovery. Cancel during a native raw send and verify a separately
   approved follow-up print, following the acceptance record.
2. Print the native 4×6 glossy borderless and DL envelope charts. Confirm
   pass-through edge coverage and media selection on the intended stock.
   The native streams were strict-decoded offline.
3. Check scanner contention during a panel copy and repeat Scan to E-mail
   with an attachment-capable desktop handler.
4. Keep `printer` as the shipped default. Native promotion needs the live
   text and duplex regressions and media evidence identified in the plan.

The owner reviews these hardware deferrals before closing Phase 6. The
acceptance record includes the original exit-chart SHA and regeneration
steps.
