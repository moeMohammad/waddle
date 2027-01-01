namespace Waddle.Engine;

/// <summary>
/// Maps PDF page space to the view and back. It accounts for rotation and the CropBox origin.
/// Always go through this, because the tests check the round trips.
/// </summary>
/// <param name="Left">Where the rotated page's left edge is, in view DIPs.</param>
public readonly record struct PageTransform(PageBounds Bounds, int Rotation, double Left, double Top, double Width, double Height)
{
    /// <summary>
    /// The transform that the page's image has on screen. The image starts on a whole pixel and its size is a
    /// whole number of them, so what is drawn over it has to follow, or it's off by a part of a pixel.
    /// </summary>
    /// <param name="scale">Points to DIPs.</param>
    /// <param name="dpiScale">DIPs to physical pixels.</param>
    public static PageTransform OfImage(PageBounds bounds, int rotation, double scale, double dpiScale, double left, double top)
    {
        var sideways = rotation is 90 or 270;
        var width = (sideways ? bounds.Height : bounds.Width) * scale * dpiScale;
        var height = (sideways ? bounds.Width : bounds.Height) * scale * dpiScale;
        // The core turns the page around its origin, then moves the edge that is left of or above it to 0. That
        // edge is first rounded outwards, as fz_round_rect does.
        static double Rounding(double size) => Math.Ceiling(size - 0.001) - size;
        var right = rotation is 90 or 180 ? Rounding(width) : 0;
        var down = rotation is 180 or 270 ? Rounding(height) : 0;
        return new PageTransform(bounds, rotation, (Math.Round(left * dpiScale) + right) / dpiScale,
                                 (Math.Round(top * dpiScale) + down) / dpiScale, width / dpiScale, height / dpiScale);
    }

    public (double X, double Y) ToView(PagePoint point)
    {
        var u = (point.X - Bounds.X0) / Bounds.Width;
        var v = (point.Y - Bounds.Y0) / Bounds.Height;
        var (x, y) = Rotation switch {
            90 => (1 - v, u),
            180 => (1 - u, 1 - v),
            270 => (v, 1 - u),
            _ => (u, v),
        };
        return (Left + x * Width, Top + y * Height);
    }

    public PagePoint ToPage(double viewX, double viewY)
    {
        var x = (viewX - Left) / Width;
        var y = (viewY - Top) / Height;
        var (u, v) = Rotation switch {
            90 => (y, 1 - x),
            180 => (1 - x, 1 - y),
            270 => (1 - y, x),
            _ => (x, y),
        };
        return new PagePoint((float)(Bounds.X0 + u * Bounds.Width), (float)(Bounds.Y0 + v * Bounds.Height));
    }

    public bool Contains(double viewX, double viewY) =>
        viewX >= Left && viewX < Left + Width && viewY >= Top && viewY < Top + Height;
}

/// <summary>Finds the page a user typed, which can be a printed label or a position.</summary>
public static class PageLabels
{
    /// <summary>Null when every label is just the page's position, so showing them adds nothing.</summary>
    public static string[]? Useful(string[] labels)
    {
        for (var i = 0; i < labels.Length; ++i)
            if (labels[i] != (i + 1).ToString()) return labels;
        return null;
    }

    /// <returns>The page index, or -1. A printed label wins over a position, as in other PDF readers.</returns>
    public static int Find(string[]? labels, int pageCount, string text)
    {
        var wanted = text.Trim();
        if (wanted.Length == 0) return -1;
        if (labels != null)
            for (var i = 0; i < labels.Length; ++i)
                if (string.Equals(labels[i], wanted, StringComparison.OrdinalIgnoreCase)) return i;
        return int.TryParse(wanted, out var number) && number >= 1 && number <= pageCount ? number - 1 : -1;
    }
}
