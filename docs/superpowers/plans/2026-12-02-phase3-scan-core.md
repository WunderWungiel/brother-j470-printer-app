# MFC-J470DW Printer Application — Phase 3 Implementation Plan (scan core)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [x]`) syntax for tracking.

**Goal:** `libbrj` scans from the MFC-J470DW over TCP 54921 with no Brother
code. It covers flatbed and ADF, in colour, grey and line-art, at the
device's native resolutions, with area selection. `brj scan` writes the
pages to PNM, PNG or JPEG.

**Architecture:**
- Everything stays in `libbrj` (no PAPPL dependency), split by job:
  - `scan_proto`: request bytes, greeting, lease, chunk framing, mm → pixel
    area. Pure functions, no I/O.
  - `scan_page`: collects one page's chunks, then decodes them to rows.
    PackBits for RLENGTH, libjpeg-turbo for JPEG. Handles white padding and
    ADF cropping.
  - `scan`: one scan session over the network, with timeouts, cancel and
    source checks. Hands each finished page to a callback.
  - `scan_out`: writes a page to PNM, PNG or JPEG.
- The session mirrors brscan4's dialogue byte for byte (`Q` connection, then
  `I`, `D ADF` for flatbed, `X`). It differs only where `scan.md` shows the
  device silently does the wrong thing. Example: it scans the feeder when
  the glass was asked for.
- A page is buffered **compressed** (JPEG bytes or PackBits rows) until its
  `0x82`, because ADF pages only learn their height at the end. Decoding
  streams rows to the writer and never holds a decoded frame.
- `tests/integration/fake54921.py` stands in for the scanner. It replays
  captured sessions, checking that our requests are byte-identical to
  brscan4's, or it plays synthetic ones. Phase 4 (eSCL) reuses it.

**Tech Stack:** C17, meson ≥ 1.3, libjpeg-turbo 3.x (installed: 3.2.1),
libpng 1.6 (installed: 1.6.59), Python 3 stdlib (tests and tools),
`djpeg` (host, test-only, already used by `test_scandump.py`).

**Spec:** `docs/superpowers/specs/2026-11-27-mfc-j470dw-printer-app-design.md`
(§7.3 Scanning, §8 phase 3, §9 Testing). Protocol facts:
`docs/protocol/scan.md`. Previous plan:
`docs/superpowers/plans/2026-11-27-phase2-native-hbp-printing.md`.

## Global Constraints

Every Phase 0–2 global constraint still applies. In particular:

- **Brother code:** no Brother binary, library or data file is shipped,
  installed or loaded. brscan4 runs only inside the `brj-rig-scan`
  container, for captures.
- **Fixtures:** captures stay in `fixtures/private/scan/` (gitignored).
  Tests that need them skip when they are absent. Committed tests use
  synthetic data only. Protocol constants already printed in `scan.md`
  are fine to use, for example the 30-byte `Q` reply and the §5 area
  table.
- **Real device:** read-only scanning needs no ink, but it needs the owner
  at the machine to place paper. Tasks 1 and 8 run captures and scans
  only after the owner says the device is ready, and they name what to
  load.
- **Device addressing:** `BRWxxxxxxxxxxxx.local` through `--host` or
  `BRJ_DEVICE_HOST`. Never the IP. Scan port 54921, overridable only with
  `--port` (for the fake).
- **Names:** library prefix `brj_scan_` (and `brj_net_` for socket
  helpers); CLI subcommand `brj scan`.
- **Dependencies:** libjpeg-turbo and libpng are added to `libbrj` (spec
  §7.7 lists both). Nothing else.
- **Memory:** never hold a whole decoded page. A full A4 page at 1200 dpi
  in colour is about 414 MB. Only the compressed page is held.
- **Build flags:** `warning_level=3`, `werror=true`.

## Review Focus

1. **The wrong source is loaded.** If paper is in the feeder, the device
   scans the feeder even when the user asked for the glass. If the user
   asks for the feeder and it is empty, the device scans the glass and
   reports no error (`scan.md` §6). A reasonable person expects a clear
   error before anything is scanned. `auto` takes whatever the device
   picks.
   Tests: Task 5 (`scan_flatbed_refuses_loaded_adf`,
   `scan_adf_empty_fails`, `scan_auto_follows_lease`).
2. **The device sends fewer rows than requested.** This happens with
   RLENGTH at 100 and 300 dpi on flatbed, with JPEG at 100 dpi on flatbed
   (counter 1157 of 1161), and with every ADF page. A flatbed image must
   still have the requested size, padded with white. An ADF page must stop
   where the paper stopped, with no grey or white legal-length tail.
   Tests: Task 4 (`page_rlength_short_padded`, `page_jpeg_short_flatbed_padded`,
   `page_jpeg_adf_cropped`, `page_rlength_adf_cropped`).
3. **The scanner is busy or asleep.** Examples: a copy is running on the
   panel, another host is scanning, or the device is waking up and slow to
   greet. A reasonable person expects "scanner busy" quickly, or a timeout
   with a message, never a hang.
   Tests: Task 5 (`scan_busy_greeting`, `scan_greeting_timeout`).
4. **The scan is interrupted.** The Wi-Fi drops mid-page, the device stalls,
   or the user presses Ctrl-C. Pages already finished in an ADF batch are
   kept. The page in progress never appears as a file, not even a partial
   one.
   Tests: Task 5 (`scan_drop_mid_page_keeps_earlier`, `scan_stall_times_out`,
   `scan_cancel_mid_page`), Task 7 (`test_drop_leaves_no_partial_file`).
5. **The area is odd.** Examples: it runs past the 210 mm width or the
   glass length, it starts at 0,0 (negative after the origin shift), it is
   narrower than 16 px, or it is empty or negative. The area must be
   clamped to the glass, at least 16 px wide and 1 row high, and an empty
   one rejected with a message. No request may carry a negative or
   inverted `A`.
   Tests: Task 2 (`area_clamp_right_bottom`, `area_origin_clamped`,
   `area_tiny_min16`, `area_empty_rejected`).

---

## Facts this plan relies on (checked against the captures while writing it)

- The final JPEG row counter (chunk header offset 6) equals the `A` height
  on intact pages (fb-colour-300/600, all subs). It is **short** on
  fb-colour-100 (1157 of 1161) and on ADF pages (3530, 3531 and 3534 of
  4175). So "intact" means counter == requested height, never "flatbed".
