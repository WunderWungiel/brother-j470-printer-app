# MFC-J470DW network scan protocol (TCP 54921)

Decoded from captures of Brother's `brscan4` 0.4.11 talking to our
MFC-J470DW, using `tools/rig/scan` and `tools/scandump.py`. Captures are in
`fixtures/private/scan/` (not committed). Every fact here comes from those
captures unless it is marked **unverified**.

Verification: `tests/tools/test_scandump.py` rebuilds all 18 flatbed cases
(Colour / Grey / Line-art × 100 / 300 / 600 dpi × full / sub-area) and the
3-page ADF case from the wire. The output is **byte-identical** to
scanimage's output in every case.

Prior art and how it compares: `prior-art.md`.

## 1. Transport

- TCP to port 54921 on the device (`BRWxxxxxxxxxxxx.local`). No TLS and no
  auth.
- brscan4 opens **two connections** per scan: a capability query
  (connection 1, closed after the reply), then the scan session
  (connection 2).
- On connect, the device first sends a 9-byte status line ending in CRLF:
  - `+OK 200\r\n` means ready. This is the only one observed.
  - `-NG 401` means busy (from prior art, **unverified**). Expect it while a
    copy or another scan is running.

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
| `X` | start scan | `R M C J B N A S P G L` (always in this order) |

### Fields of `X` (and `I`)

| Field | Values seen | Meaning |
|---|---|---|
| `R` | `100,100`, `300,300`, `600,600` | x,y dpi |
| `M` | `CGRAY` / `GRAY64` / `TEXT` | Colour 24-bit / Grey 8-bit / Line-art 1-bit |
| `C` | `JPEG` (Colour), `RLENGTH` (Grey, Line-art) | data encoding. brscan4 never sends `NONE` (**unverified** whether the device accepts it) |
| `J` | `MID` | always `MID`, meaning unknown (JPEG quality?) |
| `B`, `N` | `50` | brightness and contrast, 0–100, 50 = neutral. brscan4 sends `B`/`N` even for Colour, where its UI greys them out |
| `A` | `x1,y1,x2,y2` | scan area in device pixels at `R` (see §5) |
| `S` | `NORMAL_SCAN` | |
| `P`, `G`, `L` | `0` | unknown, always 0 |

brscan4's SANE mode names map to `M` as follows:
- "24bit Color[Fast]" → `CGRAY`;
- "True Gray" → `GRAY64`;
- "Black & White" → `TEXT`.

The fourth mode, "Gray[Error Diffusion]", was not captured. It is probably
`ERRDIF` (**unverified**).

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
| 600 | 2 | 213 | 5055 | 295 | 6968 |
| 300, ADF loaded | 1 | 213 | 2527 | **0** | **0** |

- When the ADF is loaded, the page length is unknown, so the height comes
  back as 0. brscan4 then requests legal length (355.6 mm) and the device
  sends however much paper there is (§4.3).
- The lease mode doesn't change the numbers.

### `D` (ADF probe) reply

- One byte. `0xC2` is the reply when the ADF is empty.
- brscan4 sends `D ADF` only when the source is FlatBed, presumably to warn
  if paper is in the feeder. No capture had it loaded at that moment, so the
  "paper present" reply is **unverified**.

### Device capabilities (this unit)

| | Flatbed | ADF |
|---|---|---|
| Max width | 213 mm. brscan4 caps the request at 2480 px @300 (210 mm, aligned to 16 px) | same |
| Max height | 295 mm (3484 px @300) | unbounded by the lease. brscan4 asks for 355.6 mm (legal) |
| Resolutions captured | 100, 300, 600 | 300 |
| Resolutions brscan4 offers | 100 150 200 300 400 600 1200 2400 4800 9600 (above 1200 is probably interpolated by the host, **unverified**) | |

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
- Decode with any baseline JPEG decoder. libjpeg-turbo's output is
  byte-identical to brscan4's.

