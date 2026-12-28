# MFC-J470DW network scan protocol (TCP 54921)

Decoded from captures of Brother's `brscan4` 0.4.11 talking to our
MFC-J470DW, using `tools/rig/scan` and `tools/scandump.py`. Captures are in
`fixtures/private/scan/` (not committed). Every fact here comes from those
captures unless it is marked **unverified**.

Verification: `tests/tools/test_scandump.py` rebuilds the 18-case flatbed
matrix (Colour / Grey / Line-art × 100 / 300 / 600 dpi × full / sub-area),
the 6 resolution cases added later (24 in all) and the ADF cases from the
wire. These tests allow a PSNR threshold for colour and special handling
of asymmetric leases. In the 2026-12-27 review, strict comparison of parsed
PNM dimensions and samples from `scandump` matched 23 of 24 flatbed cases.
For `fb-grey-1200-sub` the wire yielded 1184 × 2362 and scanimage delivered
2368 × 2362. Colour feeder page 1 at 300 dpi differed in 12 samples.
The app has a separate replay path. The current `build/brj` matched the
requests of all 21 supported flatbed cases, with equal dimensions and
samples in 20. The exception was `fb-colour-100`. These are Linux results.

Prior art and how it compares: `prior-art.md`.

## 1. Transport

- TCP to port 54921 on the device (`BRWxxxxxxxxxxxx.local`). No TLS and no
  auth.
- brscan4 opens **two connections** per scan: a capability query
  (connection 1, closed after the reply), then the scan session
  (connection 2).
- On connect, the device first sends a 9-byte status line ending in CRLF:
  - `+OK 200\r\n` means ready.
  - `-NG 401\r\n` means busy: another connection is open (verified, §6).
    It comes at once, not after the ~1 s a ready greeting takes.

## 2. Request framing (client → device)

```
0x1B <type> 0x0A  { <field> 0x0A }  0x80
```

- `type` is one ASCII letter.
- Each field is `K=v1,v2,…` or a bare word, followed by LF.
- 0x80 ends the request.

| Type | Meaning | Fields seen |
|---|---|---|
| `Q` | capability query | none |
| `I` | lease: "what would you give me at this resolution and mode?" | `R`, `M` |
| `D` | ADF probe | bare `ADF` |
| `X` | start scan | `R M C J B N A S P G L` (always in this order; no `J` for Grey, Line-art, ERRDIF) |
| `R` | cancel, sent after `X` while data flows | none: exactly `1b 52`, **no LF, no 0x80** (§6) |

### Fields of `X` (and `I`)

| Field | Values seen | Meaning |
|---|---|---|
| `R` | `100,100` `150,150` `200,200` `300,300` `400,400` `600,600` `1200,1200`, and `600,1200` (Grey at 1200, §3) | x,y dpi: the lease's values, not the user's |
| `M` | `CGRAY` / `GRAY64` / `TEXT` / `ERRDIF` | Colour 24-bit / Grey 8-bit / Line-art 1-bit / dithered grey 1-bit |
| `C` | `JPEG` (Colour), `RLENGTH` (Grey, Line-art, ERRDIF) | data encoding. brscan4 never sends `NONE` (**unverified** whether the device accepts it) |
| `J` | `MID` | always `MID`, meaning unknown (JPEG quality?) |
| `B`, `N` | `50` | brightness and contrast, 0–100, 50 = neutral. brscan4 sends `B`/`N` even for Colour, where its UI greys them out |
| `A` | `x1,y1,x2,y2` | scan area in device pixels at `R` (see §5) |
| `S` | `NORMAL_SCAN` | |
| `P`, `G`, `L` | `0` | unknown, always 0 |

brscan4's SANE mode names map to `M` as follows:
- "24bit Color[Fast]" → `CGRAY`;
- "True Gray" → `GRAY64`;
- "Black & White" → `TEXT`.

- "Gray[Error Diffusion]" → `ERRDIF` (verified, fb-errdif-300-sub). It
  is sent with `C=RLENGTH` and no `J`. The rows are 1-bit, `ceil(width/8)`
  bytes, PackBits-coded like Line-art, 1 = black. The device dithers:
  the decoded rows are byte-identical to brscan4's PBM. `brj scan`
  does not offer this mode; it is recorded only.

## 3. Replies (device → client)

