# Phase 4 — eSCL scanning through the service: design

Date: 2026-12-05. Builds on the main design,
`docs/superpowers/specs/2026-11-27-mfc-j470dw-printer-app-design.md`
(§7.3 Scanning, §7.7 Running it, §8 phase 4, §9 Testing). Where this
document and §7.3 differ, this document wins. §7.3 assumed PAPPL would
serve the eSCL endpoints, and §3.1 below shows it can't.

## 1. Intent

Phase 3 made the scanner work from the command line (`brj scan`). Phase 4
makes it work from ordinary desktop scanning apps: Simple Scan (GNOME
Document Scanner), `scanimage`, and anything else built on SANE. They
reach it through **sane-airscan**, the SANE backend for driverless (eSCL)
scanners. The owner should not need Brother's brscan4, a per-app setup, or
`brj scan` for everyday scans.

The service already runs as the owner's `systemd --user` unit and owns the
printer. It now owns the scanner too, so it can keep print jobs and scans
from using the device at the same time.

Success: with the service running and sane-airscan installed, Simple Scan
lists "Brother MFC-J470DW" with no configuration, and scans from the glass
and from the feeder in colour, grey and line-art. A print sent during a
scan waits for the scan and then prints.

## 2. Goals, non-goals, anti-goals

**Goals**
- An eSCL server in the `brother-j470` process, enough for sane-airscan:
  `GET /eSCL/ScannerCapabilities`, `GET /eSCL/ScannerStatus`,
  `POST /eSCL/ScanJobs`, `GET /eSCL/ScanJobs/<id>/NextDocument`,
  `DELETE /eSCL/ScanJobs/<id>`.
- Sources: Platen (glass) and Adf (simplex feeder). Modes: RGB24,
  Grayscale8, BlackAndWhite1. Resolutions: the model's native list (100,
  150, 200, 300, 400 and 600 dpi). A scan region on the glass.
- Formats: `image/png` and `image/jpeg`.
- Discovery: the scanner is advertised as `_uscan._tcp` on the loopback
  interface, so sane-airscan finds it with no setup. An `airscan.conf`
  entry is documented as the fallback.
- One device user at a time: a scan and a print never talk to the device
  together. A print waits for a running scan. A scan asked for while a
  print is sending gets "busy".
- Errors reach the app in the way sane-airscan understands: busy, feeder
  empty, feeder loaded when the glass was asked, cancel, device gone.
- Tested without the printer: unit tests for the XML and the job logic,
  and an HTTP test of the whole service against `fake54921.py`.

**Non-goals (this phase)**
- Scan buttons, the web-UI scan settings and the output folder (Phase 5).
- `application/pdf` output. sane-airscan never asks for it.
- Duplex. The J470DW's feeder is simplex.
- Device brightness and contrast over eSCL. sane-airscan applies its own
  in software. The device gets the neutral 50/50.
- Feeder sub-areas. Phase 3 refuses them, because the feeder's area rule
  is not known. A feeder job scans the whole page whatever region is asked.
- Network exposure. The server listens on localhost only. Sharing the
  scanner with other machines is out of scope.
- eSCL over TLS (`_uscans._tcp`), and authentication.
- Jam, cover-open and paper-out mid-scan as distinct states. They are not
  yet observed on the wire (`scan.md` §7), so they belong to Phase 6.
  Until then they surface as a generic device error.

**Anti-goals (failure even if it "works")**
- A web page in the owner's browser can start a scan or read a scanned
  page. The server must refuse requests whose `Host` is not a local name,
  as PAPPL does against DNS rebinding.
- The feeder pulls paper for a job nobody will collect, without end. An
  abandoned job must be cancelled.
- A scan request that hangs the app without an answer, for example a
  method or path the server ignores. Every request gets a response.
- Silently scanning the wrong source. This happens if the glass is asked
  while the feeder holds paper; the device would scan the feeder. Phase 3's
  source checks stay in force.
- Scanned pages left on disk after the job is gone.
- The print path gets slower or less reliable when nobody scans.

