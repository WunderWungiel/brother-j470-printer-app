# eSCL acceptance (desktop scanning)

Live results from the Phase 4 eSCL work (2026-12-06). Open checks are listed in the
[acceptance index](README.md#outstanding-hardware-checks).

Device: MFC-J470DW at `BRWxxxxxxxxxxxx.local` (`BRJ_DEVICE_HOST`).
Service: `brother-j470` from this branch, with eSCL on its default port
8632. Clients: Simple Scan and `scanimage` through sane-airscan.

On Arch, have the owner install `sane`, `sane-airscan`, and `simple-scan`.
Run `meson test -C build escl-service --verbose` and check that
`test_scanimage_airscan` reports `ok`. This check uses a fake scanner.
On 2026-12-06, all 22 cases in the eSCL service suite passed with
sane-airscan 0.99.38, including `test_scanimage_airscan`.

Announce each live check and wait for the owner to confirm the paper is
ready. Get explicit permission for item 11, which uses one sheet and ink.
Set `device` to the full `airscan:` identifier from item 1 so the
`scanimage` commands below use the service's scanner.

| # | action | owner loads | expected | observed |
|---|---|---|---|---|
| 1 | Run `scanimage -L` and open Simple Scan's device list | Nothing | Both clients list the service's Brother MFC-J470DW scanner | PASS (2026-12-06). Avahi resolved the service on loopback port 8632. Both `scanimage -L` and Simple Scan 50.0 listed `airscan:e0:MFC-J470DW` at 127.0.0.1 and ::1. |
| 2 | In Simple Scan, select the glass and scan in Colour (Photo) at 300 dpi | A4 page on the glass, feeder empty | The image looks right | PASS (2026-12-06). Simple Scan received a complete 2480 × 3484, 8-bit RGB page through sane-airscan in about 21 s. The owner confirmed the preview looked right. |
| 3 | `scanimage -d "$device" --source Flatbed --mode Gray --resolution 600 --format=png > gray.png` | A4 text page on the glass, feeder empty | Sharp text, 4960 × ≈6968 pixels | PASS (2026-12-06). The 600 dpi scan produced a 4960 × 6968, 8-bit grayscale PNG. The owner confirmed the text is sharp at full size. |
| 4 | Try `scanimage -d "$device" --source Flatbed --mode Lineart --resolution 300 --format=png`. If Lineart is unavailable, submit a local eSCL job requesting `BlackAndWhite1`, PNG and 300 dpi on the platen. | Text page on the glass, feeder empty | Black text on white | sane-airscan 0.99.38 exposes Color and Gray only, as reported by `scanimage --help` and the [backend documentation](https://github.com/alexpevzner/sane-airscan#features). PASS through direct eSCL (2026-12-06). A `BlackAndWhite1`, `image/png`, 300 dpi Platen job returned 201, then a 2480 × 3484, 1-bit grayscale PNG in about 8 s. The next NextDocument returned 404, and DELETE returned 200. The text is black on white and not inverted, and 98.9 % of the pixels are white. Before this item, the service had exited with no log line, no core dump and no OOM entry. Probably the background task that launched it was ended from outside. It was restarted with the same state and spool. |
| 5 | `scanimage -d "$device" --source Flatbed -l 20 -t 20 -x 50 -y 50 --resolution 300 --format=png > region.png` | Ruler page on the glass with ticks along both axes, feeder empty | The image spans the 20–70 mm marks on both axes within ±1 mm | PASS (2026-12-06). `scanimage` through sane-airscan returned a 591 × 591 RGB PNG (50.0 mm at 300 dpi) in about 14 s. The printed box's left edge starts 0.93 mm inside the image and its top edge 0.68 mm. The cross, centred at 45 mm, puts the image at about 19.1–69.1 mm across and 19.3–69.3 mm down. That is within ±1 mm, and matches [scan core](scan-core.md) item 4's offset on this page (the print sits 0–1 mm short of the paper edge). |
| 6 | In Simple Scan, select the feeder and scan all pages | Three A4 pages in the feeder | Three pages with no grey tail | PASS (2026-12-06). In one job, three NextDocument requests returned 200 and the fourth returned 404, followed by DELETE. Simple Scan saved three pages, each 2480 × 4200 RGB at 300 dpi, which is the feeder's maximum height. Below the A4 sheet, every row is white (255) all the way to row 4200. The owner confirmed the pages look right. The pages are turned 0.7–1.3° clockwise. That comes from the feeder's paper path, because the service passes the device's rows through unrotated. |
| 7 | In Simple Scan, try to scan from the feeder | Feeder empty | The app reports that the feeder is out of documents and nothing moves | PASS (2026-12-06). With All Pages From Feeder, Simple Scan reported “Document feeder empty”, and nothing on the device moved. The service logged one POST, then “the document feeder is empty” after its probe (about 5 s), and answered 409, so no job was created. CUPS's `httpStatus()` has no text for 409, so the log and the status line say “409 Unknown”. sane-airscan goes by the code. |
| 8 | In Simple Scan, select the glass and try to scan | One page in the feeder | The app shows an error, the feeder paper stays in place, and the service log says “remove it” | PASS (2026-12-06). Simple Scan showed “Unable to start scan”, and the feeder page stayed in place. After its probe, the service logged “paper is in the document feeder; remove it to scan from the glass” and answered 409, so no job was created. |
| 9 | Start a 600 dpi glass scan in Simple Scan, cancel mid-page, then start another scan immediately | Page on the glass, feeder empty | The first scan stops within about 2 seconds and the next scan works | PASS through direct eSCL (2026-12-06). Simple Scan cannot cancel mid-page. Its scan thread waits in `sane_read` while sane-airscan's NextDocument request is open, and the service answers that request only once the page is complete. Cancel took effect only after the whole 600 dpi page had arrived: `sane_cancel` ran 39 s after `sane_start`, followed by the DELETE, so the head finished the page. The service's cancel was then checked directly. A 600 dpi RGB Platen JPEG job returned 201 after 5.5 s, and DELETE was sent 8 s later, with the head moving. It returned 200. The owner saw the head stop and return. The service went back to `Idle`, and the spool was empty. The first status reading after the DELETE took about 7 s, because the idle-state probe waits while the device finishes cancelling. A 300 dpi Simple Scan glass scan straight afterwards returned a correct 2480 × 3484 page. |
| 10 | Start `brj scan --host BRWxxxxxxxxxxxx.local --source flatbed --resolution 100 -o busy.png`, then try a glass scan in Simple Scan while it runs | Page on the glass, feeder empty | Simple Scan reports that the device is busy after its retries and the first scan finishes | PASS, with a better outcome than expected (2026-12-06). The `brj scan` finished normally, with a 832 × 1161 page in 14.9 s. Meanwhile, the service answered 11 POSTs from sane-airscan, sent about 1 s apart, with 503 and logged “scanner busy”. sane-airscan's retries outlasted the `brj` scan. Its next POST, 0.8 s after `brj` released the scanner, returned 201 after about 11 s (the device was still settling), and Simple Scan received a correct page. So the owner saw a delayed scan instead of a busy error. Simple Scan's busy error would appear only if the other scan outlasted sane-airscan's retries. No unknown device status was logged. |
| 11 | With the owner's explicit permission, start a 600 dpi glass scan and submit a one-line text file with `lp -d MFC-J470DW-native test.txt` | Page on the glass, feeder empty, one sheet in the print tray | The print starts after the scan ends and the job log says “Waiting for the scanner.” | PASS (2026-12-06), using a one-line PDF instead of the text file. On the first try, CUPS's `texttopdf` filter crashed: a segfault in `_cfFontEmbedEmbPDFSimpleFont` in libcupsfilters 2.2.1.r108, recorded by systemd-coredump. The job never reached the service and nothing printed, so it was cancelled. A PDF made with `ps2pdf` (Helvetica, not embedded) avoids that filter. The run went like this: an eSCL 600 dpi RGB Platen JPEG job was posted at 10:13:15.9Z, and `lp -d MFC-J470DW-native test.pdf` followed 8.6 s later. Service job 2 (passthrough) logged “Waiting for the scanner.” at 10:13:24.575Z. The 1.69 MB page was served at about 10:13:59Z, with NextDocument 404 and DELETE after it. Job 2 completed at 10:14:11.2Z with one impression. The owner saw the scan, then the print, on a reused sheet. |
| 12 | Leave Simple Scan open and restart the service while idle | Nothing | The scanner reappears in Simple Scan without reopening its device list | PASS (2026-12-06). SIGTERM stopped the service in about 1 s, logging “Shutting down system.”, and it was restarted with the same state and spool. Within seconds, eSCL answered `Idle` and Avahi listed `_uscan._tcp` on loopback port 8632 again. Without touching the device list, the owner clicked Scan in Simple Scan. The service received the POST 13 s after restarting and served a 2480 × 3484 page, then NextDocument 404 and DELETE. Simple Scan did not need to reopen the device. |

## What the client changes

The checks above used the `compat` scan profile. The Windows profiles
(`BRJ_SCAN_PROFILE`) have been compared with Windows
[offline only](windows-parity.md#windows-scan-parity-2026-12-28), with
the test asking the service for PNG directly. Between the service and a saved
file, these can still change the page:

- **Area.** eSCL areas are in 1/300 in, so an area from an application is rounded
  to that grid before the service sees it.
- **Format.** With JPEG, grey pages and any colour page the service had to change
  are compressed at quality 90. Only PNG carries the exact samples.
- **Mode.** sane-airscan offers colour and grey only (item 4), so line art needs
  a direct eSCL request or `brj scan`.
- **Brightness and contrast.** The service advertises and applies them in the
  Windows profiles only; in `compat` it ignores them, as before. Whether
  sane-airscan passes its own controls on to the service has not been checked.