### `Q` reply: 30 bytes, the same in every capture

```
c1 00 1c 09 ff 3f 00 00 00 00 00 00 00 01 04 01 01 01 02 01 03 00 00 00 00 00 00 00 01 01
```

- Byte 0 is `0xC1`, the "query reply" magic.
- Byte 2 is `0x1c`, the number of bytes after the 2-byte prefix (28).
- The rest is uninterpreted. Old SourceForge-driver notes describe the layout
  as `magic[2] size res1 signalType colorType ntsc[2] pal[2] secam[2] hwType
  hwVersion dpi …`, which would make colorType `0x3f`, a bitmask of supported
  modes (**unverified**).
- Our client only needs to check byte 0 == `0xC1`.

### `I` reply (lease)

```
u8 status (0) | u16 LE length | ASCII "xdpi,ydpi,adf,w_mm,w_px,h_mm,h_px," | NUL
```

The `adf` field reads 2 when the ADF is empty and 1 when it holds paper.
That is the opposite of what mfc-j430w claims. Values observed:

| R | adf | w_mm | w_px | h_mm | h_px |
|---|---|---|---|---|---|
| 100 | 2 | 213 | 842 | 295 | 1161 |
| 300 | 2 | 213 | 2527 | 295 | 3484 |
| 150 | 2 | 213 | 1263 | 295 | 1742 |
| 200 | 2 | 213 | 1685 | 295 | 2322 |
| 400 | 2 | 213 | 3370 | 295 | 4645 |
| 600 | 2 | 213 | 5055 | 295 | 6968 |
| 1200 (Colour, Line-art) | 2 | 213 | 10110 | 295 | 13937 |
| 1200 (Grey) | 2 | 213 | **5055** (xdpi **600**) | 295 | 13937 |
| 300, ADF loaded | 1 | 213 | 2527 | **0** | **0** |

- When the ADF is loaded, the page length is unknown, so the height comes
  back as 0. brscan4 then requests legal length (355.6 mm) and the device
  sends however much paper there is (§4.3).
- The lease mode doesn't change the numbers, with one exception: Grey at
  1200 dpi leases **600×1200** (`xdpi` 600). brscan4 then sends `R=600,1200`
  and widens the 600-dpi rows to 1200 itself, by interpolation (not pixel
  repetition).

### `D` (ADF probe) reply

- One byte: `0xC2` when the ADF is empty, `0x80` when it holds paper
  (both verified; the latter in fb-adf-loaded).
- brscan4 sends `D ADF` when the source is FlatBed, and also when the lease
  says `adf=1`. It is never sent when the source is ADF.
- With paper in the feeder and FlatBed asked (fb-adf-loaded): the lease
  says `adf=1`, height 0; brscan4 sends `D ADF` (reply `0x80`) and then an
  `X` whose area is **shifted** in x: the 50×50 mm box at 20,20 mm, which is
  `208,211,800,801` @300 on the glass, became `1059,211,1651,801`. The
  device **fed the page** and scanned that box of it (the owner checked the
  image against the paper). One capture only, so the x shift (+851 px @300)
  has no derived rule (**unverified** beyond this case). Our client refuses
  any sub-area when the scan comes from the feeder, so it does not need the
  rule yet.

### Device capabilities (this unit)

| | Flatbed | ADF |
|---|---|---|
| Max width | 213 mm. brscan4 caps the request at 2480 px @300 (210 mm, aligned to 16 px) | same |
| Max height | 295 mm (3484 px @300) | unbounded by the lease. brscan4 asks for 355.6 mm (legal) |
| Resolutions captured | 100 150 200 300 400 600 1200 | 300 |
| Resolutions brscan4 offers | 100 150 200 300 400 600 1200 2400 4800 9600 (above 1200 is probably interpolated by the host, **unverified**) | |

### Native resolutions

A dpi is native when the lease echoes it in both axes and the image comes
back exactly the `A` extent (`test_resolution_leases`).

- **100, 150, 200, 300, 400, 600**: native in every mode (verified at 300
  for Colour, Grey and Line-art; at 150, 200 and 400 for Colour; 100 and 600
  from the first capture matrix in all three modes).
- **1200**: native for Colour and Line-art only. Grey at 1200 is 600×1200
  (§3 lease).
- Never above 1200: those are host-side interpolation in brscan4.

