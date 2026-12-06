# MFC-J470DW native Linux driver — design

Date: 2026-11-27
Status: reviewed, awaiting owner approval

## 1. Intent

Build a native, modern Linux driver for the Brother MFC-J470DW, used over
Wi-Fi. "Native" means no Brother binaries at runtime. The driver should
cover what the Windows driver package provides. Fax and Remote Setup are
deferred (see Non-goals). It should be comfortable to use day to day: the
printer and scanner show up in ordinary desktop apps, and the user never
touches a 32-bit blob, a PPD, or `brsaneconfig`.

The first user is the project owner, on their own Arch Linux machine with
one printer on the LAN. Packaging and other distros come much later.

## 2. What exists today (findings)

### 2.1 The Windows package (`original/MFC-J470DW-inst-A1-EU3.EXE`, 2013)
Unpacked with `7z`. It contains:

- **GDI printer driver** `BRPRI13A` (`driver/gdi/32_64`). It is shared by
  about 17 sibling models (MFC-J285DW/J450DW/J470DW/J475DW/J650DW/J870DW/
  J875DW/J720D/J820DN/J890DN/J980DN, DCP-J552DW/J552N/J752DW/J752N/J952N).
  The per-model capabilities are in `BRSMJ470DW.DSI`:
  - quality: Draft / Normal / High / Photographic
  - resolution: 300 / 600 dpi
  - colour modes: None / Normal / VividText, plus "AdvancedColorSettings"
  - media: Plain, Inkjet, Brother BP71 Photo Glossy, Brother BP60 Matte,
    Other Photo Glossy, Transparency
  - unit duplex, borderless sizes, borderless poster print, custom sizes
  - print profiles: general, paper-save, ink-save, two-sided, photo,
    greyscale, fast
- **Scanner**: TWAIN/WIA plus network scan (`driver/netscan`).
- **PC-FAX send** driver (`driver/pcfaxtx`, `BROFX13A`).
- **Software suite** (`data/Disk1/data1.cab`, InstallShield):
  - ControlCenter4 (scan-to-PC buttons)
  - PC-FAX receiving
  - Remote Setup (`BrRemPnP`)
  - Status Monitor (`BrStMonW`)
  - BRAdmin
- **Wi-Fi setup wizard** (`wlan_wiz`).

### 2.2 The Linux installer (`original/linux-brprinter-installer-2.2.6-1.gz`)
A shell script that downloads Brother's packages at install time:
- an LPR filter and a cupswrapper. These are closed-source i386 binaries;
  the cupswrapper is GPL.
- `brscan4` (SANE backend) and `brscan-skey` (button daemon). These are
  closed-source.

It contains no driver code itself.

### 2.3 The device itself (queried live at 192.168.1.181, read-only)
Hostname `BRWxxxxxxxxxxxx.local`. It advertises:

- **IPP** at `ipp://…/ipp/print` (IPP 2.0), plus **raw 9100**, **LPD 515**
  and **HTTP 80**.
  - `document-format-supported`: `application/octet-stream`,
    `application/vnd.brother-hbp`, `image/pwg-raster`, `image/urf`,
    `image/jpeg`.
  - `usb_CMD=HBP,BRPJL,URF`.
- **AirPrint / IPP Everywhere works today, but it is limited.** Over IPP
  the printer exposes only:
  - `printer-resolution-supported` 300 dpi
  - `print-quality` normal, high
  - `media-type` stationery, stationery-inkjet, photographic-glossy
  - duplex, borderless margins (0), copies 1–99
  - **Ink levels**: `marker-levels` (M, C, Y, BK). At query time they
    were 51, 30, 33, 39.
- **Scanner**: `_scanner._tcp` on port **54921**. This is Brother's
  proprietary protocol; the device does not advertise eSCL. TXT
  `button=T feeder=T flatbed=T`.
- **Fax**: `Fax=T`, but there is no IPP FaxOut.

**Conclusion.** Driverless printing works today but is capped at 300 dpi,
2 quality levels and 3 media types. Sending native Brother HBP is what
unlocks 600 dpi, Draft and Photo quality, the Brother media types and ink
save. Scanning needs Brother's protocol. Ink levels are already available
over IPP.

## 3. Goals

