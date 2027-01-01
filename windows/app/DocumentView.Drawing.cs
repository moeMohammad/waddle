using System.Numerics;
using Microsoft.Graphics.Canvas;
using Microsoft.Graphics.Canvas.Geometry;
using Microsoft.Graphics.Canvas.UI;
using Microsoft.Graphics.Canvas.UI.Xaml;
using Microsoft.UI;
using Waddle.Engine;
using Windows.Foundation;
using Windows.UI;

namespace Waddle;

public sealed partial class DocumentView
{
    private const int TileThreshold = 4096;   // physical pixels; bigger pages render in tiles
    private const int TileSize = 1024;
    private const int TileBaseSize = 2048;    // the long side of the blurry image under the tiles
    private const int PagesAhead = 2;

    private static readonly Color s_selection = Color.FromArgb(90, 0x33, 0x99, 0xFF);
    private static readonly Color s_searchMatch = Color.FromArgb(90, 0xFF, 0xD6, 0x00);
    private static readonly Color s_searchCurrent = Color.FromArgb(130, 0xFF, 0x7A, 0x00);
    private static readonly Color s_outline = Color.FromArgb(255, 0x00, 0x78, 0xD4);

    private readonly HashSet<RenderRequest> _inFlight = [];
    private readonly HashSet<RenderRequest> _failed = [];
    private int _firstRequested = -1;
    private int _lastRequested = -1;

    private void OnCreateResources(CanvasControl sender, CanvasCreateResourcesEventArgs args)
    {
        if (args.Reason == CanvasCreateResourcesReason.NewDevice) BitmapCache.Clear();
        // A new DPI means new pixel sizes, so queued renders are for the wrong size.
        if (args.Reason != CanvasCreateResourcesReason.FirstTime) _generation.Advance();
    }

    private void OnDraw(CanvasControl sender, CanvasDrawEventArgs args) => Draw(args.DrawingSession, sender.Dpi / 96);

#if DEBUG
    /// <summary>Whether every visible page has been drawn from its current image.</summary>
    internal bool TestIsIdle => _testDrawn && _inFlight.Count == 0;
    private bool _testDrawn;

    /// <summary>Saves what the next frame will show of the pages, without waiting for anything that still renders.</summary>
    internal async Task TestCaptureAsync(string path)
    {
        using var target = new CanvasRenderTarget(PageCanvas, (float)ViewportWidth, (float)ViewportHeight, PageCanvas.Dpi);
        using (var session = target.CreateDrawingSession()) {
            session.Clear(PageCanvas.ClearColor);
            Draw(session, PageCanvas.Dpi / 96);
        }
        await target.SaveAsync(path, CanvasBitmapFileFormat.Png);
    }
#endif

    private void Draw(CanvasDrawingSession session, float dpiScale)
    {
        if (_layout == null) return;
        var top = _scrollY - OffsetY;
        var (first, last) = _layout.VisibleRange(top, top + ViewportHeight);

        // Scrolled to a different part of the document: what's queued is no use any more.
        if (first > _lastRequested || last < _firstRequested) _generation.Advance();
        _firstRequested = first;
        _lastRequested = last;

        var ready = true;
        var room = BitmapCache.SharpBytes;
        for (var page = first; page <= last; ++page) {
            ready &= DrawPage(session, page, dpiScale, ref room);
            DrawPageOverlays(session, page);
        }
        DrawTextBox(session, dpiScale);
        if (_strokePage < 0) HideInk();   // the page has the stroke now
#if DEBUG
        ++TestPageDraws;
        _testDrawn = ready;
#endif

        // Render ahead too, so scrolling reaches pages that are already sharp. Not before the visible
        // pages are done: while the zoom changes, that work would be for sizes that are never shown.
        // OnRendered draws again, so this runs as soon as they are. And only what fits in the cache beside
        // them: otherwise each image would push out one that is still needed, and rendering would never end.
        if (ready) {
            for (var i = 1; i <= PagesAhead; ++i) {
                if (first - i >= 0) Prepare(first - i, dpiScale, ref room);
                if (last + i < _pages.Length) Prepare(last + i, dpiScale, ref room);
            }
        }
        LoadVisibleLinks(first, last);
    }

    private RenderRequest PageRequest(int page, double dpiScale) =>
        new(_document.Uid, page, _pages[page], _zoom * PageLayout.DipsPerPoint * dpiScale, _rotation, _dark,
            Version: _versions[page]);

