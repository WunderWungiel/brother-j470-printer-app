# Brother HBP print protocol — MFC-J470DW

Status: Phase 0 capture analysis, complete enough to write Phase 2.

Facts here come from running Brother's own Linux filter offline in the
`brj-rig-print` container (`tools/rig/print/`) over the matrix in
`capture-matrix.sh`, then decoding with `tools/hbpdump.py`. Every claim is
checked by `tests/tools/test_hbpdump.py` or reproducible with
`hbpdump.py --summary`. No Brother code or data is copied here.

"Observed" means: seen constant or seen varying as described across all 48
captures, with meaning not confirmed by disassembly.

## 1. Filter pipeline (`mfcj470dwlpr-3.0.0-1.i386.deb`)

`/opt/brother/Printers/mfcj470dw/lpd/filtermfcj470dw` (shell, GPL-2+):

1. Spools stdin to a temp file and sniffs it with `file(1)`.
2. PostScript → `psconvertij2`; PDF → `pdf2ps` then `psconvertij2`; anything
   else → `a2ps` then `psconvertij2`.
3. `psconvertij2` runs Ghostscript `-sDEVICE=ppmraw -r<BRResolution>`. The
   `-g` size comes from `paperinfij2` (600 dpi pixel sizes), and the imaging
   box from `ImagingArea` (points). The output is RGB PPM.
4. `brmfcj470dwfilter -pi paperinfij2 -rc <rc>` (closed i386 ELF, stripped)
   turns the PPM into HBP on stdout.

The rc file is `inf/brmfcj470dwrc` unless `$BRPRINTERRCFILE` or
`/var/tmp/lprng_mfcj470dw_rcname` overrides it.

## 2. Filter options

`brprintconf_mfcj470dw -<flag> <value>` edits the rc file. The rig accepts
these as `flag=value` (`run-filter.sh in.ps out.hbp md=Plain pt=A4`).
Capitalised `Key=value` edits an rc key directly.

| flag | rc key | values (default **bold**) |
|---|---|---|
| `md` | Media | PlainDuplex, **Plain**, Inkjet, BrotherGlossyR (BP71), BrotherBP60Matte, Glossy, Transparencies, HagakiAtena, HagakiUra, PrintableDisc |
| `reso` | BResolution | PlainFast, **PlainNormal**, Fast, Normal, Photo, Best (DiscSlow, DiscNormal for disc) |
| `bidir` | BiDirPrint | OFF, **ON** |
| `pt` | PaperType | A4, BrA4_B, **Letter**, BrLetter_B, Legal, Executive, B5, A5, A6, BrA6_B, BrPostC4x6_S/_B, BrIndexC5x8_S/_B, BrPhotoL_S/_B, BrPhoto2L_S/_B, Postcard, BrHagaki_B, DoublePostcardRotated, EnvC5, Br12cmDisc_B, EnvDL, Env10, EnvMonarch, EnvYou4, EnvChou3, EnvChou4, EnvC6 (`_B` = borderless) |
| `thick` | PaperThick | **Regular**, Thick, Env |
| `corm` | ColorOrMono | **Color**, Mono |
| `cm` | ColorMatch | Natural, **Vivid**, None |
| `jpeg` | JpegPrinting | **Recommended**, QualityPrior, SpeedPrior |
| `ht` | HalfTone | **Diffusion**, Dither |
| `ce` | ColorEnhance | **OFF**, ON |
| `sd` | SlowDrying | **OFF**, ON |
| `duplex` | BRDuplex | **None**, DuplexNoTumble (long edge), DuplexTumble (short edge) |
| `duplexmode` | BRDuplexMode | **Normal**, Duplex1, Duplex2 |
| `brit` `cont` `red` `green` `blue` | Brightness … BlueKey | −20…20, **0** |
| — | BRResolution | **600**. No flag; only `psconvertij2` reads it, for the gs dpi. No product path changes it. |

