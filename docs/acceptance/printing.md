# Printing on the real printer

Plain A4 unless noted. The open checks are in the [index](README.md#open-checks).

> **The native results below are from before native output was changed to match
> Windows** (page position, dots, colours, and which side of a two-sided sheet
> is turned). They show that the printer accepts the format, not how today's
> output looks. See [Windows parity](windows-parity.md#paper-checklist).

## Native (2026-11-28 to 2026-12-25)

| Job | Result |
|---|---|
| Colour patches, normal | Passed on the third try, see below |
| 600 dpi text, black | Passed: complete lines, even black |
| Draft; high; ink-save | Passed |
| High-quality mode (inkjet media type, on plain paper) | Passed: "very sharp and colorful" |
| Two-sided, long and short edge, 4 pages | Passed: right order, all pages upright, no smudges |
| Colours against the printer's own rendering | Failed at first, close to equal after [calibration](../calibration/README.md). This is now `brother-color-match=printer`. |
| 4×6 glossy borderless, DL envelope | Not printed: no paper |

**Rows must have their full width.** In the first two tries, cyan dashes ran from
one patch into the next. Our rows ended at the last dot. The printer doesn't pad
a short row: it reads on into the next bytes and prints them. Rows are now
written as Brother writes them, zeros included
([hbp.md §4.3](../protocol/hbp.md#43-page-body)).

## Printer rendering (2026-12-06/07)

- Ordinary jobs from CUPS print correctly, and all four ink levels reach the
  desktop.
- **Two-sided** jobs came out one-sided at first: the printer trusts the
  `Duplex` field of the raster page, not the IPP `sides` attribute. The service
  now sets both, and the sheets were right.

## Recovery (2026-12-06)

- **Out of paper:** a native job waited, continued after Start was pressed, and
  printed once.
- **Paper jam:** the job had already been reported as completed. It was not sent
  again, and the next job printed cleanly.
- **Print during a scan:** the job logged "Waiting for the scanner." and printed
  when the scan had finished.
