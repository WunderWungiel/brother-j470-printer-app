# Windows parity

How closely printing and scanning match Brother's Windows drivers. The drivers
ran in an offline Windows 11 virtual machine: prints went to files, scans came
from a fake scanner. The captures are private, because they contain Brother's
data; the tests that use them are skipped elsewhere.

| | Compared | Result |
|---|---|---|
| Printing | 399 stored print jobs, `test_windows_exact.py` | 392 are byte for byte the same |
| Scanning, `brj scan` | 542 scans, `test_windows_scan.py` | all the same: requests, samples, page sizes |
| Scanning, eSCL | the 421 of them that eSCL can express | all the same |

These are individual cases, not a proof of every combination. On
2026-12-28, 100 more print jobs with random settings and pages were compared but not
stored: all the same.

## Printing

"The same" leaves out one field: Windows puts the login name (`4Y`) in every
page header, and we deliberately don't. `tools/rig/print/windows/cases.py` lists
every case. The ones that don't match:

| Case | Reason |
|---|---|
| A3 and Ledger (2) | Windows scales them onto A4. We refuse them. |
| Brightness beyond the slider's range | Not offered |
| Glossy at a quality code the dialog never sends | Same dots, but printed in one direction |
| Slow-drying with JPEG transfer on inkjet paper | We ignore slow-drying on anything but plain paper |
| 300 dpi input on matte paper; one job without its settings | Can't be reproduced |

What still differs from printing on Windows:

- **Before the driver.** Programs and CUPS draw text and pictures differently
  from Windows. In a comparison of 6 pt text at 600 dpi, two pixels of the first
  word differed. At 300 dpi, which older versions asked for, strokes were
  coarser. Add the queue with `print-scaling-default=none`, or CUPS shrinks the
  page by about 3%.
- **Greyscale through CUPS** arrives as greys made by CUPS.
- **Landscape through CUPS** comes out turned by 180°, and colour enhancement can
  pick another brightness.
- **Identical pages** in one document get identical dots. Windows varies them. We
  can't tell such pages from the copies CUPS makes.
- **Borderless.** Windows gives programs a page larger than the paper. CUPS sends
  one of the paper's size, so we enlarge it to fill Windows' page (bilinear, same
  proportions, the rest cropped). Pages that already have that size stay as they are.
- In the pass table for high quality on borderless glossy paper, 65 entries differ
  from the driver's. No capture is affected.
- Not offered: automatic JPEG transfer, poster and page layout, and Improve
  Pattern Printing, which changed nothing in the captures.

### Paper checklist

**Not started.** On 2026-12-27 black ink was at 6%, and the limit is 10%. Ask
before each sheet. The jobs were checked in files; `brother-rendering=native` for all.

| | Job | Look at |
|---|---|---|
| 1 | A4 plain, normal | Position, cyan lines (nozzles 117, 120, 137, 163) |
| 2 | A4 plain, two-sided long edge, colour front and grey back | Page order, back the right way up, smearing |
| 3 | A4 plain, draft | Density, banding |
| 4 | A4 plain, `brother-quality=photographic` | Drying, smearing |
| 5 | 4×6 glossy, borderless | Feed, edge coverage, cropping |
| 6 | DL envelope | Feed, orientation, clipping |
| 7 | A4 plain, small text from a desktop app | Sharpness, stroke width |

`native` is the default, so this has to pass before the next release.

## Scanning

The profiles `windows-wia` and `windows-twain` copy Brother's two scanner drivers;
the rules are in [scan.md §9](../protocol/scan.md#9-the-windows-drivers).
**`compat` is the default**: it keeps feeder pages near
the paper's length and leaves colour JPEGs untouched.

The match ends at the file `brj` or the service writes, compared as PNM or PNG.
JPEG pages that had to be changed are compressed again. Desktop apps can only ask
for areas in steps of 1/300 in.

Not covered: 1200 dpi and TWAIN's interpolated resolutions (not offered),
cancelling from Windows, and the WIA driver's "white data" chunk, which we reject.

### On the scanner (2026-12-28)

With both profiles on the real scanner, through `brj scan`:

- **Glass:** `compat`, `windows-wia` and `windows-twain` in colour, grey and line
  art at 100 and 300 dpi: 18 of 18 worked. Every page equals an independent
  decode of the recorded data.
- **Feeder:** grey at 100 dpi with both profiles, six pages each, and one TWAIN
  page at 600 dpi: right order, white below the paper, equal to the independent
  decode.
- With paper in the feeder, `windows-wia` still scans the glass and leaves the
  paper alone; `windows-twain` refuses.
- An empty feeder is reported as such.

### Still to check on the scanner

1. The same sheet through Linux and Windows.
2. Other resolutions, brightness and contrast, colour and line art from the
   feeder, TWAIN areas on the glass, and both profiles through desktop apps.
