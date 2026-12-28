# Development

How to test, regenerate the data and release. For the design see
[architecture](architecture.md); for building see the
[user guide](usage.md#build-from-source).

## Tests

```sh
meson setup build --buildtype=debug
meson test -C build
```

A full run takes about four minutes, most of it in `service-smoke`. The unit
tests need no printer. `service-smoke`, `escl-service` and `buttons-service` start
the real service against fakes: `fake9100.py` (native jobs), `fake54921.py`
(scanner), `fakeskey.py` (button registration) and CUPS's `ippeveprinter`.

Without these, some checks are skipped; `build/meson-logs/testlog.txt` says which:

| Needed | Arch package | For |
|---|---|---|
| `ippeveprinter`, `ipptool`, a running Avahi | `cups`, `avahi` | `service-smoke`, parts of `passthru` |
| `gs` | `ghostscript` | `hbp-encoder` |
| `djpeg` | `libjpeg-turbo` | parts of `scandump` |
| `scanimage` with `airscan` | `sane`, `sane-airscan` | one `escl-service` test |
| captures in `fixtures/private/` | not distributed | comparisons with Brother's drivers |

Checks that need the real printer are in the
[acceptance records](acceptance/README.md). **Ask the owner before every print.**

## Private captures

Output of Brother's software stays out of the repository, in the ignored
`fixtures/private/`. Nothing from there is installed.

- **Linux drivers.** `tools/rig/fetch-brother.sh` downloads the packages and checks
  them against `tools/rig/SHA256SUMS`. Build the containers as the headers of
  `tools/rig/{print,scan,skey}/Dockerfile` say. `tools/rig/print/capture-matrix.sh`
  runs the print filter offline. `tools/rig/scan/capture-matrix.sh` and
  `tools/rig/skey/capture.sh` record the real device, so someone has to load
  paper and press buttons.
- **Windows drivers.** They run in an offline virtual machine and print to files.
  `tools/rig/print/windows/matrix.cs` prints the test pages there, `genpwg.c` draws
  the same page here, and `cases.py` lists every job and the expected result. After
  adding captures, run `cases.py fixtures/private/win-vm/captures`.
  `tools/rig/scan/proxy.py` and `manifest.py` do the same for scans.

## Generated files

| File | Made by |
|---|---|
| `libbrj/ink_tables.c` | `tools/rig/print/gen-ink-tables.py`, from Brother's Windows driver |
| `libbrj/color_calibration.h` | `tools/rig/print/gen-color-table.py`, see [calibration](calibration/README.md) |

## Packages and releases

`packaging/build.sh <target>` builds the last commit in that distribution's
Docker container, runs the tests, installs the package in a clean container and
checks it (`packaging/smoke.sh`). GitHub Actions does the same for all eight
targets.

Debian 13 and Ubuntu 24.04 only have PAPPL 1.3, so their packages contain the
version pinned in `packaging/build-pappl.sh`. When PAPPL fixes a security
problem, update the version and checksum there and release again.

To release:

1. Set the version in `meson.build` and `packaging/arch/PKGBUILD`, and merge.
2. Push the tag `v<version>`. GitHub Actions drafts a release with the packages,
   the source tarball and `SHA256SUMS`.
3. Check the draft and publish it.
4. Download the published tarball and run
   `packaging/aur/render.sh <version> <tarball> <outdir>`. Copy the three files into
   a clone of the AUR repository, build once with `makepkg`, and push.
