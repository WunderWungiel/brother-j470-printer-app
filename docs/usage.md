# brother-j470 — usage

`brother-j470` is a printer application for the Brother MFC-J470DW. It runs
as your user and presents the printer to CUPS (and anything else that speaks
IPP) as an IPP Everywhere printer on `localhost:8631`.

Phase 2 status: the service can print two ways, chosen per job by
`brother-rendering` (see [Rendering](#rendering-native-or-printer)):

- **`printer`** (the default): the job goes to the printer's own IPP endpoint
  as PWG raster, with the same print quality as a direct driverless queue.
- **`native`**: the service renders the page itself and sends Brother's raster
  format (HBP) to the printer's raw port 9100. That unlocks 600 dpi input,
  draft and high quality, every Brother media type, borderless on the sizes
  that allow it, duplex and ink-save. Its colour is not calibrated yet
  (Phase 6), so photos and saturated colour look washed out. Text, grey
  and business graphics print well.

Ink levels are read from the printer every 30 s.

## Requirements

- meson >= 1.3, a C17 compiler
- PAPPL >= 1.4 and libcups 2.4 (Arch: `pacman -S pappl`)
- libpam >= 1.4 (Arch: `pacman -S pam`) for the `/buttons` login
- libxml2 and the Avahi client library for eSCL
- mDNS name resolution for `.local` hosts (Avahi + `nss-mdns`), because the
  service reaches the printer by its mDNS name, which keeps working when its
  DHCP address changes. Brother names it `BRW` followed by the printer's
  MAC address without colons (`BRWxxxxxxxxxxxx.local`); the printer's
  network settings page or `avahi-browse -rt _ipp._tcp` shows it. Check
  with `getent hosts BRWxxxxxxxxxxxx.local`.

## Build and install

Into your home directory (no root needed):

```sh
meson setup build --prefix ~/.local
meson compile -C build
meson test -C build          # optional
meson install -C build
```

This installs:

- `~/.local/bin/brother-j470`
- `~/.local/bin/brj` (command-line tool: encode a PWG raster file to HBP,
  send an HBP file, query status)
- `~/.local/share/systemd/user/brother-j470.service`
- `~/.local/share/doc/brother-j470/usage.md`

For a system-wide install use `--prefix /usr` (or `/usr/local`) and run
`meson install` as root; the unit then goes to
`<prefix>/share/systemd/user/`. Override the unit location with
`-Dsystemd_user_unit_dir=<dir>`.

## Run the service

Tell the service which printer to use (replace the hostname with yours):

```sh
systemctl --user daemon-reload
systemctl --user edit brother-j470
# add:
#   [Service]
#   Environment=BRJ_DEVICE_HOST=BRWxxxxxxxxxxxx.local
systemctl --user enable --now brother-j470
systemctl --user status brother-j470
journalctl --user -u brother-j470 -f     # logs
```

To keep it running while you are logged out (e.g. so other users or a
remote session can print):

```sh
loginctl enable-linger $USER
```

The service listens on `localhost` only.

### Files

| What | Where |
|---|---|
| state (printer config, saved settings) | `$XDG_STATE_HOME/brother-j470/state.conf` (default `~/.local/state/brother-j470/`) |
| scan-button settings (mode 0600) | `$XDG_STATE_HOME/brother-j470/buttons.conf` (default `~/.local/state/brother-j470/`) |
| spool (deleted after each job) | `$XDG_CACHE_HOME/brother-j470/spool/` (default `~/.cache/brother-j470/spool/`) |

### Environment overrides

Set these with `systemctl --user edit brother-j470` (`[Service]`
`Environment=NAME=value`):

| Variable | Default | Meaning |
|---|---|---|
| `BRJ_DEVICE_HOST` | none (required) | printer hostname; `brj` also uses it as the default `--host` |
| `BRJ_DEVICE_IPP_PORT` | `631` | printer IPP port |
| `BRJ_DEVICE_RAW_PORT` | `9100` | printer raw port for native jobs (the host is always the device URI's) |
| `BRJ_LISTEN_PORT` | `8631` | port the service listens on |
| `BRJ_ESCL_PORT` | `8632` | eSCL scanner port on localhost |
| `BRJ_ESCL` | `on` | set to `off` to disable eSCL and its scanner advertisement |
| `BRJ_BUTTONS` | `on` | set to `off` to disable scan-button registration, the UDP listener and the `/buttons` page |
| `BRJ_BUTTON_PORT` | `54925` | UDP port the printer sends scan-button events to |
| `BRJ_AUTH_SERVICE` | `login` | PAM service that checks the `/buttons` login; `off` disables the login |
| `BRJ_STATE_DIR` | see above | state directory |
| `BRJ_SPOOL_DIR` | see above | spool directory |

`BRJ_DEVICE_HOST`/`BRJ_DEVICE_IPP_PORT` only apply when the printer is
first created; without `BRJ_DEVICE_HOST` the service refuses to start
until it has a printer. After that the device URI is kept in `state.conf`; delete
that file (with the service stopped) to re-create the printer.

## Add the CUPS queue

```sh
lpadmin -p MFC-J470DW-native -E \
  -v ipp://localhost:8631/ipp/print/MFC-J470DW -m everywhere
lpoptions -d MFC-J470DW-native     # optional: make it your default
```

GNOME/KDE printer settings then show the queue. Its four ink levels show
up after the first job has gone through the queue, because CUPS only learns
supply levels while it is talking to the printer during a job. Until then it
says "marker levels are not reported".

CUPS generates the queue's PPD only when it creates the queue. Running
`lpadmin -p … -m everywhere` again on an existing queue does **not**
refresh it, so after upgrading the service, delete and re-add the queue:
`lpadmin -x MFC-J470DW-native`, then the `lpadmin -p` command above. Check
the colour default with `lpoptions -p MFC-J470DW-native -l | grep ColorModel`.
It should read `Gray *RGB`.

## Web interface

Open <http://localhost:8631>. It shows the printer, its ink levels and jobs.
Its "Printing Defaults" page sets the default media, quality, duplex and the
three Brother options below.

## Rendering: native or printer

`brother-rendering` picks how a job is printed:

| value | path | when to use |
|---|---|---|
| `printer` (default) | PWG raster to the printer's IPP (`ipp://<host>:631/ipp/print`) | photos and colour; the printer's own colour tables |
| `native` | HBP rendered by the service, sent to `<host>:9100` | 600 dpi text, draft, high, ink-save, Brother media types, borderless, envelopes |

Set the default in the web UI (Printing Defaults → brother-rendering), or
per job with the IPP job attribute `brother-rendering` (for example from
`ipptool`). The other options below only take effect
on native jobs. A job also falls back to `printer` if its raster is not
8-bit sRGB/grey at 300 or 600 dpi, or its size has no native layout. The
log says which path each job took (`Native HBP to …` or `Passing through
to …`).

The default is `printer` because the native colour pipeline is not
calibrated yet. In the Phase 2 acceptance test its colour was much paler
than the printer's own (docs/acceptance/phase2.md). It will switch back to
`native` once calibration (Phase 6) passes the same test.

**Firewall:** nothing to open. The service connects *out* to the printer's
port 9100 (and 631); nothing connects in except on `localhost:8631`.

## Native printing options

| option | values | effect |
|---|---|---|
| `print-quality` | `draft`, `normal`, `high` | see the table below |
| `media-type` | `stationery`, `stationery-heavyweight`, `stationery-inkjet`, `photographic-matte`, `photographic-glossy`, `photographic-high-gloss`, `transparency` | Brother media setting, print mode and ink limits |
| `printer-resolution` | 300, 600 dpi | input resolution; 600 dpi is sharper for text |
| `sides` | one-sided, two-sided long/short edge | duplex |
| borderless | media with all margins 0 | sizes listed below |
| `brother-quality` | `standard`, `photographic` | no effect on the output today: Brother's driver sends byte-identical streams for its Normal, Photo and Best settings on photo/inkjet media, and HQ mode comes from the media type. Kept for compatibility; on plain paper it logs a warning |
| `brother-ink-save` | `off`, `on` | less ink |

How quality and media combine:

| media type | `draft` | `normal` | `high` |
|---|---|---|---|
| plain (`stationery`, `-heavyweight`) | 600×300, both directions, ink × 0.8 | 600×300, both directions | 600×300, one direction (sharper, slower) |
| inkjet, matte, glossy, high-gloss, transparency | 1200×2400 HQ, ink × 0.8 | 1200×2400 HQ | 1200×2400 HQ |

Draft and ink-save do not change the printer's mode; they scale the ink in
the service's own pipeline (draft × 0.8, ink-save × 0.7, both × 0.56). Each
media type also has a maximum ink level measured from Brother's driver
(`docs/protocol/hbp.md` §7.6), so photo media never get more ink than
Brother's driver would put down.

### Combinations the printer can't do

A job asking for one of these still prints, with the nearest setting the
printer can do. The job log gets a warning saying what changed:

| request | prints as |
|---|---|
| borderless on Executive, A5 or an envelope | with borders (borderless works on A4, Letter, A6, 4×6, 5×7, 5×8 and Photo L) |
| borderless on transparency | with borders |
| two-sided on anything but plain paper | one-sided |
| two-sided on an envelope | one-sided |
| two-sided (either edge) on anything but A4, Letter, Executive or A5, or when borderless | one-sided |
| `brother-quality=photographic` on plain paper | standard (warning only) |
| a photo or inkjet media type on an envelope | plain paper |
| an unknown media type | plain paper |

## Scanning from the command line

`brj scan` talks to the scanner directly (TCP port 54921), with no Brother
software:

```
brj scan [--host H] [--port N] [--source auto|flatbed|adf]
         [--mode color|gray|lineart] [--resolution DPI]
         [--area X,Y,W,H] [--brightness N] [--contrast N] -o OUT
```

| option | default | meaning |
|---|---|---|
| `--host H` | `$BRJ_DEVICE_HOST` | the printer, e.g. `BRWxxxxxxxxxxxx.local` |
| `--port N` | 54921 | only for testing against a fake scanner |
| `--source` | `auto` | `auto`: the feeder if it has paper, else the glass. `flatbed`: the glass only. `adf`: the feeder only |
| `--mode` | `color` | `color`, `gray` (256 levels) or `lineart` (black and white) |
| `--resolution` | 300 | 100, 150, 200, 300, 400 or 600 dpi |
| `--area X,Y,W,H` | whole glass or page | in mm from the glass's top-left corner; decimals allowed. Clamped to the glass. Glass only: refused when the scan comes from the feeder. Width and height must be above 0 |
| `--brightness`, `--contrast` | 50 | 0–100; 50 leaves the image as the scanner sends it |
| `-o OUT` | required | output file; its extension picks the format |

**Formats.** `.jpg`/`.jpeg` (JPEG), `.png`, `.pnm`/`.ppm`/`.pgm`/`.pbm`
(PNM). Use JPEG for colour: a page the scanner sent whole is saved exactly
as sent, with no second compression (a short or cropped page is
re-encoded at quality 90). Use PNG for grey and line-art: they stay
lossless and small. JPEG can't hold line-art.

**Page names.** The feeder can give several pages:

- if OUT contains `%d`, page *n* goes to OUT with `%d` replaced by *n*
  (`-o page%d.png` → `page1.png`, `page2.png`, …);
- otherwise page 1 goes to OUT and page *n* to `<name>-<n>.<ext>`
  (`-o scan.png` → `scan.png`, `scan-2.png`, …).

Each page prints `page N: WxH, DPI dpi -> FILE` when it is written. A file
appears only once its page is complete. An existing file of the same name
is replaced without asking, and a shorter batch leaves the higher-numbered
files of an earlier one in place: use a fresh name or folder per batch.

**Feeder pages are cropped to the paper.** The scanner does not know how
long a page in the feeder is, so it reads up to legal length and stops
shortly after the paper ends. `brj scan` keeps exactly the rows the
scanner sent: an A4 page comes out about 299 mm long in colour and 302 mm
in grey or line-art, i.e. with a 2–5 mm white strip at the bottom, never a
grey or legal-length tail. Glass scans always have the requested size.

**Errors** (exit code 1; pages already written stay):

| message | what to do |
|---|---|
| `scanner busy` | someone is copying, scanning or using the panel. Wait and retry |
| `document feeder empty` | `--source adf` with no paper in the feeder. Load it, or use `--source flatbed` |
| `document feeder loaded` (“remove it”) | `--source flatbed` with paper in the feeder: the scanner would feed it instead. Remove it, or use `--source adf` |
| `cannot connect` | wrong host, printer off or asleep on another network. Check `--host` and that `ping` reaches it |
| `timed out` | the scanner stopped answering (Wi-Fi dropped, printer busy with an error). Check the panel and retry |
| `connection lost` | the connection dropped mid-scan; the page in progress is not saved |
| `canceled` | you pressed Ctrl-C; the scanner is told to stop, and the page in progress is not saved |
| `invalid request` | an area below the bottom of the glass, or an area with the feeder (the feeder takes whole pages only) |
| `device error` | the scanner refused or ended the scan without pages; check the panel and retry |

Exit code 2 means the command line was wrong, and nothing was sent to the
scanner: an unknown option or format, a resolution the scanner doesn't have,
brightness or contrast outside 0–100, or an area that is negative, has no
width or height, or starts right of the glass.

**Firewall:** nothing to open. `brj scan` only makes outbound TCP
connections to port 54921.

## Scanning from desktop apps

Install `sane-airscan` and a SANE client such as Simple Scan (GNOME
Document Scanner). Install `sane` for the `scanimage` command. On Arch,
the packages are `sane-airscan`, `simple-scan`, and `sane`.

With Avahi and `brother-j470` running, sane-airscan discovers the scanner
automatically over loopback. Select the **MFC-J470DW** scanner in Simple
Scan or run `scanimage -L` to find its `airscan:` device name.

If automatic discovery is unavailable, add the scanner under `[devices]`
in `/etc/sane.d/airscan.conf`. Use the same port as `BRJ_ESCL_PORT` if
you changed it from 8632.

```ini
[devices]
"Brother MFC-J470DW" = http://localhost:8632/eSCL, eSCL
```

The feeder ignores the selected scan area and returns whole pages.
Remove paper from the feeder before scanning from the glass.
sane-airscan 0.99.38 offers Color and Gray. For 1-bit line art, use
`brj scan --mode lineart`.
Simple Scan's Cancel takes effect only after the current page has been
transferred, because the app waits for the whole page before it can stop.
The scan head finishes that page first.
If the scanner reports that it is busy during a print, try again after
the print finishes. Print jobs sent through `brother-j470` wait for a
running desktop scan.

The scanner listens only on localhost, so desktop apps must run on the
same machine as the service. There are no firewall ports to open.
Set `BRJ_ESCL=off` to disable desktop scanning and scanner discovery.

## Scan buttons

The printer's panel can start a scan on this computer: **Scan → to PC →
Image / OCR / E-mail / File → <LCD name> → Start**. The PC's name appears
on the LCD while the service is running. The name, the output folder, and
each button's scan settings and command are set on the **Scan buttons**
page (<http://localhost:8631/buttons>); the panel only chooses which button
was pressed.

Each button has a source (automatic: the feeder if it holds paper, else the
glass; glass; feeder), a mode (colour, grayscale or line art), a
resolution, a format (JPEG or PNG) and an optional command. The defaults
are:

| button | mode | resolution | format |
|---|---|---|---|
| Image | colour | 300 dpi | JPEG |
| OCR | grayscale | 300 dpi | PNG |
| E-mail | colour | 200 dpi | JPEG |
| File | colour | 300 dpi | JPEG |

All four default to the automatic source.

Saving the page asks for your Linux user name and password. The service
checks them through PAM service `login`, and only the account it runs as
may save; any other account gets 403. `BRJ_AUTH_SERVICE` selects another
PAM service, and `off` disables the login.

**Security note.** Only `/buttons` asks for this login. PAPPL's built-in
pages (network, printer settings, jobs) are not authenticated. Enabling
PAPPL's global authentication also made CUPS print jobs and
Set-Printer-Attributes demand credentials, which desktop printing cannot
supply, and PAPPL 1.4 has no per-page exemption. With the owner's
approval the login was therefore limited to the page that can run
commands. The web interface listens on localhost, so the exposure is
limited to local users and their browsers. This is a deliberate
deviation from the original design; see the Phase 5 note in §7.4 of the
design document.

The folder defaults to `~/Pictures/Scans` and is created with mode 0700.
Each press writes `<button>-YYYY-MM-DD-HHMMSS-<page>.<ext>`: the button
name, the local time of the press, and the page number from 1. If that
stem is already used, `_2`, `_3`, … is inserted before the page number
(`file-2026-12-06-170527_2-1.jpg`). Existing files are never overwritten.

The command runs only after a scan that finished successfully, with the
page files as arguments:

```
/bin/sh -c '<command>' brother-j470 <page-1> <page-2> …
```

so `"$@"` is every page and `"$1"` the first; `$0` is `brother-j470`.
`BRJ_BUTTON` holds the button name (`image`, `ocr`, `email` or `file`), the
working directory is the output folder, and stdout and stderr go to the
journal (`journalctl --user -u brother-j470`). The service does not wait
for the command. Stopping the service stops the command too, because
systemd stops every process in the unit's cgroup.

Examples:

- OCR to a searchable PDF next to the scan:
  `ocrmypdf --image-dpi 300 "$1" "${1%.png}.pdf"`. `"$1"` is the first
  page; use `"$@"` to pass every page.
- E-mail with the scan attached: `xdg-email --attach "$1"`. This needs a
  desktop mail client that accepts `attach=`, such as Thunderbird. A
  browser's mailto handler (for example Firefox opening Gmail) drops the
  attachment, so the composer opens without it. If the service does not
  have the session's display variables, import them once and restart:
  `systemctl --user import-environment DISPLAY WAYLAND_DISPLAY`.

On the glass the LCD asks **"Next page?"** after each page. Yes keeps the
same scan session open and the next page joins the same press: the files
share one stem, and the command runs only after you answer No. Feeder scans
do not ask; when the feeder is empty the LCD returns to the scan menu and
the press ends.

**Firewall:** the printer sends button events from its own address to UDP
54925 on this computer, so that port must be reachable from the printer.
Open UDP 54925 in the firewall if one is active. The service accepts only
events whose source is the registered printer.

**Only one listener can own UDP 54925.** Brother's `brscan-skey` uses the
same port. Stop `brscan-skey` (and remove it from autostart) before using
these buttons. If the port is taken, printing and eSCL keep working;
`/buttons` says "Not listening", and the log names `brscan-skey`.

`BRJ_BUTTONS=off` turns the registrar and the listener off and removes the
page; `BRJ_BUTTON_PORT` moves the event port (the printer must be able to
reach it). Both are in the environment table above.

## Current limitations

- **Native colour is not calibrated** (Phase 6). Saturated colours and
  photos print washed out; that is why `printer` is the default.
- **What `printer` rendering can't do.** The printer's own IPP knows only
  three media types, so the others are sent as the nearest one:
  heavyweight → plain, matte and transparency → inkjet, high-gloss →
  glossy. Borderless is passed on as zero margins on the sizes that allow
  it. Ink-save, draft and `brother-quality=photographic` have no effect.
  Each of these logs a warning in the job log.
- **Envelope margins:** on the `printer` path the printer needs about 22 mm
  at the top and bottom of envelopes but the service advertises 3 mm, so
  keep content away from those edges. On the native path, Brother's own
  envelope layout is used. That path is not yet checked on a real
  envelope.
- **Not yet printed on paper:** native borderless photo (glossy 4×6) and the
  DL envelope. Their streams match Brother's.
- **CUPS queues made before Phase 2** don't offer the new options. Delete and
  re-add the queue (see above).

## The old direct queue

If you already had a driverless queue that prints straight to the printer
(for example `MFC-J470DW` with `ipp://BRWxxxxxxxxxxxx.local/ipp/port1`), you
can:

- **keep it** — both queues work side by side; the native one is the one
  with Brother-native printing, local desktop scanning and the scan-button
  service;
- **remove it** — `lpadmin -x MFC-J470DW`.

Check which queues exist with `lpstat -v`.

## Uninstall

```sh
systemctl --user disable --now brother-j470
lpadmin -x MFC-J470DW-native
rm ~/.local/bin/brother-j470 ~/.local/bin/brj ~/.local/share/systemd/user/brother-j470.service
rm -r ~/.local/share/doc/brother-j470 ~/.local/state/brother-j470 ~/.cache/brother-j470
systemctl --user daemon-reload
```
