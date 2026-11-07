namespace Waddle.Engine;

/// <summary>
/// Maps PDF page space to the view and back. It accounts for rotation and the CropBox origin.
/// Always go through this, because the tests check the round trips.
/// </summary>
/// <param name="Left">Where the rotated page's left edge is, in view DIPs.</param>
public readonly record struct PageTransform(PageBounds Bounds, int Rotation, double Left, double Top, double Width, double Height)
{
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