1. **Print at full quality from any Linux app.** The print dialog offers:
   - quality: draft, normal, high, photo
   - 300 and 600 dpi
   - every media type in the Windows driver
   - colour or greyscale
   - duplex (long and short edge)
   - borderless on the sizes that support it
   - the media sizes the printer supports
   - ink-save
2. **Scan from any SANE app.** That includes Simple Scan, Skanlite and
   `scanimage`, through `sane-airscan` (eSCL). Required:
   - flatbed and ADF
   - colour, grey and line-art (black and white)
   - the device's resolutions
   - scan area selection
3. **Scan buttons work.** "Scan to PC/File/Image/OCR/E-mail" on the front
   panel triggers a scan on this computer. The result goes where the
   settings page says (a folder by default).
4. **Status.** Ink levels, low-ink warnings, paper jam / out of paper /
   cover open appear in the normal desktop printer status (they become IPP
   `printer-state-reasons` and markers).
5. **One web settings page** for the service. It covers:
   - device address
   - default print options
   - scan-button actions and the output folder
   - a status view
6. **One process, one systemd service, no Brother binaries at runtime.**

## 4. Non-goals (for now)

- **PC-FAX send and receive.** Postponed. The architecture should leave
  room for IPP FaxOut later, but nothing is built for it.
- **Remote Setup.** The printer's own web page covers device settings.
- **Packaging and other distros.** Build from source with `meson install`
  and a systemd unit. Snap, Flatpak, AUR and deb/rpm come in a much later
  phase.
- **The sibling models.** Keep model-specific data (media table, margins,
  resolutions, protocol quirks) separate from logic, so siblings can be
  added later. Do not test against them or promise to support them.
- **A desktop GUI app.** The standard print and scan dialogs plus the web
  page are the UI.
- **USB.** Wi-Fi/LAN only. Keep USB in mind, but don't build or test it.
- **Wi-Fi provisioning wizard.** The device is already on the network.

## 5. Anti-goals (failure even if it "works")

- Shipping, loading, or requiring any Brother binary, LUT or data file at
  runtime, or any 32-bit library.
- Breaking or degrading the driverless printing that already works. A user
  who removes our service is left where they started.
- Output visibly worse than driverless AirPrint at equal settings. If our
  colour pipeline loses to the printer's own PWG-raster path, ship
  pass-through for that mode until it's fixed (see §7.3).
- Settings spread across several tools or config files.
- Needing manual steps after install beyond "start the service, open the
  web page once to confirm the device".

## 6. Approaches considered

| | Approach | Trade-off |
|---|---|---|
| **A (chosen)** | One **PAPPL** Printer Application (C). It exposes an IPP Everywhere printer to CUPS. It also embeds an **eSCL server** that translates to Brother's scan protocol, and a scan-button listener, all with one web UI. | Unified, current OpenPrinting/CUPS 3 direction. PAPPL handles IPP, DNS-SD, supplies and the web UI. Cost: we write the eSCL layer ourselves. |
| B | A PAPPL printer app, plus a classic SANE backend, plus a separate button daemon. | The most direct scan path, but three components with scattered settings. The SANE backend is local-only. Not the "unified" driver wanted. |
| C | Everything from scratch in Rust, without PAPPL. | Memory-safe, but it rebuilds the IPP server, DNS-SD and web UI: months before any Brother work. High risk of subtle CUPS incompatibility. |

The owner chose **A**.

## 7. Design

### 7.1 Shape

```
desktop apps ──IPP──▶ CUPS (driverless queue) ──IPP Everywhere──▶ ┐
SANE apps ──sane-airscan──eSCL/HTTP──────────────────────────────▶ │  brother-j470 service (PAPPL, C)
browser ──HTTP────────── web UI ─────────────────────────────────▶ ┘
                                                                     │  libbrj  (core library)
                                                                     │   ├─ hbp/   PWG raster → Brother HBP
                                                                     │   ├─ scan/  Brother 54921 protocol client
                                                                     │   ├─ status/ device IPP/SNMP poller
                                                                     │   └─ model/ MFC-J470DW data tables
                                                                     ▼
                                                   MFC-J470DW  (9100 raw / IPP, 54921 scan, UDP button events)
```

- **`libbrj`** is a plain C library with no PAPPL dependency. It holds all
  Brother knowledge, and it is unit-tested against captured reference data.
