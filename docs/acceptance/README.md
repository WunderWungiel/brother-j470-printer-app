# Live acceptance records

Results of checks run on the real MFC-J470DW. Automated tests use fakes and
replays; these records hold what only the device can show. Every print was
approved by the owner before it was sent; scans and read-only queries need
no approval, but the owner loads paper and presses panel buttons.

| Record | Covers | Dates |
|---|---|---|
| [Printing](printing.md) | Native HBP features (resolution, quality, media, duplex, ink-save), the native-vs-printer exit comparison and the shipped `printer` default | 2026-11-28, follow-up 2026-12-06/07 |
| [Scan core](scan-core.md) | `brj scan` over TCP 54921: flatbed and feeder, modes, resolutions, scan area, cancel, busy | 2026-12-05 |
| [eSCL](escl.md) | Simple Scan and `scanimage` through sane-airscan, discovery, cancel, contention with printing and other scans | 2026-12-06 |
| [Panel buttons](panel-buttons.md) | SNMP registration and the File, Image, OCR and E-mail buttons, `/buttons` login, sleep and restart | 2026-12-06 |
| [Recovery and calibration](recovery-and-calibration.md) | Native colour calibration (chart hashes and regeneration steps), paper-out and jam recovery, scanner and button recovery, pass-through duplex fix, native media streams | 2026-12-06/07 |

Device hostnames appear as `BRWxxxxxxxxxxxx.local`, the PC's LCD name as
`<pc-name>`. The design behind these checks is in
[architecture](../architecture.md); what is and is not supported is in
[compatibility](../compatibility.md).

See also the [Windows parity checks](windows-parity.md) for the current branch’s offline print and scan results and the pending physical checks.

## Outstanding hardware checks

These were open at the review follow-up's audited revision (`c249153`) and
are still open. Each needs the owner: get explicit approval for every
physical print, and confirm the device and media are ready first. When one
is run, record in the matching record above:

- the tested revision (`git rev-parse --short HEAD`) and how the service was
  installed;
- the effective settings (queue, `brother-rendering`, media, size, quality,
  sides);
- the command or client used;
- the expected behaviour and the observed result;
- for a check still deferred, the reason.

| Check | Evidence to collect | Last state |
|---|---|---|
| Standby printing and status transitions | Print one approved job from standby. Record the desktop CUPS/PAPPL paper-empty and jam reasons while the device reports them and whether they clear after recovery. | Not run. Paper-out resume-once (job 21) and the jam follow-up (jobs 19/20) passed and stay as historical evidence ([print recovery](recovery-and-calibration.md#print-recovery-2026-12-06)). |
| Native cancel during raw transmission | With an approved job, establish that raw data has started, cancel, and observe the panel and any partial sheet. Submit one separately approved follow-up after the device settles. Record whether the queue warned about partial or uncertain output and whether the follow-up printed once. If framing recovery is needed, start a protocol investigation with a fake before another hardware job. | Deferred by the owner: a truncated HBP stream may leave the device waiting and need a power cycle. Fakes cover cancel during send, stall and retry wait. |
| Native 4×6 glossy borderless and DL envelope | Print the chart recipes from [native media streams](recovery-and-calibration.md#native-media-streams-offline-preparation). Check photo edge coverage, feed and finish, and envelope orientation, clipping, margins and feed on real stock. | Deferred for supplies. Both streams strict-decode with the expected headers. |
| Pass-through borderless and media selection | Check edge coverage and the physical media selection on supported stock. Keep the existing option mapping and zero-margin IPP evidence. | Deferred for supplies. `passthru_media_type_map` and the zero-margin request are tested. |
| Scanner contention during a panel copy | Observe scanner status and retry behaviour while a separately coordinated panel copy occupies the device. | Not run. Another scan, print/scan serialization and synthetic contention are covered ([eSCL](escl.md) items 10–11, [scan core](scan-core.md) item 11). |
| Panel E-mail attachments | Use a desktop handler that accepts attachments. Confirm the saved file and the actual attachment in compose. | Deferred: the only `mailto` handler is a browser, which drops `attach=` ([panel buttons](panel-buttons.md) item 5). |
| Windows scan profiles | With approval for each session and a test sheet, work through the [list of scanner checks](windows-parity.md#to-check-on-the-real-scanner). | Glass and feeder passed on 2026-12-28. The same sheet through Windows and other settings are open. `compat` stays the default. |
| Native default promotion | An owner decision, after the live text and duplex regressions on the native path and the media checks above. | Open. `printer` stays the shipped default. Plain A4 colour acceptance, the transport tests and the encoder comparison cover only part of it. |