- adf-empty: brscan4 sends `Q`, `I`, `X` with no `D`. The `X` asks for the
  flatbed area (`0,0,2480,3484`) because the lease height is non-zero, and
  the device scans the glass.
- The ADF `X` asks for `A=0,0,2480,4175` @300. 4175 = 4200 (355.6 mm) − 25.
  In other words, the y origin shift is 25 px @300 and the full ADF height
  is shifted with it.
- Grey and line-art `X` requests have **no `J` field**. Colour has
  `J=MID`. The order is `R M C [J] B N A S P G L`.
- The §5 area table fits this rule exactly (all 6 sub-area cells and the
  full rows):
  - origin offset `ox = 28·dpi/300`, `oy = 25·dpi/300` px;
  - `x = round16(mm·dpi/25.4 − ox)`, where round16 is the nearest
    multiple of 16 with ties going up;
  - `y = floor(mm·dpi/25.4 − oy)`;
  - full width = round16(210 mm·dpi/25.4), giving 832, 2480 and 4960.

---

## File Structure

```
libbrj/model.h, model.c        + brj_scan_caps_t (resolutions, max area, origin offset)
libbrj/net.h, net.c            + brj_net_read_some
libbrj/scan_proto.h, .c        requests, greeting, lease, chunk framing, area mm → px
libbrj/scan_page.h, .c         per-page chunk store, PackBits, JPEG decode, pad/crop, row streaming
libbrj/scan.h, scan.c          session: connect, Q, I, D, X, receive, cancel, source checks
libbrj/scan_out.h, .c          page → PNM / PNG / JPEG file (atomic)
libbrj/brj.h                   + the four scan headers
src/brj.c                      + `brj scan`
tests/test_scan_proto.c, test_scan_page.c, test_scan.c, test_scan_out.c
tests/test_net.c, test_model.c (extended)
tests/integration/fake54921.py replay a capture / play a synthetic session
tests/tools/test_brj_scan.py   CLI against fake54921 (synthetic always; replay with fixtures)
tools/rig/scan/*               + gap captures (Task 1)
tools/scandump.py              + whatever the gap captures need
docs/protocol/scan.md          gap facts; §5 rule; §6 cancel and busy
docs/usage.md                  scanning with `brj scan`
docs/acceptance/phase3.md      live checklist and results
```

---

### Task 1: Close the scan-protocol gaps (rig + owner at the device)

**Files:**
- Modify: `tools/rig/scan/capture.sh`, `tools/rig/scan/entry.sh`, `tools/rig/scan/capture-matrix.sh`
- Modify: `tools/scandump.py`, `tests/tools/test_scandump.py`
- Modify: `docs/protocol/scan.md`

**Interfaces:**
- Produces, in `scan.md`, the facts later tasks read and copy from nowhere
  else:
  - §3 "Native resolutions": the list `brj_scan_caps_t.resolutions` uses.
  - §4.2: ADF RLENGTH behaviour (rows stop at the paper, or padded).
  - §5 "Area rule": the formula from "Facts" above, plus the ADF full
    height.
  - §6 "Cancel": the bytes brscan4 sends on cancel (or "none, it closes"),
    and what the next session's greeting is.
  - §7: the busy greeting's exact bytes, and the `D ADF` reply with paper
    loaded.

**New capture cases.** Add these to `capture-matrix.sh` as new sets. The
owner is asked before each set and told what to load.

| set | cases | owner action |
|---|---|---|
| `res` | `fb-colour-{150,200,400,1200}-sub`, `fb-grey-1200-sub`, `fb-lineart-1200-sub` (area `-l 20 -t 20 -x 50 -y 50`) | page on glass |
| `errdif` | `fb-errdif-300-sub`, mode `Gray[Error Diffusion]` | page on glass |
| `adf-rle` | `adf-grey-300`, `adf-lineart-300`, each with `--batch` | 2 pages in feeder, per case |
| `fb-adf-loaded` | `fb-adf-loaded`: `--source FlatBed`, colour 300, sub-area | 1 page in feeder |
| `cancel` | `cancel-fb-600`: colour 600 full, SIGINT after 4 s; then `after-cancel`: colour 100 sub, right away | page on glass |
| `busy` | `busy-a`: colour 600 full, in the background; `busy-b`: colour 100 sub, 1 s later | page on glass |

- [x] **Step 1:** Add an optional leading `--interrupt-after SECONDS`
  argument to `capture.sh`, passed to `entry.sh`. `entry.sh` then sends
  SIGINT to scanimage after that many seconds. Add the sets above.
  Run each set with the owner. Expected: every case has a non-empty
  `.pcap`, and `.log` ends with `scanimage rc=`.
- [x] **Step 2:** Add tests to `tests/tools/test_scandump.py` (skip when a
  capture is absent):
  - `test_resolution_leases`: for every `res` case, the lease's
    `xdpi,ydpi` equals the requested dpi, or the test records that it
    differs. The decoded image size equals the `A` extent.
  - `test_adf_rlength_pages`: `adf-grey-300` and `adf-lineart-300` decode
    to 2 pages each. Report the rows sent against the `A` height.
  - `test_cancel_dialogue`: `cancel-fb-600` decodes without an exception.
    Its client bytes after `X` are exposed as `Session.after_x`
    (empty if brscan4 only closed).
  - `test_busy_greeting`: `busy-b`'s first greeting starts with `-NG`, or
    the test documents that the device queued the scan instead.

  Run: `python3 -I -m unittest discover tests/tools -v`. Expected: the new
  tests FAIL until scandump handles them.
- [x] **Step 3:** Extend `scandump.py` until all tests pass. This includes
  `Session.after_x`, client bytes after the `X` request, and a 1-byte
  non-chunk reply after `X`.
