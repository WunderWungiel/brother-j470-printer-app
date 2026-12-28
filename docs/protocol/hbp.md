# Brother HBP print protocol — MFC-J470DW

Status: capture analysis, extended during native printing work with the
layout tables (§7) and the HQ pixel format (§4.3).

Facts here come from running Brother's own Linux filter offline in the
`brj-rig-print` container (`tools/rig/print/`) over the matrix in
`capture-matrix.sh`, then decoding with `tools/hbpdump.py`. Every claim is
checked by `tests/tools/test_hbpdump.py` or reproducible with
`hbpdump.py --summary`. No Brother code or data is copied here.

"Observed" means: seen constant or seen varying as described across all 118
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

Duplex, **either edge** (DuplexTumble and DuplexNoTumble alike), is not
allowed for Legal, A6, 4x6, 5x8, Photo L/2L, DoublePostcard, any envelope
or any borderless size. That leaves A4, Letter, Executive, A5 and B5.
SlowDrying is plain-only.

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
table. That fallback is the Windows driver's plain-paper table too, and
`libbrj` reproduces its output dot for dot (§7.7).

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
| `T` u8 | `T 03` | constant 3 (observed); 1 in Windows streams |
| `s` u8 | | paper size code (table below). Windows custom size `ff` adds a little-endian u16 equal to `floor(dmPaperWidth × 90 / 254)` (width in tenths of a millimetre) before `S` (see the [VM review](../superpowers/plans/2026-12-27-windows-parity.md#vm-review-2026-12-27)) |
| `S` i16×4 | | margins/offsets in 1/600 in (table below) |
| `2S` u8 | duplex only | duplex mode: 0 Normal, 1 Duplex1, 2 Duplex2 |
| `2R` u8 | duplex only | side: 1 front, 2 back |
| `y` u8 | `y 00` | constant 0 (observed) |
| `US` u16 len, bytes | `US 04 00 …` | 4-byte block: `02 01 00 51` plain mode, `00 01 00 53` HQ |
| `Y` u16 | `Y 00 00` | constant 0 (observed) |
| `X` | | end of header |

Size codes and `S` values for every model size are in §7.1. In short:
bordered sizes use `S = 63 {73|74|76} 70 11`, every borderless size uses
`−12 −95 12 −95`, and envelopes use `505 {514|517} 70 11`. The size code
`s` is the same for a size's bordered and borderless forms.

The first two `S` values behave like top and bottom margins: DL's 505/517
match its 62 pt envelope-flap margin at 600 dpi. They swap on a
long-edge-duplex front page (rotated 180°). The meaning of the third and
fourth values is unconfirmed. These are the Linux filter's values; `libbrj`
writes those of the Windows driver (§7.0).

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
  the first pass. Where the first pass goes depends on the mode; §7.2 has
  the rules. In plain bordered mode the first imageable line (raster row 0)
  sits 16 720 units below the reference (measured with a 1-inch square 0,
  1 and 2 in below the top margin: first feeds 16 720, 40 720, 64 720).
  (An earlier note here said 13 760 above the first printable line. That
  was measured from the page top edge, not the top margin, and is wrong.)
- The final `F`s feed the page out to a fixed target (§7.3). A blank page
  is just `F`s.

**Rows and planes.** Within a pass, rows are row-major by plane:

- plain/HQ colour: slot order C, M, Y, K, C, M, Y, K, … (4 slots per nozzle row);
- mono (`I 0x40`): K only (1 slot per nozzle row).

| Mode | `I` | rows per pass | slots | feed between passes | resolution |
|---|---|---|---|---|---|
| Plain colour | 0x41 | 209 | 836 | 16 720 (= 209 rows × 80) | 600 × 300 dpi, 1 pass per line |
| Plain mono | 0x40 | 209 | 209 | 16 720 | 600 × 300 dpi |
| HQ colour | 0x31 | 203 | 812 | 2 030 | 1200 × 2400 dpi, 8 interleaved passes |
| Plain borderless / envelopes | 0x41 | 210 | 840 | 16 800 | 600 × 300 dpi |

The nozzle pitch is 80 units (1/300 in). Row *r* of a pass printed at feed
position *y* lands at *y* + 80·*r*. This was checked by rendering decoded
pages. A 160-unit pitch gives duplicate rows, which rules it out.

In HQ, feed 2030 ≡ 30 (mod 80), so 8 consecutive passes fill the 8 phases
10 units apart. Every 1/2400 in line is printed exactly once. HQ
borderless has a ramp-in (430 × 7) and a ramp-out (1470, then 910s); HQ
bordered has a ramp-out of 1015 steps. §7.2 has the details.

PlainFast (disabled in the PPD) emits 604-byte rows (150 dpi) and does not
fit the 1/300 pitch model. It is not supported; don't emit it.

**Row compression.** A payload is a sequence of control bytes, each
followed by literals:

```
for each control byte c:
    emit (c & 0x1F) zero bytes        # 0..31
    copy (c >> 5) literal bytes       # 0..7
```

A decompressed row is always the full imageable width, and has the same
byte count in both modes: `row_bytes = W600 / 2`, where `W600` is the
imageable width in 600-dpi pixels from §7.1 (already a multiple of 8).
For example A4 is 2404 bytes: 4808 px in plain mode, 9616 px in HQ.

**The encoding must be Brother's, not just any valid one.** Every one of
the 1 211 159 `G` rows in the Linux captures follows these rules, and the
encoder in `libbrj` reproduces each of them byte for byte:

- **Full width.** The trailing zeros are written out (`0x1F` per 31, then
  the remainder 1–30 as a last zero-only control byte). The device does
  **not** pad a short row. It reads the missing tail from the bytes after
  the payload. Our first live pages had rows that stopped at their
  last inked byte. Each such row printed garbage to the right of its real
  content (cyan dashes across a white gap and over the next patch), and
  one row's tail printed the following yellow row in magenta.
- **Zero runs.** One `0x1F` per 31 zeros. The remainder (0–30) goes in
  the control byte of the literals that follow, so a zero field of 31
  never carries literals: `0x3F 0x5F 0x7F 0x9F 0xBF 0xDF 0xFF` never
  occur.
- **Literals** are non-zero bytes only, up to 7 per control byte. A zero
  between two literals becomes a zero run.
- **`0x00`** is never a control byte.
- A blank row is usually `Z`, but sometimes a `G` of zero runs. Both
  occur on the same page.

**Windows JPEG transfer (2026-12-27).** The dot-row grammar does not apply
to the three `transfer470/*2.prn` speed-mode samples. Both prologue and
page use `1b 7c 02 00 0c` where dot jobs use `1b 7c 01 00 0c`. After the
page header and two NULs, each data block is `47 len_lo len_hi 00` plus
that many bytes. Concatenating the 2,687 payloads gives one 2,087,155-byte
baseline 4820×6876 JPEG (4:2:2). All three JPEGs match byte for byte.
The single-page jobs end in `47 00 00 ff 1b 40`. See the
[transfer controls](../superpowers/plans/2026-12-27-windows-parity.md#transfer-mode-controls)
for settings and scope. §4.5 describes the format.

**Windows comparison (2026-12-27).** Across 174 dot-stream jobs (245 pages),
604,129 of 4,759,714 `G` payloads expand to all zeros. These occur in 49 jobs,
including `review/x-inkq3`. Re-encoding every nonblank payload with
`brj_hbp_compress_row` and every blank payload as full-width zero runs
reproduced the original payload bytes. The current writer drops a zero
length compression result and emits `Z`. The selection rule for explicit
zero `G` versus `Z` still needs to be traced. Equal dots cannot detect this.

`hbpdump.py --strict` and the test decoder reject a row that breaks any
of these rules, or whose width differs from the other rows on its page.

**Pixels, plain mode (`I 0x41`, `0x40`).** 4 bits per pixel, 2 pixels per
byte, high nibble first, at 600 dpi. Only the values 0–4 occur:

- 0 = no ink;
- 1 … 4 = increasing ink.

A 90 % RGB grey prints all 1s; solid K is mostly 4s; mid-tones mix 1–3.

**Pixels, HQ mode (`I 0x31`).** 2 bits per pixel, 4 pixels per byte, most
significant pair first, at **1200 dpi** across. Levels 0–3 (0 = no ink).
Every HQ capture has bytes with several non-zero pairs (`0x88`, `0x22`,
`0xc0`, `0x03`), spread over all four positions. Confirmed geometrically:
on `edge-marks` the distance between the corner squares is 4709 px in
plain mode and 9417 px in HQ, and a 1-inch square is 601 px wide in plain
mode and 1202 px in HQ (`square-0in-*`). (Earlier text here said 4 bpp for
every mode. That was wrong for HQ.)

These are drop-size levels. Their mapping to physical drop volumes is
**not confirmed**. Calibrate it on paper, or confirm it by disassembly,
before tuning halftones.

### 4.4 Duplex

- Duplex needs Media=PlainDuplex. Each page header carries `2S` (mode) and
  `2R` (1 front, 2 back).
- **Long edge (DuplexNoTumble): the front side is rendered rotated 180°**
  (top/bottom `S` swapped, image upside down). The back side is upright.
  This is the Linux filter. The Windows driver turns the **back** side
  instead, and so does `libbrj`.
- Short edge (DuplexTumble): no page is rotated.
- Rendered and checked with `duplex-4p` (numbered pages with an up arrow).

This applies to the HBP path only. The device's own IPP path declares
`pwg-raster-document-sheet-back=Rotated`, which the pass-through path handles
separately.

### 4.5 JPEG pages (Windows, speed transfer)

`libbrj/hbp_jpeg.c` writes these; every captured speed job comes out byte for
byte the same, but for `4Y`.

- **When.** One-sided pages only, not on envelopes. Plain paper: only
  Photographic quality in colour. Inkjet, matte and glossy papers: any
  quality but Best. Never transparencies. The rest prints as dots.
- **Job.** `1B 7C 02 00 0C` stands where dot jobs have `1B 7C 01 00 0C`.
- **Page header.** `R 03 03` on plain paper, `R 03 04` on other, `q 02 02`,
  `p` with width and height (u16), `I` `31` (grey `30`), `D`, `N 04`,
  `N 05`, `T 01`, `s`, `S`, `h` `02` on plain paper and `00` on other, `y 00`,
  `Y` and `X` of zero.
- **Data.** Blocks of `G`, a u16 length, `00` and the bytes. `G 00 00 FF`
  ends a page. No form feed and no `t` between pages.
- **JPEG.** Baseline, 4:2:2, the usual tables at quality 75, comment
  `Compressed by Brother Ind.,Ltd.`. Colour is taken from every second pixel,
  not averaged. The quantiser cuts off instead of rounding. A block leaves
  the 1024-byte buffer when fewer than 256 bytes are free before an 8×8 block.
  Right of the page the last pixel of the line repeats, below it the block's
  last sample.

The colours are the page's own: colour enhancement and ink save are applied,
the ink tables are not.

## 5. What PWG → HBP needs

1. **Job framing:** the 4608 NULs, `ESC|` and `ESC@`, then per page
   `ESC| R I header NUL×4610 I body FF`, and `ESC@` at the end. Copy the
   constants exactly as in §4.
2. **Header:** media code (`N 05`), thickness (`N 04`), bidir (`D`), size
   code (`s`) and `S` from the tables in §4.2. Add `2S`/`2R` for duplex.
   Copy `P`/`R`/`I`/`US` per mode.
3. **Raster:**
   - plain mode: render 600×300 dpi CMYK at the imageable width (§7.1),
     halftone each plane to levels 0–4 (4 bpp);
   - HQ mode: render 1200×2400 dpi, halftone to levels 0–3 (2 bpp);
   - schedule passes per §7.2, emit C/M/Y/K rows row-major, `Z` for blank
     rows, and feed the page out per §7.3;
   - when bidirectional, emit `D` per pass per §7.4.
4. **Compression:** the zero-run/literal scheme above. Any valid encoding
   decodes the same, so no Brother table is needed.
5. **Duplex long edge:** rotate front pages 180°, swap the top/bottom `S`
   (Linux filter; Windows rotates back pages, §4.4).
6. **Open:**
   - the physical drop size for each level (plain 1–4, HQ 1–3);
   - the meaning of `S[2..3]`, `P`, `M`, `T`, `y`, `Y`, `US` and body `T 306`;
   - which bytes a real device rejects. Test with the owner's permission
     only;
   - **HQ pass doubling** (§7.2): inside the last ~17 255 units before
     `T_end`, and over other content-dependent stretches (up to ~55 000
     units before it on `tall-hq`, `szgp-*`, `blp-*-glossy`), Brother adds
     a pass halfway between two neighbouring passes (1015 on the grid, 455
     in the borderless ramp-out), and the inked rows land on a 5-unit
     (1/4800 in) lattice, not the 10-unit one. Which image line each of
     those rows carries, and what starts a stretch, is not decoded. Our
     encoder prints these stretches with the regular passes only;
   - **HQ borderless ramp-in trigger** (§7.2): the ramp-in is used when ink
     starts at raster row 0 and not when it starts ≥ 0.82 in lower. The
     threshold in between is unmeasured;
   - **`D` on mostly-K passes** (§7.4): 5 of 322 plain colour passes with
     little C/M/Y ink get `D 00`. The exact rule is unknown;
   - **Envelopes in HQ** and **A5/Executive borderless**: not captured
     (the PPD does not offer them; `libbrj/hbp_settings.c` never produces
     them);
   - **Transparencies** shift the HQ pass grid by 1015 (§7.2); only A4 is
     captured.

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
- Gap captures for §7: `sz-*`/`szp-*` (plain, each gap size),
  `szg-*`/`szgp-*` (Glossy bordered), `bl-*`/`blp-*` (borderless, Plain and
  Glossy), `square-{0,1,2}in-*`, `edge-hq-a4`, `hq-mono`, `tall-hq`,
  `szs-photol`. `edge-marks`/`square-*`/`k100` cases ink the bottom band;
  `cmyk-patches` cases stop short of it.

## 7. Layout tables

`libbrj` follows the **Windows driver**: §7.0 has its page areas, bands,
passes and page ends, and `tests/tools/test_windows_exact.py` compares whole
streams with captures of it. §7.1–7.4 describe Brother's **Linux filter**,
which differs in all of these. They are kept to read its captures.

### 7.0 The Windows driver

Found in the driver's code and checked against 382 captured jobs. Same units
as below; 80 feed units are one nozzle.

**Page area.** Width × height in 600 dpi pixels, the position of its corner on
the page, and `S`. A row is padded to a multiple of 8 pixels (A4: 4824, 2412
bytes). Draft works on half of each number, at 300 dpi.

| Size | `s` | Area | At | `S` | Borderless area |
|---|---|---|---|---|---|
| Letter | 0 | 4960×6460 | 68, 68 | 68 72 68 72 | 5172×6720 |
| A4 | 1 | 4820×6876 | 68, 68 | 68 68 68 72 | 5080×7136 |
| Legal | 2 | 4960×8260 | 68, 68 | 68 72 68 72 | — |
| Executive | 3 | 4212×6160 | 68, 68 | 68 72 68 68 | — |
| C5 | 6 | 3688×4372 | 68, 516 | 516 520 68 68 | — |
| A5 | 7 | 3356×4820 | 68, 68 | 68 72 68 72 | — |
| DL | 10 | 2460×4160 | 68, 516 | 516 520 68 68 | — |
| A6 | 11 | 2340×3356 | 68, 68 | 68 72 68 72 | 2600×3616 |
| #10 | 12 | 2336×4664 | 68, 516 | 516 520 68 68 | — |
| Monarch | 13 | 2184×3464 | 68, 516 | 516 520 68 72 | — |
| 5×8 | 19 | 2860×4660 | 68, 68 | 68 72 68 72 | 3120×4920 |
| 4×6 | 20 | 2260×3460 | 68, 68 | 68 72 68 72 | 2520×3720 |
| Photo L | 24 | 1960×2860 | 68, 68 | 68 72 68 72 | 2220×3120 |
| 5×7 | 25 | 2860×4060 | 68, 68 | 68 72 68 72 | 3120×4320 |

Borderless `S` is −62 −58 −62 −58 (Letter: −62 −58 −38 −34): the area reaches
past the paper on every side. Windows tells programs that such a page is 212
pixels larger than the paper; its corner is 44, 44 on that page (Letter 68,
44). `libbrj` recognises a page of that size, and puts one of the paper's own
size in the middle.

On a turned page (long-edge back) the first two `S` values swap, and the third
is less by the padding pixels, which are on the left now (A4: 64, Draft 56).

**Header.** As in §4.2, with `T 01`, two NULs after `X`, and a login name in
`4Y` that `libbrj` leaves out. By mode: Draft `R 02 01`, `I 3x`, `US 01 01 00
52`; Normal `R 02 01`, `I 4x`, `US 02 01 00 51`; the finer ones `I 3x`, `US 00
01 00 53` and `R 03 03` (Photographic on plain paper), `02 03` (small glossy
sheets at Fast), `03 04` or on photo and inkjet paper `03 06`.

**Bands.** The driver works on bands. With `h` lines, start with `H = h` and
`n = 1`; while `H ≥ 500` or `h > n·H`, take `H` = (n + h)/(n + 1) rounded down to
a multiple of 8, and count `n` up. A4 gives 344 lines (20 bands), Letter 240,
A5 88, C5 96. Every band starts with `I` and the mode byte in the stream,
white ones too. A turned page is cut in the same places and printed from its
last, short band.

**State.** Halftoning looks at the pixels between a band's own leftmost and
rightmost ink. A white band changes nothing. Error rows, their phase, the
direction and the line above start afresh on every page. The noise row and
the drift run on from page to page, so the second page of a job depends on
the first.

**Passes.** A bordered plain page: 209 rows per pass, each starting on the
first line with ink. Envelopes: groups of 210 rows. Everything else sits on
tables of feeds with closer steps at the edges of a borderless sheet;
`libbrj/hbp_passes.c` has them all. `tests/test_hbp_replay.c` takes the rows
out of each capture, feeds them through this code and gets the same bytes back.

**Direction.** On colour pages at Normal quality on plain paper (envelopes
excepted) each pass has a `D` of its own. The pass is divided into tiles of 16
rows and about 49 pixels. If the C + M + Y ink of any tile passes a limit, or
that of its pixels with black ink of at least 56 (of 1023) another one, the
pass prints one way only (`FF`), else either way (`00`):

| Share of full ink | First and last tile row: all / dark | Others: all / dark |
|---|---|---|
| One-sided | 0.168 / 0.042 | 0.175 / 0.053 |
| Two-sided | 0.159 / 0.153 | 0.110 / 0.110 |

Ink counts after vertical smoothing and before any head correction.
`libbrj/hbp_direction.c` keeps Brother's oddities in counting rows and columns.

**Custom paper.** Width `W` and length `H` go in tenths of a millimetre, from
88.9×127 mm to 215.9×355.6 mm; the driver moves others to the nearest limit.
In micrometres, with `F(x) = 4·floor(x·150/25400 + 0.05)` in 1/600 in, the
printable area runs from `F(2963)` to `F(W − 2964)` and `F(H − 2964)`. `s` is
`ff` and followed by a u16 `floor(W·90/254)`, `W` again in tenths of a
millimetre. An envelope (`N 04` = 4) has `F(21963)` and `F(H − 21925)` at top
and bottom (measured: 21922 to 21929) and its passes, but plain paper's ink.
Thick paper and envelopes print one way. Two-sided printing is dropped. Thick
paper exists in custom sizes only: on a listed size the driver sends `N 04` = 0
and prints as on regular paper, two-sided too.

**What the driver overrides.** Borderless Draft on plain paper is Normal.
Inkjet and matte Normal, and glossy Fast, print both ways whatever the dialog
says.

**Page ends.** A page that another one follows carries a `t`, once the paper
has passed `((h/600)·300 − 630)·80`, but only on bordered A4 and Letter,
one-sided, at Draft or Normal and not as JPEG. Every page ends with a form
feed, except the last page of a job with several copies when it could carry a
`t` and that place is its very end, after the last feed. A two-sided job with an odd number of pages gets a blank back.

**Copies.** The driver repeats whole pages in the stream: 1 1 2 2, or sheet by
sheet when two-sided; collated, the whole document over and over. CUPS
sends copies as further pages; `libbrj` takes a job for copies if its pages repeat
in either order.

Measured from the captures listed in §6 with `hbpdump.py` and the corner
squares and marks of `edge-marks` (15 pt squares in two corners, marks at
0/3/5 mm from each edge). Units: px = 1/600 in, feed units = 1/24000 in
(40 units = 1 px at 600 dpi, 80 = one 300-dpi line, 10 = one 2400-dpi
line). Tasks 2 and 4 take their values from this section only.

### 7.1 Per size

`W600`: imageable width in 600-dpi px (= decompressed row bytes × 2; HQ
rows carry 2 × `W600` pixels at 1200 dpi). `H600`: imageable height in
600-dpi px. `L`, `T`: left and top offset of raster pixel (0, 0) from the
page's left and top edge, in 600-dpi px. `T_end`: page-out target (§7.3).
Envelopes ink less than `W600` (see "Inked width" below).

| PWG size | PaperType | `s` | `S[0..3]` | `W600` | `H600` | `L` | `T` | `T_end` plain | `T_end` HQ |
|---|---|---|---|---|---|---|---|---|---|
| na_letter_8.5x11in | Letter | 0 | 63 76 70 11 | 4952 | 6452 | 75 | 74 | 274 800 | 274 050 |
| na_letter_8.5x11in | BrLetter_B | 0 | −12 −95 12 −95 | 5088 | 6584 | 8 | 8 | 273 120 | 279 545 |
| iso_a4_210x297mm | A4 | 1 | 63 74 70 11 | 4808 | 6868 | 75 | 74 | 291 440 | 290 290 |
| iso_a4_210x297mm | BrA4_B | 1 | −12 −95 12 −95 | 4944 | 7000 | 8 | 8 | 289 920 | 295 785 |
| na_executive_7.25x10.5in | Executive | 3 | 63 76 70 11 | 4200 | 6152 | 75 | 74 | 262 800 | 261 870 |
| iso_c5_162x229mm | EnvC5 | 6 | 505 514 70 11 | 3680 | 4376 | 75 | 517 | 175 040 | — |
| iso_a5_148x210mm | A5 | 7 | 63 73 70 11 | 3352 | 4808 | 75 | 74 | 209 040 | 208 075 |
| iso_dl_110x220mm | EnvDL | 10 | 505 517 70 11 | 2456 | 4168 | 75 | 517 | 166 720 | — |
| iso_a6_105x148mm | A6 | 11 | 63 76 70 11 | 2328 | 3352 | 75 | 74 | 150 800 | 150 220 |
| iso_a6_105x148mm | BrA6_B | 11 | −12 −95 12 −95 | 2464 | 3484 | 8 | 8 | 155 520 | 155 260 |
| na_number-10_4.125x9.5in | Env10 | 12 | 505 517 70 11 | 2328 | 4668 | 75 | 517 | 186 720 | — |
| na_monarch_3.875x7.5in | EnvMonarch | 13 | 505 517 70 11 | 2176 | 3468 | 75 | 517 | 138 720 | — |
| na_index-5x8_5x8in | BrIndexC5x8_S | 19 | 63 76 70 11 | 2856 | 4652 | 75 | 74 | 202 800 | 201 985 |
| na_index-5x8_5x8in | BrIndexC5x8_B | 19 | −12 −95 12 −95 | 2984 | 4784 | 8 | 8 | 205 920 | 207 480 |
| na_index-4x6_4x6in | BrPostC4x6_S | 20 | 63 76 70 11 | 2256 | 3452 | 75 | 74 | 154 800 | 154 280 |
| na_index-4x6_4x6in | BrPostC4x6_B | 20 | −12 −95 12 −95 | 2384 | 3584 | 8 | 8 | 155 520 | 159 320 |
| oe_photo-l_3.5x5in | BrPhotoL_S | 24 | 63 76 70 11 | 1952 | 2852 | 75 | 74 | 130 800 | 129 920 |
| oe_photo-l_3.5x5in | BrPhotoL_B | 24 | −12 −95 12 −95 | 2088 | 2984 | 8 | 8 | 130 320 | 135 415 |
| na_5x7_5x7in | BrPhoto2L_S | 25 | 63 73 70 11 | 2840 | 4060 | 75 | 74 | 179 120 | 178 640 |
| na_5x7_5x7in | BrPhoto2L_B | 25 | −12 −95 12 −95 | 2976 | 4200 | 8 | 8 | 180 720 | 184 135 |

How the columns were measured:

- `W600` is the row byte count × 2, identical in plain and HQ captures of
  the same size. It is the PPD's 600-dpi width rounded up to a multiple of
  8 px.
- `L`: bordered and envelope 75 px (9 pt), borderless 8 px (1 pt). From the
  corner squares (75.0–76.5 and 8.0–9.0 measured) and the 5 mm marks.
- `T`: bordered 74 px. A square drawn exactly at the 9 pt top margin
  (600-dpi line 75) starts on plain row 0, which can't tell 74 from 75,
  but on HQ row 4 (`square-*-glossy`: ink at 16 205 = `Y0` + 40), so
  row 0 is line 74. Checked against Ghostscript rasters of every
  bordered capture (`tests/tools/test_hbp_encoder.py`): with 74 the
  content tops match Brother's to the line, with 75 they sit one line
  high. (Earlier revisions said 75.) Borderless 8 px (1 pt): corner squares measured
  5–8 px. Envelopes 517 px (62 pt): the middle mark of `sz-env10` puts
  row 0 at 61.8 pt.
- Inked width (envelopes): Brother leaves about 14 pt (116-118 px) at the
  paper's right edge blank, inside `W600`: the 15 pt corner squares are
  cut and the 8.5 pt mark is missing. Inked px from `L`: C5 3634, #10
  2284, Monarch 2134 (`sz-c5`, `sz-env10`, `sz-monarch`); DL 2406 is
  derived from the same 14 pt (its captures don't reach the right edge).
  Other sizes ink up to `W600` (at most the 4 px of rounding padding stay
  blank).
- `H600`: from the corner squares (bordered and borderless, exact in every
  capture). For envelopes it is derived from `T_end = 40 · H600`, which
  fits all four envelope sizes; the corners are clipped there.
- `T_end`: the largest page feed total in each group; every capture of a
  (size, border, mode) group agrees, except as §7.3 explains.
- Header fields per mode: plain `R 02 01`, `US 02 01 00 51`,
  `P 80 01 D1` bordered, `P 80 00 D1` borderless and envelope. HQ
  `R 03 06` (`03 04` on Transparencies), `US 00 01 00 53`, `P 80 07 D1`
  bordered, `P 80 00 CA` borderless. Envelopes need `N 04 04`.
- The HQ path (Glossy) is not captured for envelopes, and no size other
  than A4 is captured on Transparencies.

### 7.2 Pass scheduling and the start rule

Positions are absolute feed positions from the page reference (the sum of
all `F` so far). A pass at position `y` prints its nozzle row `r` at
`y + 80·r`. "Line" means a raster row of the page; raster row 0 sits at
position `Y0`. A pass is only emitted if it carries at least one inked
row; no capture has an empty pass.

**Plain bordered** (`Y0` = 16 720; 209 rows per pass). Verified line by
line on all plain bordered captures:

1. The first pass starts exactly on the first inked line:
   `F_first = 16720 + 80 · L_first`, with `L_first` the first inked
   300-dpi line. No blank nozzles above the content.
2. Each next pass starts on the first inked line at or after
   `previous + 209 · 80`. Blank stretches are skipped with one larger `F`.

**Envelopes** (`Y0` = 16 800; 210 rows per pass). Passes sit on a fixed
grid `16800 · j`; the pass for line position `y` is `16800 · floor(y /
16800)`. Verified on all envelope captures.

**Plain borderless** (`Y0` = 16 800; 210 rows per pass). Verified line by
line on all 16 plain borderless captures:

- Let `Zb = T_end − 8400`.
- A line at `y < Zb` goes to the band pass `12720 + 16800 · floor((y −
  12720) / 16800)`.
- A line at `y ≥ Zb` goes to the half-band pass `12720 + 8400 · floor((y
  − 12720) / 8400)`, which only uses its rows 0–104.
- So the first pass at the top of the page is at 12 720, with its first 51
  rows above raster row 0 (blank). The last pass is at `T_end`, and its
  rows reach past `T_end` by up to 104 rows.

**HQ** (203 rows per pass, `F 2030` between consecutive passes; `Y0` =
16 165 in both border modes). Each line is printed by the **latest**
emitted pass that covers it, i.e. the one with `0 ≤ y − p ≤ 202·80` and
`(y − p) ≡ 0 (mod 80)`. This holds for every inked row of every HQ capture.

- **HQ bordered**: passes sit on the grid `1015 + 2030 · k` (Transparencies:
  `2030 · k`, shifted by 1015). The first pass is the smallest grid point
  whose last nozzle row reaches the first inked line:
  `p + 202·80 ≥ y_first`. So the head starts up to 202 rows above the
  content with blank nozzles. Verified on all 35 bordered HQ captures
  (e.g. `square-{0,1,2}in-glossy`: first feeds 1015, 25 375, 49 735 for ink
  at 16 205, 40 205, 64 205).
- **HQ bordered ramp-out**: when ink reaches the last ~17 255 units before
  `T_end`, the passes there step by 1015 instead of 2030: candidates
  `T_end − 1015·n` for `n` = 17 … 1, followed by a final `F 2030` to the
  last pass. The last pass is at `T_end − 1015` (and `F 1015` follows), or
  at `T_end` for A5 and 5x8. Candidates with no inked rows are dropped, so
  the exact list depends on the content. Observed feed lists after the last
  regular 2030 step: A4, Letter, Executive: 1015 × 14, 2030, end 1015.
  A6, 4x6, 5x7: 1015 × 12, 2030, end 1015. A5, 5x8: 1015 × 12, 2030,
  end 0. **Open:** in this zone the inked rows sit on a 5-unit lattice, so
  the line mapping above does not describe it (§5).
- **HQ borderless**: the grid is `13195 + 2030 · k`. When ink starts at
  raster row 0, a ramp-in comes first: passes at 13 015, then 7 × `F 430`
  (13 445 … 16 025), then a jump onto the grid. When ink starts lower
  (`blp-*`, ink from 35 805), there is no ramp-in and the first pass
  follows the bordered rule on this grid (21 315). The threshold is Open.
  A line goes to a ramp-in pass whenever one covers it, and to the latest
  covering grid pass otherwise: `bl-*-glossy` print their top ink (down to
  21 125) with the eight ramp-in passes only, and no capture has a pass at
  17 255 or 19 285, though both are on the grid and cover those lines.
  Grid passes from 17 255 still print what the ramp-in can't reach.
- **HQ borderless ramp-out**: after the last grid pass, `F 1470` once
  (absent on 5x8), then `F 910` until the last pass, then an end feed of
  0, 455 or 910 to `T_end`. Observed after the last 2030 step:
  A4, Photo L, 5x7: 1470, 910 × 10, end 0. Letter: 1470, 910 × 9, end 910.
  A6, 4x6: 1470, 910 × 9, end 455. 5x8: 910 × 10, end 455.
  Rows stay on the regular 10-unit lattice here, and the latest-pass rule
  holds.

### 7.3 Page-out feed

`T_end` (§7.1) is the page feed total.

- **HQ, plain borderless, envelopes**: every page feeds to exactly
  `T_end`, whatever the content. The final `F` is `T_end − last pass`.
- **Plain bordered**: `T_end = 16720 + 40 · H600` (holds for all 9 sizes).
  The final `F` is `T_end − last pass` when the last band ends at or above
  `T_end` (`last + 209·80 ≤ T_end`). When the last band reaches past
  `T_end` there is no final `F`; the page total is then the last pass
  position (`k100`: 284 240, `edge-a4`: 289 440). `FF` still ends the page.
- A blank page is `F`s to `T_end` and `FF` (`white`).

### 7.4 Per-pass `D`

- **Plain colour (`I 0x41`), bidirectional on**, every border mode: `D` is
  emitted before every pass. `D 00` on every K-only pass (120 of 120), and
  `D FF` on colour passes (317 of 322). The 5 exceptions are mostly-K
  passes on `edge-marks` pages. The Windows driver decides by ink density per
  tile (§7.0).
- **Duplex2** (`2S 02`): `D 00` on every pass (Linux filter; Windows mixes
  `00` and `FF`).
- **Plain mono (`I 0x40`)**, **HQ** (both border modes), and
  **bidirectional off** (header `D FF`): no per-pass `D`.

### 7.5 HQ mono

`corm=Mono` on Glossy (`hq-mono`) produces the same stream as HQ colour:
`I 0x31`, `R 03 06`, `US 00 01 00 53`, four planes, and the grey ramp is
composite C+M+Y with an empty K plane (5004 inked rows each in C, M and Y,
0 in K). It is not a mono mode. The Windows driver and `libbrj` do the same
with the paper's grey lattice (§7.7).

### 7.6 Ink limits per media

Brother's filter never fills a solid area with the top drop level. Mean
ink per plane, as a fraction of the top level (4 plain, 3 HQ), inside the
solid patches of `cmyk-patches` (cases `base`, `md-*`, `thick`) and the
pure-black pages (`k100`, `square-*`, `tall-hq`). Every plain
case gives the same numbers, and so does every `reso` on one HQ media:
the limit depends only on the media.

| media (`N 05`) | C | M | Y | K | pure black (sum) | source of the sum |
|---|---|---|---|---|---|---|
| Plain 0 | 0.570 | 0.572 | 0.587 | 0.940 | K 0.940 | `k100`, `square-*-plain` |
| Inkjet / BP60 Matte 1 | 0.191 | 0.195 | 0.243 | — | 0.458 | derived |
| Glossy 6 | 0.219 | 0.250 | 0.250 | — | 0.524 (C .184 M .160 Y .179) | `square-*-glossy`, `tall-hq` |
| BP71 Glossy 7 | 0.236 | 0.267 | 0.267 | — | 0.561 | derived |
| Transparencies 4 | 0.150 | 0.189 | 0.182 | — | 0.380 | derived |

- A solid primary leaves about 28 % of dots empty and puts most of the
  rest at levels 3–4 (plain `base`, C patch: 0 27.9 %, 1 5.8 %, 2 1.0 %,
  3 39.8 %, 4 25.4 %).
- HQ black is composite. Its sum is below the sum of the three plane
  limits, so HQ needs a total cap as well. "Derived" sums use glossy's
  ratio (0.524 / 0.719 of the plane-limit sum); no pure-black capture
  exists on those media.
- Plain total is capped at 1.50, the largest sum in Brother's `grey-ramp`
  (75 % grey: C .33 M .30 Y .36 K .50). With 100 % GCR our plain output
  never reaches it.
- **`brother-color-match=printer`** on plain paper. The rest of this section
  describes this option, the only use of these limits (`libbrj/color.c`): each
  plane is scaled by its limit, then all planes together if their sum passes
  the cap. Everything else follows §7.7. C, M and Y go up to **0.70**, not
  the filter's 0.57–0.59. The printer's own rendering is stronger than the
  filter: scanned side by side, its solid C, M and Y match native patches at
  0.72–0.75. On large solid areas 0.75 rippled the paper a little more than
  the printer's own print until it dried, so the limit is 0.70, at a predicted
  cost of under 1 % in colour intensity. K and the 1.50 total are unchanged.
  `stationery-heavyweight` uses the same values, unmeasured.
- **Stationery calibration.** Plain colour uses a table of ink per sRGB
  colour, fitted so that native patches scan like the same patches printed by
  the printer's own renderer. Method, results and limits are in
  [the calibration record](../acceptance/recovery-and-calibration.md#matching-the-printers-own-rendering-2026-12-25).
  - **Inputs.** `docs/calibration/stationery-scan.json`: scans of both
    renderings and of known ink mixtures. The starting point is Brother's
    filter (`stationery.json`, `stationery-dark.json`), measured from
    `run-filter.sh` output with `measure.py`.
  - **Fit.** `fit_scan.py` writes `stationery-fit.json`;
    `gen-color-table.py` turns it into `libbrj/color_calibration.h`.
    Interpolation is trilinear in HSV: 11 neutral steps plus 6 hues ×
    6 saturations × 5 values. Below saturation 0.05 colours blend into the
    neutral axis, and below value 0.1 they converge on black. No Brother
    file is shipped.
  - **Scope.** Measured for colour on `stationery` at normal quality. Other
    plain-colour settings use the same table with their quality scaling. Mono
    uses black ink by brightness.

### 7.7 Brother's tables and method

From the decompiled Windows driver (`breni13a.dll`) and Linux filter. For
plain paper both hold the same tables and the same algorithm.
`libbrj/dots.c` and `libbrj/ink.c` implement it; `tests/tools/test_plain_exact.py` runs the
kernel alone on the filter's page area and compares every dot with its captures: 0 differences on `base`, `k100`,
`grey-ramp`, `rgb-ramp`, `photo-like`, `mono` and `k100-mono`.

It was also compared with Windows' own code: a private harness maps
`breni13a.dll`, lets it pick and load its tables, and calls its plain-paper
kernel on the same pixels. Colour patches, random noise and gradients, in
colour and grey, on A4, C5 and two-sided A4 with and without the 180° turn,
each with and without one printer's head data: 0 differing dots. The harness
handed both sides the page as one piece, which Windows does not do, so it
proves the kernel but not the page.

Whole pages follow §7.0. Every captured job at the dialog's default
colours that prints graphics comes out byte for byte the same, but for the login name
(`tests/tools/test_windows_exact.py`; `cases.py` lists each job and what is
not covered).

At Normal quality the input is the imageable area at 600×600 dpi and the output
is 600×300 dpi.

1. **Colour.** 254 counts as 255. A 17³ RGB lattice gives C, M, Y, K
   (0–1023) by tetrahedral interpolation; the lattice is the driver's
   "Vivid", its default for plain paper. Mono uses
   `255 − (30R + 59G + 11B)/100` and a curve of its own, K only (two-sided
   pages differ, see below).
2. **Ink curves**, one for C, M and Y and one for K. If the sum passes 1148,
   C, M and Y are scaled down to fit.
3. **Vertical smoothing.** Row *k* is (line 2k−1 + 2 × line 2k + line 2k+1)/4.
4. **Head correction** (§7.8), Windows only: × droplet factor.
5. **Error diffusion**, serpentine, with noise-modulated thresholds, over the
 columns between each band's leftmost and rightmost ink (the Linux filter:
   the page's). Dot sizes 1–4 stand
   for 166, 235, 489 and 1023 ink (K: 195, 209, 465, 1023).

Details that change dots:

- The noise field is 256×256, mirrored per plane. Its row, the three-row error
  phase and the direction count rows, but not those of white bands (§7.0; the
  Linux filter has no bands and counts every row).
- The error rows start at 0, except cyan's, which starts from a fixed table.
- The Linux filter takes the page's full width as the right ink edge. The
  Windows driver trims it, and so does `libbrj`.
- 808 of the 39 304 interpolation weights are one lower than the formula gives
  (rounding in Brother's generator); `brj_ink_weight_fix` keeps them.

Two cases have numbers of their own:

- **Envelopes:** black uses the ink levels of C, M and Y.
- **Two-sided pages**, front and back: tables from `BRPRI13AH.BCM`
  (blocks `8811` colour, `8801` grey, `C811` curves), a total limit of 868,
  dot sizes of 182, 227, 466 and 1536 ink (K: 173, 226, 448, 1536) and stronger
  noise. **Greyscale pages are mixed from all four inks** and sent as colour
  (`I 41`). A page turned by 180° is read bottom-up but dithered left to right;
  the finished rows are then mirrored.

**Draft** (`205`) works on a 300 dpi page. Each pixel gives two dots across, in
one row; there is no vertical smoothing and no droplet factor. Dots have three
sizes, in 2 bits: 322, 499 and 1023 ink (K: 431, 458, 1023). The error diffusion
is the same. One-sided pages have a lattice and curves of their own and a limit
of 3072, two-sided ones blocks `8810`, `8800`, `C810` and `E810` and a limit of
1512. A program on Windows draws the page at 300 dpi itself; `libbrj` averages
600 dpi input two by two.

**Photographic** on plain paper (`500`) works at 600 dpi and prints 1200×1200:
each pixel gives two dots across and two rows, the first left to right, the
second back. No smoothing; the droplet factor applies. The noise is capped at
1535 instead of 255. Dot sizes stand for 732, 1249 and 1536 ink (K one-sided and
two-sided: 706, 1227, 1536); before noise they print from 0, 64 and 96. One-sided
pages have a limit of 1020, two-sided ones blocks `8813`, `8803`, `C813` and
`E813` and a limit of 728. The dialog prints it one way (`D FF`).

**Other paper** takes the lattice, curves, limit, dot sizes and noise from its
own file and prints natural colour by default:

| Paper | File | Natural / vivid / grey | Limit |
|---|---|---|---|
| Inkjet, BP60 matte | `BRPRI13AA.BCM` | `8124` / `8114` / `8104` | 1144 |
| Glossy (`600` and `700`; `508`) | `BRPRI13AD.BCM` | `8424`, `8426`; `8427` | 1380; 1648 |
| BP71 (`600` and `700`; `508`) | `BRPRI13AE.BCM` | `8524`, `8526`; `8527` | 1592; 1792 |
| Transparency | `BRPRI13AF.BCM` | `8624` / `8614` / `8604` | 1004 |

The kernel is Photographic's; `508` gives one dot across per pixel instead of
two. Greyscale is mixed from the coloured inks through the grey lattice. Glossy
paper and transparencies take no black ink, inkjet paper does. The dialog's
Fast on glossy paper always prints both ways, Best only one.

**Ink-save** changes the RGB page first; the whole page is then one band. 0
counts as 1. For each colour, `a` is the mean of `255 - v` over 19 × 19 pixels
(rows first, each mean truncated; 255 beyond the page). `d` is 255 if
`v + a >= 255`, else `tone[v * 255 / (255 - a)]`, with Brother's own table of
`1 / (255 - a)`. If the sum of `d - v` over the three colours is positive,
`338 / 1024` of it is added to each colour; the result goes through a table that
lightens dark values a little. Solid areas fade to near white, thin lines stay.

**Colour enhancement** (`brj_filter_enhance`) also changes the RGB page first,
before ink-save, and keeps the bands. One table per colour maps a dark point to
0, a light point to 255 and the mean of the page to `128 + brightness`; contrast
moves both points. White balance and the red, green and blue settings scale the
colours so that near white becomes white. Density changes the chroma in CIE Lab,
pixel by pixel. The driver has mistakes that show in the dots, and matching it
means keeping them:

- The statistics count the first pixel of each band once for every pixel of the
  band. No other pixel counts. The driver counts before it turns a landscape
  page, so there it is the first pixel of the band's last line.
- The sum behind the mean is 32 bits wide and wraps on most pages.
- The search for the dark and light points reads the near-white counts instead
  of the main ones.
- If near white has no tint, white balance shifts the first colour only.

#### Ordered dither

The native Windows path defaults to error diffusion. The dither selection
is byte 0x23a on plain paper and 0x23b on the others. Windows accepts the
setting but retains diffusion above quality 0x4ff, with both stream flags
set (0x3000), or on slow-drying or two-sided plain paper. The printer's
own rendering and JPEG transfer do their own halftoning.

For plain one-sided Normal and Draft, `gen-ink-tables.py` checks the driver
hash and reads rows 0x8201 and 0x4205 at 0x53f040 and the 128×128 tile at
0x5a26e0. Normal uses four sizes and vertical smoothing. Draft uses three
sizes and doubles each input pixel horizontally. For each size, interpolate
from its starting threshold to its ink amount using integer division by
255. If the result exceeds the next starting threshold, switch to a
single-precision ramp ending at the largest dot's amount. The smallest
size's ramp starts at 1. Nozzle correction scales these thresholds by
14-bit fixed-point factors in table order (3, 2, 1, 4).

The tile reads (x,y), (127−x,y), (y,127−x), (127−y,127−x) for K,C,M,Y.
Use absolute x within the printable area, in dots. Count only processed
rows for y and carry the counter across bands and pages. Both wrap at 128.
The private `dither470` suite checks the accepted switches, grey, nonzero
origins, gaps, multiple pages, envelopes, borderless and calibrated jobs.
The matrix, audit470 and verify470 suites also cover the unchanged
Photographic and inkjet cases. The comparator is the one in §7.8.

### 7.8 Print head data

The Windows driver reads per-head data over port 9100 with PJL queries, which
print nothing: `@PJL DINQUIRE <name>` after a UEL, each answered with a quoted
hex string (last byte: 8-bit sum of the others) and a form feed.

| Name | Bytes | Meaning |
|---|---|---|
| `{K,C,M,Y}{1,2,3}PARAM{0,1,2}` | 100 + 100 + 11 | strength of nozzles 0–209, three tables per ink |
| `KCMYRATIO0…7` | 16 | weight per ink and dot size |
| `KCMYCORRECTION0…8` | 85 | five 17-byte entries: ratio row, then a table number per ink and dot size (3, 2, 1, 4) |
| `DROPLETCORRECTION0` | 8 | big-endian thousandths for K, C, M, Y |

- **Droplets:** ink × factor/1000, capped at 1023. The factor is lowered if the
  ink curve's end would pass full scale.
- **Nozzles:** the ink a dot stands for becomes
  `(v × weight/128 + 1023) × ink/1023`, so a strong nozzle places fewer dots.
  Strength bytes above F7 mean 4 × byte − 744. Thresholds do not change.
  On two-sided pages, whose largest dot counts for 1536, an offset taken from
  each table's 211th byte comes off `v` first (`brj_head_levels`). Plain
  Normal and Draft use correction entry 0. Bordered passes in those modes
  use nozzles 1–209, borderless pages and envelopes use 0–209.

The private `head470` suite contains 34 Windows file jobs. On the disposable
M0 queue we read back the binary values after each change. Each
`HEADPARAN0…2` holds 844 bytes (four 211-byte tables in KCMY order),
`HEADPARAW` holds 128 ratio bytes then 765 correction bytes, and
`HEADPARADC` holds the eight droplet bytes. The paired DEVMODEs differ
only at 0x740 and the checksum. Removing all five values restored the
original uncorrected output.

| Mode | Effect of setting 0x740 to 0 with calibration present |
|---|---|
| Plain Normal | Only droplet correction remains |
| Draft | Same output as the uncalibrated queue |
| Plain Photographic and glossy Photographic | No change, both use only droplet correction |

The photo kernel prepares adjusted weights in separate slots but subtracts
the original weights during diffusion. The saved calibration changed the
output from the uncalibrated baseline in all four modes. A synthetic change
to black nozzle 96 changed only black dots on the Normal page.

For incomplete queue controls we give `brj hbp -o head=FILE` a complete PJL
file representing the effective Windows values. Missing N0 or N1 disables
nozzle correction, missing N2 leaves that table zero, missing W selects
built-in weights and missing DC drops droplet correction. These are queue
experiments. The native service still rejects incomplete PJL replies and
uses a valid cached copy if available. JPEG transfer and printer colour
matching bypass these corrections.

The private manifest records the input files and tool hashes. All 34 cases
are compared byte for byte except for the Windows login field with
`tools/rig/print/windows/cmp.c` (SHA-256
`2c43be0d0ae0113c73ef58ff22a3b0f77646ca66f25d65127bb77ac0401fc1a1`).

The first version had no limits and filled solids at 0.94–1.0 on every media. The
first live page (plain A4 `cmyk-patches`) cockled under the cyan patch and
the head dragged a smear from it across the gap into the magenta patch.
