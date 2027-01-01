using Microsoft.Graphics.Canvas;
using Microsoft.Graphics.Canvas.Printing;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Waddle.Engine;
using Windows.Foundation;
using Windows.Graphics.DirectX;
using Windows.Graphics.Printing;
using WinRT.Interop;

namespace Waddle;

/// <summary>
/// Prints a document through the Windows print dialog with live print preview, using Win2D's
/// <see cref="CanvasPrintDocument"/> and <see cref="PrintManagerInterop"/>.
/// </summary>
internal sealed class DocumentPrinter : IDisposable
{
    private readonly Window _window;
    private readonly DispatcherQueue _dispatcher;
    private readonly Action<string> _showMessage;
    private readonly Action<string?, Action?> _showPrinting;
    private readonly Func<string, string, Task> _showError;
    private PrintManager? _printManager;
    private PrintSession? _active;
    private bool _disposed;

    public DocumentPrinter(Window window, Action<string> showMessage, Action<string?, Action?> showPrinting, Func<string, string, Task> showError)
    {
        _window = window;
        _dispatcher = window.DispatcherQueue;
        _showMessage = showMessage;
        _showPrinting = showPrinting;
        _showError = showError;
    }

    public static bool IsSupported => PrintManager.IsSupported();

    public async Task PrintAsync(PdfDocument document, PageBounds[] pages, int currentPage, string title)
    {
        if (_disposed || pages.Length == 0) return;
        if (_active != null) return;   // a print dialog or print job is already in progress

        var hwnd = WindowNative.GetWindowHandle(_window);
        EnsureRegistered(hwnd);

        var session = new PrintSession(document, pages, currentPage, title, _showPrinting);
        _active = session;
        try {
            var shown = await PrintManagerInterop.ShowPrintUIForWindowAsync(hwnd);
            if (!shown) ClearSession(session);
        } catch (Exception error) {
            ClearSession(session);
            await _showError("Printing failed", error.Message);
        }
    }

    private void EnsureRegistered(IntPtr hwnd)
    {
        if (_printManager != null) return;
        _printManager = PrintManagerInterop.GetForWindow(hwnd);
        _printManager.PrintTaskRequested += OnPrintTaskRequested;
    }

    private void OnPrintTaskRequested(PrintManager sender, PrintTaskRequestedEventArgs args)
    {
        var session = _active;
        if (session == null) return;

        var printTask = args.Request.CreatePrintTask(session.Title, sourceArgs => {
            sourceArgs.SetSource(session.PrintDocument);
        });

        ConfigureOptions(printTask.Options, session.Pages);

        printTask.Completed += (task, completedArgs) => {
            _dispatcher.TryEnqueue(() => _ = OnCompletedAsync(session, completedArgs.Completion));
        };
    }

    private static void ConfigureOptions(PrintTaskOptions options, PageBounds[] pages)
    {
        if (!options.DisplayedOptions.Contains(StandardPrintTaskOptions.CustomPageRanges))
            options.DisplayedOptions.Add(StandardPrintTaskOptions.CustomPageRanges);

        options.PageRangeOptions.AllowAllPages = true;
        options.PageRangeOptions.AllowCurrentPage = true;
        options.PageRangeOptions.AllowCustomSetOfPages = true;

        try {
            if (pages[0].Width > pages[0].Height)
                options.Orientation = PrintOrientation.Landscape;
        } catch {
            // Some virtual printers reject explicit orientation defaults.
        }
    }

    private async Task OnCompletedAsync(PrintSession session, PrintTaskCompletion completion)
    {
        ClearSession(session);
        if (_disposed) return;
        _showPrinting(null, null);
        if (session.IsCancelled) {
            _showMessage(session.IsTakenBack
                ? $"Cancelled printing {session.Title}"
                : $"Stopped printing {session.Title}. The pages sent before may still come out.");
            return;
        }

        switch (completion) {
        // Windows calls a job that stopped partway submitted too.
        case PrintTaskCompletion.Submitted when session.Error == null:
            _showMessage($"Sent {session.Title} to the printer");
            break;
        case PrintTaskCompletion.Submitted:
        case PrintTaskCompletion.Failed:
            await _showError("Printing failed", session.Error ?? "The document could not be printed.");
            break;
        }
    }

