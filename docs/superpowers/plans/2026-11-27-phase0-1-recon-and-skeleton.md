# MFC-J470DW Printer Application — Phase 0–1 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Two parts:
- Phase 0: learn Brother's print (HBP), scan (54921) and button protocols,
  using a capture rig that never ships Brother code.
- Phase 1: ship a PAPPL service that CUPS sees as an IPP Everywhere printer.
  It prints through to the device at today's quality and shows live ink
  levels.

**Architecture:**
- `libbrj` is a C library holding all Brother knowledge. It has no PAPPL
  dependency.
- `brother-j470` is the PAPPL service. In Phase 1 it re-encodes PAPPL's
  raster lines as PWG raster and submits them to the device's own IPP
  endpoint ("pass-through").
- Phase 0 tooling is in Python and Docker under `tools/`. It is dev-only and
  is never installed.

**Tech Stack:**
- C17, meson ≥ 1.3, PAPPL ≥ 1.4 (latest is v1.4.13), libcups 2.4.
- Docker (linux/386 and amd64 Debian images) for Brother's binaries.
- Python 3 (stdlib only) for analysis tools; tcpdump in a container.

**Spec:** `docs/superpowers/specs/2026-11-27-mfc-j470dw-printer-app-design.md`

**Scope note:** Phases 2–6 get their own plans. Each is written after
Phase 0's protocol docs exist, because their tests depend on facts Phase 0
discovers.

## Global Constraints

- **Brother code:** no Brother binary, LUT or data file is shipped,
  installed or loaded by `libbrj` or the service, ever. Brother packages
  live only in `fixtures/private/` and inside rig containers.
- **`fixtures/private/`** is gitignored, and so is `original/`. No Brother
  output is committed. Synthetic fixtures we generate ourselves may be
  committed under `tests/data/`.
- **Printing on the real printer:** **ask the owner before every job sent
  to the real printer** (192.168.1.181 / `BRW2C337A54A224.local`).
  Read-only queries (IPP Get-Printer-Attributes, SNMP get) and scans need
  no permission. Button presses and loading the ADF are done by the owner
  on request.
- **Device addressing:** refer to the device by hostname
  `BRW2C337A54A224.local` by default, not by IP. The IP can change.
- **Service:**
  - listens on `localhost:8631`;
  - state lives in `$XDG_STATE_HOME/brother-j470/` (fallback
    `~/.local/state/brother-j470/`);
  - spool lives in `$XDG_CACHE_HOME/brother-j470/spool/`;
  - runs as a `systemd --user` unit named `brother-j470.service`.
- **Names:**
  - PAPPL driver name `brother_mfcj470dw`;
  - printer make-and-model string `Brother MFC-J470DW`;
  - library prefix `brj_`.
- **Brother download source:** `https://download.brother.com/pub/com/linux/linux/packages/`
  - `mfcj470dwlpr-3.0.0-1.i386.deb`
  - `mfcj470dwcupswrapper-3.0.0-1.i386.deb`
  - `brscan4-0.4.11-1.amd64.deb`
  - `brscan-skey-0.3.6-0.amd64.deb`
- **Dependencies:** dev tools use the Python stdlib only. No pip
  dependencies.

## Review Focus

1. **Printer asleep, off Wi-Fi, or busy (copying or faxing at the panel)
   when a job arrives.** A reasonable person expects a retry, not a silently
   lost job:
   - retry 3 times with 10 s backoff on connection failure or
     `server-error-busy`/`server-error-service-unavailable`;
   - then abort with a clear message;
   - never retry `client-error-*`.

   Tests: Task 7 (`test_passthru_retry_policy`, `test_passthru_unreachable`).
2. **Duplex back sides.** The device declares
   `pwg-raster-document-sheet-back=Rotated`, so even pages must be rotated
   180° before sending, or the back side prints upside down.
   Test: Task 7 (`test_rotate_page_180`).
3. **Spool cleanup.** No spool files may be left behind after success,
   failure or cancel. Multi-page colour jobs are large.
   Test: Task 7 (`test_passthru_spool_cleanup`).
4. **Device IP changes after DHCP renew.** Everything addresses
   `BRW2C337A54A224.local`.
   Test: Task 8 smoke script resolves the hostname and fails with a clear
   message if mDNS name resolution is missing.
5. **Unexpected device attributes.** For example a fifth marker after a
   firmware update, or `marker-levels` of `-1`/`-3` meaning unknown. The
   status parser must not crash or show garbage; unknown levels map to
   PAPPL "unknown".
   Test: Task 6 (`test_status_unknown_levels`, `test_status_extra_marker`).

---

## File Structure

