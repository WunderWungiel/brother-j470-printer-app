# MFC-J470DW Printer Application — Phase 2 Implementation Plan (native HBP printing)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The service prints by encoding Brother HBP itself and sending it to
the device over raw 9100. This unlocks 600 dpi input, draft/high/photographic
quality, every Brother media type, borderless on the sizes that allow it,
duplex and ink-save. Phase 1's pass-through stays available behind one
switch.

**Architecture:**
- Everything Brother-specific stays in `libbrj` (no PAPPL dependency):
  - option resolution (`hbp_settings`);
  - colour conversion, resampling and halftoning (`color`, `halftone`);
  - row compression and stream writing (`hbp_compress`, `hbp_writer`);
  - a job API that spools HBP pages and sends them with retries
    (`hbp_job`, `net`).
- `src/driver.c` picks native or pass-through per job and maps PAPPL options
  onto `brj_hbp_request_t`.
- A new `brj` CLI encodes a PWG raster file to HBP. Tests use it to compare
  our output against Brother's captures structurally.

**Tech Stack:** C17, meson ≥ 1.3, PAPPL 1.4.12 (installed), libcups 2.4,
Ghostscript 10 (host, test-only), Python 3 stdlib (tests and tools).

**Spec:** `docs/superpowers/specs/2026-11-27-mfc-j470dw-printer-app-design.md`
(§7.2 Printing, §8 phase 2). Protocol facts: `docs/protocol/hbp.md`.
Phase 1 plan: `docs/superpowers/plans/2026-11-27-phase0-1-recon-and-skeleton.md`.

## Global Constraints

Every Phase 0–1 global constraint still applies. In particular:

- **Brother code:** no Brother binary, LUT or data file is shipped,
  installed or loaded. Tables in `libbrj` are values we measured from
  captures (allowed by spec §7.8). Never copy bytes out of a `.BCM`/`lut`
  file.
- **Fixtures:** Brother captures stay in `fixtures/private/` (gitignored).
  Tests that need them skip when they are absent. Only synthetic data goes
  in `tests/data/`.
- **Ask the owner before every job sent to the real printer.** This
  includes any HBP stream, even a one-line test. Read-only IPP queries need
  no permission.
- **Device addressing:** `BRW2C337A54A224.local`. Never the IP.
- **Device URI:** stays `brj-ipp://<host>:631/ipp/print` (spec §7.2,
  "Device URI"). The raw port is derived: `<host>:9100`. Existing
  `state.conf` files must keep working unchanged. No migration.
- **Names:** driver `brother_mfcj470dw`; make-and-model `Brother MFC-J470DW`;
  library prefix `brj_`; vendor attributes `brother-quality`,
  `brother-ink-save`, `brother-rendering`.
- **Anti-goal (spec §5):** HBP output must not look worse than pass-through
  at equal settings. If it does, `brother-rendering-default` ships as
  `printer`.
- **Build flags:** `warning_level=3`, `werror=true`. No new runtime
  dependencies.

## Review Focus

1. **Option combinations the device can't do.** Examples: borderless on A5,
   duplex on glossy, short-edge duplex on A6, transparency borderless,
   photographic on plain paper. A reasonable person expects the job to
   print with the nearest valid setting and a logged warning, not to fail.
   Tests: Task 2 (`settings_borderless_unsupported_size`,
   `settings_duplex_non_plain`, `settings_short_edge_forbidden_size`,
   `settings_transparency_no_borderless`, `settings_photo_on_plain`).
2. **An existing install upgraded from Phase 1.** Its `state.conf` holds a
   `brj-ipp://` URI and Phase 1 printer defaults. After the upgrade it must
   print natively to `<host>:9100` with no manual step.
   Test: Task 8 smoke test starts from a pre-seeded Phase 1 `state.conf`.
3. **Connection drops mid-stream, or the job is cancelled during sending.**
   Retrying after any bytes reached the printer would print a partial page
   and then the whole job again. Retry only failed connects. After a
   partial send, fail with a clear message, close the socket and delete the
   spool.
   Tests: Task 6 (`hbp_no_retry_after_partial_send`,
   `hbp_cancel_during_send`, `hbp_spool_cleanup`).
4. **Large HQ photo pages.** An A4 page at 1200×2400 is about 270 MB of
   packed planes. The writer must stream with a bounded window, never
   buffering a page.
   Test: Task 4 (`writer_hq_bounded_buffer`).
5. **Odd geometry from PAPPL.** Examples: an odd pixel width, input wider or
   taller than the imageable area, a 300 dpi raster on a 600-dpi grid, a
   page shorter than one pass, a totally blank page. The output must be
   cropped or padded to the layout, never overrun a buffer, and must still
   feed the page out.
   Tests: Task 5 (`resample_odd_width`, `resample_crop_oversize`), Task 4
   (`writer_blank_page`, `writer_short_page`).

---

## Facts this plan relies on (already checked against the captures)

These were read from `fixtures/private/hbp` while writing this plan. Task 1
writes them into `hbp.md`.

- **HQ rows are not 4 bits/pixel.** In every HQ capture (`I 0x31`: glossy,
  inkjet, transparency), each decompressed byte holds four 2-bit values
  (0–3), spread evenly over all four positions (bytes such as `0x88`,
  `0x22`, `0xc0`, `0x03`). Rows are still 2404 bytes for A4. So HQ is most
  likely **1200 dpi across, 2 bits per pixel, levels 0–3**. `hbp.md` §4.3
  currently says 4 bpp for every mode, which is wrong for HQ. Plain mode
  (`I 0x41/0x40`) really is 4 bpp with levels 0–4.
- The page feed total is constant per size and border mode, not per
  content: A4 bordered 291 440, A4 borderless 289 920, DL 166 720.
- Ink-save is **not** a Linux filter option. Phase 2 implements it in our
  own pipeline.

---

## File Structure