## 3. Constraints and facts

### 3.1 PAPPL 1.4 can't serve eSCL

Read from PAPPL 1.4.13's `client.c` and `resource.c`, the installed
version:
- Custom resources (`papplSystemAddResourceCallback`) answer only GET,
  HEAD and POST. A **DELETE** falls through PAPPL's method switch and gets
  **no response at all**.
- Resource paths match exactly, or with one trailing `/`. There are no
  prefixes, so job paths such as `/eSCL/ScanJobs/<id>/NextDocument` can't
  be served without registering each one.
- POST with `Content-Type: application/ipp` is always taken as IPP.

sane-airscan sends `DELETE <job>` after **every** job, not only on cancel
(`PROTO_OP_CLEANUP`; only some RICOH devices skip it). So the eSCL server
is our own small HTTP listener on its own port, inside the same process.

### 3.2 What sane-airscan does (sane-airscan master, read 2026-12-05)

- **Discovery:** `_uscan._tcp` through Avahi, or `[devices]` entries in
  `airscan.conf`. PAPPL already advertises its `_ipp._tcp` on `lo` when
  it listens on localhost (`dnssd.c`, `if_nametoindex("lo")`). We do the
  same for `_uscan._tcp`.
- **Format:** it picks PNG if offered, then JPEG. It decodes every image
  to raw pixels for SANE. So passing the device's JPEG through gives SANE
  apps no fidelity gain.
- **Flow:** `ScannerCapabilities`, then `ScannerStatus` (a pre-check),
  then `POST ScanJobs` → expects **201** and a `Location` header. Then
  `GET <Location>/NextDocument` until a 404. For the feeder, a 404 after
  at least one page is a normal end ("no more documents"). Then
  `DELETE <Location>`.
- **Timeouts:** NextDocument has **none** (−1); a slow feeder page is
  fine. ScanJobs POST 30 s. ScannerStatus, ScannerCapabilities and DELETE
  20–30 s.
- **Errors:** after any failed request it GETs `ScannerStatus` and
  decides from it:
  - `pwg:State` `Processing` or `Testing` = busy. `Idle` = good.
  - `scan:AdfState` `ScannerAdfEmpty` = no documents. `ScannerAdfJam` =
    jammed. `ScannerAdfDoorOpen` = cover open. `ScannerAdfLoaded` = good.
  - An HTTP **503** is retried: 10 times for most requests, 30 for
    NextDocument, with a short pause, while the status says busy or good.
    After that, 503 maps to "device busy".
  - Any other failure with a good status maps to an I/O error.
- **Host header:** an IP literal or `localhost`, depending on how the
  device was found.

### 3.3 The device (`scan.md`)
- One scan connection at a time. Anyone else is greeted `-NG 401` at once
  (`BRJ_SCAN_ERR_BUSY`). That includes brscan4 on another PC and
  `brj scan` on this one.
- The lease (`ESC I`) shows the feeder state: `adf=1` means paper. A
  client that connects, reads the greeting, sends `I`, reads the lease and
  closes leaves the device idle. That was verified in Phase 3 items 8 and
  9, at about 2.2 s per probe. This is how `AdfState` is learned.
- Timing: the greeting takes ~1.1 s, the lease ~1 s more. The first image
  chunk comes about 9 s after `X` at 600 dpi colour. Feeder pages stream
  back to back.
- Feeder pages run 2–5 mm past the paper (≈299.5 mm JPEG, ≈302 mm
  RLENGTH for A4). Glass x is aligned to 16 px. So an image may differ a
  little in size from the region asked for; eSCL clients handle that.

### 3.4 Project rules (unchanged)
- `libbrj` has no PAPPL dependency. The device is addressed by mDNS name.
- Brother code and captures are never shipped. Committed tests use
  synthetic data.
- Every live check is announced first, with what to load; ink or paper use
  needs the owner's yes.
- New dependencies allowed this phase: **libxml2** (parsing `ScanSettings`)
  and **avahi-client** (the `_uscan` record). Both are installed (2.15.4,
  0.9-rc5). PAPPL already pulls in avahi.

