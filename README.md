# brother-j470

Printing, scanning and scan buttons for the **Brother MFC-J470DW** on
Linux, without Brother's drivers.

`brother-j470` is a small service that runs as your user and gives you:

- **A print queue.** CUPS sees an IPP Everywhere printer at
  `localhost:8631`. Jobs go to the printer's own renderer by default, or
  through Brother's native raster format, which adds 600 dpi, draft and
  high quality, all seven Brother media types, borderless, duplex and
  ink-save. It can also
  [pick the way for each job](docs/usage.md#let-the-driver-choose).
  Print dialogs show the standard options; the
  [user guide](docs/usage.md#what-print-dialogs-show) explains the rest.
- **A scanner** for Simple Scan and other SANE apps, through sane-airscan,
  plus `brj scan` on the command line. Both the glass and the document
  feeder work.
- **The panel's Scan → to PC buttons.** Each press saves the scan to a
  folder and can run a command of your choice.
- **Ink levels and printer status** in the desktop printer settings.

It works only with the MFC-J470DW, over Wi-Fi or Ethernet. USB and other
models are not supported.

## Quick start

On Arch Linux, build and install the package from this checkout:

```sh
sudo pacman -S --needed base-devel nss-mdns
cd packaging/arch && makepkg -si && cd ../..

systemctl --user daemon-reload
systemctl --user edit brother-j470
#   [Service]
#   Environment=BRJ_DEVICE_HOST=BRWxxxxxxxxxxxx.local
systemctl --user enable --now brother-j470

lpadmin -p MFC-J470DW -E \
  -v ipp://localhost:8631/ipp/print/MFC-J470DW -m everywhere
```

Replace `BRWxxxxxxxxxxxx.local` with your printer's name. The
[user guide](docs/usage.md#find-your-printers-name) shows how to find it.

To build without a package, into `~/.local`, see
[Build and install](docs/usage.md#build-and-install).

### Optional: hide duplicate scanners

Scanning apps may list the scanner up to three times. Use the one on
`airscan:e0:MFC-J470DW` (the number may differ). The others are SANE's
older `escl` backend finding the same service, and the printer's own WSD
scanner. To hide them:

```sh
sudo sed -i 's/^escl$/#escl/' /etc/sane.d/dll.conf
sudo mkdir -p /etc/sane.d/airscan.d
printf '[options]\nws-discovery = off\n' | sudo tee /etc/sane.d/airscan.d/brother-j470.conf
```

This applies to the whole system, so skip it if you have another scanner
that needs WSD or the `escl` backend.

## Documentation

- **[User guide](docs/usage.md):** installing, printing, scanning, the
  scan buttons, troubleshooting and known limitations. It is also
  installed as `/usr/share/doc/brother-j470/usage.md`.
- **For developers:** [architecture](docs/architecture.md),
  [compatibility with Brother's drivers](docs/compatibility.md), protocol
  notes for [printing](docs/protocol/hbp.md), [scanning](docs/protocol/scan.md)
  and [scan buttons](docs/protocol/buttons.md), and the
  [tests on the real printer](docs/acceptance/README.md).

`meson test -C build` runs the test suite. Tests that need optional tools
or private captures are skipped, and the reason is recorded in
`build/meson-logs/testlog.txt`.

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).

This project is not affiliated with Brother. It does not include or load
any Brother software or data.
