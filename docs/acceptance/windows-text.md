# Windows text and picture scaling, offline comparison

On 2026-12-27 the installed CUPS filters gave the first black line of
6 pt Arial **zero intermediate shades** in all three configurations below.
The coarser strokes at Normal come from rendering at 300 dpi. Disabling
page fitting moves the line back into place. High with fitting disabled
comes closest to Windows for this PDF. No thresholding was applied.

| Pre-encoder raster | First ink (x,y) in source pixels | T stem width | Width in 600 dpi pixels |
|---|---:|---:|---:|
| GDI 600 | 369,378 | 5 | 5 |
| CUPS Normal 300, default fitting | 214,235 | 2 | 4 |
| CUPS Normal 300, no fitting | 184,189 | 2 | 4 |
| CUPS High 600, no fitting | 369,379 | 5 | 5 |

The stem was measured 1/30 inch below the top of the T. Crops start at
the first ink and are enlarged 6× at 600 dpi and 12× at 300 dpi. The
aligned 110×48 crops for GDI and High differ at two pixels.

![Enlarged first word in GDI and three CUPS rasters](windows-text.png)

## What was compared

The Windows reference was the A4 file queue in the Windows 11 VM. The
private rig in `fixtures/private/win-vm/rig/parity/text` replays
`matrix.cs` DrawText and DrawScaled into 24-bit GDI bitmaps. These are
reconstructions, verified by re-encoding them against the printer files.
Non-antialiased text (CreateFont quality 3) reproduced the print captures.
Default display text rendering did not. The PDF embeds the same three
fonts and places each character at its GDI advance and baseline from
`text6003.txt`. The em size in pixels is floor(points × 600 / 72).
The starting position is 300,300 within the 68,68 printable origin.
Sizes are 6, 8, 10, 12 and 24 pt in that order for each face.

| Input | SHA-256 |
|---|---|
| Arial | edfbd22a3d088fc2f5d7c79b8c9c732df6dc878a60f0a80be0f92a3c7a634404 |
| Times New Roman | 0bf1b21b27b370039b60eca23d532c3fe3fb308750d8f13816db70a6cb666804 |
| Courier New | e4a66a0259718d0c8f4b6e14319b4803ced45afbddf3abba8b8c3e2006856206 |
| 300×200 RGB gradient and checkerboard | 5320c4bc7a507480228fb44f23fe5fee2267e0ebe08b1f00013e04e599978c77 |
| Text PDF | 23a560cb946c17e703e1adf4c55217e7bf46c0131bccc9a0086bc072ff8ab201 |
| Picture PDF | 30176dae3ab1e55e6474eef9a73ff431c4f49daad73cf70a3d937c4026e1d345 |
| Queue PPD | 4fb4996fc0097a26719f622088d4c322ebfb0115c546e8dc9253dc9f51e1f3e7 |

Both Windows stretch requests (3 and 4) reproduced the same nearest
sampled pixels on the printer. The display HALFTONE result failed replay.
The PDF asks for interpolation on the second copy. Ghostscript uses
`-dNOINTERPOLATE` for both. At 600 dpi CUPS shrinks the 1507×1003 image
to 1464 pixels wide with default fitting. With fitting disabled it retains
the dimensions but starts one row lower than Windows.

CUPS 2.4.21, cups-filters 2.0.1, libcupsfilters 2.2.1.r108.g3bf18925,
Ghostscript 10.08.1, RGB Apple Raster, A4. Run in the private rig for
each PDF, replacing High with Normal and omitting print-scaling for the
default fit.

```sh
cupsfilter -p queue.ppd -m image/urf -o cupsPrintQuality=High \
  -o print-scaling=none text.pdf > text.urf
```

The decoded RGB rows went through PWG to the same Normal encoder. With
fitting disabled the High text job still differed from Windows at 152,800
plane dots and the image at 278,113. At Normal the counts were 176,100
and 276,109. These numbers include placement differences. In contrast,
the four reconstructed GDI inputs in private `captures/gdi470` reproduce
all nine matrix text and scaling streams except for the Windows login
field, including Draft, Photographic, grey text and both Ink Save cases.
This tests the encoder separately from application and filter behaviour.
