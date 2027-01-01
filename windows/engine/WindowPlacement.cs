namespace Waddle.Engine;

/// <summary>Where a window was, in physical pixels of the whole desktop.</summary>
public sealed record WindowPlacement(int X, int Y, int Width, int Height, bool Maximized = false)
{
    private const int MinWidth = 400;
    private const int MinHeight = 300;

    /// <summary>Moved and shrunk so that all of it is on this part of a display, which may not be the one it was on.</summary>
    public WindowPlacement FitInto(int left, int top, int width, int height)
    {
        var fitWidth = Math.Clamp(Width, Math.Min(MinWidth, width), width);
        var fitHeight = Math.Clamp(Height, Math.Min(MinHeight, height), height);
        return this with {
            X = Math.Clamp(X, left, left + width - fitWidth),
            Y = Math.Clamp(Y, top, top + height - fitHeight),
            Width = fitWidth,
            Height = fitHeight,
        };
    }
}