    /// <param name="room">What the page's images take is subtracted from this.</param>
    /// <returns>False while the page still waits for its sharp image.</returns>
    private bool DrawPage(CanvasDrawingSession session, int page, double dpiScale, ref long room)
    {
        var rect = _layout![page];
        // Snapped to physical pixels, so text stays sharp at 125% and 150%.
        var (x, y) = ImageOrigin(page, dpiScale);
        var destination = new Rect(x, y, rect.Width, rect.Height);
        session.FillRectangle(destination, _dark ? Colors.Black : Colors.White);

        var request = PageRequest(page, dpiScale);
        var (width, height) = PdfDocument.PagePixelSize(request.Bounds, request.Scale, request.Rotation);
        if (Math.Max(width, height) > TileThreshold) {
            DrawTiles(session, request, width, height, x, y, destination, dpiScale, ref room);
            return true;   // neighbours this big aren't rendered ahead anyway
        }

        room -= PdfDocument.ImageBytes(width, height);
        // After an edit, the image from before it stays until the new one is there.
        var (sharp, version) = NewestImage(request);
        if (sharp != null) DrawSharp(session, sharp, x, y, dpiScale);
        else DrawFallback(session, request, destination);
        DrawMarks(session, page, version, sharp, destination);
        ForgetMarks(page, version);
        if (version == request.Version) return true;
        Request(request, RenderPriority.Visible, dpiScale);
        return _failed.Contains(request);   // a page that can't render mustn't hold up the others
    }

    /// <summary>The sharp image of this version of the page, or of an older one. The version is 0 if there is none.</summary>
    private (CanvasBitmap? Image, long Version) NewestImage(RenderRequest request)
    {
        if (BitmapCache.Sharp(request) is { } exact) return (exact, request.Version);
        return _imageVersions.Newest(request) is { } newest && BitmapCache.Sharp(newest) is { } image ? (image, newest.Version) : (null, 0);
    }

    /// <summary>Pixel for pixel, so nothing is resampled.</summary>
    private static void DrawSharp(CanvasDrawingSession session, CanvasBitmap image, double x, double y, double dpiScale)
    {
        var size = new Rect(x, y, image.SizeInPixels.Width / dpiScale, image.SizeInPixels.Height / dpiScale);
        session.DrawImage(image, size, image.Bounds, 1, CanvasImageInterpolation.NearestNeighbor);
    }

    private void ForgetMarks(int page, long version) => ForgetMarks(mark => mark.Page == page && mark.Version <= version);

    private void ForgetMarks(Func<Mark, bool> which) => _recentMarks.RemoveAll(mark => {
        if (!which(mark)) return false;
        mark.Picture?.Dispose();
        return true;
    });

    /// <summary>The page's last image, scaled, so it doesn't flash white while the new one renders.</summary>
    private static void DrawFallback(CanvasDrawingSession session, RenderRequest request, Rect destination)
    {
        if (BitmapCache.Fallback(request) is { } fallback)
            session.DrawImage(fallback, destination, fallback.Bounds, 1, CanvasImageInterpolation.Linear);
    }

    private void DrawTiles(CanvasDrawingSession session, RenderRequest whole, int width, int height,
                           double x, double y, Rect destination, double dpiScale, ref long room)
    {
        room -= PdfDocument.ImageBytes(TileBaseSize, TileBaseSize);
        var baseRequest = whole with { Scale = whole.Scale * TileBaseSize / Math.Max(width, height) };
        var (image, baseVersion) = NewestImage(baseRequest);
        if (image != null) session.DrawImage(image, destination, image.Bounds, 1, CanvasImageInterpolation.Linear);
        else DrawFallback(session, baseRequest, destination);
        if (baseVersion != whole.Version) Request(baseRequest, RenderPriority.Visible, dpiScale);
        var oldest = whole.Version;

        var visibleLeft = Math.Max(0, -x * dpiScale);
        var visibleTop = Math.Max(0, -y * dpiScale);
        var visibleRight = Math.Min(width, (ViewportWidth - x) * dpiScale);
        var visibleBottom = Math.Min(height, (ViewportHeight - y) * dpiScale);

        for (var row = (int)(visibleTop / TileSize); row * TileSize < visibleBottom; ++row) {
            for (var column = (int)(visibleLeft / TileSize); column * TileSize < visibleRight; ++column) {
                var tile = new PixelRect(column * TileSize, row * TileSize, TileSize, TileSize);
                var request = whole with { Tile = tile };
                room -= PdfDocument.ImageBytes(TileSize, TileSize);
                var (left, top) = (x + tile.X / dpiScale, y + tile.Y / dpiScale);
                var (bitmap, version) = NewestImage(request);
                if (bitmap != null) DrawSharp(session, bitmap, left, top, dpiScale);
                var (tileWidth, tileHeight) = request.OutputSize();
                DrawMarks(session, whole.Page, bitmap != null ? version : baseVersion, bitmap,
                          new Rect(left, top, tileWidth / dpiScale, tileHeight / dpiScale));
                if (version != request.Version) Request(request, RenderPriority.Visible, dpiScale);
                oldest = Math.Min(oldest, version);
            }
        }
        ForgetMarks(whole.Page, oldest);
    }

