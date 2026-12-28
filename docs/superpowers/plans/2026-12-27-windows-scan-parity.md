# Windows Scan Parity Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Status, 2026-12-28:** Coded as the profiles `windows-wia` and `windows-twain`; `compat` stays the default. All
542 recorded scans replay exactly, 421 of them also through eSCL, and glass and feeder worked on the real
scanner. The step boxes were not kept, and the baseline below is from before the work. Results and the checks
still open are in [windows-parity.md](../../acceptance/windows-parity.md#windows-scan-parity-2026-12-28).

**Goal:** For each Windows API and accepted setting, reproduce the scanner conversation and every delivered pixel on identical response bytes. Test WIA 2 and native TWAIN separately. If they differ, keep separate profiles and document which is selected. Never combine one API's request with the other's image.

**Baseline (2026-12-27):** No Windows scan has passed replay. The [Linux measurements](../../protocol/scan.md) distinguish the wire decoder (23/24 flatbed images exact) from the current app (20/21 supported flatbed images exact against scanimage). Before changes, save the app's requests, decoded samples, dimensions, errors and page counts for both sources as the compatibility baseline.

**Tech Stack:** C11, Python 3 (stdlib), the Windows VM, the private scan rig in `tools/rig/scan`.

**Spec:** `docs/protocol/scan.md`. Private files: `fixtures/private/re/scan/`.

## Global Constraints

- Ask the owner before the VM first reaches the scanner, and before each session that scans.
- The VM may reach only the scanner's TCP port 54921, through a recording proxy on the host. No other network access.
- Brother's files and all scans stay in `fixtures/private/`.
- Scans contain what is on the glass: use a test sheet, never a personal document.
- The compatibility profile preserves the current app’s request and output behaviour. Keep the existing Linux replay and synthetic tests.

## Task 1. Identify and trace both driver chains

**Evidence:** These are installer and binary observations. Confirm the active code paths at runtime.

- The network model section `MFCJ470DW.NET.SCN.NT` in private `re/scan/inf.txt` selects `BrWia20MiniDrvLAN` (`BrWi212c.dll` and `BrJDec.dll` in `re/win/amd64/`). `BrWia12c.dll` belongs to WIA 1. The WIA settings report optical 1200×2400, glass 8421×11614, feeder 8421×13921, `EnCmpJ=1` and `CmpRate=2`.
- The original installer contains the x86 TWAIN source `BrTwdFe.ds`, `TWMFJ470DWN.ini`, helpers `brtwds.dll` and `brtwdscn.dll`, `BrTwJDec.dll` and `BrScnFlt.dll`. The LAN INI specifies model 23, `NoUseQcmd=1`, `ScanCmdVer=9`, device brightness and contrast, margins of 40, auto crop and paper detection. These are leads, not measured behaviour.

- [ ] **Step 1:** Use the existing RE toolchain if available. Keep binary hashes, versions, extracted files and decompilation private. Trace network transport including `BrNetSti.dll`, request construction, decoder selection, scaling, clipping, grey conversion, colour profiles, gamma, noise reduction and thresholding. Check for actual reads of `BrLutCm.dat` and `brmfgray.bin`.
- [ ] **Step 2:** Snapshot the VM before installation. Verify the installed modules and hashes. Use a WIA 2 client and an x86 TWAIN client bound to the native LAN source. Reject a WIA bridge as a native TWAIN reference. Record default, supported, requested and returned properties separately for each.
- [ ] **Step 3:** Document code evidence and open questions in `docs/protocol/scan.md`. A registry setting or string alone cannot establish that a transform runs.

## Task 2. Capture and replay Windows sessions

**Files:** `tools/rig/scan/{proxy.py,wiascan.cs,twainscan.cs}`, `tools/scandump.py`, `tests/integration/fake54921.py`.

- [ ] **Step 1:** Preflight against a fake endpoint only. Use explicit addressing and an isolated VM link with no route to hardware. If setup needs discovery outside the approved port, record the blocker. Keep the real forwarding target disabled until approved.
- [ ] **Step 2:** Record ordered connect, bytes in both directions, EOF, cancel and error events per connection. Add a reader for this format or convert it to the streams used by the PCAP tools. Replay by protocol boundaries, independent of TCP segmentation. Fail on early closure, extra requests, unconsumed events or missing pages. Test split and coalesced reads, busy, empty feeder, cancellation, truncated data and disconnects.
- [ ] **Step 3:** After approval, use a stationary test chart on the glass and identifiable sheets in a mixed-length feeder batch. Start with colour, grey and line-art at 100, 300 and 600 dpi, then 150, 200 and 400 for full advertised coverage. Include full area, offset regions with odd widths, clipping and page boundaries. Test brightness and contrast separately at defaults, endpoints and intermediate values in the API's actual units. Record rejected or coerced settings. Track remaining Windows resolutions and options as uncovered.
- [ ] **Step 4:** Store a checksummed private bundle per case with API, driver and client versions, properties, transfer format, complete trace, raw payloads and lossless delivered image per page. Keep temporary images, spool and logs private. Include a second run with identical response bytes through Windows to detect nondeterminism. Reserve independent cases for validation.
- [ ] **Step 5:** Inspect the raw bytes before applying any Linux conventions. `scandump.page_to_pnm` uses external `djpeg`, whitens incomplete JPEGs and pads or truncates RLENGTH rows. Preserve received row counts, partial rows and original compressed bytes. Use decoder intermediates or controlled probes to distinguish decoding from later processing.

## Task 3. Match the request and negotiation

- [ ] **Step 1:** Compare every connection, greeting, query, lease, start, page acknowledgement and termination against the corresponding Windows trace. In particular test whether TWAIN omits the initial query that `libbrj/scan.c` currently sends. Compare raw command bytes and field order as well as parsed values.
- [ ] **Step 2:** Add failing replay tests, then implement the selected profile across `scan_proto.c`, `scan.c`, model caps, request types, CLI and eSCL. Map units, origins, rounding and negotiated X/Y resolutions explicitly. The current model offers six square resolutions. The session rejects asymmetric leases and feeder regions. `escl_xml.c` ignores feeder regions and brightness/contrast. Implement verified mappings or report unsupported combinations explicitly.
- [ ] **Step 3:** Verify the accepted settings reach the actual wire through both CLI and service. Check cancellation, device lock release and subsequent jobs. Run the compatibility baseline with Windows processing and Windows request changes disabled together.

## Task 4. Match the pixels

- [ ] **Step 1:** Implement each measured operation in driver order with a failing recorded-input test first. Cover `scan_page.c`, `scan_out.c` and the service handoff. Check integer rounding, resampling, colour management, polarity, cropping and missing bottom rows. Never repeat an adjustment already performed on device.
- [ ] **Step 2:** Compare identical compressed input through both decoders. Log dimensions, channel mismatch counts, first mismatch and maximum error. Require zero sample differences including ±1. Normalize only storage conventions such as stride, channel order, bit packing and orientation. Test odd row lengths and feeder truncation.
- [ ] **Step 3:** Test JPEG delivery separately. `scan_out.c` passes intact colour JPEG through unchanged and re-encodes other eligible pages at quality 90. Disable passthrough when a required transform would be skipped. Use lossless output for exact pixel acceptance.
- [ ] **Step 4:** Expose the verified profile and a compatibility switch. Gate default changes on passing both the new acceptance matrix and the existing baseline. Report unsupported and untested cases separately from matches.

## Task 5. Verify the complete app

- [ ] **Step 1:** Extend `tests/integration/test_escl.py` beyond its synthetic fake. Replay the recorded sessions, explicitly request `image/png`, decode each returned PNG and compare every sample to the corresponding Windows API output. Assert negotiated dimensions, page order, count, final NextDocument 404 and complete trace consumption. Include held-out cases and negative controls for one changed pixel, one wrong command and one dropped page.
- [ ] **Step 2:** Run per-API request and pixel checks together. Public tests may skip absent private fixtures. Acceptance requires a complete verified manifest, no skipped required cases and no mismatches. Document client-side changes separately (see `docs/acceptance/escl.md`).
- [ ] **Step 3:** With separate session approval, compare physical scans through SANE and Windows for repeatability. Record patch measurements, client, dimensions and any padding in `docs/acceptance/`. Physical averages cannot certify exact replay.
