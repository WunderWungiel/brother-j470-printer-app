# brother-j470 — usage

`brother-j470` is a printer application for the Brother MFC-J470DW. It runs
as your user and presents the printer to CUPS (and anything else that speaks
IPP) as an IPP Everywhere printer on `localhost:8631`.

Phase 1 status: jobs are passed through to the printer's own IPP endpoint as
PWG raster (same print quality as a direct driverless queue). Ink levels are
read from the printer every 30 s.

## Requirements

- meson >= 1.3, a C17 compiler
- PAPPL >= 1.4 and libcups 2.4 (Arch: `pacman -S pappl`)
- mDNS name resolution for `.local` hosts (Avahi + `nss-mdns`), because the
  service reaches the printer as `BRW2C337A54A224.local`, which keeps working
  when its DHCP address changes. Check with
  `getent hosts BRW2C337A54A224.local`.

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
- `~/.local/share/systemd/user/brother-j470.service`
- `~/.local/share/doc/brother-j470/usage.md`

For a system-wide install use `--prefix /usr` (or `/usr/local`) and run
`meson install` as root; the unit then goes to
`<prefix>/share/systemd/user/`. Override the unit location with
`-Dsystemd_user_unit_dir=<dir>`.

## Run the service

```sh
systemctl --user daemon-reload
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
| spool (deleted after each job) | `$XDG_CACHE_HOME/brother-j470/spool/` (default `~/.cache/brother-j470/spool/`) |

### Environment overrides

Set these with `systemctl --user edit brother-j470` (`[Service]`
`Environment=NAME=value`):

| Variable | Default | Meaning |
|---|---|---|
| `BRJ_DEVICE_HOST` | `BRW2C337A54A224.local` | printer hostname |
| `BRJ_DEVICE_IPP_PORT` | `631` | printer IPP port |
| `BRJ_LISTEN_PORT` | `8631` | port the service listens on |
| `BRJ_STATE_DIR` | see above | state directory |
| `BRJ_SPOOL_DIR` | see above | spool directory |

`BRJ_DEVICE_HOST`/`BRJ_DEVICE_IPP_PORT` only apply when the printer is
first created. After that the device URI is kept in `state.conf`; delete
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

Open <http://localhost:8631>. It shows the printer, its ink levels and jobs,
and lets you change default media, quality and duplex.

## Current limitations

- **No borderless printing yet.** The printer supports it on only some
  sizes, and the service cannot yet offer it per size, so every size prints
  with the 3 mm border. Use the old direct queue (below) for borderless.
- **Envelope margins:** the printer needs about 22 mm at the top and bottom
  of envelopes, but the service advertises 3 mm, so keep content away from
  those edges.

## The old direct queue

If you already had a driverless queue that prints straight to the printer
(for example `MFC-J470DW` with `ipp://BRW2C337A54A224.local/ipp/port1`), you
can:

- **keep it** — both queues work side by side; the native one is the one
  that will gain Brother-native printing, scanning and scan-button support
  in later phases;
- **remove it** — `lpadmin -x MFC-J470DW`.

Check which queues exist with `lpstat -v`.

## Uninstall

```sh
systemctl --user disable --now brother-j470
lpadmin -x MFC-J470DW-native
rm ~/.local/bin/brother-j470 ~/.local/share/systemd/user/brother-j470.service
rm -r ~/.local/share/doc/brother-j470 ~/.local/state/brother-j470 ~/.cache/brother-j470
systemctl --user daemon-reload
```