```
.gitignore                         original/, fixtures/private/, build/
meson.build, meson_options.txt     top-level build
libbrj/brj.h                       public umbrella header
libbrj/model.c, model.h            MFC-J470DW data tables (sizes, margins, media types, resolutions)
libbrj/status.c, status.h          device IPP status query + parser
libbrj/passthru.c, passthru.h      PWG-raster re-encode + IPP submit with retry
libbrj/raster_util.c, raster_util.h  page buffering + 180° rotation
src/main.c                         papplMainloop entry
src/driver.c, driver.h             PAPPL driver callback + raster callbacks
src/system.c, system.h             system callback (listen, state dir, timers)
tests/test.h                       minimal assert/runner macros
tests/test_*.c                     unit tests (meson test)
tests/integration/service-smoke.sh service vs ippeveprinter fake
tests/data/                        committed synthetic fixtures
systemd/brother-j470.service       user unit
docs/usage.md                      install/run/CUPS-queue instructions
docs/protocol/hbp.md, scan.md, buttons.md, prior-art.md   Phase 0 outputs
tools/rig/                         Dockerfiles + capture scripts (dev only)
tools/hbpdump.py, tools/scandump.py, tools/pcap.py, tools/skey_probe.py
```

---

## Phase 0 — Recon and capture rig

### Task 1: Repo hygiene and Brother print-filter rig

**Files:**
- Create: `.gitignore`
- Create: `tools/rig/fetch-brother.sh`
- Create: `tools/rig/print/Dockerfile`
- Create: `tools/rig/print/run-filter.sh`
- Create: `tools/rig/SHA256SUMS`

**Interfaces:**
- Produces:
  - `tools/rig/fetch-brother.sh` downloads the 4 debs in Global Constraints
    into `fixtures/private/brother-pkgs/` and verifies them against
    `tools/rig/SHA256SUMS`. That file is written on the first run, then
    committed.
  - Image `brj-rig-print` (`--platform linux/386`, `debian:bookworm-slim`,
    plus `ghostscript` and the two printer debs installed from a bind
    mount at build time).
  - `tools/rig/print/run-filter.sh <input.ps> <out.hbp> [KEY=VALUE ...]`.
    It sets each option with Brother's `brprintconf_mfcj470dw` inside the
    container, pipes the PS through the installed lpd filter
    (`/opt/brother/Printers/mfcj470dw/lpd/filtermfcj470dw`), and writes
    stdout to `out.hbp`. It never sends anything to the network
    (`--network none`).

- [ ] **Step 1:** Write `.gitignore` with `original/`, `fixtures/private/`,
  `build/`, `__pycache__/`.
- [ ] **Step 2:** Run `tools/rig/fetch-brother.sh`.
  Expected: 4 files in `fixtures/private/brother-pkgs/`, and
  `sha256sum -c` passes.
- [ ] **Step 3:** Build the image.
  Run: `docker build --platform linux/386 -t brj-rig-print tools/rig/print`.
  Expected: success.
- [ ] **Step 4:** Find the real filter path and option names.
  - Run `docker run --rm brj-rig-print sh -c 'ls -R /opt/brother; brprintconf_mfcj470dw 2>&1 | head -60'`.
  - Adjust `run-filter.sh` to the actual paths and record the option list
    in `docs/protocol/hbp.md` § "Filter options".
- [ ] **Step 5:** Smoke-test the filter.
  Run:
  `gs -q -sDEVICE=ps2write -o /tmp/blank.ps -c showpage && tools/rig/print/run-filter.sh /tmp/blank.ps fixtures/private/hbp/smoke.hbp`.
  Expected: exit 0, and `smoke.hbp` is non-empty.
- [ ] **Step 6:** Commit.
  `git add .gitignore tools/rig docs/protocol/hbp.md && git commit -m "rig: Brother print filter container"`

### Task 2: HBP capture matrix, decoder, and protocol spec

**Files:**
- Create: `tools/rig/print/pages.py` (generates the test PS pages)
- Create: `tools/rig/print/capture-matrix.sh`
- Create: `tools/hbpdump.py`
- Create: `tests/tools/test_hbpdump.py`
- Modify: `docs/protocol/hbp.md`

**Interfaces:**
- Consumes: `run-filter.sh` (Task 1).
- Produces:
  - `fixtures/private/hbp/<case>.hbp` plus
    `fixtures/private/hbp/manifest.json`, a list of
    `{case, page, options:{...}}`.
  - `tools/hbpdump.py <file.hbp> [--strict] [--json]`. It prints one line
    per command: offset, command name, parameters, and payload length.
    `--strict` exits 1 if any byte isn't claimed by a known command.
  - `docs/protocol/hbp.md`. Phase 2's plan is written from this spec.