## 4. Approaches

Three ways to serve eSCL were considered.

1. **Inside the service, its own HTTP listener** — *chosen by the owner.*
   A second localhost port, default **8632**, in the `brother-j470`
   process. It uses libcups' HTTP server calls, the same ones PAPPL uses:
   `httpAcceptConnection`, `httpReadRequest`, `httpUpdate`,
   `httpWriteResponse`. Scans and print jobs share one in-process device
   lock, so a print can wait for a scan, as §7.3 of the main spec asks.
   There is one unit to run, and the scanner's host comes from the
   printer's saved device URI.
2. **Separate `brj-escl` process.** A second binary and systemd unit on
   top of `brj_scan_run`. It is easier to test alone, but print and scan
   must coordinate across processes, through a lock file. There are two
   services to install and keep in step.
3. **PAPPL resource callbacks.** Ruled out by §3.1: no DELETE, no path
   prefixes.

## 5. Design

### 5.1 Shape

```
sane-airscan ──HTTP──► localhost:8632  src/escl_http.c   (listener, routing, Host check)
                                          │
                                          ▼
                                       src/escl.c        (job table, worker thread, spool)
                                          │      ▲
                       libbrj/escl_xml.c ─┘      │ brj_device_lock (src/devlock.c)
                       (caps/status XML,         │        ▲
                        ScanSettings parse)      │        │ rendjob: hbp/passthru finish
                                          ▼      │     src/driver.c
                                     libbrj/scan.c  (brj_scan_run, brj_scan_probe)
                                          │
                                          ▼
                                   device TCP 54921
src/escl_dnssd.c ── Avahi ── _uscan._tcp on lo
```

- **`libbrj/escl_xml.{c,h}`** (no PAPPL): pure functions.
  - Build `ScannerCapabilities` from `brj_model_t`.
  - Build `ScannerStatus` from a small status struct.
  - Parse a `ScanSettings` document into a `brj_scan_request_t` and an
    output format.
  It depends on libxml2 for parsing. Output is written with `snprintf`
  into a growing buffer.
- **`libbrj/scan.c`** gains two things:
  - `brj_scan_opts_t.on_started(ctx, from_adf)`: called once, after the
    source checks and just before `X`.
  - `brj_scan_probe(m, host, opts, &adf_loaded)`: greeting, `I` at 300 dpi
    colour, read the lease, close. It returns the same result codes as
    `brj_scan_run`, `BUSY` included.
- **`src/devlock.{c,h}`**: one mutex-and-owner record for "who is using the
  device". The calls are `brj_devlock_try(owner)`,
  `brj_devlock_wait(owner, canceled_fn)` and `brj_devlock_release()`. An
  owner is `SCAN`, `PRINT` or `PROBE`.
- **`src/escl.{c,h}`**: the scanner state. It holds the job table, the
  worker thread per job, the page spool, the cached feeder state and the
  status snapshot.
- **`src/escl_http.{c,h}`**: the listener thread and one thread per
  connection. It reads requests, checks `Host`, routes to `escl.c`, and
  writes responses.
- **`src/escl_dnssd.{c,h}`**: registers `_uscan._tcp` on `lo` with an
  Avahi threaded poll, and withdraws it on shutdown.
- The **`server`** subcommand starts eSCL after creating the PAPPL system
  and default printer. It withdraws the DNS-SD record, closes the HTTP
  listener, and cancels any active scan after `papplSystemRun` returns,
  before deleting the PAPPL system. PAPPL 1.4.13 returns from the run loop
  without emitting `PAPPL_EVENT_SYSTEM_STOPPED`.
- The scanner host is read per job from the default printer
  (`papplSystemGetDefaultPrinterID` → `papplSystemFindPrinter` →
  `papplPrinterGetDeviceURI`), through the URI splitter now private to
  `driver.c`, which becomes a shared helper. So a device-URI change in
  the web UI applies to scans too.

### 5.2 Configuration