The square list that is native in every mode is therefore
**100, 150, 200, 300, 400, 600**. That is the list our scan caps use.

## 4. Image data

After `X`, the device streams chunks on the same connection. Every chunk
starts with a header of 10 or 12 bytes:

```
off size
 0   u8   id
 1   u16  LE  0x0007 (constant)
 3   u16  LE  page number, from 1
 5   u8   0x84 (constant, in all 27 550 chunks seen)
 6   u16  LE  JPEG: rows completed so far on this page; RLENGTH: 0
 8   u16  LE  0
10   u16  LE  payload length   (only for ids 0x64, 0x42, 0x40)
12   payload
```

| id | Meaning | Header length |
|---|---|---|
| `0x64` | JPEG: a slice of one baseline JFIF stream, up to 65524 bytes | 12 |
| `0x42` | RLENGTH: **one scan row**, PackBits-coded | 12 |
| `0x40` | RLENGTH: **one scan row**, uncompressed (sent when PackBits would grow it) | 12 |
| `0x82` | end of page | 10 (no length) |
| `0x80` | end of session: a single byte after the last page's `0x82` | 1 |

- A multi-page ADF scan is one `X` and one session. Pages follow each other
  (page number in the header), each closed by `0x82`. A single `0x80` closes
  the batch.
- After the last page, brscan4's "out of documents" is reported locally.
  No further request goes to the device.

### 4.1 JPEG (Colour)

- The concatenated payloads form one JFIF file per page: 3 components,
  4:2:0 subsampling (Y 2×2), with SOF dimensions equal to the requested `A`
  extent.
- The stream uses baseline JPEG. For exact samples, record the decoder,
  its settings and the handling of incomplete final rows (§4.3).

### 4.2 RLENGTH (Grey, Line-art)

Each row is PackBits-coded:
- a control byte `n` < 128 means copy the next `n+1` bytes;
- `n` > 128 means repeat the next byte `257−n` times;
- `n` = 128 is a no-op.

The decoded row length:
- Grey: `width` bytes, 8-bit, 0 = black and 255 = white.
- Line-art: `ceil(width/8)` bytes, MSB first, **1 = black**. That is the
  same bit sense as PBM `P4`, so rows can be written out as they are.

**ADF** (adf-grey-300, adf-lineart-300, two A4 pages each): the `X` asks
for `A=0,0,2480,4175` (legal), and the device sends only the paper's rows,
3563–3571 per page (≈302 mm), then `0x82`. The page number in the `0x82`
header counts up (1, 2), and one `0x80` ends the batch. brscan4 pads each
page to 4175 rows with white. So for RLENGTH, as for JPEG (§4.3), rows
**stop at the paper's end**; nothing marks the short page except the
early `0x82`.

Rows short of the request: on full-page flatbed scans at 100 and 300 dpi,
the device sends fewer rows than requested (1155/1161 at 100 dpi, 3475/3484
at 300 dpi). At 600 dpi and on sub-areas it sends exactly the requested
count. brscan4 pads the missing bottom rows with **white**, so a client
must do the same to produce an image of the requested size.

### 4.3 ADF pages (truncated JPEG)

- For ADF scans the SOF height is the requested height (4175 rows @300 for
  legal). The data stops at the paper's end (about 3531 rows for A4) and is
  followed by a valid EOI.
- A decoder warns "premature end of data segment" and fills the rest of the
  frame. libjpeg fills it grey.
- brscan4 shows white below the paper. Our rule: whiten every row from the
  last chunk's row counter (header offset 6) down. The counter lags the
  real content by up to one 16-row MCU band, which is blank paper margin.
  This matches brscan4 to well over 40 dB PSNR.
- Our client (`scan_page`) crops ADF pages to the counter instead, so a
  page ends where the device stopped sending rows (A4: about 299 mm).

## 5. Scan area (`A`)

brscan4 turns the user's mm area into device pixels at `R` like this.

**Area rule** (checked against every sub-area capture at 100, 150, 200,
300, 400, 600 and 1200 dpi, and the 600×1200 Grey case):

- origin offset `o = dpi/12` px in each axis (25 px @300, 1/12 in ≈
  2.12 mm), using that axis's dpi;
- `x = round16(mm·dpi/25.4 − o)`, where round16 is the nearest multiple of
  16, ties up;