### Valid combinations (from the Brother PPD's UIConstraints)

| Media | Allowed quality | Notes |
|---|---|---|
| Plain, PlainDuplex | PlainNormal, Best (PlainFast is commented out of the PPD) | duplex only with **PlainDuplex** |
| Inkjet, BP60 Matte | Normal, Photo | |
| Glossy, BP71 | Fast, Photo, Best | |
| Transparencies | Normal | no borderless |

Short-edge duplex is not allowed for Legal, A6, 4x6, 5x8, Photo L/2L,
DoublePostcard, DL or any borderless size. SlowDrying is plain-only.

### What actually changes the output

- **Quality (`BResolution`) is ignored by the Linux filter** for every
  media except PlainFast. Plain PlainNormal and Plain Best are
  byte-identical, and so are Glossy Fast, Photo and Best. Inkjet and BP60
  are byte-identical.
- **Media picks the mode** (see §4.2): Plain/PlainDuplex use the plain
  mode; every other media uses the high-quality (HQ) mode.

## 3. Colour pipeline notes (from `strace`, not copied)

`brmfcj470dwfilter` opens one colour table per media, from
`inf/lut/` (Brother data, never shipped by us):

| Media | Table opened |
|---|---|
| Plain | `BRPRI13A.BCM` — **missing from the package (ENOENT)** |
| PlainDuplex | `BRPRI13AH.BCM` |
| Inkjet, BP60 | `BRPRI13AA.BCM` |
| Glossy | `BRPRI13AD.BCM` |
| BP71 | `BRPRI13AE.BCM` |
| Transparencies | `BRPRI13AF.BCM` |

On plain paper it also tries `lut/brheadparadc_12.bin` and
`lut/brheadparan0_12.bin`, which are missing too. So **Linux plain-paper
output uses the filter's built-in fallback colour conversion**, not a tuned
table. Phase 2 does its own colour management and should not aim to match
Linux plain-paper output byte-for-byte.

The filter takes RGB only (gs `ppmraw`). Gray-0 / RGB (0,0,0) maps to pure
K. CMYK `0 0 0 1` in the PostScript becomes rich black (C+M+Y+K) after
Ghostscript's ICC conversion. On non-plain media the filter never uses K:
black is composite CMY. In long-edge duplex (PlainDuplex table) black text
is printed as composite CMYK; in simplex it is pure K.

## 4. Stream grammar

All integers are little-endian. "u8/u16/i16" are byte, unsigned and signed
16-bit.

### 4.1 Job

```
job      := NUL×4608  ESC|  ESC@  page+  ESC@
page     := ESC|  R  I  header  NUL×4610  I  body  FF
ESC|     := 1B 7C 01 00 0C            (constant in every capture)
ESC@     := 1B 40                     (reset)
R        := 'R' u8 u8                 (02 01 plain mode; 03 06 HQ; 03 04 HQ on Transparencies)
I        := 'I' mode                  (0x41 plain colour, 0x40 plain mono, 0x31 HQ colour)
FF       := 0C
```

`I` appears twice per page with the same mode byte: once before the header,
once before the body. The NUL runs are constant: 4608 before the first
`ESC|`, and 4610 after each header's `X`.

### 4.2 Page header (`M` … `X`)