| Variable | Default | Meaning |
|---|---|---|
| `BRJ_ESCL_PORT` | 8632 | eSCL listen port on localhost (127.0.0.1 and ::1) |
| `BRJ_ESCL` | on | `off` disables the eSCL server and its DNS-SD record |
| `BRJ_DEVICE_SCAN_PORT` | 54921 | scanner port; tests point it at the fake |

- The scanner host is the host part of the default printer's device URI
  (§5.1). That is the same host print jobs use, so `BRJ_DEVICE_HOST`
  only matters when the printer is first created.
- Scan spool: `<spool_dir>/escl/` (`$XDG_CACHE_HOME/brother-j470/spool/escl`).
  It is swept at start-up, as the print spools are.

If port 8632 is taken, the service logs an error and keeps printing. The
scanner is then just missing. Scanning is never worth losing printing for.

### 5.3 HTTP layer

- It listens on `localhost` only, IPv4 and IPv6.
- One thread per connection, at most 8 at once. A ninth gets `503` and
  `Connection: close`. Keep-alive is supported.
- **Host check:** `Host` must be `localhost`, `127.0.0.1`, `[::1]`
  (any port), or this machine's hostname, with or without `.local`.
  Anything else gets `400`. This is the DNS-rebinding guard from §2. No
  CORS headers are ever sent.
- **Routing.** Any other path → `404`; a known path with another method →
  `405` with `Allow`.

  | Method | Path | Answer |
  |---|---|---|
  | GET | `/eSCL/ScannerCapabilities` | 200 `text/xml` |
  | GET | `/eSCL/ScannerStatus` | 200 `text/xml` |
  | POST | `/eSCL/ScanJobs` | 201 + `Location: http://<Host>/eSCL/ScanJobs/<uuid>`, or an error (§5.6) |
  | GET | `/eSCL/ScanJobs/<uuid>/NextDocument` | 200 image, 404 when no more, or an error |
  | DELETE | `/eSCL/ScanJobs/<uuid>` | 200, or 404 for an unknown job |
- A POST body is limited to 64 KiB; more gets `413`.
- Image responses are sent with `Content-Length` from the spooled file.
- Every request is logged at debug level and every error at info level,
  through `papplLog`.

### 5.4 Capabilities (static, built once)

- `pwg:Version` 2.63, `pwg:MakeAndModel` "Brother MFC-J470DW",
  `scan:UUID` = PAPPL's system UUID. It is the same in the DNS-SD record,
  so apps can match the two.
- `scan:AdminURI` = `http://localhost:<pappl port>/`.
- **Platen:** `MinWidth` 16, `MaxWidth` 2480, `MinHeight` 16, `MaxHeight`
  3484, all in 1/300 in. These come from `max_width` 210 mm and
  `flatbed_max_length` 295 mm, using `brj_model_t`, never literals.
  `MaxScanRegions` 1.
- **Adf:** `AdfSimplexInputCaps` with the same widths and `MaxHeight`
  4200 (355.6 mm). `FeederCapacity` 20. No `AdfDuplexInputCaps`.
- **One `SettingProfile` per source:**
  - `ColorModes`: RGB24, Grayscale8, BlackAndWhite1.
  - `DocumentFormats`: `image/png`, `image/jpeg`, with
    `DocumentFormatExt` for each.
  - `SupportedResolutions`: discrete, X = Y = each native dpi.
  - `SupportedIntents`: Document, TextAndGraphic, Photo, Preview.
  - `MaxOpticalXResolution` and `MaxOpticalYResolution`: 600.
- `ColorSpaces` sRGB. No brightness or contrast elements.

### 5.5 Scan settings → libbrj request

`ScanSettings` is parsed with libxml2, by local element name. Any
namespace prefix is accepted, because clients differ.

