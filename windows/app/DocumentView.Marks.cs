using System.Numerics;
using Microsoft.Graphics.Canvas;
using Microsoft.Graphics.Canvas.Effects;
using Microsoft.Graphics.Canvas.Geometry;
using Microsoft.Graphics.Canvas.UI.Xaml;
using Waddle.Engine;
using Windows.Foundation;
using Windows.UI;

namespace Waddle;

/// <summary>
/// Pen strokes and text markup that Waddle draws itself: while the user is making them, and until the page's
/// next image has them. They look as they will in that image, so nothing moves or flickers when it arrives.
/// </summary>
public sealed partial class DocumentView
{
    private const double HighlightRoundness = 4.2425;   // as pdf-appearance.c in MuPDF draws the ends
    private const double VisibleWidthChange = 0.05;     // DIPs
    private const byte MarkTint = 45;

    /// <summary>One stroke, or the mark on one line of text.</summary>
    /// <param name="Version">The first version of the page that has it.</param>
    /// <param name="Line">In page space. Empty for a highlight.</param>
    /// <param name="Width">In points.</param>
    private sealed record Mark(int Page, long Version, Color Color, PagePoint[] Line, double Width, Quad Highlight = default)
    {
        public bool IsHighlight => Line.Length == 0 && Picture == null;
        public bool IsPen { get; init; }
        /// <summary>A text box as it was drawn while it was open.</summary>
        public CanvasBitmap? Picture { get; init; }
        public RenderRequest PictureRequest { get; init; }
    }

    private readonly List<Mark> _recentMarks = [];
    private readonly ImageVersions _imageVersions = new();

    private static readonly CanvasStrokeStyle s_penStyle = new() {
        StartCap = CanvasCapStyle.Round,
        EndCap = CanvasCapStyle.Round,
        LineJoin = CanvasLineJoin.Round,
    };

    // ---- The pen's line while it is drawn -------------------------------------------------

    // The line is on a canvas of its own, above the pages, where only the part around the pen is drawn again.
    // It stays there until the page below has it.
    private int _inkPage = -1;
    private PagePoint[] _inkLine = [];
    private double _inkWidth;

#if DEBUG
    /// <summary>For the test driver: how often the pages were drawn, and the share of the ink canvas drawn at most at once.</summary>
    internal int TestPageDraws { get; set; }
    internal double TestLargestInkShare { get; set; }
#endif

    private double DipsPerPagePoint => _zoom * PageLayout.DipsPerPoint;

    private void ShowInk(int page, PagePoint[] line, double width)
    {
        var (before, oldWidth) = (_inkLine, _inkWidth);
        (_inkPage, _inkLine, _inkWidth) = (page, line, width);
        var same = 0;
        if (Math.Abs(oldWidth - width) * DipsPerPagePoint < VisibleWidthChange) {
            _inkWidth = oldWidth;   // or many small changes would add up unseen
            while (same < before.Length && same < line.Length && before[same] == line[same]) ++same;
        }
        RedrawInk([.. before.Skip(same - 1), .. line.Skip(same - 1)], Math.Max(oldWidth, width));
    }

    private void HideInk()
    {
        if (_inkPage < 0) return;
        RedrawInk(_inkLine, _inkWidth);
        (_inkPage, _inkLine, _inkWidth) = (-1, [], 0);
    }

    private void RedrawInk(PagePoint[] around, double width)
    {
        if (around.Length == 0) return;
        var transform = Transform(_inkPage);
        var (left, top, right, bottom) = (double.MaxValue, double.MaxValue, double.MinValue, double.MinValue);
        foreach (var point in around) {
            var (x, y) = transform.ToView(point);
            (left, top, right, bottom) = (Math.Min(left, x), Math.Min(top, y), Math.Max(right, x), Math.Max(bottom, y));
        }
        var margin = Math.Max(1, width * DipsPerPagePoint) / 2 + 2;
        var area = new Rect(0, 0, InkCanvas.ActualWidth, InkCanvas.ActualHeight);
        area.Intersect(new Rect(left - margin, top - margin, right - left + 2 * margin, bottom - top + 2 * margin));
        if (!area.IsEmpty && area.Width > 0 && area.Height > 0) InkCanvas.Invalidate(area);
    }

