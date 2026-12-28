# Compatibility with Brother's drivers

What `brother-j470` covers of Brother's Windows driver package for the
MFC-J470DW. For everyday use see the [user guide](usage.md); for how closely the
output matches, see [Windows parity](acceptance/windows-parity.md).

It supports the **MFC-J470DW** only, over Wi-Fi or Ethernet. Everything was
measured on this model. Related models and USB are not supported.

| Windows feature | Here |
|---|---|
| **Printing** | |
| Draft, Normal, High on plain paper | Native: the same; High equals Normal, as on Windows. Printer path: Draft prints as Normal. |
| Photographic on plain paper | `brother-quality=photographic` |
| Fast, Photographic, Best on glossy paper | Native: draft, normal, high |
| Normal, Photographic on inkjet paper | Native: normal (or draft), high |
| Media types | Eight: plain, heavyweight, inkjet, matte, glossy, high-gloss, transparency, and envelope for custom sizes. No user-defined types. |
| Paper sizes | Brother's list, and custom sizes within the limits of Brother's dialog. Others print on the default paper; Windows takes the nearest size. Legal is always native. |
| A3 and Ledger, scaled onto A4 | No |
| Borderless | A4, Letter, A6, 4×6, 5×7, 5×8, Photo L. Not checked on paper. |
| Two-sided, long and short edge | Plain A4, Letter, Executive, A5 |
| Natural, vivid, no colour matching | `brother-color-mode` |
| Colour Enhancement | `brother-color-enhancement` and a number for each slider |
| Ink Save | `brother-ink-save` |
| Diffusion or dither | `brother-halftone` |
| Slow-drying paper, two-sided modes | `brother-slow-drying`, `brother-two-sided-mode` |
| Data transfer mode | `brother-transfer=quality` or `speed`. No automatic choice: Windows decides by what a program draws, which a finished page doesn't show. |
| Print head correction | Yes, from the printer's own data |
| Improve Pattern Printing | No; it changed nothing in our tests |
| Poster and other page layouts | No; applications do layout |
| **Scanning** | |
| WIA and TWAIN | Through SANE and `brj scan`: glass and feeder, colour, grey, line art, 100–600 dpi. Optional `windows-wia` and `windows-twain` profiles copy Brother's drivers. No 1200 dpi or interpolated resolutions. |
| ControlCenter scan buttons | File, Image, OCR and E-mail, saved to a folder, with an optional command |
| **Other** | |
| Status Monitor | Printer state and ink levels in the desktop's printer settings |
| PC-FAX | No |
| Remote Setup, BRAdmin, Wi-Fi setup | No; use the printer's own web page or panel |

All Brother-specific print options work on the native path only, and don't
appear in print dialogs ([why](usage.md#what-print-dialogs-show)).

## Where the reference data comes from

No Brother program is shipped or loaded. The only Brother data in the project is
the tables in `libbrj/ink_tables.c`.

| Software | Used for |
|---|---|
| `MFC-J470DW-inst-A1-EU3.EXE`, print driver 1.1.0.0 (SHA-256 `2a7752a4d03ba77cb0f74fc1d350db3fa28b876aa38ee3fc6f21498bc835185b`) | Native printing and the Windows scan profiles; run in an offline virtual machine |
| `mfcj470dwlpr` and `mfcj470dwcupswrapper` 3.0.0-1 | The print format ([notes](protocol/hbp.md)) |
| `brscan4` 0.4.11-1 | The scan protocol ([notes](protocol/scan.md)) |
| `brscan-skey` 0.3.6-0 | The panel buttons ([notes](protocol/buttons.md)) |

The Linux packages are pinned in [`tools/rig/SHA256SUMS`](../tools/rig/SHA256SUMS).
