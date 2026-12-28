# Colour calibration

How `brother-color-match=printer` got its colours: native plain-paper printing
that looks like the printer's own rendering. The default, `windows`, uses the
tables of Brother's Windows driver instead and needs none of this.

| File | Contents |
|---|---|
| `stationery-scan.json` | The measurements: scans of 191 colour patches in both renderings, and of 83 known ink mixtures |
| `stationery.json`, `stationery-dark.json` | The starting point: ink per colour in Brother's Linux filter |
| `stationery-fit.json` | The result: ink per colour, written by `fit_scan.py` |

`libbrj/color_calibration.h` is generated from the last one. To redo it:

```sh
tools/rig/print/fit_scan.py           # needs numpy; writes stationery-fit.json
tools/rig/print/gen-color-table.py    # writes the header
git diff --exit-code libbrj/color_calibration.h
```

The header must not change unless the measurements did. The fit includes the
ink limits in `libbrj/color.c`; change both together.

## Method (2026-12-25)

- `pages.py scan-patches` and `scan-dark` print the patches with registration
  marks, `inkchart.py` the ink mixtures. All sheets were plain A4 at normal
  quality.
- The sheets were scanned on the printer's own glass at **600 dpi**, brightness
  30, contrast 50, and read with `scanread.py`. 300 dpi doesn't work: the
  scanner's colour lines beat with the print's rows and tint even black patches.
- The scanner is no colorimeter and clips bare paper to white. It only compares
  sheets made with the same ink and paper.

## Result

ΔE is CIEDE2000 between native and the printer's rendering.

| Print | Ink limit C/M/Y | Mean ΔE | 95% | Max | Colour intensity |
|---|---|---|---|---|---|
| Printer against itself | – | 1.0 | 2.8 | 3.9 | equal |
| First table, from the Linux filter | 0.57–0.59 | 4.8 | 7.3 | 12.9 | −14.5% |
| Fit 1 | 0.57–0.59 | 2.8 | 5.7 | 7.0 | −5.8% |
| Fit 2 | 0.75 | 1.2 | 2.4 | 4.2 | −2.1% |
| **In use** (predicted, not printed as patches) | 0.70 | 0.5 | 2.0 | 2.9 | −1.1% |

Predictions come out better than prints: fit 2 was predicted at a mean of 0.3.
The limit is 0.70 because large solid areas at 0.75 rippled the paper slightly
more than the printer's own print until they dried.

In a blind comparison of both renderings on one sheet, the owner found the flower
photo, colour fades and text about equal, and preferred the printer's version of
a dark picture.

## Limits

- **Fine white lines**, mostly in cyan, come from a few weak nozzles (about 117,
  120, 137 and 163). The printer's own rendering hides them better.
- Measured for colour on ordinary plain paper only. Heavyweight paper uses the
  same table unmeasured. Photo and inkjet paper don't use it.
- Recheck some patches after a head cleaning or a new cartridge. Black was at
  7–8% during the measurements.
