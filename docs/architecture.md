# Architecture

How `brother-j470` is put together, which part owns which state, and what
happens when things fail. The user-facing behaviour is in the
[user guide](usage.md); the wire formats are in the protocol notes
([HBP](protocol/hbp.md), [scan](protocol/scan.md),
[buttons](protocol/buttons.md)); what is supported is in
[compatibility](compatibility.md).

## Shape

```
desktop apps ─IPP─▶ CUPS queue ─IPP Everywhere─▶ ┐
SANE apps ─sane-airscan─ eSCL/HTTP ─────────────▶ │ brother-j470 (one process, systemd --user)
browser ─HTTP─ PAPPL web UI and /buttons ───────▶ ┘   PAPPL system + eSCL listener + button registrar
                                                      │
                                                      │ libbrj (no PAPPL dependency)
                                                      ▼
                     MFC-J470DW: IPP 631, raw 9100, scan TCP 54921, SNMP 161, button events to UDP 54925
```

The design goal is one process and one settings place, no Brother program
at runtime (the only Brother data is `libbrj/ink_tables.c`), and nothing worse than the printer's own
driverless printing: removing the service leaves the user where they
started.

## Entry points

| Program | Source | Role |
|---|---|---|
| `brother-j470` | `src/main.c` → `papplMainloop` | The service (`server` sub-command). Other PAPPL sub-commands talk to a running service over PAPPL's Unix socket; for those, `brj_cli_system_cb` creates a metadata-only system that touches no spool or state. |
| `brj` | `src/brj.c` | Development and scripting CLI over `libbrj`: `hbp` (PWG → HBP file), `send` (file to port 9100), `status`, `head` (save the print head data), `scan`. It is a separate process and does not take the service's device lock. |
| `libbrj` | `libbrj/` | Everything Brother-specific: model tables (`model`), status query (`status`), pass-through (`passthru`), HBP settings, writer, compression (`hbp_*`), plain paper by Brother's method (`dots`, `ink`, `ink_tables`) with print head data (`head`), colour and halftone for everything else (`color`, `halftone`), TCP helpers (`net`), clock, sleep and directory helpers (`util`), scan protocol, page assembly and output (`scan_*`), eSCL XML (`escl_xml`) and button registration (`skey`). Unit-tested without PAPPL. |

Inside the service:

| Area | Source | Notes |
|---|---|---|
| System setup | `src/system.c`, `src/system_config.c` | Directories, spool locks, PAPPL system and printer, eSCL and button start-up, environment overrides. |
| Printing | `src/driver.c` | PAPPL driver data from the model table; raster callbacks route each job to native HBP or pass-through; the 30-second status poller with forced refreshes around jobs. |
| eSCL | `src/escl.c` (job core), `src/escl_http.c` (loopback HTTP), `src/escl_dnssd.c` (Avahi) | Its own listener, because PAPPL 1.4 resources cannot answer `DELETE` (which sane-airscan sends after every job) or match path prefixes such as `/eSCL/ScanJobs/<id>/NextDocument`. |
| Panel buttons | `src/buttons.c` (registrar and UDP listener), `src/button_action.c` (scan to files, post-scan command), `src/buttons_conf.c`, `src/buttons_web.c`, `src/webauth.c` | SNMP registration every 5 minutes; a press scans in-process and writes the pages into the configured folder. |
| Device lock | `src/devlock.c` | One process-wide owner: free, scan, print or status probe. |

## Printing

CUPS sends PWG raster to the service's IPP Everywhere printer. PAPPL calls
the raster callbacks in `src/driver.c`, which pick a path per job from
`brother-rendering` (job attribute, else the saved default, shipped as
`printer`). For `auto`, `src/rendering.c` picks from the media, quality,
borderless and ink-save settings, and the job log gets the choice and its
reason. The two paths:

- **Pass-through** (`libbrj/passthru.c`): pages are buffered and spooled
  as 300 dpi PWG raster (600 dpi input is averaged down), `Duplex`/`Tumble`
  are stamped into each page header from `sides` (the device trusts the
  header over the IPP attribute), and the file is submitted with Print-Job
  to `ipp://<host>:631/ipp/print`.
