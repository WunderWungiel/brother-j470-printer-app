# Brother HBP print protocol — MFC-J470DW

Status: Phase 0, in progress. Facts here come from running Brother's own
filter offline in the `brj-rig-print` container (see `tools/rig/print/`).
No Brother code or data is copied into this repository.

## Filter pipeline (as installed by `mfcj470dwlpr-3.0.0-1.i386.deb`)

`/opt/brother/Printers/mfcj470dw/lpd/filtermfcj470dw` (shell, GPL-2+):

1. Spools stdin to a temp file and sniffs it with `file(1)`.
2. PostScript → `psconvertij2`; PDF → `pdf2ps` then `psconvertij2`; anything
   else → `a2ps` then `psconvertij2`.
3. `psconvertij2 <paperinfij2> <rc> <ImagingArea> <PaperDimension>` runs
   Ghostscript `-sDEVICE=ppmraw -r<BRResolution>`. The `-g` size comes from
   `paperinfij2` (600 dpi pixel sizes, halved at 300 dpi). The imaging box
   comes from `ImagingArea` (points). The output is a PPM stream.
4. `brmfcj470dwfilter -pi <paperinfij2> -rc <rc>` (i386 ELF, closed)
   converts the PPM into HBP on stdout. It loads colour tables from
   `inf/lut/BRPRI13A?.BCM` (11 files).

The rc file is `inf/brmfcj470dwrc` unless `$BRPRINTERRCFILE` or
`/var/tmp/lprng_mfcj470dw_rcname` overrides it.

## Filter options

`brprintconf_mfcj470dw -<flag> <value>` edits the rc file. The rig accepts
these as `flag=value` (`run-filter.sh in.ps out.hbp md=Plain pt=A4`).
Capitalised `Key=value` edits an rc key directly.

| flag | rc key | values (default **bold**) |
|---|---|---|
| `md` | Media | PlainDuplex, **Plain**, Inkjet, BrotherGlossyR (BP71), BrotherBP60Matte, Glossy, Transparencies, HagakiAtena, HagakiUra, PrintableDisc |
| `reso` | BResolution | PlainFast, **PlainNormal**, Fast, Normal, Photo, Best (DiscSlow, DiscNormal for disc) |
| `bidir` | BiDirPrint | OFF, **ON** |
| `pt` | PaperType | A4, BrA4_B, **Letter**, BrLetter_B, Legal, Executive, B5, A5, A6, BrA6_B, BrPostC4x6_S, BrPostC4x6_B, BrIndexC5x8_S/_B, BrPhotoL_S/_B, BrPhoto2L_S/_B, Postcard, BrHagaki_B, DoublePostcardRotated, EnvC5, Br12cmDisc_B, EnvDL, Env10, EnvMonarch, EnvYou4, EnvChou3, EnvChou4, EnvC6 (`_B` = borderless) |
| `thick` | PaperThick | **Regular**, Thick, Env |
| `corm` | ColorOrMono | **Color**, Mono |
| `cm` | ColorMatch | Natural, **Vivid**, None |
| `jpeg` | JpegPrinting | **Recommended**, QualityPrior, SpeedPrior |
| `ht` | HalfTone | **Diffusion**, Dither |
| `ce` | ColorEnhance | **OFF**, ON |
| `sd` | SlowDrying | **OFF**, ON |
| `duplex` | BRDuplex | **None**, DuplexNoTumble (long edge), DuplexTumble (short edge) |
| `duplexmode` | BRDuplexMode | **Normal**, Duplex1, Duplex2 |
| `brit` `cont` `red` `green` `blue` | Brightness, Contrast, RedKey, GreenKey, BlueKey | −20…20, **0** |
| — | BRResolution | **600** (no flag; read by `psconvertij2` for the gs render dpi) |

The function file `inf/brmfcj470dwfunc` lists these selections. Its
`[Constraint]` section is empty.

### Open questions
- With a blank A4 page, `BRResolution=300 reso=Fast` gave output
  byte-identical to the default. Task 2 must find out whether the
  resolution sent to the device follows `BResolution` (quality) rather
  than `BRResolution`.

## First look at the byte stream (blank A4, defaults)

- 4608 bytes of `0x00` preamble.
- `ESC | 01 00 0C`, `ESC @`, `ESC | 01 00 0C`, then `R 02 01`.
- `IAM` followed by short tagged fields (`D`, `N`, `P`, `T`, `s`, `S`, `J`,
  `F`, `y`, `U`, `Q`, `Y`, `X` …).
- Raster area (zero-filled for a blank page).
- Trailer: `IAF` followed by repeated `F ff 7f`, then `xr 0C ESC @`.

The full grammar is still to be written (Task 2).