- `y = floor(mm·dpi/25.4 − o)`;
- full width = `round16(210 mm·dpi/25.4)`: 832, 2480, 4960 @100/300/600.
  The lease's 213 mm (2527 px @300) is never asked for.
- full height: flatbed = the lease's `h_px`; ADF = `floor(355.6 mm·dpi/25.4 − o)`,
  4175 @300 (the lease height is 0 when the feeder is loaded).

All 28 x values fit. Of the 14 y values, 13 fit. The exception is y1 at
1200 dpi: 845 against the rule's 844 (844.88 before flooring). That is one
pixel, 0.02 mm, at a dpi our caps do not offer.

An earlier fit used an x offset of 28 px @300. That fits 100, 300
and 600 but not 400 (288 against 272) or 1200 (848 against 832); `dpi/12`
fits all of them.

The extent is kept: a 50×50 mm box gives 592×590 px @300.

| Request (mm) | 100 dpi | 300 dpi | 600 dpi |
|---|---|---|---|
| full | `0,0,832,1161` | `0,0,2480,3484` | `0,0,4960,6968` |
| 50×50 at 20,20 | `64,70,272,267` | `208,211,800,801` | `416,422,1600,1603` |

| 50×50 at 20,20 | 150 dpi | 200 dpi | 400 dpi | 1200 dpi | Grey 1200 (600×1200) |
|---|---|---|---|---|---|
| `A` | `112,105,400,400` | `144,140,528,534` | `288,281,1072,1069` | `848,845,3200,3207` | `416,845,1600,3207` |

The image comes back exactly `x2−x1` × `y2−y1` (RLENGTH may be short at the
bottom, §4.2).

## 6. Session state machine

```
connect ──► S: "+OK 200\r\n"  (or "-NG 401": busy, close, retry later)
   │
   ├─ (conn 1)  C: ESC Q        S: 30-byte caps (0xC1…)          close
   │
   └─ (conn 2)  C: ESC I R,M    S: lease
                [FlatBed, or adf=1] C: ESC D ADF   S: 0xC2 (empty) | 0x80 (paper)
                C: ESC X …      S: { chunk }* 0x82  [ { chunk }* 0x82 … ]  0x80
                   └─ C: ESC R (1b 52)   S: rest of the chunk in flight, 0x83
                close
```

- If paper is in the ADF, the device scans from the ADF whatever source the
  client meant. The lease's `adf=1` is the signal.
- If the ADF is empty and the client asked for ADF, the device scans the
  flatbed and reports no error. That is the `adf-empty` case: brscan4 got a
  normal page and returned it, with rc 0.
- So a client that wants "ADF only" must check `adf` in the lease itself and
  fail with "feeder empty".

**One connection at a time** (busy-a/busy-b, verified). While one client's
connection is open, every other connect is greeted with exactly
`2d 4e 47 20 34 30 31 0d 0a` (`-NG 401\r\n`). The device does not queue:
brscan4 closed, retried about 6 times 0.3–1 s apart, then failed
(`scanimage` rc 1, "open of device failed: Invalid argument").

**Cancel** (cancel-fb-600, SIGINT 25 s into a 600 dpi Colour scan, mid-JPEG):

- brscan4 sends `ESC R`: exactly `1b 52`, no LF and no 0x80.
- The device finishes the chunk in flight, then sends one byte, `0x83`.
  No `0x82` and no `0x80` follow.
- The socket closed about 3 s later (brscan4 itself crashed, rc 139, so who
  closed first is not shown).
- A scan started right after (after-cancel) got `+OK 200` on both
  connections and ran normally: a cancelled session leaves no busy state.
- Cancelling before `X` sends nothing: brscan4 just closes (a 4 s try).

**Live check with our client** (`brj scan`, Phase 3 acceptance,
`docs/acceptance/scan-core.md`, 2026-12-05), all verified:

- Busy: while one `brj scan` ran, a second got `-NG 401` in 0.012 s. The
  busy greeting comes at once, not after the ~1 s a ready greeting takes.
- Cancel: `ESC R` mid-page at 600 dpi Colour; the client was out 0.36 s
  later, and a scan right after ran normally (no busy state).
- Feeder empty with ADF asked, and feeder loaded with glass asked: the
  lease's `adf` field is enough. The client closes after `I`, before `D`
  or `X`, and the device does nothing.
