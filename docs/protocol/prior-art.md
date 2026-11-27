# Prior art: open-source Brother network scan implementations

Surveyed 2026-11-27 (GitHub search: "brother 54921", "brscan protocol",
"brother scan protocol"). Every fact below is a *claim made by that project*,
for other models. Each one is a hypothesis that our own MFC-J470DW captures
must confirm (`docs/protocol/scan.md`). No code from these projects is copied
into this repo. Where a licence allows reuse, we still reimplement from our
own captures and use the projects only as a guide to what to look for.

## Summary

| Project | Licence | Models | Lang | State | Reuse |
|---|---|---|---|---|---|
| [v0lp3/mfc-j430w](https://github.com/v0lp3/mfc-j430w) | **none** (all rights reserved) | MFC-J430W (brscan4, same J4xx generation as ours) | Go | Partial; no compressed-image decode | Ideas only |
| [darsto/brother-scand](https://github.com/darsto/brother-scand) → [rumpeltux/brother-scand](https://github.com/rumpeltux/brother-scand) | MIT | DCP-J105 (tested) | C11 | Working; scan + button daemon | Ideas; MIT would allow code reuse with attribution, but we don't need to |
| [Equidamoid/dcp1610](https://github.com/Equidamoid/dcp1610) | GPL-3.0 | DCP-1610 (laser) | Python | Experimental | Ideas only (GPL is incompatible with copying into our tree) |
| [jmesmon/brother2](https://github.com/jmesmon/brother2) | none stated | MFC-7820N | C | "Not yet functional" | Ideas only; its `PROTO` notes are the best written description |
| [davidar/mfc7400c](https://github.com/davidar/mfc7400c) | none stated | MFC-7400C (USB) | C | Working for USB | Ideas only; same message framing over USB |
| [tristianc/brother-scan](https://github.com/tristianc/brother-scan) | GPL-3.0 | various | Python | Button listener only | Relevant to Task 4 only |

None of them covers MFC-J470DW explicitly. mfc-j430w is the closest
relative.

## Protocol facts claimed (to verify against our captures)

### Session (TCP 54921)

- On connect, the device sends a status line: `+OK 200` means ready and
  `-NG 401` means busy. brother2 says it is followed by `0x03 0x0a`
  (unverified).
- Requests are framed as `ESC <type> \n` + `K=v1,v2\n`…, terminated by `0x80`.
  For example (mfc-j430w):
  - `\x1bI\nR=300,300\nM=CGRAY\n\x80`, the "I" request (information or lease);
  - `\x1bX\nR=…\nM=…\nC=JPEG\nJ=MID\nB=50\nN=50\nA=0,0,w,h\n\x80`, the "X"
    request (start scan). brother-scand sends the fields in the order
    `RMCJBNADGL`.
  - `\x1bK\n\x80` (brother-scand): sent at end of session (meaning unknown).
  - `Q` (query capabilities) and `R` (cancel) appear in brother2, taken from
    the old SourceForge driver.
- The "I" reply is `ESC 0x00` + 7 comma values:
  `xdpi,ydpi,adf,plane_w_mm(?),px_w,plane_h_mm(?),px_h`. The adf field is 1
  or 2, and mfc-j430w reads 2 as "ADF has paper". mfc-j430w also reports a
  "firmware bug" where plane height can be 0 and substitutes A4 294 mm. The
  ADF is used automatically when it holds paper.
- Fields:
  - `R` resolution x,y;
  - `M` mode: `CGRAY` (colour), `GRAY64` (grey), `TEXT` (line-art), with
    `ERRDIF` and `C256` on older models;
  - `C` compression: `JPEG` / `RLENGTH` / `NONE`;
  - `B` brightness and `N` contrast, 0–100 with default 50;
  - `A` area `x1,y1,x2,y2` in pixels at the chosen resolution;
  - `J`, `D`, `G` and `L` are not understood.

### Image data

- The data is chunked. brother-scand reads a 10-byte header:
  - `id` (u8);
  - `magic` (u16 LE, must be 0x07);
  - `page` (u16 LE);
  - `unk` (u8);
  - `progress` (u16 LE);
  - `unk` (u16 LE), then the payload.

  mfc-j430w instead uses a 12-byte header with the payload length as a u16
  LE at offset 10. **These two disagree, so our captures settle it.**
- Header ids:
  - `0x64` = data chunk;
  - `0x82` = end of page;
  - `0x80` = end of scan (all pages);
  - a 1-byte message `0x80` alone = end (brother-scand).
- Colour with `C=JPEG`: each page's payload is a JPEG stream.
- Grey with `C=NONE`: raw 8-bit rows.
- `RLENGTH` is unspecified everywhere. It is likely PackBits-like, to be
  determined from the captures plus disassembly of `libbrscandec*.so`.

### Scan buttons (feeds Task 4)

- brother-scand registers with SNMP set to
  `1.3.6.1.4.1.2435.2.3.9.2.11.1.1.0`. The value is a string, sent once per
  function:
  `TYPE=BR;BUTTON=SCAN;USER="<name>";FUNC=<IMAGE|OCR|EMAIL|FILE>;HOST=<ip>:54925;APPNUM=<n>;DURATION=360;BRID=<pw>;CC=1;`
- Re-registration is needed before `DURATION` (360 s) runs out.
- Button events arrive on UDP **54925**.
- Other OIDs it references are `…2435.2.3.9.4.2.1.5.5.6.0` and
  `…2435.2.3.9.2.11.1.2.0`.

## Brother's own docs

- Brother's support pages list TCP 54921 for network scanning and 54925 for
  scan-to-PC notifications on several models.
- A [Troubleshooters.com write-up](https://troubleshooters.com/linux/void/voidbrother.htm)
  reports that outbound TCP 54921 is the only port brscan4 needs.
