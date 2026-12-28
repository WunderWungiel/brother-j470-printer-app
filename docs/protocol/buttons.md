# MFC-J470DW scan-to-PC buttons (SNMP registration + UDP 54925 events)

Observed 2026-11-27 on MFC-J470DW (`BRWxxxxxxxxxxxx.local`) with Brother's
`brscan-skey` 0.3.6 in `tools/rig/skey/`, then reproduced with no Brother
code by `tools/skey_probe.py`. Captures: `fixtures/private/skey/` (gitignored).
The open-source project [brother-scand](https://github.com/rumpeltux/brother-scand)
describes the same for another model.

## 1. Overview

```
PC ──SNMPv1 SetRequest (UDP 161, community "internal")──▶ device   register, every ≤360 s
PC ◀──────────── GetResponse (echoes varbinds, error 0) ── device
       … user picks Scan → to PC → <function> → <PC name> → Start …
PC ◀──────── UDP datagram to <HOST> port 54925 (×2) ────── device   button event
PC ──TCP 54921 scan session (see scan.md), PC's own settings──▶ device
```

The device only announces which function was chosen. **Every scan parameter
(resolution, mode, area, source) is the PC's choice.** The event's `P1..P4`
were all `0` in every capture.

## 2. Registration

- Transport: SNMPv1 (`version` = 0) `SetRequest` (PDU tag `0xA3`) to
  UDP 161, with community string **`internal`**. A public/other community
  was not tried.
- OID **`1.3.6.1.4.1.2435.2.3.9.2.11.1.1.0`**, type OCTET STRING. brscan-skey
  sends **one SetRequest with four varbinds, all on this same OID**, one per
  function, in this order:

  | FUNC  | APPNUM | LCD menu entry |
  |-------|--------|----------------|
  | IMAGE | 1      | Image          |
  | OCR   | 3      | OCR            |
  | EMAIL | 2      | E-mail         |
  | FILE  | 5      | File           |

- Value (ASCII, no NUL, no trailing newline):

  ```
  TYPE=BR;BUTTON=SCAN;USER="<name>";FUNC=<FUNC>;HOST=<pc-ipv4>:54925;APPNUM=<n>;DURATION=360;BRID=;
  ```

  - `USER` is the name shown in the LCD's PC list. brscan-skey uses the
    login name (it was `root` in the container). Any short ASCII name
    worked (`brjprobe`). Quotes are literal.
  - `HOST` is the PC's IPv4 address as the device should reach it, plus
    port 54925. It must be a literal IP: the device sends there and does
    no name lookup.
  - `DURATION=360` is the registration's lifetime in seconds.
  - `BRID=` is empty: it is the PIN, and no PIN was set. brscan-skey's
    `-p` option fills it. Not tested.
- Reply: a `GetResponse` with `error-status` 0 that echoes all four
  varbinds. This took about 250 ms in the captures.
- Before each SetRequest, brscan-skey sends a `GetRequest` (community
  `public`) for
  `1.3.6.1.4.1.2435.2.4.3.2435.5.39.6.0`. This device answers
  `noSuchName` (error-status 2). Registration works without it, and the probe omits it.
- Re-registration interval: brscan-skey re-sent the same SetRequest every
  **~300 s** (observed 301, 330, 299 s), which is inside `DURATION=360`.
  The probe uses 300 s. It retries after 10 s if there is no reply or an
  error.
- Byte-exactness: `skey_probe.build_registration("root", ip, request_id)`
  reproduces brscan-skey's packet byte for byte
  (`tests/tools/test_skey_probe.py::test_registration_matches_brscan_skey`).
- Unregistering: we saw no explicit delete. The entry just ages out after
  `DURATION`. A PC that stops re-registering is still listed until the
  lifetime of its last registration runs out (360 s there too), and then
  the LCD says "check connection".

## 3. Button event (UDP 54925)

- Device → PC, from an ephemeral source port to `HOST`'s port 54925.
- **Each event is sent twice, ~2 s apart (1.97–2.0 s), with the same
  source port and identical bytes.** The second copy arrives even when the
  PC has already opened the scan session, so it is unconditional and not
  a missing-ack retry. The PC sends no reply. Dedup on
  (source IP, source port, `SEQ`).
- Layout:

  | offset | value | meaning |
  |--------|-------|---------|
  | 0      | `0x02` | constant (message type?) |
  | 1      | `0x00` | constant. Probably the high byte of the length at 1–2 |
  | 2      | n      | **total datagram length + 1** (= text length + 5). Seen 0x75–0x7b |
  | 3      | `0x30` (`'0'`) | constant |
  | 4…     | ASCII  | `KEY=VALUE;` list, no NUL terminator |

- Text, e.g.:

  ```
  TYPE=BR;BUTTON=SCAN;USER="root";FUNC=FILE;HOST=192.168.1.79:54925;APPNUM=5;P1=0;P2=0;P3=0;P4=0;REGID=18044;SEQ=1;
  ```

  - `USER`, `FUNC`, `HOST` and `APPNUM` echo the registration that was
    chosen on the LCD. `FUNC` gives the button (IMAGE / OCR / EMAIL /
    FILE).
  - `P1..P4`: always `0`. These are probably panel-side scan options this
    model doesn't offer.
  - `REGID`: a 5-digit number that changes on every event, in steps of
    ±184 in both sessions (18044, 17860, 17676, then 18228, 18412, 18596,
    18780). Opaque, and not needed.
  - `SEQ`: a device-wide event counter. It kept counting across the
    brscan-skey session and the probe session (1–4, then 5–8). It probably
    resets on power cycle (not tested).

## 4. Follow-up and LCD behaviour

- Panel flow: Scan → to PC → {Image, OCR, E-mail, File} → pick the PC name
  → **"Press Start"** → Start. The event is sent only when Start is
  pressed.
- LCD then shows **"Connecting to PC"**.
  - If the PC opens a TCP 54921 scan session (brscan-skey's script did so
    about 1.6 s after the event), the scan runs normally. If no session
    comes, the LCD stays on "Connecting to PC" for a while and then returns
    to the home screen by itself. There is no error message. The timeout
    was not measured.
- After a glass page the LCD asks **"Next page?"** (1 Yes / 2 No).
  - **No** ends the session and the LCD returns to idle.
  - **Yes** keeps the same TCP session open: the LCD asks for the next page
    and then OK, and the next page is scanned in that session. No second
    UDP event and no second TCP session arrived. The pages of one press
    share one output stem, and the PC's post-scan command runs only after
    No.
- With the feeder the device does not ask "Next page?". After the last
  sheet it returns straight to the scan menu (observed with three pages).
- During an eSCL scan started from the PC, the panel ignores Scan → to PC:
  choosing any function did nothing and no button event was sent. The PC's
  "scanner busy" path is therefore not reachable from the panel; it is
  covered by the fake-device tests.
- LCD name:
  - A new name from a re-registration appears within about 0.4 s. For a
    short while the LCD lists both the old and the new name; after a rename
    the old name was gone 74 s later.
  - With no registration (the PC disabled the buttons), the last entry ages
    out at the end of its `DURATION` (360 s from the last successful
    registration). The LCD then says **"check connection"** and no longer
    lists the name. That was observed about 3 min after the disable,
    because the last registration was already 2 min old.

## 5. Implications for the service

- To get buttons, the service needs: a UDP 54925 listener; one SNMP
  SetRequest every ≤300 s per device, sent to the device's *current* IP
  with *our* current source IP in `HOST`, re-resolved each time since
  either can change on DHCP; and dedup by `SEQ`.
- On an event, start a 54921 scan session promptly. The LCD is waiting,
  and an unanswered "Connecting to PC" gives up silently. The scan
  settings per function come from our own configuration.
- 54925 is a fixed port, so only one listener per host can bind it. That
  means Brother's `brscan-skey` and our service conflict. The probe exits
  with a clear message when the port is taken.