- **The service** is the PAPPL "system". It holds one printer object, and
  registers extra HTTP resources on PAPPL's server for eSCL
  (`/eSCL/...`) and for the extra web-UI pages. It also advertises
  `_uscan._tcp` through DNS-SD, so `sane-airscan` finds the scanner with
  no configuration.
- **CLI `brj`** is a thin tool over `libbrj`. It runs a scan to file,
  sends a test page and dumps status. It is used for development and
  debugging, and for scripting.

### 7.2 Printing

**Flow.** CUPS converts the application document to PWG raster, as for any
IPP Everywhere printer. PAPPL calls our raster callbacks
(`rstartjob/rstartpage/rwriteline/rendpage/rendjob`). `libbrj/hbp`:
1. converts sRGB to the device's CMYK;
2. halftones;
3. encodes Brother HBP (job header, PJL-style settings, compressed raster
   bands, page and job end);
4. streams it to the printer.

**Options exposed** (IPP attributes, so standard dialogs show them):
- `print-quality`: draft, normal, high. These map to the Windows Draft,
  Normal and High settings.
  - Windows "Photographic" is reached with `print-quality=high` plus a
    photo `media-type` (BP71, other glossy). The Windows driver couples
    them the same way.
  - Photographic is also exposed as a vendor attribute
    (`brother-quality=photographic`) and as a web-UI default (my call).
- `printer-resolution`: 300 and 600 dpi
- `media-type`, mapped to the Windows driver's list
- `print-color-mode`
- `sides`
- `media` and `media-col` with borderless variants
- ink-save: a vendor attribute and a web-UI default

**Known risk: colour and halftoning.** Brother's drivers use proprietary
LUTs, and we will not ship those. We'll build our own pipeline:
1. start with a simple RGB→CMYK conversion with grey component
   replacement, plus error diffusion;
2. calibrate against prints from the official driver with a test chart,
   reading the results by eye or with a phone camera;
3. iterate.

This is the area most likely to need several rounds.

**Pass-through fallback.** For any job the HBP path can't do better, the
service can forward PWG raster directly to the printer's IPP endpoint.
HBP is the default for every mode (my call). The web UI has one global
"use printer's built-in rendering" switch.

Phase 2 exit criterion: the owner compares side-by-side prints of the same
test chart (HBP vs pass-through, at 300 dpi normal). HBP must not look
worse. If it does, the switch is set on by default until a calibration
round fixes it. The
same mechanism makes printing work from Phase 1, before HBP exists.

**Transport.** Send HBP over raw 9100 (PAPPL `socket://`). Track job state
and errors by polling the device's IPP attributes. The builder can switch
to IPP with `document-format=application/vnd.brother-hbp` if that gives
better job feedback.

**Device URI (decided in Phase 1).** The printer's device URI is
`brj-ipp://<host>:631/ipp/print`, a custom PAPPL scheme whose open/write
are no-ops: libbrj submits over IPP itself. Phase 1 chose this over the
planned `socket://host:9100` because PAPPL opens the device for every job,
so `socket://` would have held a pointless 9100 connection during each
pass-through job. The URI is saved in `state.conf`. Phase 2 must therefore
keep accepting `brj-ipp://` URIs from existing state. It either keeps the
scheme and derives the 9100 and IPP endpoints from its host, or migrates
saved URIs on load. It must not leave an existing install with a printer
it can't open.

### 7.3 Scanning

**`libbrj/scan`** is a client for Brother's network scan protocol (TCP
54921). It handles:
- session open and device status;
- capability query (sources, resolutions, modes, maximum area);
- scan parameters;
- data stream reception and decoding (expected: JPEG for colour, a
  run-length format for grey and line-art; verify by capture);
- ADF multi-page and paper-empty handling.

**eSCL layer** (in the service). It implements the eSCL endpoints that
sane-airscan uses:
- `ScannerCapabilities`
- `ScannerStatus`
- `ScanJobs` (POST)
- `NextDocument`
- job `DELETE`

The service serves eSCL on its own localhost listener. See the
[Phase 4 eSCL design](2026-12-05-phase4-escl-design.md).