**Test pages** (`pages.py`, A4, each one page unless noted):
- `white`
- `k100` (full-page black)
- `cmyk-patches` (100 % C, M, Y, K squares)
- `grey-ramp` (21 steps 0–100 %)
- `rgb-ramp`
- `text-10pt`
- `photo-like` (smooth gradients)
- `duplex-4p` (4 pages numbered 1–4 with an arrow pointing up)
- `edge-marks` (crop marks at 0, 3, 5 mm from each edge)

**Option matrix:** baseline is `cmyk-patches`. Vary one axis at a time, plus
the combinations Windows couples:
- resolution 300 / 600
- quality: each Brother value
- media type: each of the 6
- colour vs mono
- duplex long / short (`duplex-4p`)
- borderless on/off (`edge-marks`, A4 and 4x6)
- ink-save on/off
- page sizes: A4, Letter, A5, A6, 4x6, DL envelope

That is about 40 cases.

- [ ] **Step 1:** Write `pages.py` and `capture-matrix.sh`.
  Run `tools/rig/print/capture-matrix.sh`.
  Expected: `manifest.json` lists every case, and every `.hbp` is
  non-empty.
- [ ] **Step 2:** Decode by diffing the captures.
  - Diff pairs that differ by one option (`cmp -l`, plus
    `hbpdump.py --json` as it develops).
  - Disassemble `filtermfcj470dw` and its `brmfcj470dw*` helpers with
    Ghidra headless or radare2 in a container, where diffs are ambiguous.
  - Identify: the job header (PJL lines), page setup commands, raster
    band commands, the compression scheme, the colour plane order, the bits
    per pixel (drop sizes), and page and job end.
- [ ] **Step 3:** Write `tests/tools/test_hbpdump.py` with a unittest test
  for each of these:
  - `test_strict_all_captures`: runs `hbpdump.py --strict` on every file
    in the manifest and asserts exit 0. It is skipped if
    `fixtures/private/hbp` is absent.
  - `test_resolution_field`: the decoded resolution of the 300 and 600
    cases equals 300 and 600.
  - `test_page_count`: `duplex-4p` decodes as 4 pages.
  - `test_decompress_white`: decompressed raster of `white` is all zero
    ink.
  - `test_decompress_k100`: `k100` is all-K, with no C, M or Y.

  Run: `python3 -I -m unittest discover tests/tools -v`.
  Expected: FAIL until the decoder is done, then PASS.
- [ ] **Step 4:** Finish `docs/protocol/hbp.md`. Include:
  - byte-level grammar;
  - a table mapping each Windows/Brother option to bytes;
  - the compression algorithm in pseudocode;
  - the drop-size encoding;
  - a "what PWG→HBP needs" section for Phase 2.
  - "Colour pipeline notes": what the filter does to RGB (from
    disassembly) and which tables it loads. These are documented, not
    copied.
- [ ] **Step 5:** Commit.
  `git add tools/rig/print tools/hbpdump.py tests/tools docs/protocol/hbp.md && git commit -m "recon: HBP capture matrix, decoder, protocol spec"`

### Task 3: Scan protocol capture, decoder, and spec

**Files:**
- Create: `tools/rig/scan/Dockerfile`
- Create: `tools/rig/scan/capture.sh`
- Create: `tools/pcap.py` (stdlib pcap reader plus TCP stream reassembly)
- Create: `tools/scandump.py`
- Create: `tests/tools/test_scandump.py`
- Create: `docs/protocol/scan.md`
- Create: `docs/protocol/prior-art.md`

**Interfaces:**
- Produces:
  - Image `brj-rig-scan` (amd64 Debian, `sane-utils`, `brscan4`,
    `tcpdump`).
  - `tools/rig/scan/capture.sh <case> <scanimage args...>` runs the
    container with `--network host --cap-add NET_RAW`. It:
    1. registers the device with `brsaneconfig4 -a name=J470 model=MFC-J470DW nodename=BRW2C337A54A224.local`;
    2. starts `tcpdump -w` filtered to host and port 54921;
    3. runs `scanimage`;
    4. writes `fixtures/private/scan/<case>.pcap` and `<case>.pnm`.
  - `tools/pcap.py`: `read_tcp_streams(path) -> list[Stream]`, where
    `Stream` has `.client: bytes` and `.server: bytes`.
  - `tools/scandump.py <case.pcap> [--image out.pnm]` prints the request
    and response dialogue and reconstructs the image.

**Capture matrix:**
- flatbed: modes Colour / Grey / Line-art at 100, 300 and 600 dpi, full
  area and one sub-area (a 50×50 mm box at 20,20 mm), on a page the owner
  puts on the glass;
- ADF: 3 pages, Colour at 300 dpi, with the owner loading the pages on
  request;
- ADF empty: an error case.

Scans need no permission, but tell the owner before each batch, because
someone has to put paper on the glass.

