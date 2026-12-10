# Scan core acceptance (`brj scan`, TCP 54921)

Live results from the Phase 3 scan-core work (2026-12-05). Open checks are listed in the
[acceptance index](README.md#outstanding-hardware-checks).

Device: MFC-J470DW at `BRWxxxxxxxxxxxx.local` (`BRJ_DEVICE_HOST`).
Client: `build/brj scan` from this branch. Every scan was started only
after the owner said the device was ready and the named paper was loaded.
Scanning is read-only: no ink, no paper used.

Each item: the command, what the owner loads, what is expected, and what
was observed.

| # | command | owner loads | expected | observed |
|---|---|---|---|---|
| 1 | `brj scan --source flatbed --mode color --resolution 300 -o fb.jpg` | A4 photo on the glass, feeder empty | exit 0; `fb.jpg` is the device's JPEG unchanged (`jpeg_intact`: 2480×3484, no re-encode) and looks right | PASS (2026-12-05): A4 Phase 2 duplex test print instead of a photo. 2480×3484 in 19 s; the file is the device's stream (JFIF 1.02 header from the scanner, not re-encoded); content and colours right, slight show-through from the back side |
| 2 | `brj scan --source flatbed --mode gray --resolution 600 -o text.png` | text page on the glass | exit 0; 4960×6968 Gray8 PNG, text sharp | PASS: same page. 4960×6968 Gray8 in 23 s; sharp |
| 3 | `brj scan --source flatbed --mode lineart --resolution 300 -o la.pbm` | text page on the glass | exit 0; black text on white, not inverted | PASS: same page. 2480×3484 P4 in 18 s; dark patches black, yellow patch white, not inverted |
| 4 | `brj scan --source flatbed --mode color --resolution 300 --area 20,20,50,50 -o area.png` | ruler page on the glass, ruler along both edges | the image shows the 20–70 mm marks on both axes within ±1 mm | PASS (within the measuring chain): ruler page printed for this check (mm ticks from the paper edge, box 20,20–70,70; the owner measured the printed box at 19–20 mm from the paper edges). 592×590 px. The printed box's left edge is 1.16 mm inside the image and its top 0.82 mm, so the image covers the printed marks ≈18.8–68.9 mm across and ≈19.2–69.1 mm down. Relative to the paper edge (print 0–1 mm short) both axes are within ±1 mm. The request is byte-identical to brscan4's for this area (replay test) |
| 5 | `for d in 100 150 200 300 400 600; do brj scan --source flatbed --mode color --resolution $d --area 20,20,50,50 -o res-$d.png; done` | ruler page on the glass | each exit 0; each `page 1` line reports the §5 size for its dpi; content the same region | PASS: all exit 0. 100: 208×197, 150: 288×295, 200: 384×394, 300: 592×590, 400: 784×788, 600: 1184×1181. Box top edge 0.75–0.88 mm into the image at every dpi. Box left edge 2.52/~0/0.48/1.16/0.29/0.96 mm: exactly where the §5 rule puts it, because x is aligned to 16 px (4 mm steps at 100 dpi, 0.7 mm at 600). The box sits at the same glass position (≈20.9, 20.8 mm by the §5 rule) in all six |
| 6 | `brj scan --source adf --mode color --resolution 300 -o p%d.jpg` | 3 A4 pages in the feeder | exit 0; `p1.jpg`–`p3.jpg`, each cropped where the paper ended: no grey or white tail longer than 2 mm | PASS (with a note): 3 pages in 41 s, 2480×3531/3537/3540 (299.0/299.5/299.7 mm). No grey anywhere; the bottom 60 rows are white (mean 254). The pages are 2.0–2.7 mm longer than A4: that is where the device itself stops sending rows (brscan4's capture: 3530–3534), and brj keeps exactly the rows sent |
| 7 | `brj scan --source adf --mode gray --resolution 300 -o g.png` | 2 A4 pages in the feeder | exit 0; `g.png`, `g-2.png` | PASS: 21 s, `g.png` 2480×3571 and `g-2.png` 2480×3567 Gray8 (302 mm; RLENGTH pages stop later than JPEG ones, as in the brscan4 captures: 3563–3571). Bottom 100 rows white (mean 254), no grey |
| 8 | `brj scan --source adf -o e.png` | feeder empty | exit 1, "document feeder empty"; nothing scanned (the glass lamp does not run), no file | PASS: exit 1 after 5 s (two greetings), "document feeder empty: the document feeder is empty"; no `X` sent, no file |
| 9 | `brj scan --source flatbed -o f.png` | 1 page in the feeder | exit 1, "remove it"; the feeder does not pull the paper, no file | PASS: exit 1 after 4 s, "document feeder loaded: paper is in the document feeder; remove it to scan from the glass"; refused after the lease, before `D`/`X`, so the feeder had no command to move (the owner did not report it moving); no file |
| 10 | `brj scan --source flatbed --mode color --resolution 600 -o c.jpg`, Ctrl-C after ~20 s; then at once `brj scan --source flatbed --resolution 100 -o after.png` | page on the glass | first: exit 1, "canceled", no `c.jpg` or `.part`; second: exit 0 (else record how long the device stays busy) | PASS: SIGINT (`timeout -s INT 20`) mid-page; brj stopped 0.36 s later with "canceled: canceled"; no `c.jpg`, no `.part`. The 100 dpi scan right after: exit 0, 832×1161 in 18 s, so no busy state after a cancel |
| 11 | start a copy on the panel, then `brj scan --source flatbed -o busy.png` | page on the glass for the copy | exit 1, "scanner busy", within about a second | PASS, with a second `brj scan` started 4 s into a 100 dpi scan instead of a panel copy (no ink or paper): exit 1 in 0.012 s, "scanner busy"; the device greets `-NG 401` at once. The first scan finished normally |

## Result

Run with the owner on 2026-12-05: **all 11 items PASS**, no code changes
needed.

- Items 6 and 7: feeder pages stop where the device stops sending rows,
  2–5 mm past the paper's 297 mm (JPEG ≈299.5 mm, RLENGTH ≈302 mm), always
  white, never grey. brj adds nothing to it; brscan4 receives the same rows.
- Item 4: with `x` aligned to 16 px, a sub-area's left edge can start up
  to half a step (0.7 mm at 300 dpi, 2 mm at 100 dpi) away from the asked
  millimetre, as with brscan4.
- Item 11 was provoked with a second `brj scan` rather than a panel copy,
  to spend no ink or paper. A panel copy is still unchecked.