    private void OnInkRegionsInvalidated(CanvasVirtualControl sender, CanvasRegionsInvalidatedEventArgs args)
    {
        foreach (var region in args.InvalidatedRegions) {
#if DEBUG
            TestLargestInkShare = Math.Max(TestLargestInkShare, region.Width * region.Height / (sender.ActualWidth * sender.ActualHeight));
#endif
            using var session = sender.CreateDrawingSession(region);   // starts out clear
            if (_inkPage < 0 || _layout == null || _inkPage >= _pages.Length) continue;
            var width = (float)Math.Max(1, _inkWidth * DipsPerPagePoint);
            using var path = NearbyLine(session, Transform(_inkPage), _inkLine, region, width);
            session.DrawGeometry(path, ShownColor(ToColor(ToolMode.Pen.Color())), width, s_penStyle);
        }
    }

    /// <summary>Only the pieces near the region: a long line takes too long to draw for every point.</summary>
    private static CanvasGeometry NearbyLine(CanvasDrawingSession session, PageTransform transform, PagePoint[] line, Rect region, float width)
    {
        using var builder = new CanvasPathBuilder(session);
        if (line.Length == 1) line = InkSmoothing.Simplify(line, 0);   // a dot
        var open = false;
        var from = ToVector(transform, line[0]);
        foreach (var point in line.Skip(1)) {
            var to = ToVector(transform, point);
            var near = Math.Max(from.X, to.X) >= region.Left - width && Math.Min(from.X, to.X) <= region.Right + width &&
                       Math.Max(from.Y, to.Y) >= region.Top - width && Math.Min(from.Y, to.Y) <= region.Bottom + width;
            if (near && !open) builder.BeginFigure(from);
            if (!near && open) builder.EndFigure(CanvasFigureLoop.Open);
            if (near) builder.AddLine(to);
            open = near;
            from = to;
        }
        if (open) builder.EndFigure(CanvasFigureLoop.Open);
        return CanvasGeometry.CreatePath(builder);
    }

    // ---- Marks on a page ------------------------------------------------------------------

    /// <summary>What a text markup will look like, one per line of text.</summary>
    private IEnumerable<Mark> MarkupLook(int page, ToolMode tool, Quad[] quads)
    {
        var color = ToColor(tool.Color());
        foreach (var quad in quads) {
            if (tool == ToolMode.Highlight) {
                yield return new Mark(page, _versions[page], color, [], 0, quad);
                continue;
            }
            // As pdf-appearance.c in MuPDF draws them.
            var up = tool == ToolMode.Underline ? 1 / 7f : 3 / 7f;
            var height = Math.Sqrt(Math.Pow(quad.UpperLeft.X - quad.LowerLeft.X, 2) + Math.Pow(quad.UpperLeft.Y - quad.LowerLeft.Y, 2));
            yield return new Mark(page, _versions[page], color,
                [Between(quad.LowerLeft, quad.UpperLeft, up), Between(quad.LowerRight, quad.UpperRight, up)], height / 16);
        }
    }

    private static PagePoint Between(PagePoint a, PagePoint b, float fraction) =>
        new(a.X + (b.X - a.X) * fraction, a.Y + (b.Y - a.Y) * fraction);

    /// <summary>Draws what an image of this version of the page doesn't have yet, and the text that is being marked.</summary>
    /// <param name="image">What is on screen there already, pixel for pixel, or null if that's only a blurry stand-in.</param>
    /// <param name="at">Where the image is.</param>
    private void DrawMarks(CanvasDrawingSession session, int page, long version, CanvasBitmap? image, Rect at)
    {
        List<Mark> marks = [.. _recentMarks.Where(mark => mark.Page == page && mark.Version > version)];
        var marking = _tool.IsMarkup() ? _selection?.QuadsOn(page) : null;
        if (marking is { Length: > 0 }) marks.AddRange(MarkupLook(page, _tool, marking));
        if (marks.Count == 0) return;

        var transform = Transform(page);
        using var clip = session.CreateLayer(1, at);
        if (marking is { Length: > 0 } && _tool != ToolMode.Highlight) {   // a line alone hardly shows which text it is
            var tint = ToColor(_tool.Color());
            tint.A = MarkTint;
            foreach (var quad in marking) FillQuad(session, transform, quad, tint);
        }
        var highlights = marks.Where(mark => mark.IsHighlight).ToList();
        if (highlights.Count > 0) DrawHighlights(session, transform, highlights, image, at);
        foreach (var mark in marks.Where(mark => mark.Picture != null)) {
            var request = PageRequest(page, PageCanvas.Dpi / 96);   // another zoom would need another picture
            if (mark.PictureRequest == request with { Tile = mark.PictureRequest.Tile, Version = 0 }) DrawPicture(session, mark.Picture!, mark.PictureRequest, PageCanvas.Dpi / 96);
        }
        foreach (var mark in marks.Where(mark => mark.Line.Length > 0)) {
            using var path = LinePath(session, transform, mark.Line);
            var width = (float)(mark.Width * DipsPerPagePoint);
            if (mark.IsPen) session.DrawGeometry(path, ShownColor(mark.Color), Math.Max(1, width), s_penStyle);
            else session.DrawGeometry(path, ShownColor(mark.Color), width);
        }
    }