- [ ] **Step 1:** Write `docs/protocol/prior-art.md`. Search for
  open-source Brother network-scan reimplementations (GitHub/GitLab:
  "brother 54921", "brscan protocol"). Record each one's licence, covered
  models and protocol facts, and note which we can reuse as ideas.
- [ ] **Step 2:** Build the image and run the flatbed matrix.
  Expected: every case yields a `.pcap` and a `.pnm`.
- [ ] **Step 3:** Write `tests/tools/test_scandump.py` with a test for
  each of these:
  - `test_reconstruct_matches_scanimage`: for every flatbed case, the
    image `scandump` rebuilds has the same width and height as
    scanimage's `.pnm`. Pixels must be identical for Grey and Line-art,
    and PSNR ≥ 40 dB for Colour, since JPEG decoders differ.
  - `test_params_parsed`: the decoded request shows the resolution, mode
    and area each case asked for.
  - `test_adf_pages`: the ADF case decodes as 3 pages.

  Skip if `fixtures/private/scan` is absent.
- [ ] **Step 4:** Implement `pcap.py` and `scandump.py` until the tests
  pass. Disassemble `libsane-brother4.so` and `libbrscandec*.so` wherever
  the stream encoding isn't evident.
- [ ] **Step 5:** Ask the owner to load 3 pages, then run the ADF and
  ADF-empty cases. Re-run the tests.
- [ ] **Step 6:** Write `docs/protocol/scan.md`. Include:
  - the session state machine;
  - every message format;
  - the capability query and its answer for this device (exact
    resolutions, maximum areas for flatbed and ADF);
  - each data encoding with a decode algorithm;
  - error and status codes.
- [ ] **Step 7:** Commit: `git commit -m "recon: scan protocol capture, decoder, spec"`.

### Task 4: Scan-button registration and events

**Files:**
- Create: `tools/rig/skey/Dockerfile`
- Create: `tools/rig/skey/capture.sh`
- Create: `tools/skey_probe.py`
- Create: `docs/protocol/buttons.md`

**Interfaces:**
- Produces:
  - `tools/skey_probe.py --host BRW2C337A54A224.local --name <LCD name>`.
    It registers this host using the protocol we decoded, with no Brother
    code. It listens and prints one JSON line per button event:
    `{"button": "image|ocr|email|file", "raw": "<hex>"}`.
  - `docs/protocol/buttons.md`. Phase 5's plan is written from this.

- [ ] **Step 1:** Run `brscan-skey` in `brj-rig-skey` (host network),
  capturing UDP 161 and any UDP from the device.
  - Ask the owner to press, on the panel, Scan → to PC → each of
    Image, OCR, E-mail and File, choosing this host.
  - Expected: a pcap containing the SNMP set(s) and the event datagrams.
- [ ] **Step 2:** Decode and write `docs/protocol/buttons.md`. Include:
  - registration OID(s) and value format;
  - re-registration interval;
  - the event port and payload per button;
  - what the LCD shows.
- [ ] **Step 3:** Write `skey_probe.py` (SNMPv1 set encoder from the
  stdlib, UDP listener).
  Live check: stop the container, run the probe, and ask the owner to
  press each of the 4 buttons.
  Expected: 4 JSON lines with the right `button` values.
- [ ] **Step 4:** Commit: `git commit -m "recon: scan-button protocol and probe"`.

---

## Phase 1 — Skeleton service (pass-through printing and status)

### Task 5: Build skeleton, test harness, model table

**Files:**
- Create: `meson.build`, `meson_options.txt`
- Create: `libbrj/brj.h`, `libbrj/model.h`, `libbrj/model.c`
- Create: `tests/test.h`, `tests/test_model.c`
- Create: `tests/data/j470dw-printer-attrs.txt`

**Interfaces:**
- Produces:

```c
typedef struct brj_media_size_s {
  const char *pwg_name;      // e.g. "iso_a4_210x297mm"
  int width, length;         // hundredths of mm
  bool borderless;           // printable with 0 margins
} brj_media_size_t;

typedef struct brj_model_s {
  const char *make_and_model;            // "Brother MFC-J470DW"
  const char *device_id_mdl;             // "MFC-J470DW"
  const brj_media_size_t *sizes; size_t num_sizes;
  const char *const *media_types; size_t num_media_types;   // PWG keywords
  int margin_left, margin_right, margin_top, margin_bottom; // hundredths of mm, bordered
  const int *resolutions; size_t num_resolutions;           // dpi, ascending
} brj_model_t;

const brj_model_t *brj_model_j470dw(void);
const brj_media_size_t *brj_model_find_size(const brj_model_t *m, const char *pwg_name); // NULL if absent
```

  - `tests/test.h`: `TEST(name)`, `ASSERT_TRUE(x)`, `ASSERT_EQ_INT(a,b)`,
    `ASSERT_EQ_STR(a,b)`, and `RUN_TESTS()` with a non-zero exit on
    failure.

