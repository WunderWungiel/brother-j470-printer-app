# Scanning on the real scanner

Checked from 2026-12-05 to 2026-12-07 with the default `compat` profile. For the
Windows profiles see [Windows parity](windows-parity.md#on-the-scanner-2026-12-28).
The open checks are in the [index](README.md#open-checks).

## `brj scan`

All passed.

| Check | Result |
|---|---|
| Glass, colour 300 dpi, JPEG | 2480×3484 in 19 s; the scanner's own JPEG, unchanged |
| Glass, grey 600 dpi, and line art 300 dpi | Sharp; line art not inverted |
| `--area 20,20,50,50` at all six resolutions | Within ±1 mm of the ruler |
| Feeder, colour, 3 pages | About 299.5 mm long: 2–3 mm of white after the paper |
| Feeder, grey, 2 pages | 302 mm long, white after the paper |
| Feeder empty, or loaded when the glass was asked for | Refused after 4–5 s; nothing moved, no file |
| Ctrl-C in the middle of a page | Stopped in 0.4 s, no file left; the next scan worked at once |
| A second scan at the same time | "scanner busy" at once; the first one finished |

The left edge of an area can be off by up to 0.7 mm at 300 dpi and 2 mm at
100 dpi, because the scanner needs a multiple of 16 pixels. Brother's Linux
driver does the same.

## Desktop apps (Simple Scan, `scanimage`)

All passed, with sane-airscan 0.99.38.

- The scanner is found without configuration, and comes back by itself after the
  service restarts.
- Glass, feeder and area scans are right. Feeder pages in Simple Scan have the
  longest possible height, white below the paper.
- An empty feeder, or paper in it when the glass was chosen, gives an error, and
  nothing moves.
- **Cancel** in Simple Scan takes effect only after the current page, because the
  app waits for it. The service itself cancels at once.
- **Busy:** sane-airscan retries for a while, so a second scan usually starts late
  instead of failing.
- sane-airscan offers no line art. A direct eSCL request for it works.

## Panel buttons

- All four buttons save their scans, from the glass and from the feeder. The PC's
  name is listed at once after a start and while the printer sleeps.
- **Next page? → Yes** continues the same scan, so all pages get one name and the
  command runs once, after No.
- The OCR example gives a searchable PDF.
- The E-mail example saved the scan, but the only mail app was a browser, which
  dropped the attachment.
- During a scan from the PC, the panel ignores its scan buttons.
- After a rename, the old name disappears within about a minute; after turning the
  buttons off, within six.
- Saving the buttons page needs the password; printing doesn't.
