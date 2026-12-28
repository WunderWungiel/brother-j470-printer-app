# brother-j470 user guide

`brother-j470` lets Linux print to, scan from and react to the panel
buttons of a Brother MFC-J470DW, without Brother's drivers. It runs as
your user under systemd and talks to the printer over the network.

- [Install](#install)
- [Printing](#printing)
- [Scanning](#scanning)
- [Scan buttons](#scan-buttons)
- [Settings](#settings)
- [Troubleshooting](#troubleshooting)
- [Known limitations](#known-limitations)
- [Uninstall](#uninstall)

## Install

### Packages

There are packages for 64-bit PCs (x86_64). Except on Arch, download the
file for your distribution from the
[releases page](https://github.com/WunderWungiel/brother-j470-printer-app/releases)
and install it from the download folder:

```sh
# Debian 13, Ubuntu 24.04 and Ubuntu 26.04
sudo apt install ./<file>.deb

# Fedora 43 and Fedora 44
sudo dnf install ./<file>.rpm

# openSUSE Tumbleweed and Leap 16
sudo zypper install --allow-unsigned-rpm ./<file>.rpm
```

On Arch Linux, install `brother-j470` from the AUR, with an AUR helper or
by hand:

```sh
sudo pacman -S --needed base-devel git
git clone https://aur.archlinux.org/brother-j470.git
cd brother-j470
makepkg -si
```

A package installs `brother-j470`, `brj`, the systemd user unit and this
guide under `/usr`, then shows the next steps. It doesn't start the
service: continue with
[Find your printer's name](#find-your-printers-name). On Arch, also
install `nss-mdns`, and for desktop scanning `sane-airscan` and
`simple-scan`. The other packages bring in all but `simple-scan`, unless
you turned recommended packages off.

Finding the printer needs a running Avahi. If `systemctl is-active
avahi-daemon` doesn't say `active`, run
`sudo systemctl enable --now avahi-daemon`.

If you installed into `~/.local` before, remove that copy first (see
[Uninstall](#uninstall), but keep `~/.local/state/brother-j470` to keep
your settings): its binaries and unit take precedence over the package's.

**To upgrade**, download and install the new file the same way; only the
AUR package can be updated by an AUR helper. Then run
`systemctl --user daemon-reload` and
`systemctl --user restart brother-j470`, and delete and re-add the print
queue as described in [Add the print queue](#add-the-print-queue).

### Requirements

The packages above bring these along. You need this list only to build from
source.

To run:

- PAPPL 1.4 or later, and CUPS 2.4 or later
- libjpeg (libjpeg-turbo), libpng, libxml2 2.9 or later, and libpam 1.4 or
  later
- Avahi, with `avahi-daemon` running, and `nss-mdns`, so that `.local`
  names resolve
- for scanning from desktop apps: `sane-airscan` and a SANE app such as
  Simple Scan

To build: meson 1.3 or later, ninja, pkg-config, a C17 compiler, the
development headers of the libraries above, and Python 3 for the tests.

On Arch Linux, this installs everything:

```sh
sudo pacman -S --needed base-devel meson pappl pam avahi nss-mdns \
  libjpeg-turbo libpng libxml2 python
```

On other distributions, install the same libraries and their `-dev` or
`-devel` packages.

### Build and install

On other distributions, or to install into your home directory without
root, install the [requirements](#requirements), then run in a checkout:

```sh
meson setup build --prefix ~/.local
meson compile -C build
meson test -C build      # optional
meson install -C build
```

This installs the service `brother-j470`, the command-line tool `brj`, a
systemd user unit, and this guide in `~/.local/share/doc/brother-j470/`.

For a system-wide install, use `--prefix /usr` and run `meson install` as
root. Each user still runs their own service. To put the unit file
elsewhere, add `-Dsystemd_user_unit_dir=<dir>`.

### Arch package from a checkout

To build a pacman package from your checkout instead of the AUR:

```sh
sudo pacman -S --needed base-devel
cd packaging/arch
makepkg -si
```

`makepkg` installs the build dependencies and runs the test suite. To
upgrade, pull the new version and run `makepkg -sif`. Without `-f`,
`makepkg` may install a package you built earlier instead.

### Find your printer's name

The service reaches the printer by its network name, which keeps working
when its IP address changes. Brother names it `BRW` followed by the
printer's MAC address without colons, for example `BRW0123456789AB.local`.
Find it with:

```sh
avahi-browse -rt _ipp._tcp
```

The printer's network settings page also shows it. Check that it
resolves:

```sh
getent hosts BRW0123456789AB.local
```

### Start the service

Tell the service which printer to use, then start it:

```sh
systemctl --user daemon-reload
systemctl --user edit brother-j470
```

In the editor, add:

```ini
[Service]
Environment=BRJ_DEVICE_HOST=BRW0123456789AB.local
```

Then run:

```sh
systemctl --user enable --now brother-j470
systemctl --user status brother-j470
```

The logs are in `journalctl --user -u brother-j470`.

To keep the service running when you are logged out, run
`loginctl enable-linger $USER`.

### Add the print queue

```sh
lpadmin -p MFC-J470DW -E \
  -v ipp://localhost:8631/ipp/print/MFC-J470DW -m everywhere \
  -o print-scaling-default=none
lpoptions -d MFC-J470DW            # optional: make it the default printer
```

`print-scaling-default=none` prints pages at their real size, as Windows does.
If you leave it out, CUPS shrinks every page by about 3% to fit inside the
margins. With it, a document larger than the paper is cut off at the edges;
print such a document with `-o print-scaling=fit`.

The service doesn't announce its printers on the network, so CUPS adds none
by itself; only the queues you add appear.

The queue then appears in GNOME's and KDE's printer settings. Ink levels
show up after the first job, because CUPS only reads them while it prints.

**After upgrading `brother-j470`, delete and re-add the queue**, so that
CUPS sees any new options:

```sh
lpadmin -x MFC-J470DW
```

Then run the `lpadmin -p` command above again. Earlier versions of this
guide named the queue `MFC-J470DW-native`; if yours has that name, delete
that one instead.

If you already have a driverless queue that prints straight to the
printer, you can keep it alongside this one. Only the new queue has
native printing, desktop scanning and the scan buttons. `lpstat -v`
lists your queues.

## Printing

### Two ways to print

Each job is printed one of two ways, chosen by the `brother-rendering`
option (a third value, `auto`, [picks one for you](#let-the-driver-choose)):

| | `printer` (default) | `native` |
|---|---|---|
| Who renders the page | the printer, from a 300 dpi image | `brother-j470`, in Brother's own format |
| Best for | photos and colour | sharp text, draft and high quality, special media |
| 600 dpi input | reduced to 300 dpi | kept |
| Quality | normal and high | draft, normal and high |
| Media types | 3; the rest are mapped to the nearest one | all 8 |
| Ink-save | no | yes |
| Borderless | A4, Letter, A6, 4×6, 5×7, 5×8, Photo L | the same, except on transparency |
| Two-sided | yes | plain paper, on A4, Letter, Executive or A5 |

Native plain paper uses the colour tables and dot method of Brother's Windows
driver at its default settings. At draft, normal and photographic quality that gives, dot for dot,
what Windows prints from the same pixels, though a program may draw text and
pictures differently there. With print head data available, Normal uses
both nozzle and droplet corrections, Draft uses only nozzle corrections and
Photographic uses only droplet corrections. These were checked against
Windows jobs printed to a file.
Like on Windows, two-sided greyscale pages use
colour ink as well as black. To imitate the colours of
`printer` instead, set `brother-color-match=printer`. Native
photo, inkjet and transparency printing follow the Windows driver in the same
way, but have not been tried on paper yet. For photos, stay with `printer`.

To change the default, open <http://localhost:8631>, go to **Printing
Defaults** and set **brother-rendering**. The same page sets the default
paper size, quality and two-sided printing. To choose for a single job,
set the IPP job attribute `brother-rendering`, for example with `ipptool`.

A `native` job, or one that `auto` sends that way, is printed the
`printer` way instead if its page size has no native layout, or if the
image is not 8-bit colour or grey at 300 or 600 dpi. Legal is the other way
round: only `native` has it, so it is always printed that way.

### Let the driver choose

With `brother-rendering=auto`, `brother-j470` picks the way for each job
from the settings a print dialog sends. The first matching row decides:

| Job | Way | Why |
|---|---|---|
| Legal paper | `native` | `printer` has no such size |
| `brother-ink-save=on` | `native` | `printer` can't save ink |
| envelope | `printer` | native envelopes are not yet checked on paper |
| glossy photo paper | `printer` | native photo printing is not yet checked on paper |
| heavyweight, matte, high-gloss or transparency | `native` | `printer` uses another media type |
| a custom paper size | `printer` | native custom sizes are not yet checked on paper |
| borderless on plain or inkjet paper, if the size allows it | `printer` | native borderless is not yet checked on paper |
| draft quality | `native` | `printer` prints it as normal |
| inkjet paper | `printer` | native inkjet printing is not yet checked on paper |
| anything else on plain paper | `native` | sharper text |

It looks only at the settings, not at the page: a photo on plain paper is
printed the `native` way. The job log says which way was picked and why. To
use `auto` for every job, set it as the default as described above, or run:

```sh
brother-j470 modify -d MFC-J470DW -o brother-rendering=auto
```

### What print dialogs show

Print dialogs offer the paper size (with borderless variants), media type,
quality (draft, normal, high), colour or greyscale, and two-sided
printing. They don't offer `brother-rendering`, `brother-ink-save` or the
resolution, because CUPS doesn't pass a printer's own options on. The
dialogs also list some combinations the printer can't do, such as a
borderless envelope; see
[When a request can't be met](#when-a-request-cant-be-met).

### A second queue for the other way

To pick one way or ink-save yourself from any print dialog, add a second
printer with its own defaults. It then appears as a separate printer:

```sh
brother-j470 add -d MFC-J470DW-InkSave -m brother_mfcj470dw \
  -v brj-ipp://BRW0123456789AB.local:631/ipp/print
brother-j470 modify -d MFC-J470DW-InkSave \
  -o brother-rendering=native -o brother-ink-save=on
lpadmin -p MFC-J470DW-InkSave -E \
  -v ipp://localhost:8631/ipp/print/MFC-J470DW-InkSave -m everywhere \
  -o print-scaling-default=none
```

Use your printer's name in the `-v` address. The options must be set with
`modify`; `add` ignores them. To remove the second printer, run
`lpadmin -x MFC-J470DW-InkSave` and
`brother-j470 delete -d MFC-J470DW-InkSave`.

### Native options

These options take effect on `native` jobs:

| Option | Values | Effect |
|---|---|---|
| `print-quality` | `draft`, `normal`, `high` | see the next table |
| `media-type` | `stationery`, `stationery-heavyweight`, `stationery-inkjet`, `photographic-matte`, `photographic-glossy`, `photographic-high-gloss`, `transparency`, `envelope` | print mode and colours, as in Brother's driver; `envelope` is for envelopes of a custom size |
| paper size | the listed sizes, or a custom one | custom: 88.9×127 mm to 215.9×355.6 mm, the limits of Brother's dialog. By IPP give the dimensions in `media-col`; a custom name in `media` is ignored. Any other size is reported as unsupported and the job prints on the default paper |
| `printer-resolution` | 600 dpi | jobs of 300 dpi are accepted too, but look coarser |
| `brother-ink-save` | `off`, `on` | solid areas fade and lines and edges stay, as in Brother's Windows driver; with `brother-color-match=printer`, 30% less ink instead |
| `brother-color-match` | `windows`, `printer` | plain paper: colour tables of Brother's Windows driver, or of the printer's own rendering |
| `brother-quality` | `standard`, `photographic` | `photographic`: plain paper at 1200×1200 dpi, one direction, slower; on other media the Windows dialog's Photographic: one direction, not the extra passes of `high` |
| `brother-color-mode` | `auto`, `natural`, `vivid`, `none` | the Windows dialog's colour tables; `none` is no colour matching; `auto` is `vivid` on plain paper and `natural` on every other |
| `brother-slow-drying` | `on`, `off` | for plain paper that dries slowly: the ink of two-sided pages |
| `brother-two-sided-mode` | `normal`, `1`, `2` | two-sided plain paper: `1` tells the printer so, `2` also uses still less ink |
| `brother-bidirectional` | `auto`, `on`, `off` | whether the head prints both ways (faster); `auto` does as the Windows dialog for the paper and quality |
| `brother-halftone` | `diffusion`, `dither` | `diffusion` is the default. `dither` uses a repeating dot pattern for one-sided plain Normal and Draft with Windows colour matching. Two-sided, slow-drying, Photographic and specialty paper use diffusion. |
| `brother-transfer` | `quality`, `speed` | `speed` sends photo and inkjet pages, and plain ones at `brother-quality=photographic`, as JPEG: smaller and a little less exact. Not for `high` on glossy paper, transparencies or two-sided pages, which print as with `quality` |
| `brother-color-enhancement` | `off`, `on` | the Windows dialog's Colour Enhancement, with the numbers below |
| `brother-density`, `brother-white-balance` | -2 to 2 | colour strength; tint of near-white areas |
| `brother-brightness`, `brother-contrast`, `brother-red`, `brother-green`, `brother-blue` | -20 to 20 | as named |

Colour enhancement changes the page a little even with every number at 0. As in
Brother's driver, the brightness it aims for depends on a few pixels at the
page's left edge only. It has no effect with `brother-color-match=printer`.

How quality and media combine:

| Media | `draft` | `normal` | `high` |
|---|---|---|---|
| plain and heavyweight plain | 600×300 dpi from a 300 dpi page, 3 dot sizes instead of 4; borderless as `normal` | 600×300 dpi | the same as `normal`, as on Windows; see `brother-quality` |
| inkjet, matte | as `normal` | 1200×1200 dpi, both directions | the same, one direction |
| glossy, high-gloss | 1200×1200 dpi, both directions; 4×6 and Photo L 600×1200 dpi | 1200×1200 dpi, one direction | the same in more passes |
| transparency | as `normal` | 1200×1200 dpi, one direction | as `normal` |

### When a request can't be met

A job that asks for something the chosen path can't do still prints,
with the nearest setting. The job log has a warning, and the job's status
message in CUPS and in the web interface lists what changed, for example:

```
Sent to the printer. Changes: Ignored by the printer's own rendering: ink-save.
```

On the `native` path:

| Request | Prints as |
|---|---|
| borderless on Executive, A5, a custom size, an envelope or transparency | with borders |
| `stationery-heavyweight` on a listed size | plain paper, as Brother's driver does; no warning |
| `brother-bidirectional=off` on inkjet or matte at `normal`, or on glossy at `draft` | both directions, as Brother's driver does; no warning |
| two-sided on anything but plain A4, Letter, Executive or A5, or with borderless | one-sided |
| a photo or inkjet media type on an envelope, `envelope` on a listed size that is none, or an unknown media type | plain paper |

On the `printer` path:

| Request | Prints as |
|---|---|
| `stationery-heavyweight`, `envelope` | `stationery` |
| `photographic-matte`, `transparency` | `stationery-inkjet` |
| `photographic-high-gloss` | `photographic-glossy` |
| borderless on a size not listed above | with borders |
| `draft` quality | `normal` |
| 600 dpi, as CUPS sends every job | 300 dpi; only the job log says so |
| `brother-ink-save`, `brother-quality`, `brother-bidirectional`, `brother-color-mode`, `brother-slow-drying`, `brother-two-sided-mode`, `brother-halftone`, `brother-transfer`, `brother-color-enhancement` | ignored |

## Scanning

The scanner works with paper on the glass or in the document feeder. The
feeder always scans whole pages, so remove any paper from it before
scanning from the glass.

### From desktop apps

Install `sane-airscan` and a scanning app such as Simple Scan. On Arch,
install the `sane-airscan`, `simple-scan` and `sane` packages.

With Avahi and `brother-j470` running, the scanner appears as
**MFC-J470DW** in Simple Scan. `scanimage -L` shows its `airscan:` device
name.

If the scanner does not appear, add it by hand to
`/etc/sane.d/airscan.conf`:

```ini
[devices]
"Brother MFC-J470DW" = http://localhost:8632/eSCL, eSCL
```

Things to know:

- Desktop apps offer colour and grey. For black-and-white line art, use
  `brj scan --mode lineart`.
- Cancel in Simple Scan takes effect after the current page has finished
  scanning.
- The scanner is only reachable from this computer.

### From the command line

`brj scan` talks to the scanner directly:

```sh
brj scan -o scan.jpg
brj scan --source adf --mode gray -o page%d.png
brj scan --area 0,0,100,150 --resolution 600 -o crop.png
```

| Option | Default | Meaning |
|---|---|---|
| `-o OUT` | required | output file; the extension sets the format |
| `--source` | `auto` | `auto`: the feeder if it holds paper, else the glass. `flatbed`: the glass. `adf`: the feeder |
| `--mode` | `color` | `color`, `gray` or `lineart` (black and white) |
| `--resolution` | 300 | 100, 150, 200, 300, 400 or 600 dpi |
| `--area X,Y,W,H` | the whole glass | in mm from the top-left corner of the glass. Glass only, except with a [Windows profile](#windows-scan-profiles) |
| `--brightness`, `--contrast` | 50 | 0–100; 50 leaves the image unchanged |
| `--profile` | `compat` | `windows-wia` or `windows-twain`: scan as Brother's Windows drivers do. Experimental |
| `--host H` | `$BRJ_DEVICE_HOST` | the printer's name |

**Formats.** `.jpg` or `.jpeg`, `.png`, and `.pnm`, `.ppm`, `.pgm` or
`.pbm`. Use JPEG for colour: the scanner's own JPEG is saved without
recompression. Use PNG for grey and line art; JPEG can't hold line art.

**Several pages.** The feeder can scan several pages in one go:

- If OUT contains `%d`, it is replaced by the page number:
  `-o page%d.png` gives `page1.png`, `page2.png`, and so on.
- Otherwise the first page goes to OUT and the others get a number:
  `-o scan.png` gives `scan.png`, `scan-2.png`, and so on.

Existing files with the same names are overwritten, so use a new name or
folder for each batch.

Feeder pages come out about 2–5 mm longer than the paper, with a white
strip at the bottom, because the scanner can't measure the page in
advance.

### Windows scan profiles

`--profile windows-wia` and `windows-twain` copy Brother's two Windows scanner
drivers. They are experimental, but both have worked on a real scanner. They
differ from the notes above:

- **Area.** Both also accept `--area` with the feeder. `windows-twain` accepts
  only areas that start at `0,0`, and its image is 2 mm (0.08 in) smaller than
  asked in each direction.
- **Feeder pages.** Without `--area`, `windows-wia` pages are always 14 in long
  and `windows-twain` pages slightly shorter, with white below the paper. Give
  the paper's size as the area to avoid that, for example `--area 0,0,210,297`.
- **Paper in the feeder.** `windows-wia --source flatbed` scans the glass even
  with paper in the feeder. The others refuse.
- **JPEG.** `windows-wia` pages are always compressed again, because the driver
  adds white margins. `windows-twain` pages are when columns are cut off or
  added. Use PNG to keep the exact image.
- **Brightness and contrast** act more strongly, because the Windows drivers
  adjust the image as well as asking the scanner to. `windows-twain` does so for
  grey only.

## Scan buttons

You can start a scan from the printer's panel: **Scan → to PC → Image,
OCR, E-mail or File → your computer's name → Start**. Your computer's name
appears on the printer's display while the service runs.

Configure the buttons at <http://localhost:8631/buttons>. Saving the page
asks for your Linux user name and password.

For each button you can set the source (automatic, glass or feeder), mode,
resolution, file format and an optional command. The defaults:

| Button | Mode | Resolution | Format |
|---|---|---|---|
| Image | colour | 300 dpi | JPEG |
| OCR | grey | 300 dpi | PNG |
| E-mail | colour | 200 dpi | JPEG |
| File | colour | 300 dpi | JPEG |

Scans are saved in `~/Pictures/Scans` by default, named after the button,
the date and time, and the page number, for example
`file-2026-12-06-170527-1.jpg`. Existing files are never overwritten.

On the glass, the printer asks **Next page?** after each page. Answer Yes
to add pages to the same scan, and No to finish. Feeder scans don't ask.

### Running a command after a scan

A button's command runs after a scan finishes successfully, with the
scanned files as its arguments: `"$1"` is the first page and `"$@"` is
all of them. It runs in the scan folder, `$BRJ_BUTTON` holds the button
name (`image`, `ocr`, `email` or `file`), and its output goes to the
service's log.

Examples:

- Make a searchable PDF:
  `ocrmypdf --image-dpi 300 "$1" "${1%.png}.pdf"`
- Attach the scan to a new e-mail: `xdg-email --attach "$1"`. This needs
  a desktop mail app such as Thunderbird; browser-based mail drops the
  attachment. If no window opens, run
  `systemctl --user import-environment DISPLAY WAYLAND_DISPLAY` once and
  restart the service.

### Firewall

The printer sends button presses to UDP port **54925** on your computer.
If you run a firewall, allow incoming UDP 54925 from the printer.
Printing and scanning need no open ports.

Only one program can use port 54925. If Brother's `brscan-skey` is
installed, stop it and remove it from autostart. Otherwise the buttons
page shows **Not listening**, and the log names `brscan-skey`.

## Settings

### Environment variables

Set these with `systemctl --user edit brother-j470`, as
`Environment=NAME=value` lines under `[Service]`, then restart the
service.

| Variable | Default | Meaning |
|---|---|---|
| `BRJ_DEVICE_HOST` | required | the printer's name; see the note below |
| `BRJ_DEVICE_IPP_PORT` | `631` | the printer's IPP port |
| `BRJ_DEVICE_RAW_PORT` | `9100` | the printer's port for native jobs |
| `BRJ_HEAD_DATA` | `on` | `off` prints without reading the print head data from the printer |
| `BRJ_LISTEN_PORT` | `8631` | the service's print port and web interface |
| `BRJ_ESCL_PORT` | `8632` | the service's scanner port; also change `airscan.conf` if you set it there |
| `BRJ_ESCL` | `on` | `off` turns desktop scanning off |
| `BRJ_SCAN_PROFILE` | `compat` | desktop scanning's `--profile`; experimental, see [Scanning](#scanning) |
| `BRJ_ESCL_UNSERVED_TIMEOUT_MS` | `120000` | how long a scanned page waits for the app before the scan is cancelled |
| `BRJ_ESCL_FINISHED_TTL_MS` | `300000` | how long a finished scan job is kept |
| `BRJ_BUTTONS` | `on` | `off` turns the scan buttons and their page off |
| `BRJ_BUTTON_PORT` | `54925` | UDP port for button presses |
| `BRJ_AUTH_SERVICE` | `login` | PAM service for the buttons page login; `off` turns the login off |
| `BRJ_STATE_DIR` | `~/.local/state/brother-j470` | saved settings |
| `BRJ_SPOOL_DIR` | `~/.cache/brother-j470/spool` | temporary job files |

`BRJ_DEVICE_HOST` and `BRJ_DEVICE_IPP_PORT` are read only when the
service first sets up the printer. To switch to another printer later,
stop the service, delete `~/.local/state/brother-j470/state.conf`, set
the new name and start the service again.

### Files

| File | Contents |
|---|---|
| `~/.local/state/brother-j470/state.conf` | the printer and its print defaults |
| `~/.local/state/brother-j470/buttons.conf` | scan button settings (readable only by you) |
| `~/.local/state/brother-j470/head-*.pjl` | print head data read from the printer once a day, before a native job that uses Windows dot rendering |
| `~/.cache/brother-j470/spool/` | temporary job files, deleted after each job |

These paths follow `XDG_STATE_HOME` and `XDG_CACHE_HOME` if you set them.

### Security

The service listens only on `localhost`, so other computers can't reach
it. Only the buttons page asks for a password, because it is the one
page that can set commands to run. The other pages of the web interface
are open to anyone logged in to this computer. A login there would also
block printing from CUPS.

## Troubleshooting

### A print failed or didn't come out

The service **never resends a job** once printing may have started,
because a second copy is worse than a missing one. Check the log and the
printer before you print again:

```sh
journalctl --user -u brother-j470
```

- **Network problem before printing started:** the service retries by
  itself. Nothing was printed.
- **Connection lost during printing:** the log says the outcome is
  uncertain. Part or all of the job may have printed, so check the
  printer.
- **Out of paper:** load paper and follow the printer's prompt. The job
  continues.
- **Paper jam:** clear it on the printer. The jammed page is not reprinted
  automatically, so print it again yourself.
- **Cancelled a native job while it was sending:** the printer may stay
  waiting for the rest of the page. If it is stuck, turn it off and on
  before printing again.

A native job's status always ends with "Check the device for physical
completion", because the printer doesn't report when a native job is
finished.

A print waits while a desktop scan is running, then continues.

### `brj scan` errors

`brj scan` exits with code 1 on these errors. Pages that finished before
the error are kept.

| Message | What to do |
|---|---|
| `scanner busy` | the printer is copying, scanning or in use at the panel. Wait and try again |
| `document feeder empty` | load the feeder, or use `--source flatbed` |
| `document feeder loaded` | remove the paper from the feeder, or use `--source adf` |
| `cannot connect` | check `--host`, and that the printer is on and reachable |
| `timed out`, `connection lost` | check the printer's display, then try again |
| `canceled` | you pressed Ctrl-C |
| `invalid request` | the area is below the glass, or you asked for an area from the feeder |
| `device error`, `device reported status 0xNN` | check the printer for a jam or an open cover, then try again |

Exit code 2 means a mistake on the command line; nothing was sent to the
scanner.

A failed scan is never restarted automatically, because the feeder may
already have moved paper. Clear any jam, then start a new scan. The same
holds for the scan buttons: pages that finished are saved, but the
button's command doesn't run.

### The scanner doesn't appear in Simple Scan

Check that `avahi-daemon` and `brother-j470` are running, and that
`BRJ_ESCL` is not `off`. If it still doesn't appear, add it to
`airscan.conf` as shown in [From desktop apps](#from-desktop-apps).

### The scanner is busy during a print

Try again after the print finishes.

## Known limitations

- **Not yet tried on real paper:** borderless photos and DL envelopes on
  either path, and the `printer` path's media mapping. The native output
  for these has been checked against Brother's format, but not printed.
- **Native photo, inkjet and transparency printing** gives the same data as
  Brother's Windows driver in every captured case, but has not been tried on
  paper either. On plain paper, solid areas, mostly cyan, may show fine white
  lines.
- **Envelopes on the `printer` path:** the printer needs about 22 mm at
  the top and bottom of an envelope but reports 3 mm, so keep text away
  from those edges.
- **Print dialogs** don't show the rendering way, ink-save or the
  resolution. See [What print dialogs show](#what-print-dialogs-show).
- **Landscape pages** come out of the tray turned by 180° compared with
  Windows. The print is the same otherwise, except with
  `brother-color-enhancement`: CUPS doesn't say that a page was turned, so
  its brightness can differ from Windows. Pictures sent straight to the service,
  without CUPS, are turned as on Windows.
- **Greyscale from CUPS** arrives as grey pixels made by CUPS, whose greys
  differ slightly from those Brother's driver makes from the colours.
- **Not supported:** USB, fax, other Brother models, and A3 or Tabloid.

## Other `brj` commands

`brj` also has these commands, mainly for testing:

- `brj status`: show the printer's state and ink levels.
- `brj hbp IN.pwg OUT.hbp [-o key=value …]`: convert a PWG raster file to
  Brother's native format. Run `brj` without arguments to see the keys.
- `brj send FILE.hbp`: send a native file to the printer.

## Uninstall

If you installed a package:

```sh
systemctl --user disable --now brother-j470
lpadmin -x MFC-J470DW
sudo apt remove brother-j470      # Debian, Ubuntu
sudo dnf remove brother-j470      # Fedora
sudo zypper remove brother-j470   # openSUSE
sudo pacman -R brother-j470       # Arch
rm -r ~/.local/state/brother-j470 ~/.cache/brother-j470
```

If you installed into `~/.local` with meson:

```sh
systemctl --user disable --now brother-j470
lpadmin -x MFC-J470DW
rm ~/.local/bin/brother-j470 ~/.local/bin/brj \
   ~/.local/share/systemd/user/brother-j470.service
rm -r ~/.local/share/doc/brother-j470 \
   ~/.local/state/brother-j470 ~/.cache/brother-j470
systemctl --user daemon-reload
```

Your scans in `~/Pictures/Scans` are kept.