- [ ] **Step 1:** Save the live attributes. Run
  `ipptool -tv ipp://BRW2C337A54A224.local/ipp/print get-printer-attributes.test > tests/data/j470dw-printer-attrs.txt`.
  This is the source for every value in the table. In Phase 1:
  - `media_types`: the device's 3 IPP types (`stationery`,
    `stationery-inkjet`, `photographic-glossy`);
  - resolutions: `{300}`;
  - margins: 300 on every side;
  - borderless sizes: those whose `media-col-database` entries list
    0 margins.

  Phase 2 extends the table from `hbp.md`.
- [ ] **Step 2:** Write `tests/test_model.c`:
  - `model_name`: `make_and_model` equals `"Brother MFC-J470DW"`.
  - `has_a4`: the A4 entry has width 21000 and length 29700.
  - `has_letter`: `na_letter_8.5x11in` is present.
  - `a4_borderless`: A4 has `borderless == true`.
  - `margins_default`: all four margins are 300.
  - `no_a3`: `iso_a3_297x420mm` is absent (the device can't print A3;
    the Windows DSI lists it only for its series).
  - `res_300`: `resolutions[0]` is 300.
- [ ] **Step 3:** Write `meson.build`:
  - project `brother-j470`, `c_std=c17`, `warning_level=3`, `werror=true`;
  - `libbrj` static library;
  - `test('model', ...)`;
  - deps `cups`, plus `pappl` only for the `src/` executable.

  Run `meson setup build && meson test -C build model`.
  Expected: FAIL (link error, `brj_model_j470dw` undefined).
- [ ] **Step 4:** Implement `libbrj/model.c` from the attrs file.
- [ ] **Step 5:** Run `meson test -C build model`. Expected: PASS.
- [ ] **Step 6:** Commit: `git commit -m "libbrj: build skeleton and J470DW model table"`.

### Task 6: Device status query and parser

**Files:**
- Create: `libbrj/status.h`, `libbrj/status.c`
- Create: `tests/test_status.c`

**Interfaces:**
- Produces:

```c
#define BRJ_MAX_MARKERS 8
typedef enum { BRJ_LEVEL_UNKNOWN = -1 } brj_level_special_t;

typedef struct brj_marker_s {
  char name[32];        // "M", "C", "Y", "BK"
  char color[16];       // "#FF00FF"
  char type[32];        // "inkCartridge"
  int  level;           // 0-100, or BRJ_LEVEL_UNKNOWN
  int  low_level;       // marker-low-levels value
} brj_marker_t;

typedef struct brj_status_s {
  ipp_pstate_t state;              // printer-state
  char reasons[512];               // comma-joined printer-state-reasons, "none" removed
  size_t num_markers;
  brj_marker_t markers[BRJ_MAX_MARKERS];
} brj_status_t;

bool brj_status_parse(ipp_t *response, brj_status_t *out);                  // false on missing printer-state
bool brj_status_query(const char *host, int port, const char *resource,
                      int timeout_ms, brj_status_t *out);                    // false on network/IPP error
```

- [ ] **Step 1:** Write `tests/test_status.c`. Each test builds an `ipp_t`
  in code with `ippNew` and `ippAddIntegers`/`ippAddStrings`.
  - `status_live_shape`: input has markers M, C, Y, BK with levels
    51, 30, 33, 39 and low levels 17, 17, 17, 18. Expect `num_markers` 4,
    `markers[3].name` `"BK"`, `markers[0].level` 51,
    `markers[3].low_level` 18.
  - `status_unknown_levels`: levels `-1` and `-3` both parse to
    `BRJ_LEVEL_UNKNOWN`.
  - `status_extra_marker`: 9 markers are truncated to 8, with no
    overflow and a true return.
  - `status_reasons`: `printer-state-reasons` of
    `media-empty-error,cover-open` gives reasons
    `"media-empty-error,cover-open"`; `none` gives `""`.
  - `status_mismatched_counts`: 4 names but 3 levels. The fourth level is
    `BRJ_LEVEL_UNKNOWN`.
  - `status_missing_state`: a response without `printer-state` returns
    false.
- [ ] **Step 2:** Run `meson test -C build status`. Expected: FAIL.
- [ ] **Step 3:** Implement. `brj_status_query` uses `httpConnect2` with
  `HTTP_ENCRYPTION_IF_REQUESTED`. It sends `IPP_OP_GET_PRINTER_ATTRIBUTES`
  with `requested-attributes` = `printer-state`, `printer-state-reasons`
  and `marker-*`, then calls `brj_status_parse`.