    /// <summary>Multiplied with the page, as a PDF highlight is. A dark page is inverted after that.</summary>
    private void DrawHighlights(CanvasDrawingSession session, PageTransform transform, List<Mark> marks, CanvasBitmap? image, Rect at)
    {
        using var ink = new CanvasCommandList(session);
        using (var drawing = ink.CreateDrawingSession()) {
            drawing.Transform = Matrix3x2.CreateTranslation((float)-at.X, (float)-at.Y);
            foreach (var mark in marks) {
                using var path = HighlightPath(drawing, transform, mark.Highlight);
                drawing.FillGeometry(path, ShownColor(mark.Color));
            }
        }
        var (x, y) = ((float)at.X, (float)at.Y);
        if (image == null) {
            using var half = new OpacityEffect { Source = ink, Opacity = 0.5f };   // for the moment that the page is blurry
            session.DrawImage(half, x, y);
            return;
        }
        using var blend = new BlendEffect { Background = image, Foreground = ink, Mode = _dark ? BlendEffectMode.Screen : BlendEffectMode.Multiply };
        session.DrawImage(blend, x, y, image.Bounds, 1, CanvasImageInterpolation.NearestNeighbor);
    }

    private static Vector2 ToVector(PageTransform transform, PagePoint point)
    {
        var (x, y) = transform.ToView(point);
        return new Vector2((float)x, (float)y);
    }

    private static CanvasGeometry LinePath(CanvasDrawingSession session, PageTransform transform, PagePoint[] line)
    {
        using var builder = new CanvasPathBuilder(session);
        builder.BeginFigure(ToVector(transform, line[0]));
        foreach (var point in line.Skip(1)) builder.AddLine(ToVector(transform, point));
        builder.EndFigure(CanvasFigureLoop.Open);
        return CanvasGeometry.CreatePath(builder);
    }

    /// <summary>The quad with round ends, as pdf-appearance.c in MuPDF draws it.</summary>
    private static CanvasGeometry HighlightPath(CanvasDrawingSession session, PageTransform transform, Quad quad)
    {
        var (ul, ur) = (ToVector(transform, quad.UpperLeft), ToVector(transform, quad.UpperRight));
        var (ll, lr) = (ToVector(transform, quad.LowerLeft), ToVector(transform, quad.LowerRight));
        var along = ll == lr ? Vector2.UnitX : Vector2.Normalize(lr - ll);
        var outwards = along * (float)(Vector2.Distance(ll, ul) / HighlightRoundness);
        var (left, right) = ((ul - ll) / (float)HighlightRoundness, (ur - lr) / (float)HighlightRoundness);
        using var builder = new CanvasPathBuilder(session);
        builder.BeginFigure(ll);
        builder.AddCubicBezier(ll - outwards + left, ul - outwards - left, ul);
        builder.AddLine(ur);
        builder.AddCubicBezier(ur + outwards - right, lr + outwards + right, lr);
        builder.EndFigure(CanvasFigureLoop.Closed);
        return CanvasGeometry.CreatePath(builder);
    }

    /// <summary>A page colour as it looks now: dark pages are drawn with their lightness inverted.</summary>
    private Color ShownColor(Color color)
    {
        if (!_dark) return color;
        // As fz_invert_pixmap_luminance does to the page.
        var shift = 259 - ((39336 * color.R + 76884 * color.G + 14900 * color.B + 32768) >> 16);
        byte Shifted(byte value) => (byte)Math.Clamp(value + shift, 0, 255);
        return Color.FromArgb(color.A, Shifted(color.R), Shifted(color.G), Shifted(color.B));
    }
}
