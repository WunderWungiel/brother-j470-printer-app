# Compatibility

What `brother-j470` covers compared with Brother's own driver packages for
the MFC-J470DW, where its reference data came from, and what is left out.
For day-to-day behaviour see the [user guide](usage.md), in particular
[the two ways to print](usage.md#two-ways-to-print)
and [known limitations](usage.md#known-limitations).

## Hardware and connection

- The **MFC-J470DW** only, over Wi-Fi or Ethernet, by its mDNS name or
  address. The model tables, layouts, ink limits and colour calibration
  were measured on this model; the sibling models that share Brother's
  Windows driver are not supported or tested.
- **USB is not supported.**
- The service runs as one user (`systemd --user`) and listens on
  localhost only; desktop apps must run on the same machine.

## Windows driver package (provenance)

The local, gitignored `original/MFC-J470DW-inst-A1-EU3.EXE` (SHA-256
`2a7752a4d03ba77cb0f74fc1d350db3fa28b876aa38ee3fc6f21498bc835185b`) was
extracted statically with 7-Zip during the 2026-12-07 review; nothing was
run on Windows then. On 2026-12-27 the same driver was installed in an
offline Windows 11 virtual machine and its print streams were captured to
files (108 jobs, private) as the reference for the native path. To reproduce
the extraction, check the hash with `sha256sum` and extract into a temporary
directory.

- **Print driver.** `install/driver/gdi/32_64/BRPRI13A.INF` identifies
  print driver 1.1.0.0 and binds the model to `BRSMJ470DW.DSI`. That file
  defaults to Normal, 600 dpi and VividText, and advertises Draft, Normal,
  High and Photographic quality, six baseline media types and custom
  media. It also lists A3 and Tabloid while setting `A3Printable=0`; size
  tokens there are evidence of shared driver data, and device support was
  established separately from captures and the device's own IPP.
- **Print help.** The shared UK help, `brpri13a_en-gb.ch_` expanded to
  CHM, describes Natural/Vivid colour and an outline-style Ink Save.
- **Scanner.** `brimi13a.inf` has USB and LAN WIA/TWAIN entries, and
  `install/driver/netscan` holds the Windows network scan components.
- **Fax.** `install/driver/pcfaxtx/32_64/BROFX13A.INF` is the separate
  PC-FAX driver.
- **Utilities.** The InstallShield header names ControlCenter (scan
  buttons) and Status Monitor components.

## Linux reference data

The protocol notes and the test fixtures come from Brother's **Linux**
packages, run only in development containers (`tools/rig/`), never
installed or shipped. Their hashes are pinned in
[`tools/rig/SHA256SUMS`](../tools/rig/SHA256SUMS):

| Package | Used for |
|---|---|
| `mfcj470dwlpr-3.0.0-1.i386.deb` | The LPR filter, run offline over the test-page × option matrix to capture reference HBP ([HBP notes](protocol/hbp.md)) and to measure the starting point of the plain-colour calibration |
| `mfcj470dwcupswrapper-3.0.0-1.i386.deb` | The PPD's options and constraints |
| `brscan4-0.4.11-1.amd64.deb` | The SANE backend, captured against the device on TCP 54921 ([scan notes](protocol/scan.md)) |
| `brscan-skey-0.3.6-0.amd64.deb` | The button daemon, captured for SNMP registration and UDP events ([button notes](protocol/buttons.md)) |

Captures stay in the gitignored `fixtures/private/`; the
[architecture notes](architecture.md#tests-and-fixtures) describe how to
regenerate them. Equalities observed there are properties of the tested
**Linux filter** settings: `md-glossy-fast`, `md-glossy-photo` and
`md-glossy-best` are byte-identical (SHA-256
`aeef15f6e04443d31c3dd7422cb2a89aab352c0e1f28b7e7e22d7e28a02f00b7`), and
inkjet Normal equals inkjet Photo.

## Coverage against the Windows package

| Windows feature | Here |
|---|---|
| Quality Draft, Normal, High | Native plain paper: draft and normal as on Windows, high equals normal, as on Windows. On glossy paper draft, normal and high are the dialog's Fast, Photographic and Best; on inkjet paper high is its Photographic, the rest its Normal. Printer path: `draft` prints `normal`. |
| Quality Photographic | `brother-quality=photographic` prints plain paper in the Windows driver's 1200×1200 dpi mode. The Linux filter has no such mode. |
| Print dialog | Size, borderless, media type, Draft/Normal/High, colour/grey and two-sided appear in Linux print dialogs. The rendering path, ink-save and resolution do not, because CUPS drops vendor options; set them as defaults of a queue, or let `brother-rendering=auto` pick the path (user guide: [second queue](usage.md#a-second-queue-for-the-other-way), [auto](usage.md#let-the-driver-choose)). |
| 300 / 600 dpi | Both accepted as input. Native prints 600×300 (plain) or 1200×1200 (HQ media); the printer path sends 300 dpi. |
| Six media types plus custom media | Eight `media-type` values (plain, heavyweight plain, inkjet, matte, glossy, high-gloss, transparency, and envelope for custom sizes), each with the Windows driver's modes and colours on the native path. No custom media types. Sizes are Brother's list, or custom within the limits of Brother's dialog; a size outside them is reported as unsupported and prints on the default paper, where Windows takes the nearest size. Legal is printed natively whatever `brother-rendering` says, because the printer's own rendering has no such size. |
| Natural / Vivid / VividText colour | Native plain paper uses the tables and dot method of the Windows default (Draft, Normal and Photographic quality, VividText). Captured Windows pages of graphics at this setting come out byte for byte the same, but for the login name Windows adds ([hbp.md §7.0](protocol/hbp.md#70-the-windows-driver)); `brother-color-match=printer` imitates the printer's own rendering instead. `brother-color-mode` chooses Natural, Vivid or none. Photo, inkjet and transparency media use the Windows default there (Natural), with the same result. |
| Print head correction | Native Windows dot rendering uses nozzle correction for plain Normal and Draft, and droplet correction for every quality except Draft. Checked against Windows file captures with saved head data ([hbp.md §7.8](protocol/hbp.md#78-print-head-data)). |
| Halftone | `brother-halftone=dither` selects ordered dots for native one-sided plain Normal and Draft. Windows keeps diffusion for duplex, slow-drying, Photographic and specialty media. |
| Ink Save (outline style) | `brother-ink-save` is the Windows driver's outline effect on the native path. With `brother-color-match=printer` it scales the ink × 0.7 instead. Ignored on the printer path. |
| Colour Enhancement | `brother-color-enhancement` with a number per slider, native path, `brother-color-match=windows`. Captured at both ends of the ranges offered: byte for byte the same. Ignored on the printer path. |
| Data transfer mode | `brother-transfer=quality` (default) or `speed`, which sends JPEG for the same papers and qualities as Windows, byte for byte in the captured pages. Windows' "Automatic" is not offered: on Brother's own network port it picks JPEG page by page from the kind of objects a program draws, which a finished page does not show. |
| Improve Pattern Printing | Not offered: it changed nothing in the captured pages, fine lines included. |
| Duplex, long and short edge | Plain paper on A4, Letter, Executive or A5, not borderless. Verified on paper: native both edges, printer path long edge. |
| Borderless | A4, Letter, A6, 4×6, 5×7, 5×8 and Photo L. Not yet checked on paper on either path. |
| A3 / Tabloid | Not offered: the driver data marks A3 not printable. |
| Poster and other layout profiles | Not offered; applications do layout. |
| Network scan (TWAIN/WIA) | eSCL for SANE apps and `brj scan`: glass and feeder, colour, grey and line art, 100–600 dpi, scan area on the glass. Two optional profiles copy the requests and image processing of Brother's WIA 2 and TWAIN drivers ([usage](usage.md#scanning)). They match 542 captured Windows scans offline and work on the real scanner's glass; the feeder has not been tried ([details](acceptance/windows-parity.md#windows-scan-parity-2026-12-28)). Not offered: 1200 dpi and TWAIN's interpolated resolutions. |
| ControlCenter scan buttons | File, Image, OCR and E-mail buttons, saving to a folder and running optional commands. |
| Status Monitor | Printer state, state reasons and the four ink levels in the desktop printer status, polled every 30 s. |

## Not implemented

- PC-FAX send and receive, and IPP FaxOut.
- USB printing and scanning.
- Remote Setup, BRAdmin and the Wi-Fi setup wizard; the printer's own web
  page covers device settings.
- Windows utilities and any desktop GUI beyond the standard dialogs and
  the service's web pages.
- Sibling models and packaging for other distributions.
- Brother programs: none are shipped or loaded. The only Brother data is the
  colour tables in `libbrj/ink_tables.c`.

Open live checks (borderless and envelope stock, mid-send cancel, panel
copy contention, mail attachments) are tracked in the
[acceptance index](acceptance/README.md#outstanding-hardware-checks).