- Feeder pages: the device stops sending rows 2–5 mm past the paper
  (A4: 3531–3540 rows @300 in JPEG, 3567–3571 in RLENGTH), always white.
- §5 area rule: six dpis of the same 20,20,50,50 mm area put a printed
  box at the same glass position, within the 16 px `x` alignment.

**Timing** (matters for client timeouts): the greeting arrives about
1.05–1.1 s after connect, and brscan4 waits about 1.1 s more before `I`.
At 600 dpi Colour the first image chunk comes about 9 s after `X`, and the
last about 30 s after that.

## 7. Errors and status codes

| Where | Value | Meaning |
|---|---|---|
| greeting | `+OK 200` | ready (observed) |
| greeting | `-NG 401\r\n` | busy: another connection is open (verified, §6) |
| after `X` | `0x83` | cancel acknowledged, after `ESC R` (verified, §6) |
| lease byte 0 | `0x00` | OK (only value observed) |
| `D ADF` reply | `0xC2` | ADF empty (observed) |
| `D ADF` reply | `0x80` | ADF holds paper (observed) |
| scanimage | "Document feeder out of documents" | local brscan4 status after the last ADF page; nothing on the wire |

The live run (§6) saw no status byte beyond these, and neither did the eSCL
acceptance run (`docs/acceptance/escl.md`, 2026-12-06) or the recovery
checks (2026-12-07). Not yet observed: a cover opened mid-scan, a paper jam and
a non-zero lease status; capture them with
`tools/rig/scan/capture.sh <case> …`.

Until such a code is captured, the service names an unknown byte by value
(`device reported status 0xNN`), reports a lost connection as `connection lost`
(or the more specific "the scanner closed the connection") and silence as a
timeout. A scan that may have moved paper or emitted a page is never restarted
automatically; check the panel for a jam or open cover before retrying.

## 8. Tooling

- `tools/rig/scan/capture.sh <case> <scanimage args…>` runs one capture in
  the `brj-rig-scan` container (brscan4 + tcpdump, host network).
- `tools/rig/scan/capture.sh --interrupt-after SECONDS <case> …` sends
  SIGINT to scanimage after SECONDS (the cancel case).
- `tools/rig/scan/capture-matrix.sh [flatbed|adf|adf-empty|res|errdif|adf-rle|fb-adf-loaded|cancel|busy]`
  runs the matrices above. The header of the script says what to load for
  each set.
- `tools/scandump.py <case.pcap> [--image out.pnm]` dumps the dialogue and
  rebuilds the pages.
- `tools/pcap.py` is a stdlib pcap reader with TCP reassembly.
- Rig gotcha: brscan4 crashes (NULL deref after `getprotobyname("tcp")`) when
  `/etc/protocols` is missing. The image therefore installs `netbase`.

## 9. The Windows drivers (offline, 2026-12-27)