    private void ClearSession(PrintSession session)
    {
        if (ReferenceEquals(_active, session)) _active = null;
        session.Dispose();
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        if (_printManager != null) {
            _printManager.PrintTaskRequested -= OnPrintTaskRequested;
            _printManager = null;
        }
        _active?.Dispose();
        _active = null;
    }

    private sealed class PrintSession : IDisposable
    {
        private readonly PdfDocument _document;
        private readonly int _initialPage;
        private readonly Action<string?, Action?> _showProgress;
        private readonly DateTime _started = DateTime.UtcNow.AddSeconds(-1);   // the spooler drops parts of a second
        private bool _firstOptions = true;
        private int _running;   // preview and print handlers that haven't finished
        private bool _disposed;

        public PrintSession(PdfDocument document, PageBounds[] pages, int initialPage, string title, Action<string?, Action?> showProgress)
        {
            _document = document;
            Pages = pages;
            _initialPage = initialPage;
            Title = title;
            _showProgress = showProgress;
            _cancel = () => IsCancelled = true;

            PrintDocument = new CanvasPrintDocument();
            PrintDocument.PrintTaskOptionsChanged += OnPrintTaskOptionsChanged;
            PrintDocument.Preview += OnPreview;
            PrintDocument.Print += OnPrint;
        }

        public PageBounds[] Pages { get; }
        public string Title { get; }
        public CanvasPrintDocument PrintDocument { get; }
        /// <summary>Why the printout is incomplete, or null if it isn't.</summary>
        public string? Error { get; private set; }

        /// <summary>The user doesn't want it any more. The page that is being rendered is the last one.</summary>
        public bool IsCancelled { get; private set; }

        /// <summary>The cancelled job was still in the printer's queue, and is gone from it.</summary>
        public bool IsTakenBack { get; private set; }
        private readonly Action _cancel;

        private void OnPrintTaskOptionsChanged(CanvasPrintDocument sender, CanvasPrintTaskOptionsChangedEventArgs args)
        {
            if (_disposed) return;
            sender.SetPageCount((uint)Pages.Length);

            var page = _firstOptions ? (uint)(_initialPage + 1) : args.CurrentPreviewPageNumber;
            _firstOptions = false;
            args.NewPreviewPageNumber = Math.Clamp(page, 1u, (uint)Pages.Length);
        }

        private async void OnPreview(CanvasPrintDocument sender, CanvasPreviewEventArgs args)
        {
            var deferral = args.GetDeferral();
            ++_running;
            try {
                if (_disposed) return;
                var pageIndex = (int)args.PageNumber - 1;
                if (pageIndex < 0 || pageIndex >= Pages.Length) return;

                var desc = args.PrintTaskOptions.GetPageDescription(args.PageNumber);
                var (image, placement) = await RenderAsync(pageIndex, desc, PrintLayout.MaxPreviewDpi);
                if (_disposed || image == null) return;

                DrawPage(args.DrawingSession, image, placement);
            } catch (ObjectDisposedException) {
                // The tab closed during the preview.
            } catch (EngineException) {
                // The page stays blank, and printing it says why.
            } finally {
                Finish(deferral);
            }
        }