- [x] **Step 4:** Write the facts into `scan.md`:
  - **§3 Native resolutions.** A dpi is native when the lease echoes it
    and the image has the `A` size. Never list above 1200.
  - **§4.2 ADF RLENGTH.** Say whether rows stop at the paper's end.
  - **§5 Area rule.** The formula, checked against every capture's `A`.
  - **§6 Cancel.** What brscan4 sends, and whether `after-cancel` got
    `+OK 200`.
  - **§7 Busy and `D ADF`.** The exact busy greeting bytes, and the
    `D ADF` reply with paper loaded.
  - **§2 ERRDIF.** Whether `Gray[Error Diffusion]` is `M=ERRDIF` and how it
    is encoded. Document it only: Phase 3 does not offer it (spec goal 2
    lists colour, grey and line-art).

  Mark each fact verified, or **unverified** if a capture failed.
- [x] **Step 5:** Commit:
  `git add tools/rig/scan tools/scandump.py tests/tools/test_scandump.py docs/protocol/scan.md && git commit -m "recon: scan resolutions, ADF RLENGTH, cancel, busy captures"`

### Task 2: Scan model data and area conversion

**Files:**
- Modify: `libbrj/model.h`, `libbrj/model.c`, `tests/test_model.c`
- Create: `libbrj/scan_proto.h`, `libbrj/scan_proto.c` (area part only; Task 3 adds the rest), `tests/test_scan_proto.c`
- Modify: `libbrj/brj.h`, `meson.build` (add `scan_proto.c`; add `scan_proto` to the plain test loop)

**Interfaces:**
- Consumes: `scan.md` §3 "Native resolutions" and §5 "Area rule".
- Produces:

```c
// model.h
typedef struct brj_scan_caps_s {
  const int *resolutions;     // native square dpi, ascending (scan.md §3)
  size_t num_resolutions;
  int max_width;              // hundredths of mm: 21000
  int flatbed_max_length;     // hundredths of mm: 29500 (lease h_mm)
  int adf_max_length;         // hundredths of mm: 35560 (legal; what brscan4 asks for)
  int origin_x_300, origin_y_300; // device origin offset in 1/300 in: 28, 25
} brj_scan_caps_t;
// brj_model_t gains: const brj_scan_caps_t *scan;
bool brj_scan_caps_has_dpi(const brj_scan_caps_t *c, int dpi);

// scan_proto.h
typedef enum { BRJ_SCAN_COLOR, BRJ_SCAN_GRAY, BRJ_SCAN_LINEART } brj_scan_mode_t;
typedef struct brj_scan_area_s { int x, y, w, h; } brj_scan_area_t;   // hundredths of mm; w==0 && h==0: whole source
typedef struct brj_scan_px_area_s { int x1, y1, x2, y2; } brj_scan_px_area_t; // device px at dpi

// Full-source height in px. Flatbed: lease_h_px. ADF: floor(adf_max_length·dpi/2540 − origin_y_300·dpi/300).
int brj_scan_max_height_px(const brj_scan_caps_t *c, int dpi, bool adf, int lease_h_px);
// false (err set) when the area is negative, or empty after clamping to [0, round16(max_width)] × [0, max_h_px].
bool brj_scan_area_to_px(const brj_scan_caps_t *c, int dpi, const brj_scan_area_t *a,
                         int max_h_px, brj_scan_px_area_t *out, char *err, size_t errlen);
```

- [x] **Step 1: Write the failing tests.**
  - In `test_model.c`, `model_scan_caps`: `max_width == 21000`, the
    origin is 28/25, `resolutions` equals the `scan.md` §3 list, and
    `brj_scan_caps_has_dpi(c, 300)` is true while 
    `brj_scan_caps_has_dpi(c, 2400)` is false.
  - In `test_scan_proto.c`, `area_table`: a table loop over `scan.md`
    §5. The area is in hundredths of mm and `max_h` uses flatbed lease
    heights 1161, 3484 and 6968.
    - full (`w=h=0`) → `0,0,832,1161`, `0,0,2480,3484`, `0,0,4960,6968`
      at 100, 300 and 600;
    - `{2000,2000,5000,5000}` → `64,70,272,267`, `208,211,800,801` and
      `416,422,1600,1603`.
  - `area_adf_full`: `brj_scan_max_height_px(c, 300, true, 0) == 4175`.
    The full area then gives `0,0,2480,4175`.
  - `area_clamp_right_bottom`: `{20000,28000,5000,5000}` @300 gives
    `x2 == 2480` and `y2 == 3484`.
  - `area_origin_clamped`: `{0,0,5000,5000}` @300 gives `x1 == 0` and
    `y1 == 0`.
  - `area_tiny_min16`: `{2000,2000,10,10}` @300 gives `x2 - x1 == 16`
    and `y2 - y1 >= 1`.
  - `area_empty_rejected`: `{-100,0,5000,5000}` and `{30000,0,5000,5000}`
    return false, with a non-empty err.
- [x] **Step 2:** Run `meson test -C build model scan_proto`. Expected:
  FAIL (missing symbols).
- [x] **Step 3:** Implement. Use the formulas in "Facts" above, in
  `double`.
  - **Tiny areas:** if `x2 − x1 < 16`, set `x2 = x1 + 16`. If that passes
    the max width, move `x1` left by the excess.
  - **Rows:** if `y2 ≤ y1`, set `y2 = y1 + 1`.
  - **J470DW data:** the `scan.md` §3 resolutions.
- [x] **Step 4:** Run `meson test -C build`. Expected: all PASS.
- [x] **Step 5:** Commit:
  `git add libbrj tests meson.build && git commit -m "scan: model caps and mm-to-device area conversion"`

### Task 3: Protocol framing (requests, greeting, lease, chunks)

**Files:**
- Modify: `libbrj/scan_proto.h`, `libbrj/scan_proto.c`, `tests/test_scan_proto.c`

**Interfaces:**
- Consumes: Task 2's types.
- Produces:

