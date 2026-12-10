# brother-j470

A Linux printer application for the Brother MFC-J470DW. It runs as your
user, presents the printer to CUPS as an IPP Everywhere queue on
`localhost:8631` and the scanner to SANE (sane-airscan) as an eSCL scanner
on `localhost:8632`, and handles the panel's **Scan → to PC** buttons. It
does not need Brother's Linux drivers.

## Scope

- **Printing** through the service, two ways per job: the printer's own IPP
  endpoint (PWG raster, the default) or Brother's native raster format
  (HBP) on raw port 9100. Native rendering adds 600 dpi input, draft and
  high quality, every Brother media type, borderless where allowed,
  duplex and ink-save.
- **Scanning** from desktop apps over eSCL, from the command line
  (`brj scan`), and from the panel's scan buttons.
- **Status:** ink levels and printer state, polled every 30 s.
- The command-line tool `brj` encodes PWG raster to HBP, sends HBP files,
  scans and queries status.

## Supported hardware

The Brother **MFC-J470DW** on Wi-Fi or Ethernet, reached by its mDNS name
(`BRWxxxxxxxxxxxx.local`). USB is not supported. Other Brother models are
not supported: the model tables, calibration and protocol limits are
measured on this printer only.

## Quick start

On Arch Linux (see the [user guide](docs/usage.md#requirements) for other
distributions and the full dependency list):

```sh
sudo pacman -S --needed base-devel meson pappl pam avahi nss-mdns
meson setup build --prefix ~/.local
meson compile -C build
meson install -C build
systemctl --user daemon-reload
systemctl --user edit brother-j470      # [Service] Environment=BRJ_DEVICE_HOST=BRWxxxxxxxxxxxx.local
systemctl --user enable --now brother-j470
lpadmin -p MFC-J470DW-native -E \
  -v ipp://localhost:8631/ipp/print/MFC-J470DW -m everywhere
```

`meson test -C build` runs the test suites; tests that need private
captures or optional tools are logged as skipped (with the reason) in
`build/meson-logs/testlog.txt`.

## Documentation

- [User guide](docs/usage.md): install, configuration, rendering paths,
  scanning, scan buttons, troubleshooting and current limitations. It is
  also installed as `<prefix>/share/doc/brother-j470/usage.md`.
- Protocol notes: [HBP printing](docs/protocol/hbp.md),
  [scanning](docs/protocol/scan.md),
  [scan buttons](docs/protocol/buttons.md) and
  [prior art](docs/protocol/prior-art.md).
- Compatibility: what is supported is in the user guide's
  [current limitations](docs/usage.md#current-limitations) and
  [what each path actually prints](docs/usage.md#what-each-path-actually-prints).
- Live acceptance on the printer: [printing](docs/acceptance/phase2.md),
  [scan core](docs/acceptance/phase3.md), [eSCL](docs/acceptance/phase4.md),
  [scan buttons](docs/acceptance/phase5.md) and
  [recovery and calibration](docs/acceptance/phase6.md).

## License

The repository has no license file yet. The owner has not chosen a
license; until they do, no license is granted, and a public release
waits on that decision.