        private async void OnPrint(CanvasPrintDocument sender, CanvasPrintEventArgs args)
        {
            var deferral = args.GetDeferral();
            ++_running;
            try {
                if (_disposed) return;
                var options = args.PrintTaskOptions;
                var ranges = options.CustomPageRanges
                    .Select(range => (range.FirstPageNumber, range.LastPageNumber))
                    .ToArray();
                var pageIndices = PrintLayout.ResolvePages(Pages.Length, ranges);

                var firstDesc = options.GetPageDescription(1);
                var printerDpi = Math.Max(firstDesc.DpiX, firstDesc.DpiY);
                args.Dpi = (float)(printerDpi > 0 ? Math.Min(PrintLayout.MaxPrintDpi, printerDpi) : PrintLayout.MaxPrintDpi);

                var failed = 0;
                var firstFailure = "";
                for (var i = 0; i < pageIndices.Length; ++i) {
                    if (_disposed) return;
                    if (IsCancelled) break;
                    _showProgress($"Printing {Title}, page {i + 1} of {pageIndices.Length}", _cancel);
                    var pageIndex = pageIndices[i];
                    var desc = options.GetPageDescription((uint)(i + 1));
                    try {
                        var (image, placement) = await RenderAsync(pageIndex, desc, PrintLayout.MaxPrintDpi);
                        if (_disposed) return;
                        if (image == null) continue;

                        using var drawingSession = args.CreateDrawingSession();
                        DrawPage(drawingSession, image, placement);
                    } catch (EngineException error) {
                        if (failed++ == 0) firstFailure = $"page {pageIndex + 1}: {error.Message}";
                    }
                }
                // Before the job is complete, because what has been sent would be printed.
                if (IsCancelled) IsTakenBack = await Task.Run(() => Spooler.Delete(Title, _started)) > 0;
                if (failed > 0)
                    Error = $"{failed} of {pageIndices.Length} pages couldn't be printed. The first was {firstFailure}";
            } catch (ObjectDisposedException) {
                Error = "The document was closed before all its pages were printed.";
            } finally {
                Finish(deferral);
            }
        }

        /// <summary>The image is null if the paper has no room for the page.</summary>
        private Task<(RenderedImage? Image, PrintPagePlacement Placement)> RenderAsync(
            int pageIndex, PrintPageDescription desc, double maxDpi)
        {
            var imageable = new ViewRect(desc.ImageableRect.X, desc.ImageableRect.Y,
                                         desc.ImageableRect.Width, desc.ImageableRect.Height);
            var paper = new Waddle.Engine.Size(desc.PageSize.Width, desc.PageSize.Height);
            return Task.Run<(RenderedImage?, PrintPagePlacement)>(() => {
                // Not from Pages: a long document may still be being measured, or the file may have changed.
                var bounds = _document.GetPageBounds(pageIndex);
                var placement = PrintLayout.FitPage(bounds, imageable, paper, Math.Max(desc.DpiX, desc.DpiY), maxDpi);
                if (placement.IsEmpty) return (null, placement);
                var request = new RenderRequest(_document.Uid, pageIndex, bounds,
                                                placement.RenderScale, Rotation: 0, Dark: false);
                return (_document.Render(request), placement);
            });
        }

        private static void DrawPage(CanvasDrawingSession session, RenderedImage image, PrintPagePlacement placement)
        {
            using var bitmap = CanvasBitmap.CreateFromBytes(
                session, image.Pixels, image.Width, image.Height,
                DirectXPixelFormat.B8G8R8A8UIntNormalized, placement.RenderDpi,
                CanvasAlphaMode.Premultiplied);
            var destination = new Rect(placement.Destination.X, placement.Destination.Y,
                                       placement.Destination.Width, placement.Destination.Height);
            session.DrawImage(bitmap, destination, bitmap.Bounds, 1, CanvasImageInterpolation.HighQualityCubic);
        }

        public void Dispose()
        {
            if (_disposed) return;
            _disposed = true;
            try {
                PrintDocument.PrintTaskOptionsChanged -= OnPrintTaskOptionsChanged;
                PrintDocument.Preview -= OnPreview;
                PrintDocument.Print -= OnPrint;
            } catch (ObjectDisposedException) {
                return;   // Win2D closes it itself after a print, and then it doesn't take calls any more
            }
            if (_running == 0) DisposePrintDocument();
        }

        private void Finish(CanvasPrintDeferral deferral)
        {
            deferral.Complete();
            if (--_running == 0 && _disposed) DisposePrintDocument();
        }

        /// <summary>
        /// Win2D draws the page after its deferral completes, from the same queue at normal priority,
        /// and crashes if the document has been disposed by then.
        /// </summary>
        private void DisposePrintDocument() =>
            DispatcherQueue.GetForCurrentThread().TryEnqueue(DispatcherQueuePriority.Low, PrintDocument.Dispose);
    }
}
