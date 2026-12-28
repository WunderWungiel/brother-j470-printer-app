# Windows parity checks, 2026-12-27

**Physical checks deferred.** The read-only `brj status` query reported
idle, marker supply low, black 6%, yellow 18%, cyan 38% and magenta 37%.
The test plan stops below 10% for any ink. No sheets were sent and the
installed service and its defaults were left alone. Recheck all four levels
and confirm paper and owner approval before each sheet.

## IPP service to file, offline

Revision bdc3d17 on `windows-exact-plain`, built with Meson. A separate
instance of `brother-j470 server` used an isolated state directory,
loopback ports, `fake9100.py` with neutral head data and an IPP fake.
The private reproduction script is `win-vm/rig/parity/paper/run.sh`.
It submitted RGB PWG rasters using `ipptool` Print-Job with explicit
`brother-rendering=native` and `print-color-mode=color`. Each job
completed with one raw stream identical to `brj hbp` with the same options.
All eight pages decoded with `hbpdump.py --strict`. The IPP fake received
no jobs. The real printer was outside this test.

| Order | Job and effective settings | Evidence from the file | Still to check on paper |
|---|---|---|---|
| 1 | A4 plain Normal, 600 dpi input | 13 passes, both D 00 and D FF, margins 68/68/68/72 | Position, changes of direction, cyan lines |
| 2 | A4 plain Normal, two-sided long edge | One colour job, sides 1 and 2, grey artwork on back, 13 passes per side | Page order, back orientation, smearing |
| 3 | A4 plain Draft, 300 dpi | 13 passes, two bits per dot | Density, position, banding |
| 4 | A4 plain Photographic | 57 passes, two bits per dot | Drying and smearing |
| 5 | 4×6 glossy Normal, all four margins zero | Size 20, media 6, margins −62/−58/−62/−58 | Feed, edge coverage, cropping and finish |
| 6 | DL envelope, plain Normal | Size 10, thickness 4, margins 516/520/68/68 | Feed, orientation, clipping and margins |
| 7 | A4 plain High, 600 dpi CUPS text | 5 passes, see [text crops](windows-text.md) | Stem width, small type and edge sharpness |

Inspect cyan for white lines near nozzles 117, 120, 137 and 163. None of
the physical observations can be inferred from the files. Earlier physical
results in [printing.md](printing.md) predate this branch's changes to
geometry, back rotation, dot placement and calibration.

## Capture coverage

The private manifest contains 382 cases. For the same encoder inputs,
376 matched the full Windows stream after removing only the Windows
`4Y` login field. We omit it deliberately to keep the account name off
the wire. The following six cases account for the remainder.

| Cases | Limit |
|---|---|
| `matrix/size-a3`, `matrix/size-ledger` | Windows scales onto A4. The native encoder rejects the larger sizes. |
| `enhance470/e-bright-far` | Beyond the supported brightness range. |
| `review/x-bp60q1` | Observed 300 dpi matte input unavailable from the dialog. |
| `review/x-glq1` | Dots match. Glossy Fast at a quality code the dialog never uses prints one way; the dialog's own prints both ways. |
| `review/x-heavy` | Original settings unavailable. |

The case inventory and requests are in
[cases.py](../../tools/rig/print/windows/cases.py). The manifest hashes
the comparator, generators, recordings and applicable calibration and GDI
inputs. These are individual cases, not a proof of every combination.
The 35 dither requests include diffusion overrides and head controls.

Other limits include CUPS page fitting (off with
`print-scaling-default=none`), greyscale made by CUPS, text rasterization, landscape
rotation, application-side layout and poster printing, and custom media
outside supported dimensions. Automatic JPEG selection on a Windows
network port depends on drawing operations that a raster cannot convey.
Improve Pattern Printing has no separate control here. Physical borderless
placement remains open. The native path centres a paper-sized input at its
original scale. Whether to enlarge and crop it instead is an owner decision.
The 16-pass borderless closing table has 65 known entry differences with
no effect on the captures. CUPS repeats the pages for copies; the service
prints a repeated page dot for dot like the first one, in the order CUPS sends. An
ordinary document with two identical pages gets this too, where Windows would
give the second one its own dot noise.

Keep `brother-rendering=printer` pending physical acceptance and the
owner's decision. In particular, recheck native live text, duplex rotation
and the two special media before reconsidering the default.

# Windows scan parity, 2026-12-28

