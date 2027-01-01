using Microsoft.Win32.SafeHandles;

namespace Waddle.Engine;

internal sealed class PrintJobHandle() : SafeHandleZeroOrMinusOneIsInvalid(ownsHandle: true)
{
    protected override bool ReleaseHandle()
    {
        NativeMethods.wdl_print_close(handle);
        return true;
    }
}

/// <summary>A printer and the pages to send it. Printing renders every page, so run it on a worker.</summary>
public sealed class PrintJob : IDisposable
{
    private readonly PrintJobHandle _handle;

    private PrintJob(PrintJobHandle handle) => _handle = handle;

    /// <summary>Shows the print dialog on the UI thread. Null means the user cancelled.</summary>
    /// <exception cref="EngineException">No printer is available.</exception>
    public static PrintJob? ShowDialog(IntPtr ownerWindow, int pageCount, int currentPage)
    {
        NativeMethods.Check(NativeMethods.wdl_print_dialog(ownerWindow, pageCount, currentPage, out var handle));
        if (!handle.IsInvalid) return new PrintJob(handle);
        handle.Dispose();
        return null;
    }

    /// <summary>A named printer without the dialog. <paramref name="outputFile"/> suits file printers.</summary>
    public static PrintJob ToPrinter(string printer, string outputFile, int firstPage = -1, int lastPage = -1)
    {
        NativeMethods.Check(NativeMethods.wdl_print_open(printer, outputFile, firstPage, lastPage, out var handle));
        return new PrintJob(handle);
    }

    /// <returns>False if it was cancelled.</returns>
    public bool Print(PdfDocument document, string title, int pageCount) => document.Print(_handle, title, pageCount);

    /// <summary>Stops <see cref="Print"/> after the page it is at. From any thread.</summary>
    public void Cancel() => NativeMethods.wdl_print_cancel(_handle);

    public void Dispose() => _handle.Dispose();
}
