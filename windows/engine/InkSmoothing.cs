namespace Waddle.Engine;

/// <summary>Turns a raw pen stroke into what gets stored. Follows the Linux app's AnnotationController.</summary>
public static class InkSmoothing
{
    private const float DotLength = 0.1f;
    private const double MinPressureFactor = 0.3;
    private const double MaxPressureFactor = 2;

    /// <summary>A 3-point moving average that keeps the endpoints. A single point becomes a dot.</summary>
    public static PagePoint[] Smooth(IReadOnlyList<PagePoint> points)
    {
        if (points.Count == 1) {
            var only = points[0];
            return [only, new PagePoint(only.X + DotLength, only.Y + DotLength)];
        }
        var smoothed = points.ToArray();
        if (points.Count > 3) {
            for (var i = 1; i + 1 < points.Count; ++i) {
                smoothed[i] = new PagePoint((points[i - 1].X + points[i].X * 2 + points[i + 1].X) / 4,
                                            (points[i - 1].Y + points[i].Y * 2 + points[i + 1].Y) / 4);
            }
        }
        return smoothed;
    }

    /// <summary>PDF ink has one width per annotation, so the average pressure sets it.</summary>
    public static double Width(double penWidth, double averagePressure) =>
        penWidth * Math.Clamp(averagePressure * 2, MinPressureFactor, MaxPressureFactor);
}