| eSCL | brj | rule |
|---|---|---|
| `InputSource` Platen / Feeder | `FLATBED` / `ADF` | missing → Platen; anything else → 409 |
| `ColorMode` RGB24 / Grayscale8 / BlackAndWhite1 | COLOR / GRAY / LINEART | missing → RGB24; others → 409 |
| `XResolution`, `YResolution` | `dpi` | must be equal and native; missing → 300; else 409 |
| `DocumentFormatExt`, else `DocumentFormat` | PNG / JPEG | missing → PNG; others → 409. BlackAndWhite1 as JPEG → 409 |
| `ScanRegions/ScanRegion` (`ContentRegionUnits` `escl:ThreeHundredthsOfInches`) | `area` | Platen: see below. Feeder: ignored, whole page (logged at debug) |
| `Intent`, `Brightness`, `Contrast`, `Duplex`, others | — | ignored. `Duplex` true → 409 |

Platen region: offsets and sizes in 1/300 in are converted to hundredths
of a millimetre (`v·2540/300`, rounded). The rules:
- If the region covers the whole bed, within 1/300 in on each edge, the
  request uses `{0,0,0,0}` (whole source). This matches what brscan4 asks
  for.
- Otherwise it goes through `brj_scan_request_check`. An area it refuses
  → 409.
- Width or height 0 → 409.

`brightness` = `contrast` = 50.

### 5.6 Jobs

**One job at a time.** A job is created by POST and lives until DELETE,
or until it is purged.

- States: `Processing` → `Completed` | `Aborted` | `Canceled`.
- Fields: uuid, request, format, state, pages spooled, pages served,
  result code and message, timestamps.