- [ ] **Step 4:** Run `meson test -C build status`. Expected: PASS.
- [ ] **Step 5:** Live read-only check. Add a tiny `tests/manual/status_live.c`
  (built only with `-Dmanual=true`). It prints the 4 marker levels from
  `BRW2C337A54A224.local:631/ipp/print`.
  Expected: they match `ipptool` output.
- [ ] **Step 6:** Commit: `git commit -m "libbrj: device status query and parser"`.

### Task 7: Pass-through encoder and submitter

**Files:**
- Create: `libbrj/raster_util.h`, `libbrj/raster_util.c`
- Create: `libbrj/passthru.h`, `libbrj/passthru.c`
- Create: `tests/test_raster_util.c`, `tests/test_passthru.c`

**Interfaces:**
- Consumes: nothing from earlier tasks except the build.
- Produces:

```c
// raster_util.h
void brj_rotate_page_180(unsigned char *page, unsigned width, unsigned height, unsigned bytes_per_pixel);

// passthru.h
typedef struct brj_passthru_s brj_passthru_t;

typedef struct brj_passthru_cfg_s {
  const char *host; int port; const char *resource;   // "BRW2C337A54A224.local", 631, "/ipp/print"
  const char *spool_dir;                              // created if missing
  int max_attempts;                                   // 3
  int retry_delay_ms;                                 // 10000 (tests pass 0)
} brj_passthru_cfg_t;

typedef struct brj_passthru_job_s {
  const char *job_name, *user;
  const char *media;           // PWG name
  const char *media_type;      // PWG keyword
  const char *sides;           // "one-sided" | "two-sided-long-edge" | "two-sided-short-edge"
  const char *color_mode;      // "color" | "monochrome"
  ipp_quality_t quality;
  int copies;
} brj_passthru_job_t;

brj_passthru_t *brj_passthru_begin(const brj_passthru_cfg_t *cfg, const brj_passthru_job_t *job);
bool brj_passthru_start_page(brj_passthru_t *p, const cups_page_header_t *hdr, unsigned page_number); // 1-based
bool brj_passthru_write_line(brj_passthru_t *p, unsigned y, const unsigned char *line);
bool brj_passthru_end_page(brj_passthru_t *p);
bool brj_passthru_finish(brj_passthru_t *p, char *errbuf, size_t errlen);  // submits, retries, frees, deletes spool
void brj_passthru_abort(brj_passthru_t *p);                                 // frees, deletes spool, sends nothing
bool brj_passthru_should_retry(ipp_status_t status);                         // exposed for testing
```

**Behaviour that tests and signatures don't fully determine:**
- **Page writing.** Each page is buffered in memory. On `end_page` it is
  written to a spool file through `cupsRasterOpenIO(..., CUPS_RASTER_WRITE_PWG)`.
- **Back sides.** When `sides` is two-sided and `page_number` is even,
  call `brj_rotate_page_180` first.
- **Submitting.** `finish` sends `Print-Job` with
  `document-format=image/pwg-raster` and the job attributes, streaming
  the spool file with `cupsSendRequest` and `cupsWriteRequestData`.
- **Retries.** On connect failure or a retryable status, sleep
  `retry_delay_ms` and retry, up to `max_attempts`.
- **Cleanup.** The spool file is unlinked on every exit path.

- [ ] **Step 1:** Write `tests/test_raster_util.c`:
  - `rotate_2x2_rgb`: pixels `[A B / C D]` become `[D C / B A]`, at 3
    bytes per pixel.
  - `rotate_odd_1x3_gray`: `[1 2 3]` becomes `[3 2 1]`.
- [ ] **Step 2:** Write `tests/test_passthru.c`:
  - `passthru_retry_policy`: `should_retry` is true for
    `IPP_STATUS_ERROR_BUSY`, `IPP_STATUS_ERROR_SERVICE_UNAVAILABLE` and
    `IPP_STATUS_ERROR_TEMPORARY`. It is false for
    `IPP_STATUS_ERROR_DOCUMENT_FORMAT_NOT_SUPPORTED`,
    `IPP_STATUS_ERROR_BAD_REQUEST` and `IPP_STATUS_OK`.
  - `passthru_unreachable`: host `127.0.0.1`, a closed port (bind a
    socket, read its port, then close it), `max_attempts` 3, delay 0.
    `finish` returns false, and `errbuf` contains `"3 attempts"`.
  - `passthru_spool_cleanup`: use a temporary `spool_dir`.
    - After `finish` (unreachable), the directory is empty.
    - After `begin`, one page, then `abort`, the directory is empty.
  - `passthru_to_fake`. Skip if `ippeveprinter` is not in PATH.
    - Start `ippeveprinter -p <free port> -f image/pwg-raster -d <tmpdir> -k "Fake J470"`.
    - Submit 2 pages of 8×8 sRGB, `two-sided-long-edge`.
    - Expect `finish` to return true, and a file to appear in `<tmpdir>`
      within 10 s.
    - Read it with `cupsRasterReadHeader2`: 2 pages, 8×8.
    - Page 2's first pixel equals the last pixel written for page 2 (it
      was rotated).