```
libbrj/model.h, model.c          + per-size HBP layout, media-type table (struct)
libbrj/hbp_settings.h, .c        request (IPP-level) → resolved HBP settings, downgrades
libbrj/color.h, color.c          sRGB/sGray line → device CMYK planes (GCR, ink scale), resampling
libbrj/halftone.h, halftone.c    streaming serpentine error diffusion to N levels, packing
libbrj/hbp_compress.h, .c        row compression (zero-run + literal)
libbrj/hbp_writer.h, .c          page header, pass scheduler (plain bands / HQ interleave), feeds
libbrj/hbp_job.h, hbp_job.c      begin/start_page/write_line/end_page/finish/abort, spool, copies, send
libbrj/net.h, net.c              raw TCP connect with timeout + full writes
src/brj.c                        CLI: `brj hbp`, `brj send`, `brj status`
src/driver.c                     native/pass-through switch, vendor attrs, new driver data
tests/hbp_decode.h               test-only C decoder (header fields, passes, rows → planes)
tests/test_hbp_*.c, test_color.c, test_halftone.c, test_net.c
tests/tools/test_hbp_encoder.py  fixture comparison: brj hbp vs Brother captures
tests/integration/fake9100.py    raw-socket sink for the smoke test
tools/rig/print/capture-matrix.sh  + Phase 2 gap cases
docs/protocol/hbp.md             §4.3 corrected, new §7 "Layout tables"
docs/usage.md                    native printing, options, the rendering switch
```

---

### Task 1: Close the HBP gaps (rig only, no printer)

**Files:**
- Modify: `tools/rig/print/capture-matrix.sh`, `tools/rig/print/pages.py`
- Modify: `tools/hbpdump.py`, `tests/tools/test_hbpdump.py`
- Modify: `docs/protocol/hbp.md`

**Interfaces:**
- Produces:
  - `hbp.md` §4.3 corrected for the HQ pixel format.
  - `hbp.md` §7 "Layout tables". Tasks 2 and 4 copy their values from
    this section and nowhere else. It holds one row per (model size ×
    {bordered, borderless where allowed}) with these columns:
    - `s`;
    - `S[0..3]`;
    - imageable width in device pixels (plain 600 dpi, HQ 1200 dpi);
    - left offset of the imageable area from the page's left edge, at
      600 dpi;
    - top offset of the first printable line from the page top, at
      600 dpi;
    - rows per pass and pass feed;
    - page `feed_total`;
    - HQ ramp-in and ramp-out feed lists, where present.
  - §7 "Start rule": for each mode, the formula that relates the first `F`
    to the first inked row, and whether the first passes start above the
    content with blank nozzles. It is measured on `edge-marks` and on a
    square shifted down by 0, 1 and 2 inches.
  - §7 "Per-pass D": when `D` is emitted, and its value, for plain, plain
    borderless and HQ.
  - §7 "HQ mono": what Brother emits for `corm=Mono` on Glossy (mode byte,
    planes).
  - `hbpdump.py`: decodes HQ rows as 2 bpp. `page_resolution` reports
    `(1200, 2400)` for HQ. `IMAGEABLE_WIDTH_600` gains an entry per size
    code.

**New capture cases** (add to `capture-matrix.sh`; each is a one-page
`cmyk-patches` or `edge-marks` page unless noted):
- Every model size not yet captured, bordered: `Executive`,
  `BrIndexC5x8_S`, `BrPhotoL_S`, `Env10`, `EnvMonarch`, `EnvC5`. For 5x7
  use `BrPhoto2L_S`.
- Borderless, each `_B` the PPD offers that matches a model size: `BrA4_B`,
  `BrLetter_B`, `BrA6_B`, `BrPostC4x6_B`, `BrIndexC5x8_B`, `BrPhotoL_B`,
  `BrPhoto2L_B`. Capture each on Plain and on Glossy.
- `edge-marks` in HQ (Glossy, A4 bordered and 4x6 borderless).
- `hq-mono`: Glossy, `corm=Mono`, `grey-ramp`.
- `square-0in`, `square-1in`, `square-2in` (a 1-inch square at 0/1/2 in
  from the top margin) on Plain and on Glossy. Add these pages to
  `pages.py`.
- `tall-hq`: Glossy, `k100`, to see whether HQ has a ramp-out at the page
  end.

- [ ] **Step 1:** Add the cases and pages. Run `tools/rig/print/capture-matrix.sh`.
  Expected: `manifest.json` lists the new cases, and every `.hbp` is
  non-empty.
- [ ] **Step 2:** Add tests to `tests/tools/test_hbpdump.py` (skip if the
  fixtures are absent):
  - `test_hq_pixel_format`: in `md-glossy-photo` every decompressed byte's
    four 2-bit fields are in 0..3, at least one byte has two non-zero
    fields, and `page_resolution` is `(1200, 2400)`.
  - `test_plain_levels`: in `base` every nibble is in 0..4.
  - `test_feed_total_per_size`: every capture of the same (size, border)
    has the same `feed_total`. A4 bordered is 291440, A4 borderless 289920
    and DL 166720.
  - `test_strict_all_captures` still passes on the extended manifest.

  Run: `python3 -I -m unittest discover tests/tools -v`. Expected: the new
  tests FAIL.
- [ ] **Step 3:** Update `hbpdump.py` until all the tests pass.
- [ ] **Step 4:** Measure and write `hbp.md` §7. Correct §4.3: HQ is
  2 bpp, levels 0–3, 1200 dpi across. Confirm 1200 with `edge-marks` HQ,
  where the crop-mark spacing in pixels must equal 2× the plain-mode
  value. If any table cell can't be measured, write "unmeasured" there and
  list it under §5 "Open". Task 2 then leaves that size out of the HBP
  table, and that size falls back to pass-through.
- [ ] **Step 5:** Commit:
  `git add tools/rig/print tools/hbpdump.py tests/tools docs/protocol/hbp.md && git commit -m "recon: HBP layout tables, HQ 2-bpp pixel format, gap captures"`

### Task 2: Model tables and option resolution

**Files:**
- Modify: `libbrj/model.h`, `libbrj/model.c`, `tests/test_model.c`
- Create: `libbrj/hbp_settings.h`, `libbrj/hbp_settings.c`, `tests/test_hbp_settings.c`
- Modify: `libbrj/brj.h`, `meson.build`, `src/driver.c` (only where it
  reads `media_types`, so the build stays green)

**Interfaces:**
- Consumes: `hbp.md` §2 (valid combinations) and §7 (layout tables).
- Produces:

