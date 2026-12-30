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
- **Landscape pages** already turned by CUPS can come out rotated 180°,
  and colour enhancement can pick another brightness.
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

**Jobs 1 to 4 and 7 passed; jobs 5 and 6 have not been printed.** Ask before each sheet. The
jobs were checked in files; `brother-rendering=native` for all.

| | Job | Look at |
|---|---|---|
| 1 | A4 plain, normal | Position, cyan lines (nozzles 117, 120, 137, 163) |
| 2 | A4 plain, two-sided long edge, colour front and grey back | Page order, back the right way up, smearing |
| 3 | A4 plain, draft | Density, banding |
| 4 | A4 plain, `brother-quality=photographic` | Drying, smearing |
| 5 | 4×6 glossy, borderless | Feed, edge coverage, cropping |
| 6 | DL envelope | Feed, orientation, clipping |
| 7 | A4 plain, small text from a desktop app | Sharpness, stroke width |

**Job 1, 2026-12-30** (0.3.1 output, revision 794fa03; A4 plain, normal, native;
`brj send page.hbp --host BRWxxxxxxxxxxxx.local`; black ink at 6%, on the back of
a used sheet). Expected a complete page with the frame 10 mm from each edge.

- The page is complete. The margins measure about 9.8 to 10 mm.
- Text is readable down to 5 pt, black is solid, thin lines in all four colours
  are unbroken, and the vertical lines are straight.
- Faint, apparently regular horizontal lines show in the light cyan band. Such
  lines have been seen on this printer before. It is not known whether the
  Windows driver or printer rendering produces them too.

**Job 2, 2026-12-30** (revision 794fa03; A4 plain, normal, native, two-sided long
edge, colour front and grey back; `brj send job2.hbp --host
BRWxxxxxxxxxxxx.local`; black ink at 6%). Expected the back the right way up,
both frames 10 mm from each edge and no smearing.

- Both sides printed in order, and the back is the right way up.
- The margins are right on both sides.
- Smearing is almost absent: very slight in a few places.

**Job 3, 2026-12-30** (revision 794fa03; A4 plain, draft, native; `brj send
job3.hbp --host BRWxxxxxxxxxxxx.local`; black ink at 6%, on the back of a used
sheet). Expected the page of job 1, lighter, with draft's coarser fill.

- The page is complete and the small text is readable.
- Banding shows in the colour areas, with some slight smearing.

**Job 4, 2026-12-30** (revision 794fa03; A4 plain, normal,
`brother-quality=photographic`, native; `brj send job4.hbp --host
BRWxxxxxxxxxxxx.local`; black ink at 5%). Expected denser colour, without heavy
smearing.

- Colours are very vivid.
- Very slight smearing. The sheet comes out a little wet, as it does from Windows.

**Job 7, 2026-12-29** (A4 plain, text from a desktop app, on another computer
with a fresh install, so native): passed.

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
