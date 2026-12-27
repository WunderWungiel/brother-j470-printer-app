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

The private manifest contains 305 cases. For the same encoder inputs,
299 matched the full Windows stream after removing only the Windows
`4Y` login field. We omit it deliberately to keep the account name off
the wire. The following six cases account for the remainder.

| Cases | Limit |
|---|---|
| `custom470/k-duplex` | Dots and pass positions match. Windows omits the inter-page t when the requested duplex mode is dropped. |
| `matrix/size-a3`, `matrix/size-ledger` | Windows scales onto A4. The native encoder rejects the larger sizes. |
| `enhance470/e-bright-far` | Beyond the supported brightness range. |
| `review/x-bp60q1` | Observed 300 dpi matte input unavailable from the dialog. |
| `review/x-heavy` | Original settings unavailable. |

The case inventory and requests are in
[cases.py](../../tools/rig/print/windows/cases.py). The manifest hashes
the comparator, generators, recordings and applicable calibration and GDI
inputs. These are individual cases, not a proof of every combination.
The 35 dither requests include diffusion overrides and head controls.

Other limits include CUPS page fitting, text rasterization, landscape
rotation, application-side layout and poster printing, and custom media
outside supported dimensions. Automatic JPEG selection on a Windows
network port depends on drawing operations that a raster cannot convey.
Improve Pattern Printing has no separate control here. Physical borderless
placement remains open. The native path centres a paper-sized input at its
original scale. Whether to enlarge and crop it instead is an owner decision.
The 16-pass borderless closing table has 65 known entry differences with
no effect on the captures. A URF job relying on its copies attribute alone
can print only once. CUPS normally repeats the pages.

Keep `brother-rendering=printer` pending physical acceptance and the
owner's decision. In particular, recheck native live text, duplex rotation
and the two special media before reconsidering the default.
