# Windows Scan Parity Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A scan through our app has the same pixels as the same scan through Brother's Windows driver.

**Architecture:** Scan parity has two halves: the request sent to the scanner, and what the driver does to the returned data. Today only Brother's *Linux* driver has been compared (24 byte-identical cases). This plan first learns what Windows does, then ports it. Tasks 3 and 4 depend on what Tasks 1 and 2 find, so they get their details then.

**Tech Stack:** C11, Python 3 (stdlib), the Windows VM, the private scan rig in `tools/rig/scan`.

**Spec:** `docs/protocol/scan.md`. Private files: `fixtures/private/re/scan/`.

## Global Constraints

- Ask the owner before the VM first reaches the scanner, and before each session that scans.
- The VM may reach only the scanner's TCP port 54921, through a recording proxy on the host. No other network access.
- Brother's files and all scans stay in `fixtures/private/`.
- Scans contain what is on the glass: use a test sheet, never a personal document.
- Existing Linux-driver cases stay byte-identical when the new processing is off.

## Known facts

From strings and settings in the driver files, not yet from running them:

- The WIA drivers contain sRGB profile conversion, a grey correction table and gamma code.
- The TWAIN driver contains colour matching (`BrLutCm.dat`), `brmfgray.bin` and noise reduction. Neither data file was found by name in the installer.
- Whether any of this runs for this model is unknown.
- Driver settings file: optical 1200×2400 dpi, glass 8421×11614, feeder 8421×13921, `EnCmpJ=1`, `CmpRate=2`.

---

### Review gates for exact parity

- Identify the Windows API for every reference. The private WIA DLL `brwia12c.dll` is x64 and imports `wiasWritePageBufToFile`. Both TWAIN helpers `brtwds.dll` and `brtwdscn.dll` are x86. Verify the installed data source and use a matching client. A WIA capture cannot establish TWAIN behaviour.
- Save negotiated properties, driver version, request, response and lossless API output together. Compare dimensions, page order and every sample after unpacking stride, orientation and channel order. Record any profile conversion. Avoid a second lossy encode.
- Replay the same recorded scanner response through the app and explicitly request `image/png` for the decoded eSCL comparison. Test JPEG delivery separately. The JPEG path in `src/escl.c` and `libbrj/scan_out.c` re-encodes at quality 90. Include truncated feeder pages and partial final rows. Separate physical scans measure repeatability only. Windows pixel parity remains unverified until replay passes.

### Task 1: Read the Windows scan drivers

**Files:** Create `fixtures/private/re/decompiled/scan-*.c` (private); modify `docs/protocol/scan.md`

- [ ] **Step 1:** Check for the existing print RE toolchain first. Decompile the WIA and TWAIN drivers.
- [ ] **Step 2:** For this model's settings, trace: the fields of the `X` request, every step from received bytes to delivered pixels, and where its tables come from.
- [ ] **Step 3:** Write the findings into `scan.md` as *(code)* facts, with a list of open questions for Task 2.

### Task 2: Record real Windows scans

**Files:** Create `tools/rig/scan/proxy.py`, `tools/rig/scan/wiascan.cs` and a TWAIN capture client

- [ ] **Step 1:** Write the proxy: listens for the VM, forwards to the scanner, saves both directions. Test it against the existing fake scanner.
- [ ] **Step 2:** Install the scan driver in the VM from the installer already there. Take a snapshot first.
- [ ] **Step 3:** Ask the owner, then scan one test sheet without moving it: colour, grey and black-and-white at 100, 300 and 600 dpi; one sub-area; brightness and contrast at −50, 0 and +50; the same through the feeder.
- [ ] **Step 4:** For each scan store the request, the raw data and the delivered image.
- [ ] **Step 5:** Decode the raw data with `scandump.py` and compare it with the delivered image. This shows exactly what the driver changed, with no scan-to-scan noise.

### Task 3: Match the request

- [ ] **Step 1:** Compare Windows' `X` fields with ours for each case and put the differences in a table in `scan.md`.
- [ ] **Step 2:** Test, then implement each difference in `libbrj/scan_proto.c`.

### Task 4: Match the processing

- [ ] **Step 1:** From Task 2's pairs, list each processing step: resampling, colour conversion, grey table, gamma, edge cropping.
- [ ] **Step 2:** One step at a time: failing test that feeds the recorded raw data, port, test passes.
- [ ] **Step 3:** Compare JPEG decoding on identical compressed bytes. Record mismatch counts and maximum error per channel. Even ±1 fails exact parity.
- [ ] **Step 4:** Offer the steps over eSCL as the default, with an option to switch them off.

### Task 5: Check through the app

- [ ] **Step 1:** Ask the owner, then scan the test sheet with SANE through our app and with Windows, one after the other. Compare average colour per patch.
- [ ] **Step 2:** Record the result in `docs/acceptance/`.