Each request is translated into a `libbrj/scan` session. The service
serialises device access, so only one scan at a time, and prints during a
scan queue behind it. Output formats: JPEG (pass through when the device
sends JPEG) and PNG or raw. PDF is optional, because sane-airscan
doesn't need it.

### 7.4 Scan buttons

Brother devices send button events only to hosts that registered with
them. The official `brscan-skey` registers through SNMP and listens for UDP
events, with ports around 54925 (verify by capture). The service will:
1. on start, and periodically after that, register this host with the
   display name shown on the printer's LCD (configurable, default
   hostname);
2. listen for events;
3. map each button (Image / OCR / E-mail / File) to an action.

An action is "scan with these settings and save to this folder, named by
date". OCR and E-mail actions are plain post-scan commands configured in
the web UI (for example `ocrmypdf`, `xdg-email`). Nothing is built in.

Firewall: the UDP listener port must be reachable from the printer.
Document this; don't change firewall rules automatically.

**As implemented (Phase 5).** The button settings live in
`<state_dir>/buttons.conf` (mode 0600), separate from PAPPL's state file.
Saving the `/buttons` page requires the Unix password of the account the
service runs as; the service checks it through PAM service `login` (or
`BRJ_AUTH_SERVICE`), and any other user is refused. Each page is written
as its own PNG or JPEG file, named
`<button>-YYYY-MM-DD-HHMMSS[_N]-<page>.<ext>`; there is no PDF writer. The
optional post-scan command receives every page file as an argument.

PAPPL's own settings pages remain unauthenticated. Creating the system
with the `login` auth service made PAPPL also demand credentials for
Print-Job and Set-Printer-Attributes; CUPS sends none, so printing would
break. PAPPL 1.4 offers no per-resource exemption, so the owner approved
(2026-12-06) limiting the login to `/buttons`, the only page that can run
commands. The web interface listens on localhost, which bounds the
exposure to local users. This also adds `pam` as a build dependency, used
only by `src/webauth.c` for that check.

### 7.5 Status

Poll the device's IPP `Get-Printer-Attributes`:
- every 30 s while idle, more often during jobs;
- map `marker-*` to PAPPL supplies;
- map device `printer-state-reasons` to ours.

If IPP lacks a condition the Windows Status Monitor shows (for example ink
"empty but printable", or which cartridge), add SNMP (Printer MIB and
Brother MIB) in `libbrj/status`.

### 7.6 Web UI

Use PAPPL's built-in pages (status, supplies, default print options, jobs).
Add:
- device address (auto-discovered through DNS-SD, overridable);
- scan-button actions and the output folder;
- the LCD display name;
- ink-save and colour-tuning defaults.

Settings persist through PAPPL's state file.

### 7.7 Running it

- **Build:** meson; C17.
- **Dependencies:** PAPPL (AUR on Arch, or a meson subproject), libcups
  2.4, libjpeg-turbo, libpng, avahi (through PAPPL). SNMP only if §7.5
  needs it.
- **Service:** a `systemd --user` service running as the owner, with
  `loginctl enable-linger` so it runs without a desktop session (my call).
  This lets button scans write straight into the owner's home
  (default `~/Pictures/Scans`). Post-scan commands such as `xdg-email` and
  `ocrmypdf` then run as the owner. State lives in
  `$XDG_STATE_HOME/brother-j470/`.
  - PAPPL listens on localhost at a fixed port (default 8631).
  - The button listener's UDP port must be reachable from the LAN.
  - sane-airscan works over localhost, so eSCL needs no LAN exposure.
  - If system-wide use is ever needed (multi-user, packaging), revisit
    then.
- **CUPS:** the service appears as a driverless IPP Everywhere printer.
  The owner should delete any direct queue to 192.168.1.181, or keep it
  as a fallback. The docs explain both.

### 7.8 How the Brother formats get learned

The owner has authorised unrestricted reverse engineering. The device is
theirs, and Brother has agreed to modifications. Allowed methods:
- black-box capture;
- disassembly and decompilation of the official Linux and Windows
  binaries;
- colour tables measured from Brother's filter output.

The only line kept: no Brother binary, LUT or data file is shipped or
loaded at runtime (§5). Tables we derive ourselves are our own data.

**Hardware rules:**
- **Ask the owner before every print job.** Scans and read-only queries
  don't need asking.