**The comparison with Windows is offline.** On the real scanner, both profiles
have been tried on the [glass](#on-the-real-scanner-glass-2026-12-28) and with
the [feeder](#on-the-real-scanner-feeder-2026-12-28). Brother's WIA 2 and TWAIN drivers ran in an offline virtual machine
against a fake scanner. Their requests and images were recorded, and each
recording was then replayed to `brj scan` and to the service. The rules derived
from them are in [scan.md §9](../protocol/scan.md#9-the-windows-drivers-offline-2026-12-27).

| | WIA 2 | TWAIN | Total |
|---|---|---|---|
| Captured scans in the manifest | 376 | 166 | 542 |
| of these, made after the rules were written | 26 | 16 | 42 |
| of these, repeats of another scan | 12 | 12 | 24 |

Together they hold 576 pages and two requests that Windows refuses. They cover
glass and feeder, colour, grey and line art, and 100, 150, 200, 300, 400 and
600 dpi. Five more captures are left out: four have an incomplete recording, and
in one the feeder's state contradicts the source, which `brj` refuses.

- **`brj scan`:** all 542 match, in every request byte, sample, page size and
  page count. Compared as PNM.
- **eSCL:** 421 match in the same way, compared as PNG. The other 121 have an
  area that eSCL's 1/300 in units cannot express.

`tests/integration/test_windows_scan.py` repeats this where the private captures
are present, and is skipped elsewhere. It proves these cases, not every
combination of settings.

## What an application changes afterwards

The match ends at the file `brj` or the service writes. A colour JPEG page that
needed no change is the scanner's own data. Any other JPEG is compressed again at
quality 90, so its samples are not the Windows ones; ask for PNG or PNM to
compare. What scanning applications then do with the page is listed with the
[eSCL checks](escl.md#what-the-client-changes).

## Not covered

- 1200 dpi and TWAIN's interpolated resolutions; neither is offered.
- Cancelling a scan from Windows.
- The "white data" chunk that the WIA driver accepts. Our parser rejects it.
- Whether the drivers open `BrLutCm.dat` or `brmfgray.bin`. No capture shows a
  change that needs them.
- WIA rows with fewer bytes than asked for. We fill them with white, which is our
  choice and not a Windows result.

## On the real scanner: glass, 2026-12-28

Revision ac1ebdb, `brj scan` through a recording proxy, the ruler page on the
glass and the feeder empty, approved by the owner. The recordings are private
(`re/scan/live1`).

- **Requests.** The scanner accepted every request. `S` with `FB` answered 0x80.
  The lease reply was the same in all three profiles, with or without `D=SIN`.
- **Scans.** `compat`, `windows-wia` and `windows-twain`, each in colour, grey
  and line art at 100 and 300 dpi: 18 of 18 completed.
- **Pixels.** Each page equals a separate decode of the recorded bytes by
  `scandump.py`, placed by the rules of scan.md §9: no pixel differs.
- **Position.** TWAIN lines up with `compat`. WIA sits 3 px lower and further right at
  100 dpi and 11 px at 300 dpi, the driver's margin; line art moves right to a
  whole byte (8 and 16 px).
- **Area.** `windows-wia --area 20,20,50,50` at 300 dpi gave 591×591 px showing
  the ruler's 20–70 mm box.

Not tried here: other resolutions, brightness and contrast, TWAIN areas and eSCL.

## On the real scanner: feeder, 2026-12-28

Revision 91dd6a1, recorded in the same way (`re/scan/live2`). Six numbered A4 test
sheets, the ruler page still on the glass, approved by the owner.

| Scan | Result |
|---|---|
| `windows-twain`, glass, feeder loaded | Refused before the scan. Nothing moved. |
| `windows-wia`, glass, feeder loaded | Not refused, contrary to what we expected: it scanned the ruler page on the glass. The feeder kept its paper. |
| `windows-wia`, feeder, grey, 100 dpi | Six pages in order, 850×1400 px, white below the paper |
| `windows-twain`, feeder, grey, 100 dpi | Six pages in order, 819×1392 px |
| `windows-twain --area 0,0,210,297`, feeder, grey, 600 dpi, one sheet | 4913×6968 px. The scanner sent 4912 columns and the last is white. This size failed before 80db59a. |
| `windows-wia`, feeder, empty | Nothing to scan. The scanner answered 0xC2 to the start, shown as “device reported status 0xc2”. Fixed since, and repeated: it now says that the feeder is empty. |

All 13 feeder pages equal the separate decode of the recorded bytes. On the
600 dpi page this covers the columns sent.

## To check on the real scanner

Each session needs the owner's approval and a test sheet, never a personal
document. Keep `BRJ_SCAN_PROFILE=compat` until these are settled.

1. The same sheet through SANE and Windows, for repeatability. Averages from
   paper cannot prove an exact match.
2. Other resolutions, brightness and contrast, colour and line art from the feeder,
   TWAIN areas on the glass, and both profiles through eSCL.
