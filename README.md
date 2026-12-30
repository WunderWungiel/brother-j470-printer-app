# brother-j470

Printing, scanning and scan buttons for the **Brother MFC-J470DW** on
Linux, without Brother's drivers.

`brother-j470` is a small service that runs as your user and gives you:

- **A print queue.** CUPS sees an IPP Everywhere printer at
  `localhost:8631`. Pages are rendered the way Brother's Windows driver does
  it, with 600 dpi text, draft quality, more media types and ink-save. The
  printer can also [render them itself](docs/usage.md#two-ways-to-print).
- **A scanner** for Simple Scan and other SANE apps, through sane-airscan,
  plus `brj scan` on the command line. Both the glass and the document
  feeder work.
- **The panel's Scan → to PC buttons.** Each press saves the scan to a
  folder and can run a command of your choice.
- **Ink levels and printer status** in the desktop printer settings.

It works only with the MFC-J470DW, over Wi-Fi or Ethernet. USB and other
models are not supported.

## Quick start

### 1. Install

There are packages for 64-bit PCs (x86_64). Except on Arch, download the
one for your distribution from the
[releases page](https://github.com/WunderWungiel/brother-j470-printer-app/releases).

| Distribution | Install |
|---|---|
| Arch Linux | `brother-j470` from the [AUR](https://aur.archlinux.org/packages/brother-j470) |
| Debian 13, Ubuntu 24.04, Ubuntu 26.04 | `sudo apt install ./<file>.deb` |
| Fedora 43, Fedora 44, Fedora 45 | `sudo dnf install ./<file>.rpm` |
| openSUSE Tumbleweed, Leap 16 | `sudo zypper install --allow-unsigned-rpm ./<file>.rpm` |
| Others | [build from source](docs/usage.md#build-from-source) |

Outside Arch, updates are manual: download and install the new file.

### 2. Set up

As your user, not root:

```sh
systemctl --user daemon-reload
systemctl --user edit brother-j470
#   [Service]
#   Environment=BRJ_DEVICE_HOST=BRWxxxxxxxxxxxx.local
systemctl --user enable --now brother-j470

lpadmin -p MFC-J470DW -E \
  -v ipp://localhost:8631/ipp/print/MFC-J470DW -m everywhere \
  -o print-scaling-default=none
```

Replace `BRWxxxxxxxxxxxx.local` with your printer's name. The
[user guide](docs/usage.md#find-your-printers-name) shows how to find it.

### Firewall for Scan → to PC

If you use the printer's [Scan → to PC buttons](docs/usage.md#scan-buttons),
allow incoming **UDP port 54925** from the printer on your PC. A blocked
port can leave the printer at “Connecting to PC” until it times out.
Printing and scans started from the PC don't need this rule.

With UFW, replace `192.168.1.100` with your printer's IP address and run

```sh
sudo ufw allow from 192.168.1.100 to any port 54925 proto udp comment 'Brother Scan to PC'
```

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

- **[User guide](docs/usage.md):** installing, printing, scanning, the scan
  buttons, troubleshooting and known limitations. Packages install it as
  `/usr/share/doc/brother-j470/usage.md`.
- **[Compatibility](docs/compatibility.md):** what it covers of Brother's Windows
  software.
- **For developers:** [architecture](docs/architecture.md),
  [development](docs/development.md) (tests, releases), protocol notes for
  [printing](docs/protocol/hbp.md), [scanning](docs/protocol/scan.md) and the
  [scan buttons](docs/protocol/buttons.md), and the
  [checks on the real printer](docs/acceptance/README.md).

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).

One exception: `libbrj/ink_tables.c` holds colour, ink-curve and noise
tables copied from Brother's MFC-J470DW driver, so that native prints
use its colours. Those numbers are Brother's, not ours, and the GPL grant
does not cover them. No Brother program code is included or loaded.

This project is not affiliated with Brother.