```c
// model.h
typedef struct brj_hbp_layout_s {
  bool valid;              // false: size not measured; HBP falls back to pass-through
  uint8_t size_code;       // header 's'
  int16_t S[4];            // header 'S', upright page
  unsigned width_px;       // imageable width in plain-mode pixels (600 dpi)
  unsigned left_px;        // imageable left edge from page left, 600 dpi
  unsigned top_px;         // first printable line from page top, 600 dpi
  unsigned feed_total;     // 1/24000 in per page
} brj_hbp_layout_t;

typedef struct brj_media_size_s {
  const char *pwg_name; int width, length; bool borderless;   // unchanged
  bool envelope;           // forces thickness Env
  bool short_edge_ok;      // hbp.md §2: short-edge duplex allowed
  brj_hbp_layout_t hbp, hbp_borderless;
} brj_media_size_t;

typedef struct brj_media_type_s {
  const char *pwg;         // IPP media-type keyword
  uint8_t hbp_media;       // header 'N 05'
  uint8_t thickness;       // header 'N 04' (0 Regular, 2 Thick)
  bool hq;                 // uses HQ mode
  bool borderless_ok, duplex_ok;
} brj_media_type_t;
// brj_model_t.media_types becomes const brj_media_type_t *; resolutions becomes {300, 600}.
const brj_media_type_t *brj_model_find_type(const brj_model_t *m, const char *pwg); // NULL if absent

// hbp_settings.h
typedef enum { BRJ_HBP_PLAIN, BRJ_HBP_HQ } brj_hbp_mode_t;
typedef enum { BRJ_DUPLEX_NONE, BRJ_DUPLEX_LONG, BRJ_DUPLEX_SHORT } brj_duplex_t;

typedef struct brj_hbp_request_s {
  const char *media, *media_type, *sides;   // IPP keywords; NULL = default
  bool color;
  ipp_quality_t quality;
  bool photographic;       // brother-quality=photographic
  bool ink_save;           // brother-ink-save=on
  bool borderless;         // all four media-col margins are 0
} brj_hbp_request_t;

typedef struct brj_hbp_settings_s {
  brj_hbp_mode_t mode;
  bool color, use_k, bidir, borderless;
  brj_duplex_t duplex;
  const brj_media_size_t *size; const brj_media_type_t *type;
  const brj_hbp_layout_t *layout;          // &size->hbp or &size->hbp_borderless
  uint8_t hbp_media, thickness;
  uint8_t R[2], I, P[3], US[4];
  unsigned rows_per_pass, pass_feed;       // from layout table / mode
  unsigned x_dpi, y_dpi, bits, levels;     // plain 600,300,4,4; HQ 1200,2400,2,3
  unsigned width_px;                       // device pixels per row (HQ = 2 * layout->width_px)
  float ink_scale;                         // 1.0; draft x0.8; ink-save x0.7
  char warning[256];                       // "" unless the request was downgraded
} brj_hbp_settings_t;

// false only when HBP can't print this at all (unknown or unmeasured size); err says why.
bool brj_hbp_resolve(const brj_model_t *m, const brj_hbp_request_t *rq,
                     brj_hbp_settings_t *out, char *err, size_t errlen);
```

**Media types** (PWG keyword → Brother media; codes from `hbp.md` §4.2):

| keyword | Brother | `N 05` | thick | HQ | borderless | duplex |
|---|---|---|---|---|---|---|
| `stationery` | Plain / PlainDuplex | 0 | 0 | no | yes | yes |
| `stationery-heavyweight` | Plain, Thick | 0 | 2 | no | yes | no |
| `stationery-inkjet` | Inkjet | 1 | 0 | yes | yes | no |
| `photographic-matte` | BP60 Matte | 1 | 0 | yes | yes | no |
| `photographic-glossy` | Other Glossy | 6 | 0 | yes | yes | no |
| `photographic-high-gloss` | BP71 | 7 | 0 | yes | yes | no |
| `transparency` | Transparencies | 4 | 0 | yes | no | no |

**Resolution rules** (in this order; every downgrade appends a sentence to
`warning`):
1. Unknown `media` → error. A size whose layout is `valid == false` →
   error. A NULL size → A4.