- [ ] **Step 3:** Run `meson test -C build raster_util passthru`. Expected:
  FAIL.
- [ ] **Step 4:** Implement `raster_util.c`, then `passthru.c`.
- [ ] **Step 5:** Run `meson test -C build`. Expected: all PASS.
- [ ] **Step 6:** Commit: `git commit -m "libbrj: PWG pass-through with retry, duplex rotation, spool cleanup"`.

### Task 8: PAPPL service

**Files:**
- Create: `src/main.c`, `src/driver.h`, `src/driver.c`, `src/system.h`, `src/system.c`
- Create: `tests/integration/service-smoke.sh`
- Modify: `meson.build` (add `executable('brother-j470', ...)`,
  `dependency('pappl', version: '>=1.4')`, and the integration test)

**Interfaces:**
- Consumes:
  - `brj_model_j470dw()` (Task 5);
  - `brj_status_query` (Task 6);
  - `brj_passthru_*` (Task 7).
- Produces:
  - Executable `brother-j470`, run as `brother-j470 server` (the standard
    papplMainloop subcommands work).
  - Environment overrides, for tests:
    - `BRJ_DEVICE_HOST` (default `BRW2C337A54A224.local`)
    - `BRJ_DEVICE_IPP_PORT` (default 631)
    - `BRJ_LISTEN_PORT` (default 8631)
    - `BRJ_STATE_DIR`
    - `BRJ_SPOOL_DIR`

**Pinned values:**
- `papplMainloop(argc, argv, VERSION, footer, 1, drivers, autoadd_cb, driver_cb, NULL, NULL, system_cb, NULL, NULL)`.
- The drivers array is
  `{ "brother_mfcj470dw", "Brother MFC-J470DW", "MFG:Brother;MDL:MFC-J470DW;", NULL }`.
- `autoadd_cb` returns `"brother_mfcj470dw"` when the device ID contains
  `MDL:MFC-J470DW`. Otherwise it returns NULL.
- `system_cb` does the following:
  - creates the system with `PAPPL_SOPTIONS_MULTI_QUEUE | PAPPL_SOPTIONS_WEB_INTERFACE`;
  - listens on `localhost`, port `BRJ_LISTEN_PORT`;
  - saves state to `<state dir>/state.conf`;
  - names the system `Brother MFC-J470DW`;
  - at first start, when no printer exists, creates printer
    `MFC-J470DW` with device URI `socket://<BRJ_DEVICE_HOST>:9100`.
    Pass-through ignores this URI's port, but Phase 2 uses it.
  - registers a status timer with `papplSystemAddTimerCallback` at a 30 s
    interval.
- `driver_cb` fills `pappl_pr_driver_data_t` from the model table:
  - `raster_types = PAPPL_PWG_RASTER_TYPE_SRGB_8 | PAPPL_PWG_RASTER_TYPE_SGRAY_8`;
  - `color_supported = PAPPL_COLOR_MODE_AUTO | PAPPL_COLOR_MODE_COLOR | PAPPL_COLOR_MODE_MONOCHROME`;
  - `sides_supported = one-sided | two-sided-long-edge | two-sided-short-edge`;
  - `duplex = PAPPL_DUPLEX_NORMAL` (we rotate ourselves);
  - qualities normal and high;
  - resolution 300×300;
  - `num_source = 1` (`"main"`);
  - a media-ready entry for A4 stationery;
  - supplies: 4 entries, colours magenta, cyan, yellow, black, type
    `PAPPL_SUPPLY_TYPE_INK`.
- The raster callbacks map 1:1 onto `brj_passthru_*`:
  - `rstartjob` → `begin`
  - `rstartpage` → `start_page`
  - `rwriteline` → `write_line`
  - `rendpage` → `end_page`
  - `rendjob` → `finish`

  `rendjob` returns false and logs `errbuf` with `papplLogJob` at
  `PAPPL_LOGLEVEL_ERROR` on failure.
- The status timer and `status_cb` call `brj_status_query`, then do two
  things:
  - Map the markers to `papplPrinterSetSupplies`: `BRJ_LEVEL_UNKNOWN`
    becomes level -1, and BK maps to black.
  - Map the reasons to `papplPrinterSetReasons`:
    - `media-empty*` → `PAPPL_PREASON_MEDIA_EMPTY`
    - `media-jam*` → `MEDIA_JAM`
    - `cover-open*` / `door-open*` → `COVER_OPEN`
    - `marker-supply-low*` → `MARKER_SUPPLY_LOW`
    - `marker-supply-empty*` → `MARKER_SUPPLY_EMPTY`
    - a failed query → `PAPPL_PREASON_OTHER`, logged as "device
      unreachable"