Brother's WIA 2 driver (`BrWi212c.dll`, 3.18.1.1) and x86 TWAIN driver
(`BrTwdFe.ds`, `BrTwdScn.dll`, 3.17) were run in an offline Windows 11 VM
against `fake54921.py`, which sent a test chart or the recorded bytes of §4.
Everything here comes from those traces and images, and from the decompiled
drivers. `brj scan` has also used both dialogues with the real scanner, see
[On the device](#on-the-device-2026-12-28). The Windows drivers themselves have
never talked to it.

### Requests

Each uses one connection, with no `Q` and no `D ADF` probe.

| | WIA 2 | TWAIN |
|---|---|---|
| source | `S`, then `FB` or `ADF`; one status byte back | none |
| lease `I` | `R`, `M`, an empty line | `R`, `M`, `D=SIN` |
| scan `X` | `R M C [J=MID] B N U=OFF A`, then `P=1` when the glass was asked for | `R M C [J=MIN] B N A D=SIN G=0` |

`B` and `N` are 50 plus the brightness or contrast in -50..50. TWAIN's
-1000..1000 is divided by 20. WIA goes on whatever byte answers `S` (0x80,
0xC2, 0xC3 and 0xC5 were tried). It takes 0x00 for no answer and waits
about 50 s. WIA's threshold property changes nothing on the wire.

### Area

Lengths are in 1/1000 in and all divisions truncate, except where noted.

**WIA.** The paper is 8500×11693 (glass) or 8500×14000 (feeder). The scannable
part, 8421×11614 or 8421×13921, starts 39 units (0.039 in) from the left and top.

- On the glass, the request leaves out what lies in a margin, and `A` counts
  from the scannable part. The feeder keeps that margin on both sides whatever the
  offset.
- The width in `A` is rounded up to 16 px and shortened in steps of 16 px to
  end within the lease's width.
- The page has the size asked for. The image sits at the margin, moved right
  to a whole byte for line art; everything else is white, including rows the
  scanner did not send.
- An area wholly inside a margin fails without a scan.

**TWAIN.** Only the frame's size counts: the driver discards its position.
The image is the frame less 80 units (0.08 in) in each direction, at most the scannable
part. The feeder centres it. Pixels are rounded to nearest and the width in
`A` up to 16 px, and the extra columns are cut off. The default frame is A4,
8267×11692.

### Image processing

- JPEG rows from the last chunk's row counter on are white, as in §4.3.
- Brightness and contrast are applied by the driver **as well as** sent. With
  b and c in -50..50 and d = v - 128, a sample v becomes
  `t + 128 + 2b` clamped to 0..255, where t is `d*255/(255-4c)` for c > 0 and
  `d*(255+4c)/255` otherwise, truncated towards zero and not clamped.
- WIA does this for grey and for each colour channel. TWAIN does it for grey
  only. Neither does it for line art or for the white it adds.
- Nothing else changes a sample: no colour table, gamma or sharpening
  appeared. WIA reads a grey correction table only if the registry has
  `DeviceData\GrayCorrect`, which this installation does not. Whether
  `BrLutCm.dat` and `brmfgray.bin` are opened was not traced.

### On the device (2026-12-28)

- `S` answered 0x80 for `FB` and `ADF`, whatever the feeder held.
- After `S` the lease names the source asked for, not the feeder's state: 2 after
  `FB` with paper in the feeder, 1 after `ADF` with none.
- `S` with `FB` scans the glass and leaves paper in the feeder alone.
- `S` with `ADF` and no paper: `X` is answered with the single byte 0xC2.
- `D=SIN` changes nothing in the lease. With paper in the feeder it names the
  feeder, as without `D=SIN`.
- An `A` height of 14 in is accepted from the feeder; A4 sheets end after about
  1185 rows at 100 dpi.

### Status bytes named by the WIA driver

0xC2 no document, 0xC3 document jam, 0xC4 cover open, 0xC5 device busy, 0xC6
memory full, 0xC8 duplex document length, 0xC9 secure function lock, 0xD0
illegal parameter, 0xE3 cancelled after a timeout, 0xE5 lamp, 0xE6 A/D
converter, 0xE7 CCD, 0xEA multiple feed, 0x86 stop key. The driver also
accepts a "white data" chunk, a header without a payload. Our parser rejects
it, and no capture holds one.

### In this app

`--profile windows-wia|windows-twain` and `BRJ_SCAN_PROFILE` follow these
drivers. `compat`, the default, is the brscan4 dialogue of §6. Deliberate
differences from Windows:

- TWAIN refuses a glass scan with paper in the feeder, and a feeder scan without
  paper, from the lease. Windows goes on.
- WIA scans the glass whatever the feeder holds, as Windows does. An empty feeder
  is reported after `X`, so over eSCL the job starts and then fails.
- `--source auto` with WIA uses a separate connection to look at the feeder.
- The TWAIN profile refuses an area with an offset.
- With TWAIN, rounding a centred feeder frame can ask for one column fewer than
  the page has (A4 at 600 dpi, for example). We leave that column white; no
  capture shows what Windows does.
- With no area given, the feeder scans 14 in. Areas in mm are rounded to the
  nearest pixel.

Not covered: 1200 dpi, TWAIN's interpolated resolutions, cancelling from
Windows and TWAIN's private set-area call.

### Captures

`tools/rig/scan/proxy.py NAME.jsonl --fake-port PORT` records a trace, on
loopback only. `manifest.py` lists the captures with checksums, and
`tests/integration/test_windows_scan.py` replays them through `brj scan` and
eSCL. The WIA sizes in the manifest are those Windows delivered, so the replay
does not test how an oversize request is cut down. The captures stay in
`fixtures/private/re/scan`. 42 cases were made after the rules above were
written and were not used to derive them; 24 are repeats.