    private void DrawPageOverlays(CanvasDrawingSession session, int page)
    {
        var transform = Transform(page);

        foreach (var index in Search.MatchesOnPage(page)) {
            var color = index == Search.CurrentIndex ? s_searchCurrent : s_searchMatch;
            foreach (var quad in Search.Matches[index].Quads) FillQuad(session, transform, quad, color);
        }

        if (_selection != null && !_tool.IsMarkup())   // DrawMarks shows it otherwise
            foreach (var quad in _selection.QuadsOn(page)) FillQuad(session, transform, quad, s_selection);

        if (_selectedAnnotation is { } selected && _selectedPage == page && (_moving || SelectedTextBox == null)) {   // it has a frame
            var moved = selected.Rect.Offset(_moveDelta.X, _moveDelta.Y);
            DrawDashedRect(session, transform, moved, 3);
        }

        if (_boxDragging && _boxPage == page)
            DrawDashedRect(session, transform, PageBounds.Normalized(_boxStart, _boxEnd), 0);
    }

    private static void FillQuad(CanvasDrawingSession session, PageTransform transform, Quad quad, Color color)
    {
        Vector2 Corner(PagePoint point)
        {
            var (x, y) = transform.ToView(point);
            return new Vector2((float)x, (float)y);
        }
        using var geometry = CanvasGeometry.CreatePolygon(session,
            [Corner(quad.UpperLeft), Corner(quad.UpperRight), Corner(quad.LowerRight), Corner(quad.LowerLeft)]);
        session.FillGeometry(geometry, color);
    }

    private static void DrawDashedRect(CanvasDrawingSession session, PageTransform transform, PageBounds rect, double margin)
    {
        var a = transform.ToView(new PagePoint(rect.X0, rect.Y0));
        var b = transform.ToView(new PagePoint(rect.X1, rect.Y1));
        var left = Math.Min(a.X, b.X) - margin;
        var top = Math.Min(a.Y, b.Y) - margin;
        var width = Math.Abs(a.X - b.X) + 2 * margin;
        var height = Math.Abs(a.Y - b.Y) + 2 * margin;
        using var style = new CanvasStrokeStyle { DashStyle = CanvasDashStyle.Dash };
        session.DrawRectangle(new Rect(left, top, width, height), s_outline, 1.5f, style);
    }

    private void Prepare(int page, double dpiScale, ref long room)
    {
        var request = PageRequest(page, dpiScale);
        var (width, height) = PdfDocument.PagePixelSize(request.Bounds, request.Scale, request.Rotation);
        var bytes = PdfDocument.ImageBytes(width, height);
        if (Math.Max(width, height) > TileThreshold || bytes > room) return;
        room -= bytes;
        if (BitmapCache.Sharp(request) == null) Request(request, RenderPriority.Nearby, dpiScale);
    }

    private void Request(RenderRequest request, RenderPriority priority, double dpiScale)
    {
        if (_failed.Contains(request) || !_inFlight.Add(request)) return;
        var dpi = (float)(dpiScale * 96);
        RenderQueue.Shared.Enqueue(_document, request, priority, _generation,
            image => _dispatcher.TryEnqueue(() => OnRendered(request, image, dpi)),
            () => _dispatcher.TryEnqueue(() => OnSkipped(request)));
    }

    private void OnSkipped(RenderRequest request)
    {
        _inFlight.Remove(request);
        if (!_disposed) PageCanvas.Invalidate();   // the page may still be on screen
    }

    private void OnRendered(RenderRequest request, RenderedImage? image, float dpi)
    {
        _inFlight.Remove(request);
#if DEBUG
        _testDrawn = false;
#endif
        if (_disposed) return;
        if (image == null) {
            _failed.Add(request);   // don't ask again on every paint
            PageCanvas.Invalidate();   // the pages ahead were waiting for this one
            return;
        }
        if (!PageCanvas.ReadyToDraw) return;
        if (_imageVersions.Add(request, out var outdated)) {
            BitmapCache.Add(request, image, PageCanvas, dpi);
            if (outdated is { } old) BitmapCache.Remove(old);
        }
        PageCanvas.Invalidate();
    }

    private static double Snap(double value, double dpiScale) => Math.Round(value * dpiScale) / dpiScale;
}