- [ ] **Step 1:** Write `tests/integration/service-smoke.sh` (bash,
  `set -euo pipefail`). It does the following:
  1. Start `ippeveprinter` on a free port with `-f image/pwg-raster` and
     spool dir A.
  2. Start `brother-j470 server` with `BRJ_DEVICE_HOST=127.0.0.1`,
     `BRJ_DEVICE_IPP_PORT` set to the fake's port, and temporary
     state/spool dirs, in the background. Wait until
     `ipptool -q ipp://localhost:$PORT/ipp/print get-printer-attributes.test`
     succeeds, with a 15 s timeout.
  3. Assert that `printer-make-and-model` is `Brother MFC-J470DW` and
     that `document-format-supported` includes `image/pwg-raster`.
  4. Make a 1-page PWG raster and submit it to the service with
     `ipptool -f <file> ... print-job.test`, using
     `document-format=image/pwg-raster`. Assert that a file appears in
     spool dir A within 20 s.
  5. Assert that the service's spool dir is empty.
  6. Separately, run `getent hosts BRW2C337A54A224.local`. If it fails,
     print `WARN: mDNS hostname not resolvable — install/enable nss-mdns`,
     without failing the test.
  7. Kill both processes in a `trap`.

  Register it in meson as `test('service-smoke', find_program('tests/integration/service-smoke.sh'), depends: brother_j470, timeout: 90)`.
- [ ] **Step 2:** Install PAPPL from the AUR (`pappl`), or vendor it as a
  meson wrap subproject if the AUR version is older than 1.4.
  Run `pkg-config --modversion pappl`. Expected: ≥ 1.4.
- [ ] **Step 3:** Run `meson test -C build service-smoke`. Expected: FAIL
  (no executable).
- [ ] **Step 4:** Implement `src/`.
- [ ] **Step 5:** Run `meson test -C build`. Expected: all PASS.
- [ ] **Step 6:** Commit: `git commit -m "service: PAPPL skeleton with pass-through printing and live supplies"`.

### Task 9: User unit, docs, live acceptance

**Files:**
- Create: `systemd/brother-j470.service`
- Create: `docs/usage.md`
- Modify: `meson.build` (install the unit to `<prefix>/lib/systemd/user/`)

**Interfaces:**
- Consumes: `brother-j470 server` (Task 8).

**Unit content:**
- `[Service] ExecStart=@BINDIR@/brother-j470 server`, `Restart=on-failure`;
- `[Install] WantedBy=default.target`;
- the bindir is substituted by meson `configure_file`.

**`docs/usage.md` covers:**
- build and install commands;
- `systemctl --user enable --now brother-j470`;
- `loginctl enable-linger $USER`;
- adding the CUPS queue:
  `lpadmin -p MFC-J470DW-native -E -v ipp://localhost:8631/ipp/print/MFC-J470DW -m everywhere`;
- the web UI at `http://localhost:8631`;
- removing or keeping the old direct queue.

- [ ] **Step 1:** Write the unit and docs. Run `meson install` into a
  user prefix (`--prefix ~/.local`), then
  `systemctl --user daemon-reload && systemctl --user start brother-j470`.
  Expected: `systemctl --user is-active brother-j470` prints `active`.
- [ ] **Step 2:** Read-only live check. Run
  `ipptool -tv ipp://localhost:8631/ipp/print/MFC-J470DW get-printer-attributes.test | grep marker-levels`.
  Expected: 4 values within ±1 of the device's own `marker-levels`.
- [ ] **Step 3:** Add the CUPS queue, and check that GNOME/KDE printer
  settings shows the 4 ink levels. **Ask the owner** to confirm what they
  see.
- [ ] **Step 4:** **Ask the owner for permission**, then print one page:
  `lp -d MFC-J470DW-native` on a short text-plus-colour test (generate it
  with `gs` from `pages.py`'s `cmyk-patches`). Ask the owner to confirm
  that it printed correctly.
- [ ] **Step 5:** **Ask the owner for permission**, then print a 2-page
  duplex job (`-o sides=two-sided-long-edge`) of `duplex-4p` pages 1–2.
  Ask the owner to confirm that the back side is upright.
- [ ] **Step 6:** Commit: `git commit -m "service: systemd user unit and usage docs"`.

---

## After this plan

When Task 4 is committed, write the Phase 2 plan (native HBP printing)
from `docs/protocol/hbp.md`, then plans for Phases 3–5 from `scan.md` and
`buttons.md`. Each follows this plan's format.