- **Native** (`libbrj/hbp_*`): `hbp_settings` resolves the request against
  the measured layouts and downgrades combinations the device cannot do;
  `dots` turns plain-paper pages into dots with the tables and method of
  Brother's Windows driver, once a page is complete; HQ media, and plain paper with
  `brother-color-match=printer`, go through `color` (ink amounts) and
  `halftone` (diffusion) line by line; then `hbp_writer` writes headers and
  bands, and `hbp_passes` spreads the rows over the head's passes. The pages
  go into a spool file; when the job ends `hbp_job` sends them to
  `<host>:9100`, with copies and page ends as Windows orders them.

**Vendor options and CUPS.** CUPS's `ipp` backend forwards standard job
attributes only, so `brother-rendering` and `brother-ink-save` never arrive
from a print dialog. These carriers were tried and do not work:
`cupsMandatory` in a PPD makes CUPS refuse every job that lacks the
option, raster header fields are overwritten by the filters, and PAPPL
rejects `finishings` values it does not know. The supported way is a second
printer in the service with its own saved defaults
([user guide](usage.md#a-second-queue-for-the-other-way)). All printers
share the device lock; scanning and buttons follow the default printer.

**Status timer.** PAPPL 1.4.13 stops listening after each wake-up of its
main loop until the next one, so a new connection can wait for the next
timer. `BRJ_STATUS_TICK` is 1 second to keep that wait short.

A job falls back to pass-through when its raster is not 8-bit sRGB or grey
at 300 or 600 dpi or its size has no native layout. Every change from what
was asked (fallback, resolution reduction, media mapping, ignored option,
native downgrade) is logged and summarised in the job's
`job-state-message` after the delivery note.

**Device URI.** The printer's URI is `brj-ipp://<host>:631/ipp/print`, a
custom scheme whose open and write do nothing: `libbrj` submits by itself,
and the raw port is derived from the same host. A `socket://` URI would
have held a 9100 connection open for every pass-through job. State saved
by the earliest service (pass-through only) loads unchanged;
`tests/data/passthru-only-state.conf` and the service smoke test keep that true.

## Scanning

`libbrj/scan.c` runs one session over TCP 54921 (`scan.md` §6):
status query, lease, feeder probe for glass scans, scan request, then
image chunks. `scan_page.c` collects a page compressed and validates it
before any consumer sees it: a page needs mode-appropriate data and at
least one usable row, a JPEG needs a matching header, row count and a
final EOI, and RLENGTH rows must decode to samples. Pages then go to a
callback:

- `brj scan` writes each page with `scan_out.c` (PNM, PNG, or the device's
  JPEG unchanged);
- eSCL spools each page under `<spool>/escl/` and serves it on
  `NextDocument`;
- a button press writes each page into the button folder.

The scanner host is the host part of the printer's device URI, so
printing and scanning always talk to the same device.

## Configuration and saved state

| Owner | What | Where |
|---|---|---|
| PAPPL | Printer, device URI, saved print defaults (including `brother-rendering` and the other vendor attributes) | `$XDG_STATE_HOME/brother-j470/state.conf` (`BRJ_STATE_DIR`) |
| `src/buttons_conf.c` | Button folder, LCD name, per-button settings and post-scan commands; mode 0600 | `$XDG_STATE_HOME/brother-j470/buttons.conf` |
| Environment | Device host (first start only), ports, eSCL and button switches, eSCL timeouts, PAM service | systemd unit drop-in; the full table is in the [user guide](usage.md#environment-variables) |
| `src/system.c` | Spool: `jobs/` (PAPPL), `passthru/` and `hbp/` (libbrj), `escl/` (eSCL) | `$XDG_CACHE_HOME/brother-j470/spool/` (`BRJ_SPOOL_DIR`) |

`BRJ_DEVICE_HOST` matters only when no printer exists yet; after that the
URI in `state.conf` wins. To point the service at another device, stop
it and delete `state.conf` (see the user guide).

## Locks

**Device lock** (`src/devlock.c`, in-process). The device handles one
scan session at a time and a print can block a scan, so the service
serialises its own use:

- eSCL jobs and button presses hold it as `SCAN` for the whole session;
  eSCL status probes hold it briefly as `PROBE`.
- A print holds it as `PRINT` only while sending (`rendjob`); rasterising
  and spooling run during a scan. A print waiting for a scan logs
  "Waiting for the scanner." and stays cancelable.
- An eSCL request that finds the lock taken answers 503 (sane-airscan
  retries); a button press waits for it.
- Device status queries over IPP do not take the lock.
- `brj` and other machines are outside the lock; the device itself
  answers a second scan session with `-NG 401` (busy).

**Spool ownership** (`src/system.c`). At start the service takes an
exclusive, non-blocking `flock` on the spool root and on each of the
`jobs`, `passthru` and `hbp` directories (symlinked children are refused),
and the eSCL core takes one on `escl/`. A second service sharing the spool
exits with "already owned by another service", whatever port it uses,
before it sweeps anything. Only a process that holds the locks sweeps
leftover files from a killed predecessor. `flock` ends with the process,
so a crash cannot leave a stale lock. PAPPL and libbrj take paths, so the
service hands them `/proc/self/fd/<n>` paths anchored to the locked
directories.

## Network exposure and the `/buttons` login

Every listener binds `localhost` only: PAPPL on 8631 and eSCL on 8632.
sane-airscan and CUPS reach them over loopback, so no LAN port is opened
for printing or scanning. The eSCL listener also checks `Host`
(`localhost`, `127.0.0.1`, `[::1]` or this machine's name) against DNS
rebinding and sends no CORS headers. eSCL is advertised as
`_uscan._tcp` on the loopback interface through its own Avahi client,
which waits for the daemon and re-registers after an Avahi restart; the
manual `airscan.conf` entry in the user guide covers systems without
loopback discovery. The printers themselves are not advertised (`hide_printer`
in `src/system.c`): CUPS would list each one a second time as an automatic
printer. The only inbound LAN traffic is the printer's button
events to UDP 54925.

PAPPL's own web pages are unauthenticated. Turning on PAPPL's login made
it demand credentials for Print-Job too, which CUPS does not send, and
PAPPL 1.4 has no per-resource exemption. The login is therefore limited
to `/buttons`, the one page that can set commands to run (a deliberate
choice, made 2026-12-06). `src/webauth.c` checks the password through PAM (service
`login`, or `BRJ_AUTH_SERVICE`) and accepts only the account the service
runs as.

## Failure semantics

The rule throughout: never repeat an operation that may already have
moved paper or put ink down, release every lock and spool file on every
exit path, and tell the user when the outcome is uncertain.

- **Print retries** happen only before the device has accepted any job
  data: a native connection is tried three times, pass-through retries a
  known refusal or busy status. Once data has gone out, the job is never
  resent.
- **Uncertain delivery.** A connection lost during submission, an IPP
  request with no reply (30-second stall limit), or a raw connection still
  open 2 minutes after the last byte ends the job with an uncertain-
  delivery message. (The device closes only when it has taken the whole
  job, which took it more than 10 seconds for a two-page job.) A native cancel during transfer warns of possible
  partial output. A clean native handoff still says "Check the device for
  physical completion": the raw port gives no completion signal.
- **Paper out** during a native send: the write waits up to 30 minutes
  without progress for the panel to resume.
- **Cancellation** is checked while waiting for the lock, while resolving
  and connecting (bounded by a deadline; a late connection is closed by
  its worker and never handed to the caller), during send, and during
  retry sleeps.
- **Scans are never restarted automatically.** A failed batch keeps the
  complete pages already delivered: `brj scan` keeps the earlier files and
  exits non-zero, eSCL serves the queued pages and then reports the job
  aborted, and a button press keeps its saved pages but does not run the
  post-scan command. No partial page file is left behind.
- **File output** is atomic: `brj hbp`, `brj scan` and button pages write a
  staging file in the destination directory and rename it into place, so
  a failed encode or scan never damages an existing file. `brj hbp`
  refuses symbolic links and special files as its output. A new file gets
  mode 0644 less the umask; a replaced file keeps its permission bits but
  gets a new inode, so other hard links keep the old content. Ownership,
  ACLs and extended attributes are not preserved.
- **Button scans** never overwrite: a name collision inserts `_2`, `_3`, …
  before the page number. The post-scan command runs as
  `/bin/sh -c '<command>' brother-j470 <pages…>` in the output folder,
  is not waited for, and stops with the unit's cgroup.
- **Unknown device states** (an unknown scan status byte, a silent
  device) are reported by value or as a timeout, not guessed.
- **Avahi absent or restarting** affects discovery only; eSCL keeps
  serving and printing is unaffected. If the eSCL port is taken, the
  service logs it and keeps printing.

## Tests and fixtures

`meson test` runs the C unit suites, the Python tool suites and the
integration suites (`service-smoke`, `escl-service`, `buttons-service`),
which start the real service against fakes: `fake9100.py` (raw port),
`fake54921.py` (scanner), `fakeskey.py` (SNMP registrar) and `ippeveprinter` as
the printer's IPP endpoint. Skipped cases and their reasons are in
`build/meson-logs/testlog.txt`.

Optional tools; without them the listed checks are skipped:

| Tool | Package (Arch) | Used by |
|---|---|---|
| `ippeveprinter`, `ipptool`, and a running Avahi | `cups`, `avahi` | `service-smoke` (skipped as a whole), `passthru` cases against a fake printer |
| `gs` (Ghostscript) | `ghostscript` | `hbp-encoder` comparison against Brother's captures |
| `djpeg` | `libjpeg-turbo` | `scandump` JPEG page checks |
| `scanimage` with the `airscan` backend | `sane`, `sane-airscan` | `escl-service` `test_scanimage_airscan` |
| private captures under `fixtures/private/` | not distributed | `hbpdump`, `scandump`, `skey-probe`, `hbp-encoder`, `scan-cli` replay cases |

Committed test data is our own: `tests/data/j470dw-printer-attrs.txt` (the
device's Get-Printer-Attributes reply with the name anonymised; the
model tables in `libbrj/model.c` cite it) and
`tests/data/passthru-only-state.conf` (state from the first pass-through
release, a live migration input).

Brother output stays out of the repository, under the gitignored
`fixtures/private/`. When it is present, the HBP encoder, compression and
scan replay suites compare against it; without it those cases are
skipped. To regenerate it (development only; nothing here is installed):

1. `tools/rig/fetch-brother.sh` downloads Brother's Linux packages into
   `fixtures/private/brother-pkgs/`, checked against
   `tools/rig/SHA256SUMS`.
2. Build the rig images as the headers of `tools/rig/print/Dockerfile`,
   `tools/rig/scan/Dockerfile` and `tools/rig/skey/Dockerfile` describe.
3. HBP: `tools/rig/print/capture-matrix.sh` runs Brother's filter offline
   over the test pages from `tools/rig/print/pages.py` into
   `fixtures/private/hbp/`.
4. Scan and buttons: `tools/rig/scan/capture-matrix.sh` and
   `tools/rig/skey/capture.sh` capture live traffic with the device
   (`BRJ_DEVICE_HOST`; someone loads paper and presses buttons) into
   `fixtures/private/scan/` and `fixtures/private/skey/`.

**Colour calibration.** `libbrj/color_calibration.h` is generated, never
edited. `docs/calibration/stationery-scan.json` holds the measurements,
`tools/rig/print/fit_scan.py` (needs numpy) fits `stationery-fit.json` to
them, and `gen-color-table.py` writes the header
([method and results](acceptance/recovery-and-calibration.md#matching-the-printers-own-rendering-2026-12-25)).
The fit covers plain colour on stationery and includes the media ink limits in
`libbrj/model.c`; change both together. HQ colour and mono use the
uncalibrated conversion. After running either script, check that the header is
unchanged (`git diff --exit-code libbrj/color_calibration.h`) unless the
measurements changed on purpose.

## Packages and releases

`packaging/build.sh <target>` builds the last commit into a package inside
that distribution's Docker container, runs the full test suite there, then
installs the package in a clean container and checks it
(`packaging/smoke.sh`). `.github/workflows/packages.yml` runs the same
script for all eight targets. All packages show the setup steps from
`packaging/arch/brother-j470.install`.

Debian 13 and Ubuntu 24.04 have PAPPL 1.3, so their packages link the
PAPPL release pinned in `packaging/build-pappl.sh` statically.

To release:

1. Set the new version in `meson.build` and `packaging/arch/PKGBUILD`, and
   merge it.
2. Push the tag `v<version>`. GitHub Actions stops if it doesn't match
   `meson.build`; otherwise it creates a draft release with the packages,
   the source tarball and `SHA256SUMS`.
3. Check the draft and publish it.
4. Download the published source tarball and run
   `packaging/aur/render.sh <version> <tarball> <outdir>`. Copy the three
   files into a clone of the AUR repository, build once with `makepkg`,
   and push.

Debian 13 and Ubuntu 24.04 packages contain PAPPL; release again when
PAPPL fixes a security problem. Update the version and checksum in
`packaging/build-pappl.sh` first.