| Field | Bytes | Meaning |
|---|---|---|
| `M` u8 | `M 08` | constant 8 (observed) |
| `D` u8 | `D 00` | bidirectional printing: `00` on, `FF` off |
| `N 04` u8 | | paper thickness: 0 Regular, 2 Thick, 4 Envelope |
| `N 05` u8 | | media: 0 Plain/PlainDuplex, 1 Inkjet/BP60, 4 Transparencies, 6 Glossy, 7 BP71 |
| `P` u8 u8 u8 | `P 80 xx yy` | `80` constant. `xx`: 1 plain bordered, 0 borderless or envelope, 7 HQ bordered. `yy`: 0xD1 (209), or 0xCA (202) for HQ borderless. Observed, not decoded. |
| `T` u8 | `T 03` | constant 3 (observed) |
| `s` u8 | | paper size code (table below) |
| `S` i16×4 | | margins/offsets in 1/600 in (table below) |
| `2S` u8 | duplex only | duplex mode: 0 Normal, 1 Duplex1, 2 Duplex2 |
| `2R` u8 | duplex only | side: 1 front, 2 back |
| `y` u8 | `y 00` | constant 0 (observed) |
| `US` u16 len, bytes | `US 04 00 …` | 4-byte block: `02 01 00 51` plain mode, `00 01 00 53` HQ |
| `Y` u16 | `Y 00 00` | constant 0 (observed) |
| `X` | | end of header |

Size codes and `S` values seen:

| PaperType | `s` | `S` |
|---|---|---|
| Letter | 0 | 63 76 70 11 |
| A4 | 1 | 63 74 70 11 |
| A5 | 7 | 63 73 70 11 |
| EnvDL | 10 | 505 517 70 11 |
| A6 | 11 | 63 76 70 11 |
| BrPostC4x6_S | 20 | 63 76 70 11 |
| BrA4_B, BrPostC4x6_B (borderless) | 1, 20 | −12 −95 12 −95 |

The first two `S` values behave like top and bottom margins: DL's 505/517
match its 62 pt envelope-flap margin at 600 dpi. They swap on a
long-edge-duplex front page (rotated 180°). The meaning of the third and
fourth values is unconfirmed. Phase 2 should replay these per
(size, borderless, rotation) until disassembly confirms them.

### 4.3 Page body

```
body     := I  (F+ pass)*  F*  FF
pass     := [D]  'i'  'v'  T  row×slots
F        := 'F' u16          paper feed in 1/24000 in (several F in a row add up; max 0x7FFF each)
D        := 'D' u8           only present when bidirectional printing is on (header D 00).
                             Observed: 00 on K-only passes and on every Duplex2 ("slower") pass,
                             FF on most colour passes (one exception in borderless 4x6).
                             Likely 00 = print this pass unidirectionally, FF = bidirectional.
T        := 'T' u16          constant 306 (observed)
row      := G | Z
G        := 'G' u16 len, payload[len]   one compressed row
Z        := 'Z'                         one all-blank row
```

- The `F` before the first pass is the distance from the page reference to
  the first pass. That reference sits 13 760 units (0.573 in) above the
  first printable line (measured with a 1-inch square moved down 1, 2 and
  3 in: feeds 37 760, 61 760, 85 760).
- The final `F`s feed the page out. A blank page is just `F`s.

**Rows and planes.** Within a pass, rows are row-major by plane:

- plain/HQ colour: slot order C, M, Y, K, C, M, Y, K, … (4 slots per nozzle row);
- mono (`I 0x40`): K only (1 slot per nozzle row).

| Mode | `I` | rows per pass | slots | feed between passes | resolution |
|---|---|---|---|---|---|
| Plain colour | 0x41 | 209 | 836 | 16 720 (= 209 rows × 80) | 600 × 300 dpi, 1 pass per line |
| Plain mono | 0x40 | 209 | 209 | 16 720 | 600 × 300 dpi |
| HQ colour | 0x31 | 203 | 812 | 2 030 | 600 × 2400 dpi, 8 interleaved passes |
| Plain borderless / DL | 0x41 | 210 | 840 | 16 800 | 600 × 300 dpi |

The nozzle pitch is 80 units (1/300 in). Row *r* of a pass printed at feed
position *y* lands at *y* + 80·*r*. This was checked by rendering decoded
pages. A 160-unit pitch gives duplicate rows, which rules it out.

In HQ, feed 2030 ≡ 30 (mod 80), so 8 consecutive passes fill the 8 phases
10 units apart. Every 1/2400 in line is printed exactly once. HQ
borderless starts with short ramp-in feeds (430, 910, 1470, then 2030).