- Button presses and loading the ADF are done by the owner on request.
- A Windows VM with the official driver is available from the owner on
  request. Use it when the Linux binaries don't cover something, for
  example Windows-only options.

1. **Print (HBP):**
   - Disassemble the LPR filter where it speeds things up, especially for
     the colour and halftone stages.
   - Download the official Linux LPR driver into an isolated directory and
     run its filter in a 32-bit container, outside the project tree.
   - Feed it PostScript test pages across every option combination, and
     capture the HBP it emits as reference files.
   - Do the same for the Windows driver output if needed (print to file
     in a VM).
   - Decode the structure, write a spec in `docs/protocol/hbp.md`, then
     implement against that spec.
2. **Scan:**
   - Run the official `brscan4` backend (x86_64 is available) in a
     container against the real printer.
   - Capture the 54921 traffic with tcpdump for each option combination.
   - Survey existing open-source reimplementations of the Brother scan
     protocol, and record what they cover.
   - Write `docs/protocol/scan.md`, then implement.
3. **Buttons:** run `brscan-skey` in a container and capture the SNMP
   registration and UDP events. Write `docs/protocol/buttons.md`.

The captures become test fixtures. Each test compares our encoder output
or decoder results with them. Fixtures that contain Brother output are
**not committed** if their licence is unclear; store them in a gitignored
`fixtures/private/`. Small synthetic fixtures we derive ourselves are
committed.

## 8. Phases

Each phase ends with something usable on the real printer.

0. **Recon and capture rig.**
   - Containers for the official drivers.
   - Capture scripts.
   - Protocol notes for HBP, scan and buttons.
   - Existing open-source prior art reviewed.
1. **Skeleton service.**
   - PAPPL system, one printer, pass-through PWG-raster printing to the
     device.
   - Supplies and status from device IPP.
   - systemd unit.
   - Result: CUPS sees it and prints at today's quality, with live ink
     levels.
2. **Native printing.**
   - HBP encoder; all options in §7.2; colour pipeline v1.
   - Result: 600 dpi, Draft/Photo, Brother media types, ink save.
3. **Scan core.** `libbrj/scan` plus `brj scan` CLI; flatbed and ADF; all
   modes.
4. **eSCL.** The service exposes the scanner; Simple Scan and `scanimage`
   work through sane-airscan.
5. **Scan buttons.** Registration, listener, actions, web-UI settings.
6. **Polish.**
   - Colour calibration rounds.
   - Error handling: device asleep, Wi-Fi drops, jams mid-job, ADF empty.
   - Docs.

**Later (not planned now):** fax (IPP FaxOut), sibling models, packaging.

## 9. Testing

- **Unit tests** (`meson test`) for `libbrj`:
  - the HBP encoder against reference streams;
  - the scan decoders against captured data;
  - the eSCL XML;
  - the option mapping.
- **Fake device.** A small test server that replays captured 54921
  sessions and accepts 9100 jobs to a file. The service can be tested
  without the printer, and without wasting ink.
- **Real-device checks** at each phase end:
  - a printed test chart;
  - a scan of a known page;
  - a button press.

  These are manual and listed in a checklist.

## 10. Decided by the owner

- Approach A (a unified PAPPL service with eSCL).
- No desktop GUI app.
- Fax postponed.
- Packaging postponed to a much later phase.
- First target: the owner's own machine, J470DW only.
- Reverse engineering is unrestricted, including disassembly and measured
  colour tables.
- Ask before every print. A Windows VM is available on request.

## 11. Proposed by me, open to correction

- Remote Setup dropped, because the printer's web page covers it.
- USB and the Wi-Fi wizard are out of scope.
- C17 + meson; a `libbrj` core with no PAPPL dependency; `brj` CLI.
- Raw 9100 for HBP; IPP polling for status (SNMP only if needed).
- OCR and e-mail button actions are user-configured external commands.
- Brother-derived fixtures stay uncommitted.

## 12. Left to the builder

- Exact HBP and scan-protocol details: this is discovered in Phase 0, by
  design.
- Halftoning algorithm and colour-conversion math.
- Internal module layout beyond §7.1, naming, the config file format
  inside PAPPL state.
- Exact eSCL subset beyond what sane-airscan requires.
- Polling intervals and the retry/backoff policy.
