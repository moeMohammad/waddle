# TODO

Differences between the apps are listed in [docs/shared-spec.md](docs/shared-spec.md#open-parity-gaps).

## macOS

- Saving a 256-bit encrypted PDF that needs a password keeps only the typed password and 128-bit encryption (after a warning).
- Multi-line text boxes show a stray character at line ends in MuPDF.
- Documents share one print setup until Page Setup is used.
- Check on a real install that App Management lets an update replace the app.
- Check on a real upgrade from 0.2.0 that Open Recent still opens the files it lists.

## Linux

- A reload collapses outline entries that were expanded.
- Rebuild and install on the Fedora machine, then check by hand: smooth scrolling on Wayland, printing to a real printer, cancelling a print, Pages in the system print dialog, leaving full screen from a maximized window, and the prompt for a file changed on disk.

## Windows

- `Shift+F3` in the find bar changes the case of the typed word instead of finding the previous match.
- A change by another program within 2 seconds of Waddle's own save isn't reloaded. Saving still asks first.
- The installer creates empty `OpenWithProgids` keys, so Waddle may be missing from "Open with" for some file types.
- Saving fails if the file was deleted or renamed on disk.
- Check on a Windows PC: the print dialog's preview and a print, which changed and can't run in CI, then `install.ps1`.
- Polish: a resizable sidebar, remembering the window size, hiding the cursor during presentations, and a way to cancel a print.