2. Unknown or NULL `media_type` → `stationery`.
3. `photographic` on a non-HQ type → ignored, with a warning ("photographic
   quality needs photo or inkjet paper").
4. `mode` = HQ if `type->hq`, else plain.
5. Borderless if requested and `size->borderless`, `type->borderless_ok`
   and `size->hbp_borderless.valid`. Otherwise bordered, with a warning.
6. Duplex if `sides` is two-sided and `type->duplex_ok`, and for short edge
   also `size->short_edge_ok` and not borderless. Otherwise one-sided, with
   a warning.
7. `thickness` = 4 if `size->envelope`, else `type->thickness`.
8. Plain: `R=02 01`, `US=02 01 00 51`. `I` is 0x41 for colour, 0x40 for
   mono. `P = 80 01 D1` bordered, or `80 00 D1` borderless or envelope.
   Rows/feed are 209/16720, or 210/16800 for borderless and envelopes.
9. HQ: `R=03 06`, or `03 04` on transparency. `US=00 01 00 53`, `I=0x31`.
   `P = 80 07 D1` bordered, `80 00 CA` borderless. Rows/feed are 203/2030.
   Mono on HQ follows `hbp.md` §7 "HQ mono".
10. `use_k` = plain mode and not HQ (Brother never uses K on non-plain
    media).
11. `bidir` is true, except `quality == IPP_QUALITY_HIGH` in plain mode
    (unidirectional, for better registration).
12. `ink_scale` = 1.0 × 0.8 for `IPP_QUALITY_DRAFT` × 0.7 for `ink_save`.

- [ ] **Step 1:** Update `tests/test_model.c`:
  - `res_300_600`: resolutions are `{300, 600}`;
  - `types_count`: 7 media types;
  - `find_type_bp71`: `photographic-high-gloss` has `hbp_media == 7`;
  - `a4_layout`: A4 `hbp.size_code == 1`, `S == {63,74,70,11}`,
    `width_px == 4808`, `feed_total == 291440`;
  - `a4_borderless_layout`: `S == {-12,-95,12,-95}`, `feed_total == 289920`;
  - `dl_envelope`: DL has `envelope`, `size_code == 10`, `S[0..1] == 505,517`;
  - `a6_no_short_edge`: A6 has `short_edge_ok == false`, and A4 has it true.

  Keep every Phase 1 test, but replace `res_300`.
- [ ] **Step 2:** Write `tests/test_hbp_settings.c`:
  - `settings_a4_plain_color`: stationery, A4, colour, normal. Expect
    PLAIN, `I 0x41`, `P {0x80,1,0xD1}`, `rows_per_pass` 209, `pass_feed`
    16720, `use_k`, `bidir`, empty warning.
  - `settings_mono`: `I 0x40`.
  - `settings_glossy_hq`: HQ, `R {3,6}`, `I 0x31`, `US {0,1,0,0x53}`,
    `x_dpi` 1200, `bits` 2, `levels` 3, `!use_k`, `width_px` 9616.
  - `settings_transparency_R`: `R {3,4}`.
  - `settings_borderless_4x6_glossy`: borderless, `P {0x80,0,0xCA}`,
    layout is `hbp_borderless`.
  - `settings_borderless_unsupported_size`: A5 borderless. Expect bordered,
    `warning` contains `"borderless"`.
  - `settings_transparency_no_borderless`: bordered, with a warning.
  - `settings_duplex_non_plain`: glossy plus two-sided-long-edge. Expect
    `BRJ_DUPLEX_NONE` and a warning.
  - `settings_short_edge_forbidden_size`: A6 short edge. Expect NONE and a
    warning.
  - `settings_duplex_long_a4`: `BRJ_DUPLEX_LONG`, no warning.
  - `settings_envelope_thickness`: DL on stationery gives `thickness` 4.
  - `settings_heavyweight`: thickness 2, media 0.
  - `settings_photo_on_plain`: photographic on stationery stays PLAIN, with
    a warning.
  - `settings_high_unidirectional`: plain plus high gives `!bidir`.
  - `settings_ink_scale`: draft plus ink-save gives `ink_scale` within
    1e-6 of 0.56.
  - `settings_unknown_size`: `"iso_a3_297x420mm"` returns false, and `err`
    is non-empty.
  - `settings_unknown_type`: `"foo"` resolves as stationery.
- [ ] **Step 3:** Run `meson test -C build model hbp_settings`. Expected:
  FAIL.
- [ ] **Step 4:** Implement the tables from `hbp.md` §7 and the rules
  above. Update `driver.c`'s media-type loop to use `->pwg`.
- [ ] **Step 5:** Run `meson test -C build`. Expected: all PASS, including
  `service-smoke`.
- [ ] **Step 6:** Commit: `git commit -m "libbrj: HBP layout tables and option resolution"`

### Task 3: Row compression and the test decoder

**Files:**
- Create: `libbrj/hbp_compress.h`, `libbrj/hbp_compress.c`
- Create: `tests/hbp_decode.h` (header-only, test-only), `tests/test_hbp_compress.c`

**Interfaces:**
- Produces:

```c
// hbp_compress.h
// Worst case for n input bytes: n + n/7 + 2.
size_t brj_hbp_compress_bound(size_t n);
// Encodes row (n bytes) into out; returns the payload length. Returns 0 when
// the row is all zero (the caller emits 'Z').
size_t brj_hbp_compress_row(const uint8_t *row, size_t n, uint8_t *out);

// tests/hbp_decode.h: parses a whole HBP job from memory.
typedef struct { uint8_t s, media, thickness, R[2], I, P[3], US[4], dup_mode, dup_side; bool bidir_off;
                 int16_t S[4]; bool has_duplex; } hbpd_header_t;
typedef struct { unsigned feed_before; int D; /* -1 absent */ unsigned slots;
                 uint8_t **rows; /* slots entries, NULL = Z */ size_t *row_len; } hbpd_pass_t;
typedef struct { hbpd_header_t h; hbpd_pass_t *passes; size_t num_passes; unsigned feed_total; } hbpd_page_t;
typedef struct { hbpd_page_t *pages; size_t num_pages; char error[128]; } hbpd_job_t;
bool hbpd_parse(const uint8_t *d, size_t n, hbpd_job_t *out);   // grammar of hbp.md §4, strict
size_t hbpd_unpack_row(const uint8_t *payload, size_t len, uint8_t *out, size_t cap);
void hbpd_free(hbpd_job_t *j);
```

**Encoding choice** (any valid encoding decodes the same; this one is
simple and close to optimal):
- walk the row; take a zero run `z` (cap 31) then a literal run `l`
  (cap 7) of bytes up to the next run of ≥ 2 zeros;
- emit `(l << 5) | z` and the literals;
- stop at the last non-zero byte. Trailing zeros are implicit, because
  the decoder pads to the row width.

**`hbp_decode.h` must reject:** a `G` before a pass start, a literal that
overruns its payload, a `G` length longer than the remaining bytes,
unknown command bytes, and a job not framed by `NUL×4608 ESC| ESC@ … ESC@`.

- [ ] **Step 1:** Write `tests/test_hbp_compress.c`:
  - `compress_zero_row`: returns 0;
  - `compress_single_byte`: `{0,0,0,5}` encodes as `{0x23, 0x05}`;
  - `compress_long_zero_run`: 40 zeros then `0x11` encodes as
    `{0x1F, 0x29, 0x11}`;
  - `compress_long_literal`: 10 non-zero bytes give 2 control bytes;
  - `compress_roundtrip_random`: 1000 rows with seed 1, lengths 1..2404,
    ~70 % zeros. `hbpd_unpack_row` padded to n equals the input, and the
    length is ≤ `brj_hbp_compress_bound(n)`;
  - `decode_rejects_overrun`: payload `{0xE0, 1, 2}` fails.
- [ ] **Step 2:** Run `meson test -C build hbp_compress`. Expected: FAIL.
- [ ] **Step 3:** Implement both files.
- [ ] **Step 4:** Run the test. Expected: PASS.
- [ ] **Step 5:** Commit: `git commit -m "libbrj: HBP row compression, test decoder"`

### Task 4: Stream writer and pass scheduler

**Files:**
- Create: `libbrj/hbp_writer.h`, `libbrj/hbp_writer.c`, `tests/test_hbp_writer.c`

**Interfaces:**
- Consumes: `brj_hbp_settings_t` (Task 2), `brj_hbp_compress_row` (Task 3),
  `hbp_decode.h` (Task 3, tests only).
- Produces:

```c
typedef bool (*brj_write_fn)(void *ctx, const void *buf, size_t len);

bool brj_hbp_write_prologue(brj_write_fn fn, void *ctx);   // NUL×4608, ESC|, ESC@
bool brj_hbp_write_epilogue(brj_write_fn fn, void *ctx);   // ESC@

typedef struct brj_hbp_writer_s brj_hbp_writer_t;
brj_hbp_writer_t *brj_hbp_writer_new(const brj_hbp_settings_t *s, brj_write_fn fn, void *ctx);
// side: 0 simplex, 1 front, 2 back. rotated: page is emitted 180° turned
// (top/bottom S swapped); the caller has already turned the pixels.
bool brj_hbp_writer_page_begin(brj_hbp_writer_t *w, int side, bool rotated);
// One device row (s->y_dpi), top to bottom from the layout's first printable
// line. planes[i] holds packed pixels (s->bits per pixel, MSB first,
// s->width_px pixels); planes is C,M,Y,K (colour) or K only (mono); NULL = blank.
bool brj_hbp_writer_row(brj_hbp_writer_t *w, const uint8_t *const *planes);
bool brj_hbp_writer_page_end(brj_hbp_writer_t *w);   // flushes passes, feeds out to layout->feed_total, FF
size_t brj_hbp_writer_buffered_rows(const brj_hbp_writer_t *w);  // for tests
void brj_hbp_writer_free(brj_hbp_writer_t *w);
```

**Page framing** (exactly `hbp.md` §4.1–4.2):
`ESC| R I M08 D N04 N05 P T03 s S [2S 2R] y00 US Y0000 X NUL×4610 I body FF`.
`D` is `00` for bidirectional and `FF` otherwise. `2S` is always 0
(Normal). `2R` is `side`.

**Scheduler** (the part the signatures don't determine). Rows sit at
positions `y_k = k · step` in feed units: plain `step = 80`, HQ
`step = 10`. Each pass has a start position `F_p`. Nozzle `r` of pass `p`
prints the row at `F_p + 80·r`.
- **Plain:** `F_p = first + p · pass_feed`, so each pass prints `rows_per_pass`
  consecutive rows. A pass whose rows are all blank is not emitted. Its
  feed is added to the next pass's `F`.
- **HQ:** `F_p` follows the ramp-in list from `hbp.md` §7 (borderless),
  then `+2030` per pass, then the ramp-out list if there is one. A row is
  emitted by the unique `(p, r)` that hits its position.
- **Buffering:** the writer keeps only rows that a pass not yet emitted
  still needs, which is at most `80 · rows_per_pass / step` rows. A pass is
  written as soon as its last row has arrived (or at `page_end`).
- **First feed and blank top:** apply `hbp.md` §7 "Start rule" exactly.
- **Per-pass `D`:** apply §7 "Per-pass D" exactly.
- **`T 306`** per pass, constant.
- **Feed-out:** split into `F` commands of at most 0x7FFF each, so that
  the page's `F` total equals `layout->feed_total`.

- [ ] **Step 1:** Write `tests/test_hbp_writer.c`. Each test writes into a
  growable memory buffer, then parses it with `hbpd_parse`.
  - `writer_framing`: one blank A4 plain page. The bytes start with 4608
    NULs then `1B 7C 01 00 0C 1B 40`, end with `0C 1B 40`, and parse with
    1 page.
  - `writer_header_a4`: the page header fields equal the Task 2 settings:
    `s` 1, `S {63,74,70,11}`, media 0, `I 0x41`, `US 02 01 00 51`.
  - `writer_blank_page`: no passes, and `feed_total == 291440`.
  - `writer_plain_band`: 418 rows where only row 0 and row 209 have K
    ink. That gives 2 passes of 836 slots, with feed 16720 between them.
    Slot 3 of pass 0 decodes to the input row, and every other slot is `Z`.
  - `writer_plain_skip_blank_band`: ink in band 0 and band 2 only gives 2
    passes, the second with feed 33440.
  - `writer_rotated_swaps_S`: `rotated = true` gives `S {74,63,70,11}`.
  - `writer_duplex_side`: side 2 gives `2R == 2` and `2S == 0`.
  - `writer_hq_interleave`: HQ A4, 1624 rows, every row inked with a
    distinct first byte. Every input row appears exactly once across the
    passes, at position `F_p + 80 r` equal to `first + 10·k`, and the
    steady-state pass feeds are 2030.
  - `writer_hq_bounded_buffer`: stream 20 000 HQ rows. Throughout,
    `brj_hbp_writer_buffered_rows(w) <= 1624`.
  - `writer_short_page`: 5 rows on A4. Feed total is still 291440.
  - `writer_feed_split`: no `F` value in any page is above 0x7FFF.
- [ ] **Step 2:** Run `meson test -C build hbp_writer`. Expected: FAIL.
- [ ] **Step 3:** Implement `hbp_writer.c`.
- [ ] **Step 4:** Run the test. Expected: PASS.
- [ ] **Step 5:** Commit: `git commit -m "libbrj: HBP stream writer with plain and HQ pass scheduling"`

### Task 5: Colour pipeline v1 (convert, resample, halftone)

**Files:**
- Create: `libbrj/color.h`, `libbrj/color.c`, `tests/test_color.c`
- Create: `libbrj/halftone.h`, `libbrj/halftone.c`, `tests/test_halftone.c`

**Interfaces:**
- Consumes: `brj_hbp_settings_t` (Task 2).
- Produces:

```c
// color.h — turns PAPPL lines (sRGB_8 / sGray_8 at in_dpi) into device rows of
// 8-bit ink amounts per plane, at the settings' device grid, cropped to the
// layout's imageable area.
typedef struct brj_color_s brj_color_t;
brj_color_t *brj_color_new(const brj_hbp_settings_t *s, unsigned in_width, unsigned in_height,
                           unsigned in_dpi, unsigned in_channels /*1 or 3*/);
// Feeds one input line. Calls emit(ctx, planes) zero or more times, one call per
// device row; planes[i] is s->width_px bytes of ink 0..255 (C,M,Y,K or K).
bool brj_color_line(brj_color_t *c, const uint8_t *line,
                    bool (*emit)(void *ctx, const uint8_t *const *planes), void *ctx);
bool brj_color_flush(brj_color_t *c, bool (*emit)(void *, const uint8_t *const *), void *ctx);
void brj_color_free(brj_color_t *c);
// Exposed for tests: one sRGB pixel to CMYK ink (0..255) under settings s.
void brj_color_rgb_to_cmyk(const brj_hbp_settings_t *s, uint8_t r, uint8_t g, uint8_t b, uint8_t out[4]);

// halftone.h — streaming serpentine Floyd–Steinberg, one plane.
typedef struct brj_halftone_s brj_halftone_t;
brj_halftone_t *brj_halftone_new(unsigned width, unsigned levels /*4 or 3*/, unsigned bits /*4 or 2*/);
// in: width ink values 0..255; out: packed row, width*bits/8 bytes rounded up, MSB first.
// Returns true if any pixel is non-zero.
bool brj_halftone_row(brj_halftone_t *h, const uint8_t *in, uint8_t *out);
void brj_halftone_free(brj_halftone_t *h);
```

**Pinned math (v1; calibration comes in Phase 6):**
- **RGB→CMYK.** Use `c = 255 − r` (likewise m, y), with no linearisation
  in v1.
  - If `use_k`: `k = min(c,m,y)`, then subtract `k` from c, m, y
    (100 % grey-component replacement).
  - Else: `k = 0`, and c, m, y stay as they are.
- **Mono.** Use `k = 255 − (r·77 + g·150 + b·29) / 256`. For gray input,
  `k = 255 − g`.
  - In HQ mono, where there is no K (see §7 "HQ mono"), put that `k` into
    c, m and y equally.
- **Ink scale.** Multiply every plane by `ink_scale`, rounding to nearest.
- **Resampling.** Map the input pixel at 600-dpi page coordinates
  `(x·600/in_dpi, …)` to the device grid. Do this by:
  - replicating along x (×1, ×2 or ×4);
  - replicating along y (plain: ×1 for 300 in, or the average of 2 lines
    for 600 in; HQ: ×4 or ×8).
  - Crop to `[left_px, left_px + layout->width_px)` across and from
    `top_px` down, in 600-dpi page units scaled to the device grid.
  - Pixels outside the input are 0 ink.
- **Halftone.** Level `q` stands for ink `q·255/levels`. Quantise to the
  nearest level and diffuse the error with weights 7/16, 3/16, 5/16 and
  1/16. Go left to right on even rows and right to left on odd rows. Clamp
  the accumulated error to ±255.
- **Packing.** Plain: 4 bits, two pixels per byte, high nibble first. HQ:
  2 bits, four pixels per byte, MSB first. Pad bits are 0.

- [ ] **Step 1:** Write `tests/test_color.c`:
  - `cmyk_white`: (255,255,255) gives all 0;
  - `cmyk_black_plain`: (0,0,0) with `use_k` gives `{0,0,0,255}`;
  - `cmyk_grey_is_k_only`: (128,128,128) with `use_k` gives c = m = y = 0
    and k = 127;
  - `cmyk_black_hq`: (0,0,0) without `use_k` gives `{255,255,255,0}`;
  - `cmyk_ink_scale`: `ink_scale` 0.5 on red (255,0,0) gives
    `{0,128,128,0}`;
  - `resample_300_plain`: a 300-dpi A4 line gives one device row per line,
    each input pixel twice across;
  - `resample_600_plain_average`: two 600-dpi lines of 0 and 255 ink give
    one row of ink 128 (±1);
  - `resample_600_hq_rows`: one 600-dpi line gives 4 device rows;
  - `resample_odd_width`: an input width of 4961 gives no overrun (run it
    under `-Db_sanitize=address` in CI) and exactly `width_px` bytes per
    plane;
  - `resample_crop_oversize`: an input wider and taller than the page gives
    rows cropped to `width_px`, and the row count is ≤ the layout's
    printable height.
- [ ] **Step 2:** Write `tests/test_halftone.c`:
  - `ht_zero`: an all-0 input gives an all-0 output, and the call returns
    false;
  - `ht_full`: 255 gives every pixel at `levels`, so plain bytes are
    `0x44` and HQ bytes are `0xFF`;
  - `ht_mean_preserved`: constant ink 100 over 64 rows of 600 px. The mean
    level × 255 / levels is within ±1 % of 100;
  - `ht_levels_range`: random input gives no plain nibble > 4 and no HQ
    field > 3;
  - `ht_deterministic`: the same input twice gives identical output.
- [ ] **Step 3:** Run `meson test -C build color halftone`. Expected: FAIL.
- [ ] **Step 4:** Implement both files.
- [ ] **Step 5:** Run the tests. Expected: PASS.
- [ ] **Step 6:** Commit: `git commit -m "libbrj: colour pipeline v1 (GCR, ink scale, resampling, error diffusion)"`

### Task 6: HBP job API, spool, raw-socket send

**Files:**
- Create: `libbrj/net.h`, `libbrj/net.c`, `tests/test_net.c`
- Create: `libbrj/hbp_job.h`, `libbrj/hbp_job.c`, `tests/test_hbp_job.c`
- Modify: `libbrj/brj.h`, `meson.build`

**Interfaces:**
- Consumes: Tasks 2–5. `brj_rotate_page_180` (Phase 1) is not used,
  because rotation happens on packed device planes (see below).
- Produces:

```c
// net.h
int  brj_net_connect(const char *host, int port, int timeout_ms);   // fd, or -1 with errno
bool brj_net_write_all(int fd, const void *buf, size_t len, int timeout_ms);

// hbp_job.h — mirrors brj_passthru_* so driver.c can switch between them.
typedef struct brj_hbp_job_s brj_hbp_job_t;
typedef struct brj_hbp_cfg_s {
  const char *host; int port;          // "BRW2C337A54A224.local", 9100
  const char *spool_dir;               // created if missing; files named "brj-job-*"
  int max_attempts, retry_delay_ms;    // 3, 10000 (tests: delay 0)
  int io_timeout_ms;                   // 60000
  bool (*canceled)(void *ctx); void *cancel_ctx;   // polled between 64 KiB writes; may be NULL
} brj_hbp_cfg_t;

brj_hbp_job_t *brj_hbp_begin(const brj_hbp_cfg_t *cfg, const brj_hbp_settings_t *s, int copies);
bool brj_hbp_start_page(brj_hbp_job_t *j, const cups_page_header2_t *hdr, unsigned page_number);
bool brj_hbp_write_line(brj_hbp_job_t *j, unsigned y, const unsigned char *line);
bool brj_hbp_end_page(brj_hbp_job_t *j);
bool brj_hbp_finish(brj_hbp_job_t *j, char *errbuf, size_t errlen);  // sends; always frees and unlinks
void brj_hbp_abort(brj_hbp_job_t *j);                                 // frees and unlinks, sends nothing
```

**Behaviour:**
- **Spool.** The page sections (`page_begin` … `page_end` output) go to one
  spool file. `finish` connects and sends: the prologue, then the spooled
  pages `copies` times (collated), then the epilogue. A copy of an
  odd-page-count duplex job gets a blank back page appended, so that each
  copy starts on a front side.
- **Duplex.**
  - Odd pages are fronts (side 1) and even pages are backs (side 2).
  - Long edge: fronts are rotated. The page's packed device rows are
    buffered (plain mode only, since duplex implies stationery), then
    emitted in reverse order with each row's pixels reversed, and
    `rotated = true` is passed to the writer.
  - Short edge: nothing is rotated.
- **Retry.** Only `brj_net_connect` failures are retried (`max_attempts`,
  `retry_delay_ms`). Once any byte has been written, a write failure or a
  cancel ends the job: close the socket, then return false with errbuf
  `"connection lost after N bytes; not retried (would reprint)"`, or
  return true for a cancel.
- **Cleanup.** The spool file is unlinked on every exit path.

- [ ] **Step 1:** Write `tests/test_net.c`:
  - `net_connect_closed_port`: returns -1 within 2 s;
  - `net_roundtrip`: a listener thread on 127.0.0.1 receives exactly the
    1 MiB that `brj_net_write_all` sent.
- [ ] **Step 2:** Write `tests/test_hbp_job.c`. Use a listener thread that
  stores what it receives, and can close early after N bytes. Each test
  also parses the received bytes with `hbpd_parse`.
  - `hbp_job_one_page`: one 8-line sRGB A4 page gives 1 page received, and
    the spool dir is empty afterwards;
  - `hbp_job_copies`: 2 pages × 3 copies gives 6 pages, in the order
    1,2,1,2,1,2 (check by the first inked row of each page);
  - `hbp_job_duplex_long`: 3 pages, 1 copy gives 4 pages with `2R`
    1,2,1,2, and pages 1 and 3 have swapped `S`;
  - `hbp_job_duplex_short`: no swapped `S`;
  - `hbp_unreachable`: a closed port, 3 attempts, delay 0. `finish` is
    false and errbuf contains `"3 attempts"`;
  - `hbp_no_retry_after_partial_send`: the listener closes after 10 000
    bytes. `finish` is false, errbuf contains `"not retried"`, and the
    listener saw exactly 1 connection;
  - `hbp_cancel_during_send`: `canceled` returns true after the first
    poll. `finish` is true, and fewer bytes were received than a full job;
  - `hbp_spool_cleanup`: after `abort`, after a failed `finish` and after
    a good `finish`, the spool dir is empty.
- [ ] **Step 3:** Run `meson test -C build net hbp_job`. Expected: FAIL.
- [ ] **Step 4:** Implement `net.c`, then `hbp_job.c`.
- [ ] **Step 5:** Run `meson test -C build`. Expected: all PASS.
- [ ] **Step 6:** Commit: `git commit -m "libbrj: HBP job API with spool, copies, duplex, 9100 send"`

### Task 7: `brj` CLI and fixture comparison

**Files:**
- Create: `src/brj.c`
- Create: `tests/tools/test_hbp_encoder.py`
- Modify: `meson.build` (`executable('brj', 'src/brj.c', dependencies: libbrj_dep, install: true)`;
  register the Python test as `test('hbp-encoder', python3, args: [...], env: {'BRJ': brj.full_path()})`)

**Interfaces:**
- Consumes: Tasks 2, 6, and `brj_status_query` (Phase 1).
- Produces:
  - `brj hbp <in.pwg> <out.hbp> [-o key=value ...]`. Keys: `media`,
    `media-type`, `sides`, `print-color-mode`, `print-quality`
    (`draft|normal|high`), `brother-quality`, `brother-ink-save`,
    `borderless` (`true|false`), `copies`. It writes prologue, pages and
    epilogue to the file, prints the settings warning (if any) to stderr,
    and exits 0, or 1 with the reason.
  - `brj send <file.hbp> [--host H] [--port 9100]`. It never runs in
    tests against the real printer.
  - `brj status [--host H]` prints the markers and reasons.

  Internally `brj hbp` uses `brj_hbp_*` with a file sink instead of a
  socket. Add `brj_hbp_finish_to_fd(j, fd, errbuf, errlen)` to
  `hbp_job.h` for this: the same output as `finish`, written to an open
  fd, with no retries.

**Comparison test** (skips if `fixtures/private/hbp` or `gs` is absent).
For each manifest case whose options map to a request (table in the test),
it does this:
1. Renders `fixtures/private/hbp/ps/<page>-<size>.ps` with
   `gs -q -dSAFER -sDEVICE=pwgraster -r600 -sOutputFile=<tmp>.pwg`.
2. Runs `$BRJ hbp` with the mapped options.
3. Compares `hbpdump.py --summary` of ours with Brother's.

The checks:
- `test_headers_match`: every page's `size_code`, `media`, `thickness`,
  `margins`, `P`, `US`, `R`, `I`, `duplex_side` and `duplex_mode` are
  equal.
- `test_pass_geometry_match`: `slots_per_pass`, `feed_total` and the set of
  `pass_feeds` are equal.
- `test_ink_position`: for `edge-marks` and `square-*`, the bounding box of
  inked pixels per page is within ±2 device rows and ±4 device pixels of
  Brother's. Use `hbpdump.decode_planes` plus the pass feeds.
- `test_strict`: `hbpdump.py --strict` passes on every file we produce.

Case → option map: `pt` → `media` (`A4` → `iso_a4_210x297mm`, `*_B` →
`borderless=true`); `md` → `media-type` per Task 2's table (PlainDuplex →
stationery plus duplex); `corm=Mono` → `print-color-mode=monochrome`;
`duplex` → `sides`; `bidir=OFF` → `print-quality=high`; `thick=Thick` →
`stationery-heavyweight`. Cases with no mapping are skipped by name:
`cm-*`, `ce-on`, `dither`, `sd-on`, `q-plainfast`, `jpeg-*`,
`duplex-long-d1/-d2`.

- [ ] **Step 1:** Write `tests/tools/test_hbp_encoder.py`.
  Run `meson test -C build hbp-encoder`. Expected: FAIL (no `brj`).
- [ ] **Step 2:** Implement `src/brj.c` and `brj_hbp_finish_to_fd`.
- [ ] **Step 3:** Run `meson test -C build hbp-encoder -v`. Expected: PASS.
  Any mismatch means the Task 2 tables or the Task 4 scheduler disagree
  with Brother. Fix the code, not the test, unless `hbp.md` §7 was wrong.
  In that case, fix §7 first.
- [ ] **Step 4:** Commit: `git commit -m "brj: CLI encoder/sender; encoder vs Brother fixture comparison"`

### Task 8: Service integration

**Files:**
- Modify: `src/driver.c`, `src/driver.h`, `src/system.c`
- Create: `tests/integration/fake9100.py`
- Modify: `tests/integration/service-smoke.sh`, `meson.build`

**Interfaces:**
- Consumes: `brj_hbp_resolve` (Task 2), `brj_hbp_*` (Task 6),
  `brj_passthru_*` (Phase 1).
- Produces:
  - New environment override `BRJ_DEVICE_RAW_PORT` (default 9100). The raw
    host is always the `brj-ipp` URI's host.
  - Vendor attributes (`d->num_vendor = 3`). Each gets `-supported` and
    `-default` added through `driver_attrs`, so PAPPL's web UI "Printing
    Defaults" page shows them:
    - `brother-quality`: `standard` | `photographic`, default `standard`;
    - `brother-ink-save`: `off` | `on`, default `off`;
    - `brother-rendering`: `native` | `printer`, default `native`.
      This is the spec's global "use printer's built-in rendering"
      switch.

**Driver data changes:**
- resolutions 300×300 and 600×600, default 600;
- qualities draft, normal and high;
- media types from the model table (7);
- `d->borderless = true`. PAPPL can't limit borderless per size, so
  `brj_hbp_resolve` downgrades unsupported sizes and logs the warning
  (Review Focus 1). Delete the smoke test's "no 0 margin advertised"
  assertion. Replace it with: `media-col-database` contains A4 with
  0 margins.
- `media_ready[0]` stays A4 stationery.

**Per-job switch (`rstartjob`):**
- **Rendering.** Read `brother-rendering` from `o->vendor`. Use
  pass-through if any of these holds:
  - it is `printer`;
  - `brj_hbp_resolve` returns false (log its `err` at WARN, then use
    pass-through);
  - the job's raster is not 8-bit sRGB/sGray.

  Otherwise use native. Keep the job's backend in a small struct put in
  `papplJobSetData`; the callbacks dispatch on it.
- **Request fields.**
  - `borderless`: all four `o->media` margins are 0.
  - `photographic`: `brother-quality=photographic`.
  - `ink_save`: `brother-ink-save=on`.
  - `copies`: as Phase 1. For `image/pwg-raster` input, `o->copies`;
    otherwise 1.
- **Logging.** Log a non-empty `settings.warning` with `papplLogJob` at
  WARN. Log the chosen path at INFO: `"Native HBP to host:9100 (plain,
  600x300)"` or `"Passing through to ipp://…"`.
- **Cancel.** `canceled` is `papplJobIsCanceled(job)`.
- **Status during jobs.** Call `request_query(printer, true)` at
  `rstartjob` and at `rendjob`, so ink and jam reasons update around each
  job.

**Smoke test additions** (`service-smoke.sh`):
- **Fake device.** Start `fake9100.py <port> <outdir>`. It accepts
  connections and writes each one to `<outdir>/job-N.hbp`. Pass
  `BRJ_DEVICE_RAW_PORT`. `ippeveprinter` stays as the IPP/status fake.
- **Native job.** Submit the 1-page PWG. Within 20 s there is one
  `job-*.hbp`, `hbpdump.py --strict` on it exits 0, and ippeveprinter got
  no new document.
- **Copies.** Submit 2 pages with copies 2. The HBP has 4 pages.
- **Pass-through switch.** Run
  `ipptool` Set-Printer-Attributes `brother-rendering-default=printer`.
  The next job reaches ippeveprinter and not fake9100.
- **Phase 1 upgrade** (Review Focus 2). Before the first start of a second
  service instance, copy a `state.conf` written by the Phase 1 binary into
  its state dir. Generate it once: build Phase 1 commit `6770f9a` in a
  separate `git worktree`, start it against a temp state dir, stop it, and
  commit the resulting file as `tests/data/phase1-state.conf` with the
  device host and port replaced by `@HOST@`/`@PORT@` (the script
  substitutes them). A native job to that instance must reach fake9100.
- **Spool.** The service spool is empty after each job.

- [ ] **Step 1:** Write `fake9100.py` and the smoke additions. Run
  `meson test -C build service-smoke -v`. Expected: FAIL on the native job
  step.
- [ ] **Step 2:** Implement the driver and system changes.
- [ ] **Step 3:** Run `meson test -C build`. Expected: all PASS.
- [ ] **Step 4:** Commit: `git commit -m "service: native HBP printing with pass-through switch and vendor options"`

### Task 9: Live acceptance, exit criterion, docs

**Files:**
- Modify: `docs/usage.md`
- Modify: `src/driver.c` (only if step 5 flips the default)
- Create: `docs/acceptance/phase2.md` (the checklist with the owner's
  results)

**Interfaces:**
- Consumes: the installed service (`meson install --prefix ~/.local`,
  `systemctl --user restart brother-j470`).

Before sending any HBP to the real printer:
1. Produce each job with `brj hbp`.
2. Run `hbpdump.py --strict` on it.
3. Compare its `--summary` with the nearest Brother capture.

Only then ask.

- [ ] **Step 1:** Read-only check. Run `ipptool -tv` against the service.
  Expect `printer-resolution-supported` 300 and 600 dpi,
  `print-quality-supported` 3,4,5, 7 media types, and the three
  `brother-*-supported` attributes.
- [ ] **Step 2: Ask the owner for permission**, then send one A4 plain page
  of `cmyk-patches` via `lp -d MFC-J470DW-native`. Ask whether it printed,
  is positioned correctly (patch edges vs a ruler: within 1 mm of the
  Brother-equivalent position) and has no banding or misregistered bands.
  If the device rejects or mangles it, stop and debug with captures. Don't
  send further jobs.
- [ ] **Step 3: Ask permission each time**, then run each of these one at a
  time. Record the owner's verdict for each in `docs/acceptance/phase2.md`:
  - 600 dpi `text-10pt`, mono;
  - draft `cmyk-patches`;
  - high (unidirectional) `cmyk-patches`;
  - `photographic-glossy` with photographic quality, on 4x6 borderless
    `photo-like` (owner loads glossy 4x6);
  - duplex long edge `duplex-4p`, then short edge `duplex-4p` (arrows
    upright and consistent);
  - ink-save `cmyk-patches`;
  - DL envelope (owner loads an envelope), with the address area in the
    right place.
- [ ] **Step 4: Exit criterion (spec §7.2).** With permission, print the
  same `photo-like` + `grey-ramp` A4 chart at 300 dpi normal twice: once
  native and once with `brother-rendering=printer`. The owner compares
  them side by side.
- [ ] **Step 5:** If the owner judges native worse in step 4, change the
  `brother-rendering` default to `printer` in `driver.c`, record why in
  `docs/acceptance/phase2.md`, and run `meson test -C build`. Otherwise
  leave `native`.
- [ ] **Step 6:** Update `docs/usage.md`. Cover:
  - the new options and how they map (quality × media → mode);
  - the rendering switch in the web UI;
  - which combinations get downgraded;
  - that ink-save and draft scale ink in our pipeline;
  - firewall: none needed (outbound 9100).
- [ ] **Step 7:** Commit: `git add docs src && git commit -m "phase 2: live acceptance and docs"`

---

## After this plan

- Phase 6 calibration builds on Task 5. It covers per-media tone curves,
  ink limits, drop-size levels measured on paper, and HQ on plain paper
  for `print-quality=high` (untested here; Brother's Linux filter never
  does it).
- Write the Phase 3 plan (scan core) from `docs/protocol/scan.md`.