```c
#define BRJ_SCAN_PORT 54921

typedef enum { BRJ_GREETING_READY, BRJ_GREETING_BUSY, BRJ_GREETING_BAD } brj_scan_greeting_t;
brj_scan_greeting_t brj_scan_parse_greeting(const char *line);  // line without CR/LF; "+OK 200" / "-NG 401…"

// Each writes one framed request (scan.md §2) and returns its length, 0 if cap is too small.
size_t brj_scan_req_query(uint8_t *buf, size_t cap);                                   // ESC Q
size_t brj_scan_req_lease(uint8_t *buf, size_t cap, int dpi, brj_scan_mode_t m);        // ESC I R M
size_t brj_scan_req_adf_probe(uint8_t *buf, size_t cap);                               // ESC D ADF
size_t brj_scan_req_start(uint8_t *buf, size_t cap, int dpi, brj_scan_mode_t m,
                          int brightness, int contrast, const brj_scan_px_area_t *a); // ESC X …

typedef struct brj_scan_lease_s {
  int status, xdpi, ydpi;
  int adf;                    // 1 = paper in feeder, 2 = empty (scan.md §3)
  int width_mm, width_px, height_mm, height_px;
} brj_scan_lease_t;
// >0: bytes consumed; 0: need more bytes; -1: malformed.
int brj_scan_parse_lease(const uint8_t *buf, size_t len, brj_scan_lease_t *out);
// Same convention for the 30-byte Q reply; malformed unless byte 0 == 0xC1.
int brj_scan_parse_query_reply(const uint8_t *buf, size_t len);

typedef enum {
  BRJ_CHUNK_NEED_MORE, BRJ_CHUNK_JPEG /*0x64*/, BRJ_CHUNK_ROW /*0x42*/, BRJ_CHUNK_RAW_ROW /*0x40*/,
  BRJ_CHUNK_PAGE_END /*0x82*/, BRJ_CHUNK_SESSION_END /*0x80*/, BRJ_CHUNK_UNKNOWN
} brj_scan_chunk_kind_t;
typedef struct brj_scan_chunk_s {
  brj_scan_chunk_kind_t kind;
  uint8_t id;                 // first byte, also for UNKNOWN
  unsigned page;              // header offset 3
  unsigned rows_done;         // header offset 6 (JPEG progress)
  const uint8_t *payload; size_t len;
  size_t consumed;            // bytes to drop from buf; 0 for NEED_MORE, 1 for SESSION_END/UNKNOWN
} brj_scan_chunk_t;
void brj_scan_next_chunk(const uint8_t *buf, size_t len, brj_scan_chunk_t *out);
```

- **Request bytes:** copy the values from `scan.md` §2 and "Facts".
  - Mode names: `CGRAY`, `GRAY64`, `TEXT`.
  - Encoding: `C=JPEG` with `J=MID` for colour, `C=RLENGTH` with no `J`
    otherwise.
  - Then `B`, `N`, `A=x1,y1,x2,y2`, `S=NORMAL_SCAN`, `P=0`, `G=0`, `L=0`.
  - Each field ends with LF, and the request ends with 0x80.
- **Chunk validation:** a known id whose bytes 1–2 aren't `07 00` is
  `UNKNOWN`. A data chunk claiming more than 65524 payload bytes is
  `UNKNOWN`.

- [x] **Step 1: Write the failing tests** in `test_scan_proto.c`:
  - `req_start_grey_bytes`: `memcmp` against
    `"\x1bX\nR=300,300\nM=GRAY64\nC=RLENGTH\nB=50\nN=50\nA=208,211,800,801\nS=NORMAL_SCAN\nP=0\nG=0\nL=0\n\x80"`.
  - `req_start_colour_bytes`: the same at `A=0,0,2480,4175` with `M=CGRAY`
    and `C=JPEG`, plus `J=MID` after `C`.
  - `req_lease_bytes`: `"\x1bI\nR=300,300\nM=CGRAY\n\x80"`.
  - `req_query_bytes` and `req_adf_probe_bytes`: `"\x1bQ\n\x80"` and
    `"\x1bD\nADF\n\x80"`.
  - `req_cap_too_small`: cap 4 returns 0.
  - `greeting_parse`: `"+OK 200"` → READY, `"-NG 401"` → BUSY,
    `"garbage"` → BAD.
  - `lease_parse`: `00 1d 00 "300,300,2,213,2527,295,3484," 00` (the
    captured bytes; the length counts the NUL) → consumed == 32,
    `adf == 2`, `height_px == 3484`. The first 10 bytes alone → 0. A
    non-digit field → -1.
  - `lease_adf_loaded`: `"300,300,1,213,2527,0,0,"` → `adf == 1`,
    `height_px == 0`.
  - `query_reply_parse`: the 30 bytes from `scan.md` §3 → 30. The same
    with byte 0 = 0x00 → -1.
  - `chunk_row`: a hand-built `42 07 00 01 00 84 00 00 00 00 03 00 aa bb cc`
    gives ROW, page 1, len 3 and consumed 15. The first 11 bytes give
    NEED_MORE.
  - `chunk_page_end_and_session_end`: `82 07 00 02 00 84 00 00 00 00 80`
    gives PAGE_END, page 2 and consumed 10. Then the rest gives
    SESSION_END with consumed 1.
  - `chunk_unknown`: `c3` → UNKNOWN, id 0xC3, consumed 1.
    `64 09 00 …` → UNKNOWN.
- [x] **Step 2:** Run `meson test -C build scan_proto`. Expected: FAIL.
- [x] **Step 3:** Implement the functions above in `scan_proto.c`.
- [x] **Step 4:** Run `meson test -C build`. Expected: all PASS.
- [x] **Step 5:** Commit: `git commit -am "scan: protocol framing"`

### Task 4: Page assembly and decoding

**Files:**
- Create: `libbrj/scan_page.h`, `libbrj/scan_page.c`, `tests/test_scan_page.c`
- Modify: `meson.build`. Add `dependency('libjpeg')` and `dependency('libpng')`
  to `libbrj` (png is used from Task 6). Add `scan_page.c`. Add the
  `scan_page` test.
- Modify: `libbrj/brj.h`

**Interfaces:**
- Consumes: `brj_scan_chunk_t`, `brj_scan_mode_t`, `brj_scan_px_area_t` (Task 3).
- Produces:

```c
typedef struct brj_scan_page_priv_s brj_scan_page_priv_t;
typedef struct brj_scan_page_s {
  unsigned number;            // from 1
  brj_scan_mode_t mode;
  int dpi;
  bool from_adf;
  unsigned width;             // A extent x2-x1
  unsigned req_height;        // A extent y2-y1
  unsigned rows_sent;         // RLENGTH: row chunks; JPEG: last chunk's rows_done (≤ req_height)
  unsigned height;            // delivered rows: flatbed = req_height (white-padded); ADF = rows_sent
  size_t row_bytes;           // colour 3·width, grey width, line-art ceil(width/8)
  const uint8_t *jpeg; size_t jpeg_len;  // colour only: the concatenated JFIF stream
  bool jpeg_intact;           // colour && rows_sent == req_height == SOF height: write jpeg as is
  brj_scan_page_priv_t *priv;
} brj_scan_page_t;

brj_scan_page_t *brj_scan_page_new(unsigned number, brj_scan_mode_t m, int dpi,
                                   const brj_scan_px_area_t *a, bool from_adf);
bool brj_scan_page_add(brj_scan_page_t *pg, const brj_scan_chunk_t *c);  // false: chunk kind wrong for the mode, or page number mismatch
void brj_scan_page_finish(brj_scan_page_t *pg);                         // sets rows_sent, height, jpeg_intact
void brj_scan_page_free(brj_scan_page_t *pg);

// Streams `height` rows of `row_bytes` each, top to bottom. Pixels: 0 = black for colour/grey,
// 1 = black (MSB first) for line-art. Rows past rows_sent are white. false stops (fn false, or
// a decode error: err says which).
typedef bool (*brj_scan_row_fn)(void *ctx, const uint8_t *row);
bool brj_scan_page_rows(const brj_scan_page_t *pg, brj_scan_row_fn fn, void *ctx,
                        char *err, size_t errlen);

// PackBits (scan.md §4.2). Writes at most cap bytes; returns bytes produced.
size_t brj_packbits_decode(const uint8_t *src, size_t n, uint8_t *dst, size_t cap);
```

- **Storage:** RLENGTH rows are kept as received: one growing byte
  buffer, plus each row's kind and length. They are decoded one row at a
  time in `brj_scan_page_rows`.
- **Row lengths:** a decoded row shorter than `row_bytes` is padded white.
  A longer one is cut.
- **JPEG:** decode with libjpeg (`jpeg_mem_src`), output `JCS_RGB`. Read
  scanlines only up to `rows_sent`; every row after that is white. That
  is the "whiten from the counter" rule in `scan.md` §4.3. Never read
  past `rows_sent`, so libjpeg's grey fill never shows. Install an
  `error_exit` that `longjmp`s, so a corrupt stream returns false with
  libjpeg's message. Treat warnings (premature end) as non-fatal.
- An SOF width that differs from `width` is an error.

- [x] **Step 1: Write the failing tests** in `test_scan_page.c`. The
  tests build JPEGs with a libjpeg encoder helper in the test file:
  quality 95, 4:2:0, a deterministic gradient. They slice the JPEG into
  `0x64` chunks of at most 65524 bytes, with a chosen final `rows_done`.
  - `packbits_cases`: `02 41 42 43` → `ABC`. `fd 5a` → `ZZZZ`.
    `80 01 41 42` → `AB` (0x80 is a no-op). Output capped at `cap`.
  - `page_rlength_grey`: 4 rows of width 8 (2 PackBits, 2 raw `0x40`),
    flatbed, `A` height 4. The rows come back exactly, with height 4.
  - `page_rlength_short_padded`: the `A` height is 6 and 4 rows are sent,
    flatbed. Height is 6, rows 4–5 are all 0xFF and `rows_sent == 4`.
  - `page_rlength_adf_cropped`: the same, with `from_adf`. Height is 4.
  - `page_lineart_rows`: width 10, so `row_bytes == 2`. Padding rows are
    `00 00`.
  - `page_jpeg_intact`: a 64×48 JPEG with the final `rows_done` at 48.
    `jpeg_intact` is true, `jpeg_len` equals the encoded size, and every
    decoded row matches libjpeg's own decode of the same buffer.
  - `page_jpeg_short_flatbed_padded`: final `rows_done` 40 of 48, flatbed.
    Height is 48, rows 40–47 are all 0xFF and `jpeg_intact` is false.
  - `page_jpeg_adf_cropped`: the same with `from_adf`. Height is 40.
  - `page_jpeg_corrupt`: a JPEG payload with bytes 200–400 zeroed →
    `brj_scan_page_rows` returns false with a non-empty err, and does
    not crash.
  - `page_wrong_chunk_kind`: a `ROW` chunk on a colour page →
    `brj_scan_page_add` returns false.
- [x] **Step 2:** Run `meson test -C build scan_page`. Expected: FAIL.
- [x] **Step 3:** Implement `scan_page.c`.
- [x] **Step 4:** Run `meson test -C build`. Expected: all PASS.
- [x] **Step 5:** Commit: `git commit -am "scan: page assembly, PackBits and JPEG decoding"`

### Task 5: Scan session

**Files:**
- Modify: `libbrj/net.h`, `libbrj/net.c`, `tests/test_net.c`
- Create: `libbrj/scan.h`, `libbrj/scan.c`, `tests/test_scan.c`
- Modify: `meson.build` (add `scan.c`; add `scan` to the threaded test loop), `libbrj/brj.h`

**Interfaces:**
- Consumes: Tasks 2–4. Also `brj_net_connect` and the `scan.md` §6
  Cancel and §7 facts from Task 1.
- Produces:

