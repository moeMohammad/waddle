# TODO

Differences between the apps are listed in [docs/shared-spec.md](docs/shared-spec.md#open-parity-gaps).

## macOS

- Saving a PDF that has separate owner and user passwords drops the owner password and gives the user password full permissions.
- Closing a tab within a second of changing pages can, in theory, crash: `ReaderViewController.savePageTask` isn't cancelled.
- Check on a real install that App Management lets an update replace the app.
- Check on a real upgrade from 0.2.0 that Open Recent still opens the files it lists.

## Linux

- The hand tool shows a pointing hand over links, but clicking one does nothing.
- If a reload fails, the tab has no document until the file changes again, and Save stays enabled.
- A file that changes on disk reloads under a text box that is still being typed.
- A change by another program within 2 seconds of Waddle's own save isn't reloaded. Saving still asks first.
- Rebuild and install on the Fedora machine, then check by hand: smooth scrolling on Wayland, printing to a real printer, and the prompt for a file changed on disk.

## Windows

- Pressing P after clicking a page may do nothing, because the click moves the focus out of the page view. Other keys may be affected.
- The installer creates empty `OpenWithProgids` keys, so Waddle may be missing from "Open with" for some file types.
- Annotations made while a file reloads can be lost.
- Saving fails if the file was deleted or renamed on disk.
- Check on a Windows PC: the print dialog's preview and a print, which changed and can't run in CI, then `install.ps1`.
- Polish: a resizable sidebar, remembering the window size, hiding the cursor during presentations, and a way to cancel a print.