### 4.2 RLENGTH (Grey, Line-art)

Each row is PackBits-coded:
- a control byte `n` < 128 means copy the next `n+1` bytes;
- `n` > 128 means repeat the next byte `257−n` times;
- `n` = 128 is a no-op.

The decoded row length:
- Grey: `width` bytes, 8-bit, 0 = black and 255 = white.
- Line-art: `ceil(width/8)` bytes, MSB first, **1 = black**. That is the
  same bit sense as PBM `P4`, so rows can be written out as they are.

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
- A real client should also crop to the counter, rather than return a
  legal-length page with white at the bottom. That is a product decision
  for the eSCL phase.

## 5. Scan area (`A`)

brscan4 turns the user's mm area into device pixels at `R` like this:

- x1 and x2 are aligned to multiples of 16 px. The full width is 2480 px
  @300 rather than the lease's 2527.
- The origin is shifted by about **−2.4 mm in x and −2.1 mm in y**. Asking
  for a box at (20 mm, 20 mm) sends x1/y1 = 208/211 @300 (17.6/17.9 mm).
  The device's coordinate origin therefore sits a couple of millimetres
  outside the visible glass corner.
- The extent is kept: a 50×50 mm box gives 592×590 px @300.

| Request (mm) | 100 dpi | 300 dpi | 600 dpi |
|---|---|---|---|
| full | `0,0,832,1161` | `0,0,2480,3484` | `0,0,4960,6968` |
| 50×50 at 20,20 | `64,70,272,267` | `208,211,800,801` | `416,422,1600,1603` |

The image comes back exactly `x2−x1` × `y2−y1` (RLENGTH may be short at the
bottom, §4.2).

## 6. Session state machine

```
connect ──► S: "+OK 200\r\n"  (or "-NG 401": busy, close, retry later)
   │
   ├─ (conn 1)  C: ESC Q        S: 30-byte caps (0xC1…)          close
   │
   └─ (conn 2)  C: ESC I R,M    S: lease
                [flatbed only] C: ESC D ADF   S: 0xC2 (ADF empty)
                C: ESC X …      S: { chunk }* 0x82  [ { chunk }* 0x82 … ]  0x80
                close
```

- If paper is in the ADF, the device scans from the ADF whatever source the
  client meant. The lease's `adf=1` is the signal.
- If the ADF is empty and the client asked for ADF, the device scans the
  flatbed and reports no error. That is the `adf-empty` case: brscan4 got a
  normal page and returned it, with rc 0.
- So a client that wants "ADF only" must check `adf` in the lease itself and
  fail with "feeder empty".

## 7. Errors and status codes

| Where | Value | Meaning |
|---|---|---|
| greeting | `+OK 200` | ready (observed) |
| greeting | `-NG 401` | busy (prior art; **unverified**) |
| lease byte 0 | `0x00` | OK (only value observed) |
| `D ADF` reply | `0xC2` | ADF empty (observed) |
| scanimage | "Document feeder out of documents" | local brscan4 status after the last ADF page; nothing on the wire |

Not yet observed: a cover opened mid-scan, a paper jam, cancel (`ESC R` in
prior art) and a non-zero lease status. Capture these in Phase 3 when
writing the client, with `tools/rig/scan/capture.sh <case> …`.

## 8. Tooling

- `tools/rig/scan/capture.sh <case> <scanimage args…>` runs one capture in
  the `brj-rig-scan` container (brscan4 + tcpdump, host network).
- `tools/rig/scan/capture-matrix.sh [flatbed|adf|adf-empty]` runs the
  matrices above.
- `tools/scandump.py <case.pcap> [--image out.pnm]` dumps the dialogue and
  rebuilds the pages.
- `tools/pcap.py` is a stdlib pcap reader with TCP reassembly.
- Rig gotcha: brscan4 crashes (NULL deref after `getprotobyname("tcp")`) when
  `/etc/protocols` is missing. The image therefore installs `netbase`.