- **POST ScanJobs:**
  1. Parse and check the settings (409 on a bad setting, 400 on bad XML).
  2. If a job is already running, or the device lock is held by a print,
     → **503**. If an earlier job is finished but not deleted, it is
     purged first: one user, so a new scan means the old one is done
     with.
  3. Take the device lock for `SCAN`. Start the worker thread. Wait until
     the session either calls `on_started` or ends, for at most 25 s
     (sane-airscan's POST timeout is 30 s).
     - `on_started` → **201**, with Location. The job is `Processing`.
     - The session ended before `X`, mapped as below. The job record is
       dropped and the lock released.

     | brj result | HTTP | ScannerStatus afterwards |
     |---|---|---|
     | `BUSY` | 503 | State Processing |
     | `FEEDER_EMPTY` | 409 | AdfState ScannerAdfEmpty |
     | `FEEDER_LOADED` (glass asked) | 409 | AdfState ScannerAdfLoaded, State Idle → the app shows an I/O error. The log says "paper is in the document feeder; remove it to scan from the glass" |
     | `CONNECT`, `TIMEOUT`, `IO`, `PROTOCOL`, `DEVICE` | 503 if CONNECT or TIMEOUT, else 500 | State Idle (CONNECT and TIMEOUT: Down) |
     | `INVALID` | 409 | — |
     - Still waiting after 25 s → 503, and the session is cancelled.
- **Worker:** runs `brj_scan_run` with the job's cancel flag.
  - Each page is written by `brj_scan_page_write` to `escl/<uuid>/<n>.png`
    or `.jpg`. Colour JPEG stays the device's stream when `jpeg_intact`.
    Grey JPEG is re-encoded at quality 90. PNG is decoded and written as
    RGB8, Gray8 or Gray1.
  - After each page it signals waiting readers.
  - At the end it records the result, sets the final state and releases
    the device lock.
- **GET NextDocument:**
  - If page n+1 is spooled → 200 with the file (`image/png` or
    `image/jpeg`), then delete the file.
  - If the worker is still running → wait for the next page or the end.
    The wait has no limit, but it stops if the client disconnects or the
    job is deleted.
  - If the job ended `Completed` or `Canceled` with nothing left → 404.
  - If the job ended `Aborted` with nothing left → 500. An error must
    not look like "no more pages", which a 404 would. ScannerStatus then
    shows the cause:
    - `BUSY` → State Processing.
    - `CONNECT`, `TIMEOUT` or `IO` → Down.
    - Anything else → Idle, which the app reports as an I/O error.
- **DELETE:** sets the cancel flag. The worker sends `ESC R` (libbrj
  already does) and ends. The call returns 200 at once and removes the
  job's spooled files and record once the worker has stopped. DELETE
  after a normal end just cleans up.
- **Abandoned jobs:**
  - A running job whose spooled-but-unserved pages are older than 120 s
    is cancelled. This stops the feeder for a client that went away.
  - A finished job not deleted within 300 s is purged.
  - A timer thread in `escl.c` checks every 10 s.
- **Shutdown:** cancel the running job, join the worker, delete the spool.

### 5.7 Scanner status

`ScannerStatus` reports:
- **`pwg:State`:**
  - `Processing` while a job runs or a print holds the device lock.
  - `Down` if the last device contact failed to connect, until a later
    contact succeeds.
  - Else `Idle`.
- **`scan:AdfState`:** `ScannerAdfLoaded` or `ScannerAdfEmpty`, from the
  feeder cache. It is omitted when unknown.
- **`scan:Jobs`:** the current job, if any. It carries `JobUri`,
  `JobUuid`, `Age`, `ImagesCompleted`, `ImagesToTransfer`, `pwg:JobState`
  and `pwg:JobStateReasons` (e.g. `JobCompletedSuccessfully`,
  `JobCanceledByUser`, `AbortedBySystem`).

**The feeder cache** is refreshed by `brj_scan_probe` when a
ScannerStatus request finds the cache older than 5 s and no job is
running:
- The probe takes the device lock as `PROBE`, with try-lock only. If the
  lock is held, the old value is used.
- It is run at most once at a time. Concurrent requests wait for it, up
  to 8 s.
- The result feeds `State` too: `BUSY` (another host scanning) →
  Processing, `CONNECT` → Down.
- Sessions update the cache as a side effect. `on_started` reports
  `from_adf`; `FEEDER_EMPTY` means empty; `FEEDER_LOADED` means loaded.

### 5.8 Device lock and printing

- A print touches the device only when it sends: `brj_hbp_finish` and
  `brj_passthru_finish`, in `rendjob`. Rasterising and spooling go on
  during a scan.
- `rendjob` takes the lock with `brj_devlock_wait(PRINT, job canceled)`
  before finishing, and releases it after. While it waits, it logs once,
  "Waiting for the scanner" (PAPPL 1.4 has no printer state-message
  setter, so the log is the only trace). A job cancelled while waiting
  aborts as before.
- Status queries (IPP to the device) don't take the lock; they never
  disturbed scans in Phase 3.
- A scan finding the lock held by `PRINT` → 503 + State Processing.
  sane-airscan retries for about 10 s, then reports "device busy". The
  owner tries again after the print.
- `brj scan` (CLI) doesn't use the lock. It is another process; the
  device's own `-NG 401` covers it.

### 5.9 DNS-SD

- An Avahi threaded-poll client, separate from PAPPL's, registers one
  service on `lo` (`if_nametoindex("lo")`), with protocol unspec:
  - type `_uscan._tcp`, port `BRJ_ESCL_PORT`;
  - name = the PAPPL printer's DNS-SD name, so one device shows once;
  - TXT: `txtvers=1`, `vers=2.63`, `rs=eSCL`,
    `ty=Brother MFC-J470DW`, `uuid=<system uuid>`,
    `pdl=image/png,image/jpeg`, `cs=color,grayscale,binary`,
    `is=platen,adf`, `duplex=F`,
    `representation=http://localhost:<pappl port>/` + PAPPL's icon path,
    `adminurl=http://localhost:<pappl port>/`.
- Name collisions → Avahi's alternative name, logged.
- If the Avahi daemon is missing, or the client fails, the service logs a
  warning and goes on. The `airscan.conf` fallback still works.
- Avahi 0.9-rc5 resolved both the fake-backed PAPPL printer and the
  scanner on `lo`. PAPPL served the printer icon at
  `/MFC-J470DW/icon-lg.png`. On systems without loopback discovery,
  the manual `airscan.conf` entry is:
  ```
  [devices]
  "Brother MFC-J470DW" = http://localhost:8632/eSCL, eSCL
  ```

## 6. Testing

- **Unit (`meson test`):**
  - `test_escl_xml`:
    - The capabilities XML parses back with libxml2 and holds every
      native dpi and the right extents.
    - The status XML for each state.
    - `ScanSettings`: settings written as sane-airscan writes them and
      with other namespace prefixes, missing elements, each 409 case,
      whole-bed and partial regions, and a feeder region ignored.
  - `test_scan` (existing): `on_started` is called once before `X` and not
    on early failures. `brj_scan_probe` returns the feeder state, busy,
    and connect errors, against the in-process fake socket the existing
    tests use.
  - `test_devlock`: try, wait, release, wait cancelled.
- **Service test (`tests/integration/test_escl.py`, Python stdlib):**
  - Starts `brother-j470` with `BRJ_DEVICE_HOST=127.0.0.1`,
    `BRJ_DEVICE_SCAN_PORT=<fake>`, temporary state and spool directories,
    and `BRJ_ESCL_PORT=<free>`. `fake54921.py synth` plays the scanner.
  - Cases:
    - Capabilities.
    - Status with feeder loaded and empty.
    - Glass PNG and JPEG.
    - Feeder of 3 pages → 3 documents then 404.
    - Feeder empty → 409 + `ScannerAdfEmpty`.
    - Busy → 503 + Processing.
    - DELETE mid-scan → session cancelled and spool empty.
    - A bad `Host` → 400.
    - An unknown path → 404; a wrong method → 405.
    - A second POST while one runs → 503.
    - An abandoned job is cancelled (with the timeouts shortened by a test
      variable).
  - `fake54921.py` gains a `--row-delay-ms` option so that a cancel can
    land mid-page.
- **sane-airscan end to end, optional:** if `scanimage` and the airscan
  backend are installed, the test runs
  `scanimage -d 'airscan:e0:Test' --format=png` with a temporary
  `SANE_CONFIG_DIR` that points airscan at the test port. Otherwise it
  skips (77).
- **Print lock:** the existing service smoke test gets a case: a print job
  sent while a slow fake scan runs completes only after the scan ends.
- **Live acceptance (`docs/acceptance/phase4.md`):** a checklist run with
  the owner:
  - Discovery (`avahi-browse`, Simple Scan's list).
  - Glass colour, grey and line-art at two dpis.
  - A glass region.
  - Feeder of 3 pages.
  - Feeder empty.
  - Glass asked with paper in the feeder.
  - Cancel in Simple Scan mid-page.
  - A second scanner user (`brj scan` running) → busy.
  - A print during a scan: needs the owner's yes, because it uses one
    sheet and ink.

  Installing `sane`, `sane-airscan` and `simple-scan` from Arch's `extra`
  repository is the owner's step. The plan asks first.

## 7. Calls I made (open to correction)

- Port 8632, next to PAPPL's 8631; `BRJ_ESCL=off` turns scanning off.
- Colour is offered as PNG and JPEG. sane-airscan takes PNG, so colour is
  decoded from the device's JPEG and re-encoded losslessly. There is no
  quality loss, only CPU time.
- The feeder ignores the requested region and returns the whole page, at
  the length the device sends.
- A busy scan returns 503 at once rather than waiting for a print to end.
  The app's retries cover short prints.
- Glass asked with paper in the feeder fails. The app shows a generic
  error, and the log says why. The other choice, scanning the feeder
  instead, would be a wrong-source scan, which §2 rules out.
- The timeouts: 25 s start, 120 s unserved page, 300 s finished job, 5 s
  feeder cache.
- libxml2 for parsing, rather than a hand-written parser. Clients vary
  namespace prefixes, and it is already on the system.

## 8. Left to the builder

- The exact XML layout and namespace declarations, within the eSCL 2.63
  schema that sane-airscan reads.
- Thread layout details: the connection limit, the timer mechanism, the
  condition variables.
- Log wording, apart from the messages named here.
- Whether the HTTP layer uses libcups `http_t` server calls or a minimal
  hand-written reader. It must handle keep-alive, `Expect: 100-continue`
  and chunked request bodies, which libcups already does.