PlainFast (disabled in the PPD) emits 604-byte rows (150 dpi) and does not
fit the 1/300 pitch model. It is not supported; don't emit it.

**Row compression.** A payload is a sequence of control bytes, each
followed by literals:

```
for each control byte c:
    emit (c & 0x1F) zero bytes        # 0..31
    copy (c >> 5) literal bytes       # 0..7
```

A decompressed row is always the full imageable width:
`row_bytes = ceil(width_px / 2)`, e.g. 2404 bytes (4808 px) for A4.

**Pixels.** 4 bits per pixel, 2 pixels per byte, high nibble first, at
600 dpi. Only the values 0–4 occur:

- 0 = no ink;
- 1 … 4 = increasing ink.

A 90 % RGB grey prints all 1s; solid K is mostly 4s; mid-tones mix 1–3.
These are the drop-size levels. Their mapping to physical drop volumes is
**not yet confirmed**. Phase 2 must calibrate it on paper, or confirm it by
disassembly, before tuning halftones.

### 4.4 Duplex

- Duplex needs Media=PlainDuplex. Each page header carries `2S` (mode) and
  `2R` (1 front, 2 back).
- **Long edge (DuplexNoTumble): the front side is rendered rotated 180°**
  (top/bottom `S` swapped, image upside down). The back side is upright.
- Short edge (DuplexTumble): no page is rotated.
- Rendered and checked with `duplex-4p` (numbered pages with an up arrow).

This applies to the HBP path only. The device's own IPP path declares
`pwg-raster-document-sheet-back=Rotated`, which Phase 1 handles separately.

## 5. What PWG → HBP needs (Phase 2)

1. **Job framing:** the 4608 NULs, `ESC|` and `ESC@`, then per page
   `ESC| R I header NUL×4610 I body FF`, and `ESC@` at the end. Copy the
   constants exactly as in §4.
2. **Header:** media code (`N 05`), thickness (`N 04`), bidir (`D`), size
   code (`s`) and `S` from the tables in §4.2. Add `2S`/`2R` for duplex.
   Copy `P`/`R`/`I`/`US` per mode.
3. **Raster:**
   - render to 600 dpi CMYK at the imageable width;
   - halftone each plane to levels 0–4;
   - plain mode: cut into 209-line bands, emit C/M/Y/K rows row-major,
     `Z` for blank rows, `F 16720` between bands;
   - HQ mode: render at 600×2400, dispatch line *n* to pass `n mod 8`
     per the 2030-unit feed schedule;
   - when bidirectional, emit `D` per pass: 00 (likely unidirectional) for
     K-only passes, FF for colour passes.
4. **Compression:** the zero-run/literal scheme above. Any valid encoding
   decodes the same, so no Brother table is needed.
5. **Duplex long edge:** rotate front pages 180°, swap the top/bottom `S`.
6. **Open:**
   - the physical drop size for each level 1–4;
   - the meaning of `S[2..3]`, `P`, `M`, `T`, `y`, `Y`, `US` and body `T 306`;
   - which bytes a real device rejects. Test with the owner's permission
     only.

## 6. Tooling

- `tools/rig/fetch-brother.sh`: download and verify Brother debs into
  `fixtures/private/brother-pkgs/`.
- `docker build --platform linux/386 --build-context pkgs=fixtures/private/brother-pkgs -t brj-rig-print tools/rig/print`
- `tools/rig/print/run-filter.sh in.ps out.hbp [opts]` runs offline
  (`--network none`).
- `tools/rig/print/capture-matrix.sh` writes `fixtures/private/hbp/*.hbp`
  and `manifest.json`.
- `tools/hbpdump.py file.hbp [--strict] [--json] [--rows] [--summary]`
- `python3 -I -m unittest discover tests/tools -v`