```c
// net.h
// Waits up to timeout_ms for data, polling canceled(ctx) (may be NULL) about every 250 ms.
// Returns bytes read (≥1), 0 on orderly close, -1 with errno (ETIMEDOUT, ECANCELED, other).
ssize_t brj_net_read_some(int fd, void *buf, size_t cap, int timeout_ms,
                          bool (*canceled)(void *ctx), void *ctx);

// scan.h
typedef enum { BRJ_SCAN_SRC_AUTO, BRJ_SCAN_SRC_FLATBED, BRJ_SCAN_SRC_ADF } brj_scan_source_t;
typedef struct brj_scan_request_s {
  brj_scan_source_t source;
  brj_scan_mode_t mode;
  int dpi;                    // must be in caps->resolutions
  int brightness, contrast;   // 0..100, 50 = neutral
  brj_scan_area_t area;       // {0,0,0,0} = whole source
} brj_scan_request_t;
void brj_scan_request_default(brj_scan_request_t *rq); // AUTO, COLOR, 300, 50, 50, whole

typedef enum {
  BRJ_SCAN_OK, BRJ_SCAN_ERR_INVALID, BRJ_SCAN_ERR_CONNECT, BRJ_SCAN_ERR_BUSY,
  BRJ_SCAN_ERR_FEEDER_EMPTY, BRJ_SCAN_ERR_FEEDER_LOADED, BRJ_SCAN_ERR_PROTOCOL,
  BRJ_SCAN_ERR_DEVICE, BRJ_SCAN_ERR_IO, BRJ_SCAN_ERR_TIMEOUT, BRJ_SCAN_ERR_CANCELED,
  BRJ_SCAN_ERR_SINK
} brj_scan_result_t;
const char *brj_scan_result_str(brj_scan_result_t r);

typedef struct brj_scan_opts_s {
  int port;                   // BRJ_SCAN_PORT
  int connect_timeout_ms;     // 5000
  int reply_timeout_ms;       // 10000: greeting, Q, I, D replies
  int data_timeout_ms;        // 60000: silence between image bytes (ADF page changes)
  bool (*canceled)(void *ctx); void *cancel_ctx;
} brj_scan_opts_t;
void brj_scan_opts_default(brj_scan_opts_t *o);

// Called once per finished page, in order; pg is freed after it returns. false aborts (ERR_SINK).
typedef bool (*brj_scan_page_fn)(void *ctx, const brj_scan_page_t *pg);

// Runs one scan session. Pages already delivered stay delivered whatever the result.
brj_scan_result_t brj_scan_run(const brj_model_t *m, const char *host, const brj_scan_opts_t *o,
                               const brj_scan_request_t *rq, brj_scan_page_fn on_page, void *ctx,
                               char *err, size_t errlen);
```

**Session rules** (in this order; each failure closes the socket):
1. **Validate the request.** The dpi must be in `caps`, and brightness
   and contrast must be in 0..100. Otherwise `ERR_INVALID`.
2. **Connection 1: capability query.** Connect, or `ERR_CONNECT`. Read
   the greeting line up to LF, at most 64 bytes:
   - BUSY → `ERR_BUSY`;
   - BAD → `ERR_PROTOCOL`, with the line quoted.

   Send `Q`. A reply other than `0xC1…` → `ERR_PROTOCOL`. Close.
   This mirrors brscan4. The capabilities themselves come from
   `brj_scan_caps_t`, because the reply is uninterpreted (`scan.md` §3).
3. **Connection 2: lease.** Greeting as above. Send `I`.
   - A lease `status != 0` → `ERR_DEVICE`.
   - A lease whose `xdpi`/`ydpi` differs from `dpi` → `ERR_DEVICE`
     ("device offered N dpi").
