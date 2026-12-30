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

There are packages for 64-bit PCs (x86_64). On Arch Linux, install
`brother-j470` from the [AUR](https://aur.archlinux.org/packages/brother-j470).
For the others, download the file from the
[releases page](https://github.com/WunderWungiel/brother-j470-printer-app/releases)
and install it:

```sh
sudo apt install ./<file>.deb                             # Debian 13, Ubuntu 24.04 and 26.04
sudo dnf install ./<file>.rpm                             # Fedora 43, 44 and 45
sudo zypper install --allow-unsigned-rpm ./<file>.rpm     # openSUSE Tumbleweed and Leap 16
```

On Arch, also install `nss-mdns`, and `sane-airscan` and `simple-scan` for
desktop scanning. The other packages bring all but `simple-scan`.

Finding the printer needs Avahi. If `systemctl is-active avahi-daemon` doesn't
say `active`, run `sudo systemctl enable --now avahi-daemon`.

If you installed into `~/.local` before, [remove that copy](#uninstall) first, or
it will be used instead of the package. Keep `~/.local/state/brother-j470` to
keep your settings.

### Build from source

You need PAPPL 1.4, CUPS 2.4, libjpeg, libpng, libxml2 2.9, libpam 1.4 and Avahi
(or later versions) with their development files, `nss-mdns`, meson 1.3, ninja,
pkg-config, a C17 compiler, and Python 3 for the tests. On Arch Linux:

```sh
sudo pacman -S --needed base-devel meson pappl pam avahi nss-mdns \
  libjpeg-turbo libpng libxml2 python
```

Then, in a checkout:

```sh
meson setup build --prefix ~/.local
meson compile -C build
meson test -C build      # optional, about 4 minutes
meson install -C build
```

For a system-wide install, use `--prefix /usr` and run `meson install` as root.
Each user still runs their own service. `-Dsystemd_user_unit_dir=<dir>` changes
where the unit file goes. On Arch you can also build a package: run `makepkg -si`
in `packaging/arch`, and `makepkg -sif` to upgrade it later.

### Find your printer's name

The printer's network name keeps working when its IP address changes. It is
`BRW` and the printer's MAC address, for example `BRW0123456789AB.local`. The
printer's network settings page shows it, and so does:

```sh
avahi-browse -rt _ipp._tcp
getent hosts BRW0123456789AB.local      # checks that the name works
```

### Start the service

As your user, not root:

```sh
systemctl --user daemon-reload
systemctl --user edit brother-j470
```

In the editor, add your printer's name:

```ini
[Service]
Environment=BRJ_DEVICE_HOST=BRW0123456789AB.local
```

Then start the service:

```sh
systemctl --user enable --now brother-j470
```

To keep it running while you are logged out, run
`loginctl enable-linger $USER`.

### Add the print queue

```sh
lpadmin -p MFC-J470DW -E \
  -v ipp://localhost:8631/ipp/print/MFC-J470DW -m everywhere \
  -o print-scaling-default=none
lpoptions -d MFC-J470DW            # optional: make it the default printer
```

`print-scaling-default=none` prints pages at their real size, as Windows does.
Without it, CUPS shrinks every page by about 3%. With it, a document larger than
the paper is cut off. Print that one with `-o print-scaling=fit`.
For landscape pages, choose Landscape in the application and keep the usual
paper size. The driver turns wide pages to match the paper feed.

The queue now appears in your desktop's printer settings. Ink levels show up
after the first job. You can keep a queue that prints straight to the printer,
but only this one has native printing.

### Upgrade

Install the new package or build, then restart the service, and delete and add
the queue again so that CUPS sees new options:

```sh
systemctl --user daemon-reload
systemctl --user restart brother-j470
lpadmin -x MFC-J470DW
```

Then run the `lpadmin -p` command above. If your queue has the old name
`MFC-J470DW-native`, delete that one.

## Printing

### Two ways to print

The `brother-rendering` option decides who turns a page into dots. A third value,
`auto`, [picks one for each job](#let-the-driver-choose).

| | `printer` | `native` (default) |
|---|---|---|
| Who renders the page | the printer, from a 300 dpi image | `brother-j470`, as Brother's Windows driver does |
| Best for | photos and colour | sharp text, draft, special paper |
| Quality | normal and high | draft, normal and high |
| Media types | 3; the rest are mapped to the nearest | all 8 |
| Ink-save and [other options](#native-options) | no | yes |
| Borderless | A4, Letter, A6, 4×6, 5×7, 5×8, Photo L | the same, except on transparency |
| Two-sided | yes | plain A4, Letter, Executive and A5 |

`native` sends the printer the same dots as Brother's Windows driver, including
its correction for your print head. This was checked against files printed on
Windows, but **the current version has not been tried on paper yet**. If a print
looks wrong, change to `printer`.

Upgrading keeps the way you had before, which was `printer` unless you changed it.

To change the default, open <http://localhost:8631>, go to **Printing Defaults**
and set **brother-rendering**, or run:

```sh
brother-j470 modify -d MFC-J470DW -o brother-rendering=printer    # or native
```

Some jobs ignore the setting. Legal paper is always `native`, because the printer
itself can't do it. A page size without a native layout, or an image that isn't
8-bit colour or grey at 300 or 600 dpi, always goes the `printer` way.

### Borderless pages

With `native`, a borderless page is enlarged until it reaches past the paper's
edges, as on Windows, so that no white edge is left. About 4 mm on each side of an
A4 or 4×6 page is cut off: keep text and faces away from the edges. With
`printer`, the printer does this its own way.

### Let the driver choose

With `brother-rendering=auto`, the first matching row decides:

| Job | Way | Why |
|---|---|---|
| Legal paper, or `brother-ink-save=on` | `native` | `printer` can't do it |
| envelope, or glossy photo paper | `printer` | native is not yet checked on paper |
| heavyweight, matte, high-gloss or transparency | `native` | `printer` would use another media type |
| custom size, or borderless on plain or inkjet paper | `printer` | native is not yet checked on paper |
| draft quality | `native` | `printer` prints it as normal |
| inkjet paper | `printer` | native is not yet checked on paper |
| anything else on plain paper | `native` | sharper text |

It looks at the settings only, so a photo on plain paper is printed the `native`
way. The job log says which way was picked and why.

### What print dialogs show

Print dialogs offer paper size (with borderless), media type, quality, colour or
grey, and two-sided printing. They don't show the options that start with
`brother-`, because CUPS doesn't pass a printer's own options on. Set those as
defaults in the web interface, or add a second printer.

### A second printer with other defaults

This one always prints natively and saves ink. It appears in every print dialog:

```sh
brother-j470 add -d MFC-J470DW-InkSave -m brother_mfcj470dw \
  -v brj-ipp://BRW0123456789AB.local:631/ipp/print
brother-j470 modify -d MFC-J470DW-InkSave \
  -o brother-rendering=native -o brother-ink-save=on
lpadmin -p MFC-J470DW-InkSave -E \
  -v ipp://localhost:8631/ipp/print/MFC-J470DW-InkSave -m everywhere \
  -o print-scaling-default=none
```

Use your printer's name in the `-v` address. Set options with `modify`; `add`
ignores them. To remove it, run `lpadmin -x MFC-J470DW-InkSave` and
`brother-j470 delete -d MFC-J470DW-InkSave`.

### Native options

They work like the settings of the same name in Brother's Windows driver. The
first value is the default, and 0 for the numbers.

| Option | Values | Effect |
|---|---|---|
| `brother-quality` | `standard`, `photographic` | `photographic`: plain paper at 1200×1200 dpi, slower |
| `brother-ink-save` | `off`, `on` | solid areas fade, lines and edges stay |
| `brother-color-mode` | `auto`, `natural`, `vivid`, `none` | `auto` is vivid on plain paper and natural on all other; `none` is no colour matching |
| `brother-color-match` | `windows`, `printer` | plain paper: `printer` imitates the colours of the printer's own rendering |
| `brother-color-enhancement` | `off`, `on` | turns on the numbers below; changes the page a little even when all are 0 |
| `brother-density`, `brother-white-balance` | -2 to 2 | colour strength; tint of near-white areas |
| `brother-brightness`, `brother-contrast`, `brother-red`, `brother-green`, `brother-blue` | -20 to 20 | as named |
| `brother-slow-drying` | `off`, `on` | plain paper that dries slowly |
| `brother-two-sided-mode` | `normal`, `1`, `2` | two-sided plain paper: `2` uses less ink |
| `brother-bidirectional` | `auto`, `on`, `off` | `on`: the head prints both ways, which is faster |
| `brother-halftone` | `diffusion`, `dither` | `dither`: a regular dot pattern, on one-sided plain paper at draft and normal |
| `brother-transfer` | `quality`, `speed` | `speed` sends photo, inkjet and `photographic` pages as JPEG: faster, a little less exact |

With `brother-color-match=printer`, ink-save uses 30% less ink instead, and
colour enhancement, dither and `photographic` do nothing.

**Quality** depends on the paper:

| Media | `draft` | `normal` | `high` |
|---|---|---|---|
| plain, heavyweight | 300 dpi page; borderless as `normal` | 600×300 dpi | as `normal`; for more, use `brother-quality=photographic` |
| inkjet, matte | as `normal` | 1200×1200 dpi | the same, one direction |
| glossy, high-gloss | 1200×1200 dpi, fast; 4×6 and Photo L 600×1200 dpi | 1200×1200 dpi | the same in more passes |
| transparency | as `normal` | 1200×1200 dpi | as `normal` |

**Custom paper sizes** go from 88.9×127 mm to 215.9×355.6 mm. IPP clients must
send the dimensions in `media-col`, not as a `media` name. Other sizes print on the
default paper. Use the media type `envelope` for envelopes of a custom size.

### When a request can't be met

The job still prints, with the nearest setting. Its status message in CUPS and in
the web interface lists what changed:

```
Sent to the printer. Changes: Ignored by the printer's own rendering: ink-save.
```

| Request | `native` prints | `printer` prints |
|---|---|---|
| borderless on a size without it | with borders | with borders |
| two-sided on other paper than listed above, or borderless | one-sided | – |
| draft | – | normal |
| heavyweight, envelope | plain on listed sizes, as on Windows | plain |
| matte, transparency | – | inkjet |
| high-gloss | – | glossy |
| photo or inkjet media type on an envelope | plain | – |
| native options | – | without them |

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

`--profile windows-wia` and `windows-twain` scan as Brother's two Windows drivers
do. They are experimental, though both have worked on a real scanner:

- **Area.** Both accept `--area` with the feeder. `windows-twain` only accepts areas
  that start at `0,0`, and its image is 2 mm smaller than asked.
- **Feeder pages** are about 14 in long, with white below the paper. Give the
  paper's size to avoid that: `--area 0,0,210,297`.
- **Paper in the feeder.** `windows-wia --source flatbed` scans the glass anyway. The
  others refuse.
- **JPEG** pages are usually compressed again. Use PNG to keep the exact image.
- **Brightness and contrast** act more strongly.

For desktop apps, set `BRJ_SCAN_PROFILE` ([Settings](#settings)). The scan buttons
always use the default profile.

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
| `BRJ_SCAN_PROFILE` | `compat` | the [scan profile](#windows-scan-profiles) for desktop apps |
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

- **Not tried on paper yet:** the current native output, borderless and envelopes
  on either path, and the `printer` path's media types.
- **White lines.** Native solid areas, mostly cyan, may show fine white lines.
- **Envelopes on the `printer` path** need about 22 mm free at the top and bottom,
  although the printer reports 3 mm.
- **Landscape pages** already turned by CUPS can come out rotated 180°
  compared with Windows.
- **Greyscale** pages from CUPS have slightly different greys than on Windows.
- **Not supported:** USB, fax, other Brother models, A3 and Tabloid.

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
