# Checks on the real printer

What has been seen on a real MFC-J470DW, and what has not. The automated
tests use fakes and recorded data; these records hold what only the device
can show.

- [Printing](printing.md): native and printer rendering, two-sided, recovery
- [Scanning](scanning.md): `brj scan`, desktop apps and the panel buttons
- [Windows parity](windows-parity.md): comparison with Brother's Windows
  drivers, offline and on the scanner
- [Colour calibration](../calibration/README.md): matching the printer's own
  colours

The step-by-step logs of 2026 are in the Git history of this folder.

## Open checks

| Check | What to look at |
|---|---|
| **Windows-exact native printing** | The [paper checklist](windows-parity.md#paper-checklist). Nothing has been printed since native output was changed to match Windows. |
| Borderless and photo paper, both paths | Edge coverage, feed, finish, and that the printer uses the right media type. Needs 4×6 glossy paper. |
| DL envelope, both paths | Orientation, clipping, margins and feed |
| Cancel while a native job is being sent | Whether the printer ejects the page, waits for the rest, or misreads the next job. It may need a power cycle. |
| Print from standby | That it prints, and that paper-out and jam states appear and clear on the desktop |
| Scan during a panel copy | That the scanner reports busy, and works again afterwards |
| E-mail button with a desktop mail app | That the scan is attached. Browser-based mail drops it. |
| Windows scan profiles, remaining settings | See the [scanner list](windows-parity.md#still-to-check-on-the-scanner) |

`brother-rendering` stays at `printer` until the first row has passed and the
owner decides to change it.

## Rules

- Ask the owner before **every** printed sheet and before each scan session.
- Check the ink first with `brj status`. Stop if any colour is below 10%.
- Use a test sheet on the scanner, never a personal document.
- Record the revision, the settings, the command, and the expected and the
  observed result. Write the printer's name as `BRWxxxxxxxxxxxx.local`.