4. **Source check.**
   - FLATBED with `adf == 1` → `ERR_FEEDER_LOADED` ("paper is in the
     document feeder; remove it to scan from the glass").
   - ADF with `adf == 2` → `ERR_FEEDER_EMPTY`.
   - AUTO takes what the lease says: `from_adf = (adf == 1)`.
5. **ADF probe.** If `from_adf` is false, send `D ADF`, exactly as
   brscan4 does for the glass. (ADF with an empty feeder already failed
   in rule 4.) A reply other than `0xC2` →
   `ERR_FEEDER_LOADED`, the same as rule 4.
6. **Area.** `max_h = brj_scan_max_height_px(caps, dpi, from_adf, lease.height_px)`.
   Then `brj_scan_area_to_px`; on failure → `ERR_INVALID`.
7. **Scan.** Send `X`, then loop `brj_net_read_some` (`data_timeout_ms`)
   and `brj_scan_next_chunk` over a buffer of at least 128 KiB:
   - `JPEG`/`ROW`/`RAW_ROW` → add to the current page. Create the page on
     its first chunk. An add failure → `ERR_PROTOCOL`.
   - `PAGE_END` → finish the page, call `on_page`, free the page.
   - `SESSION_END` → `BRJ_SCAN_OK`.
   - `UNKNOWN` → `ERR_DEVICE` ("device reported status 0xNN").
   - EOF before `SESSION_END` → `ERR_IO`.
   - `ETIMEDOUT` → `ERR_TIMEOUT`.
   - `ECANCELED` → send the `scan.md` §6 cancel bytes, if any, then close
     → `ERR_CANCELED`.

   A page in progress is freed, never delivered.

- [x] **Step 1: Write the failing tests.**
  - In `test_net.c`: `net_read_some_eof` (the peer closes → 0),
    `net_read_some_timeout` (a silent peer, 300 ms → -1/ETIMEDOUT within
    1 s) and `net_read_some_cancel` (cancel flag → -1/ECANCELED within
    0.5 s).
  - In `test_scan.c`: an in-process fake device, a pthread on a free
    loopback port, the same pattern as `test_net.c`. It is scripted per
    test:
    - greeting text per connection;
    - lease `adf` and height;
    - the `D` reply byte;
    - a byte string to stream after `X`, built from helpers for grey
      `0x40` rows, `0x82` and `0x80`;
    - optional "close after N bytes" and "go silent after N bytes".

    It records every request it receives. Tests, with `opts.port` set to
    the fake's port and the short timeouts noted:
  - `scan_flatbed_grey_ok`: one 16×4 page. The recorded requests are
    exactly `Q`, `I`, `D`, `X` (byte compare against Task 3 builders),
    `on_page` is called once with height 4, and the result is OK.
  - `scan_adf_two_pages`: lease `adf=1`, two pages. There is no `D`, and
    the `X` area ends at `y2 == 4175` @300. `on_page` is called twice
    with `from_adf` set.
  - `scan_flatbed_refuses_loaded_adf`: FLATBED, lease `adf=1` →
    `ERR_FEEDER_LOADED`, and no `X` was received.
  - `scan_adf_empty_fails`: ADF, lease `adf=2` → `ERR_FEEDER_EMPTY`, and
    no `X`.
  - `scan_auto_follows_lease`: AUTO with `adf=1` → pages `from_adf`.
    AUTO with `adf=2` → `D` sent, flatbed area.
  - `scan_busy_greeting`: greeting `-NG 401\r\n` → `ERR_BUSY` in under 1 s.
  - `scan_greeting_timeout`: no greeting, `reply_timeout_ms = 300` →
    `ERR_TIMEOUT` in under 1.5 s.
  - `scan_drop_mid_page_keeps_earlier`: page 1 complete, then half of
    page 2, then close. `on_page` is called once and the result is
    `ERR_IO`.
  - `scan_stall_times_out`: silence after 2 rows, `data_timeout_ms = 300`
    → `ERR_TIMEOUT`, and `on_page` is not called.
  - `scan_cancel_mid_page`: the cancel flag is set after the first row →
    `ERR_CANCELED` within 1 s. `on_page` is not called, and the fake
    received the §6 cancel bytes (or nothing, if §6 says none).
  - `scan_device_status_byte`: after page 1, stream `c3` → `ERR_DEVICE`,
    with err containing `0xc3`, and page 1 delivered.
  - `scan_invalid_dpi`: dpi 250 → `ERR_INVALID`, and the fake saw no
    connection.
  - `scan_sink_abort`: `on_page` returns false → `ERR_SINK`.
- [x] **Step 2:** Run `meson test -C build net scan`. Expected: FAIL.
- [x] **Step 3:** Implement `brj_net_read_some` and `scan.c`.
- [x] **Step 4:** Run `meson test -C build`. Expected: all PASS.
- [x] **Step 5:** Commit: `git commit -am "scan: session client with source checks, timeouts and cancel"`

### Task 6: Page writers

**Files:**
- Create: `libbrj/scan_out.h`, `libbrj/scan_out.c`, `tests/test_scan_out.c`
- Modify: `meson.build`, `libbrj/brj.h`

**Interfaces:**
- Consumes: `brj_scan_page_t`, `brj_scan_page_rows` (Task 4).
- Produces:

```c
typedef enum { BRJ_OUT_PNM, BRJ_OUT_PNG, BRJ_OUT_JPEG } brj_out_format_t;
// By extension, case-insensitive: .pnm .ppm .pgm .pbm / .png / .jpg .jpeg. false if none.
bool brj_out_format_from_path(const char *path, brj_out_format_t *out);
// Writes <path>.part, then renames it to path. On false (err set) no file is left at either name.
bool brj_scan_page_write(const brj_scan_page_t *pg, brj_out_format_t f, const char *path,
                         char *err, size_t errlen);
```

**Format rules:**
- **PNM:** `P6` for colour, `P5` for grey and `P4` for line-art, each with
  a `maxval 255` header (none for P4). The header is `Px\n<w> <h>\n`.
- **PNG:** colour is RGB8 and grey is Gray8. Line-art is Gray1 with the
  bits **inverted**, because PNG 1-bit uses 0 = black. Write `pHYs` from
  `dpi` (pixels per metre = round(dpi / 0.0254)).
- **JPEG:**
  - colour with `jpeg_intact` → write the `jpeg` bytes unchanged;
  - colour without it → re-encode the rows at quality 90;
  - grey → encode as one component at quality 90;
  - line-art → false, with "line-art can't be saved as JPEG; use .png or
    .pnm".
  - Set the JFIF density to `dpi`.

- [x] **Step 1: Write the failing tests.** Each builds pages through the
  Task 4 API, with synthetic chunks.
  - `out_format_from_path`: `.PNG` → PNG, `.jpeg` → JPEG, `.pbm` → PNM,
    `.tiff` → false.
  - `out_pnm_grey`: a 16×4 grey page → file bytes are `"P5\n16 4\n255\n"`
    plus the rows.
  - `out_pnm_lineart`: a 10×3 page → `"P4\n10 3\n"` plus 2 bytes per row,
    unchanged.
  - `out_png_lineart_inverted`: a 10-px page row `80 00` (pixel 0 black)
    reads back with libpng at bit depth 1 as first byte `7f`, and second
    byte `& 0xc0 == 0xc0` (the 2 real pixels white; the padding bits are
    not checked). pHYs is 11811 at 300 dpi.
  - `out_jpeg_intact_passthrough`: the file bytes equal `pg->jpeg`.
  - `out_jpeg_reencoded_when_short`: a short flatbed page → the file
    decodes to 64×48, and rows 40–47 have mean ≥ 250.
  - `out_jpeg_lineart_rejected`: returns false, and neither `path` nor
    `path.part` exists.
  - `out_failure_leaves_nothing`: path in a nonexistent directory →
    false, and no `.part` is left behind.
- [x] **Step 2:** Run `meson test -C build scan_out`. Expected: FAIL.
- [x] **Step 3:** Implement `scan_out.c`.
- [x] **Step 4:** Run `meson test -C build`. Expected: all PASS.
- [x] **Step 5:** Commit: `git commit -am "scan: PNM, PNG and JPEG page writers"`

### Task 7: `brj scan` and the fake scanner

**Files:**
- Modify: `src/brj.c`
- Create: `tests/integration/fake54921.py`, `tests/tools/test_brj_scan.py`
- Modify: `meson.build` (a `scan-cli` test, run like `hbp-encoder`, with env `BRJ`)

**Interfaces:**
- Consumes: `brj_scan_run`, `brj_scan_page_write`, `brj_out_format_from_path`.
- Produces:
  - **CLI.** Added to `usage()`:
    ```
    brj scan [--host H] [--port N] [--source auto|flatbed|adf] [--mode color|gray|lineart]
             [--resolution DPI] [--area X,Y,W,H] [--brightness N] [--contrast N] -o OUT
    ```
    - `--area` is in mm (decimals allowed) from the glass's top-left
      corner.
    - Defaults: `brj_scan_request_default`.
    - OUT's extension picks the format.
    - **Page naming:** if OUT contains `%d`, page *n* goes to
      `printf(OUT, n)`. Otherwise page 1 goes to OUT and page *n* ≥ 2 to
      `<stem>-<n><ext>`.
    - Each page prints `page N: WxH, DPI dpi -> PATH` on stderr.
    - **Errors:** a failure prints `brj: scan failed: <brj_scan_result_str>: <err>`.
    - **Ctrl-C:** SIGINT sets a flag that the `canceled` callback reads.
    - **Exit codes:** 0 OK, 1 any scan or write failure (pages already
      written stay), 2 usage.
  - **`fake54921.py`:**
    - `fake54921.py --port P replay <case.pcap>`: connection *i* replays
      capture connection *i*. It sends the greeting on accept. For each
      captured client request, it reads one request from the client (up
      to 0x80) and compares bytes. On a mismatch it prints both on
      stderr and exits 3. Otherwise it sends the captured device reply.
      If the client closes early, it moves to the next connection. It
      exits 0 once every connection is served or abandoned.
    - `fake54921.py --port P synth [--busy] [--adf N] [--pages K] [--rows R] [--width W] [--drop-after-rows N]`:
      a scripted grey device. `--adf N` loads N pages; it gives an
      `adf=1` lease and N pages. Rows are raw `0x40` with a gradient.
    - It reuses `tools/pcap.py` and `tools/scandump.parse_requests`.
    - It prints `listening` on stdout once bound, so tests can wait for
      it.

- [x] **Step 1: Write the failing tests** in `test_brj_scan.py`.
  - Synthetic, always run:
    - `test_flatbed_png`: synth, 1 page 64×20, `-o out.png` → exit 0,
      and the PNG is 64×20 Gray8.
    - `test_adf_pages_naming`: synth `--adf 3`, `-o scan.pnm` → files
      `scan.pnm`, `scan-2.pnm` and `scan-3.pnm`. With `-o p%d.pgm` →
      `p1.pgm`, `p2.pgm` and `p3.pgm`.
    - `test_busy_message`: synth `--busy` → exit 1, and stderr contains
      `busy`.
    - `test_adf_empty_message`: synth with no `--adf`, `--source adf` →
      exit 1, stderr contains `feeder`, and no output file.
    - `test_drop_leaves_no_partial_file`: synth `--adf 2
      --drop-after-rows 30` with 20-row pages → exit 1, page 1 written,
      and neither page 2 nor any `.part` file.
    - `test_usage`: an unknown `--mode` → exit 2.
  - Replay, skipped without `fixtures/private/scan`:
    - `test_replay_flatbed`: for every `fb-<mode>-<dpi>[-sub]` case, run
      `brj scan --source flatbed --mode … --resolution … [--area 20,20,50,50] -o out.pnm`
      against `replay`.
      - The fake must exit 0, which proves our requests are
        byte-identical to brscan4's.
      - Grey and line-art: `out.pnm` == brscan4's `.pnm` byte for byte.
      - Colour, intact: byte-identical.
      - Colour, short (100 dpi): PSNR ≥ 40 dB, using the `psnr` helper
        from `test_scandump.py`.
    - `test_replay_adf`: `adf-colour-300` with `--source adf -o p%d.ppm`
      gives 3 pages. Page *n*'s height is the capture's last counter
      (3530, 3531, 3534). Its rows match brscan4's `-p<n>.pnm` top rows
      at PSNR ≥ 40 dB.
    - `test_replay_adf_empty`: `adf-empty` with `--source adf` → exit 1,
      "feeder", and the fake exits 0 (we closed after `I`).
    - With Task 1's `adf-grey-300`: the same as `test_replay_adf` for
      RLENGTH pages.
- [x] **Step 2:** Run `meson test -C build scan-cli -v`. Expected: FAIL.
- [x] **Step 3:** Implement `cmd_scan` in `src/brj.c`, then `fake54921.py`.
- [x] **Step 4:** Run `meson test -C build`. Expected: all PASS. With
  fixtures present, the replay tests ran and did not skip (check `-v`
  output).
- [x] **Step 5:** Commit:
  `git add src/brj.c tests/integration/fake54921.py tests/tools/test_brj_scan.py meson.build && git commit -m "scan: brj scan CLI and capture-replaying fake scanner"`

### Task 8: Live acceptance and docs

**Files:**
- Create: `docs/acceptance/phase3.md`
- Modify: `docs/usage.md`, `docs/protocol/scan.md`

- [x] **Step 1:** Write `docs/acceptance/phase3.md` as a checklist, in
  the same shape as `phase2.md`. Each line has the command, what the
  owner loads, the expected result, and the observed result.
  1. Flatbed colour 300, A4, a photo → `-o fb.jpg`. The JPEG is
     unchanged from the device (`jpeg_intact`) and looks right.
  2. Flatbed grey 600, a text page → `-o text.png`.
  3. Flatbed line-art 300 → `-o la.pbm`. Black text on white, not
     inverted.
  4. Area: a ruler page, `--area 20,20,50,50` at 300. The image shows
     the 20–70 mm marks within ±1 mm on both axes.
  5. Each native resolution from `scan.md` §3, sub-area, colour.
  6. ADF, 3 pages, colour 300, `-o p%d.jpg` → 3 files, each cropped to
     the paper. No grey or white tail longer than 2 mm.
  7. ADF, 2 pages, grey 300 → 2 PNGs.
  8. `--source adf` with the feeder empty → "feeder" error, nothing
     scanned.
  9. `--source flatbed` with paper in the feeder → "remove it" error.
     The feeder does not pull paper.
  10. Ctrl-C mid-scan at 600 dpi, then a 100-dpi scan right away. The
      second scan works (or record how long the device stays busy).
  11. Busy: start a copy on the panel, then scan → "busy" error within
      a second.
- [x] **Step 2:** Run the checklist with the owner, item by item. Record
  the observed results. File each failure as a fix in this branch with a
  test that reproduces it on the fake, then rerun the item.
- [x] **Step 3:** Update `scan.md` with what the live run confirmed:
  - mark §6/§7 facts verified;
  - add any status byte seen in items 8–11 to §7.
- [x] **Step 4:** Add "Scanning from the command line" to
  `docs/usage.md`. Cover:
  - every `brj scan` option, and the default source `auto`, which means
    the feeder if it has paper;
  - page naming;
  - which format to pick (JPEG for colour, PNG for grey and line-art);
  - the ADF crop;
  - the errors and what to do about each;
  - firewall: none needed (outbound TCP 54921 only);
  - desktop apps get the scanner in Phase 4 (eSCL).
- [x] **Step 5:** Commit:
  `git add docs && git commit -m "phase 3: live acceptance and docs"`

---

## After this plan

- Phase 4 (eSCL) builds on `brj_scan_run` and `fake54921.py`. It covers
  device serialisation against print jobs, mapping `-NG 401` to an eSCL
  busy status, and AdfState from a lease probe.
- Error-diffusion grey (`ERRDIF`) is documented by Task 1, but not
  offered. Add it only if someone asks.
- Cover open and paper jam mid-scan (`scan.md` §7, "not yet observed")
  move to Phase 6 error handling, unless Task 8 happens to see them.
