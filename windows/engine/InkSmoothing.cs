namespace Waddle.Engine;

/// <summary>
/// The line that a pen stroke becomes: a curve through the input points, without the jitter of the hand
/// and of whole-pixel mouse positions. Follows StrokeSmoother in the Linux app, and docs/shared-spec.md.
/// </summary>
public static class InkSmoothing
{
    private const double Sigma = 3;       // of the blur along the line, in screen pixels
    private const double MaxStep = 1;     // points between samples, so the curve holds up when zoomed in
    private const double SamePoint = 1e-6;
    private const float DotLength = 0.1f;
    private const double MinPressureFactor = 0.3;
    private const double MaxPressureFactor = 2;

    private readonly record struct Vector(double X, double Y)
    {
        public static Vector operator +(Vector a, Vector b) => new(a.X + b.X, a.Y + b.Y);
        public static Vector operator -(Vector a, Vector b) => new(a.X - b.X, a.Y - b.Y);
        public static Vector operator *(Vector a, double f) => new(a.X * f, a.Y * f);
        public static double Dot(Vector a, Vector b) => a.X * b.X + a.Y * b.Y;
        public double Length => Math.Sqrt(X * X + Y * Y);
        public PagePoint ToPoint() => new((float)X, (float)Y);
    }

    private static Vector ToVector(PagePoint point) => new(point.X, point.Y);

    /// <summary>
    /// The smooth line starts and ends at the first and last point. A new point only changes the last bit
    /// of it, so a stroke can be shown this way while it is drawn.
    /// </summary>
    /// <param name="pixel">The size of a screen pixel in points: what counts as jitter depends on the zoom.</param>
    public static PagePoint[] Smooth(IReadOnlyList<PagePoint> input, double pixel)
    {
        var points = new List<Vector>(input.Count);
        foreach (var point in input) {
            var next = ToVector(point);
            if (points.Count == 0 || (next - points[^1]).Length > SamePoint) points.Add(next);
        }
        if (points.Count < 3) return [.. points.Select(point => point.ToPoint())];

        // A plain blur shrinks small letters. What a second one takes away is about what the first
        // one took too much, so that goes back in.
        var step = Math.Min(pixel, MaxStep);
        var even = Resample(points, step);
        var once = Blur(even, Sigma * pixel / step);
        var twice = Blur(once, Sigma * pixel / step);
        var result = new PagePoint[once.Length];
        for (var i = 0; i < result.Length; ++i) result[i] = (once[i] * 2 - twice[i]).ToPoint();
        return result;
    }

    /// <summary>Evenly spaced points on a curve through the input, or the blur would depend on how fast the pen moved.</summary>
    private static Vector[] Resample(List<Vector> points, double step)
    {
        var even = new List<Vector> { points[0] };
        var left = step;   // until the next sample
        for (var i = 0; i + 1 < points.Count; ++i) {
            var (b, c) = (points[i], points[i + 1]);
            var a = i > 0 ? points[i - 1] : b * 2 - c;
            var d = i + 2 < points.Count ? points[i + 2] : c * 2 - b;
            var pieces = Math.Max(1, (int)Math.Ceiling((c - b).Length / step * 2));
            var from = b;
            for (var k = 1; k <= pieces; ++k) {
                var to = k == pieces ? c : OnSpline(a, b, c, d, (double)k / pieces);
                var length = (to - from).Length;
                var at = left;
                for (; at <= length; at += step) even.Add(from + (to - from) * (at / length));
                left = at - length;
                from = to;
            }
        }
        if ((points[^1] - even[^1]).Length > step / 2) even.Add(points[^1]);
        else even[^1] = points[^1];
        return [.. even];
    }

    // Centripetal Catmull-Rom from b to c: no loops or overshoot where the input points are unevenly spaced.
    private static Vector OnSpline(Vector a, Vector b, Vector c, Vector d, double fraction)
    {
        var t1 = Math.Sqrt((b - a).Length);
        var t2 = t1 + Math.Sqrt((c - b).Length);
        var t3 = t2 + Math.Sqrt((d - c).Length);
        var t = t1 + (t2 - t1) * fraction;
        Vector Mix(Vector p, Vector q, double from, double to) => to - from < 1e-9 ? p : p + (q - p) * ((t - from) / (to - from));
        var (ab, bc, cd) = (Mix(a, b, 0, t1), Mix(b, c, t1, t2), Mix(c, d, t2, t3));
        return Mix(Mix(ab, bc, 0, t2), Mix(bc, cd, t1, t3), t1, t2);
    }

    // Gaussian, over evenly spaced points.
    private static Vector[] Blur(Vector[] points, double sigma)
    {
        var reach = (int)Math.Ceiling(3 * sigma);
        var weights = new double[reach + 1];
        for (var k = 0; k <= reach; ++k) weights[k] = Math.Exp(-k * k / (2 * sigma * sigma));
        var total = 2 * weights.Sum() - weights[0];
        var last = points.Length - 1;
        // Mirrored through the ends, which keeps them where they are.
        Vector Sample(int i) => i < 0 ? points[0] * 2 - points[Math.Min(-i, last)]
                              : i > last ? points[last] * 2 - points[Math.Max(2 * last - i, 0)]
                              : points[i];
        var blurred = new Vector[points.Length];
        for (var i = 0; i <= last; ++i) {
            var sum = points[i] * weights[0];
            for (var k = 1; k <= reach; ++k) sum += (Sample(i - k) + Sample(i + k)) * weights[k];
            blurred[i] = sum * (1 / total);
        }
        return blurred;
    }

    /// <summary>
    /// Drops the points that are within <paramref name="tolerance"/> of the line without them (Douglas-Peucker).
    /// A single point becomes a dot.
    /// </summary>
    public static PagePoint[] Simplify(IReadOnlyList<PagePoint> points, double tolerance)
    {
        if (points.Count == 1) return [points[0], new PagePoint(points[0].X + DotLength, points[0].Y + DotLength)];
        if (points.Count < 3) return [.. points];
        var keep = new bool[points.Count];
        keep[0] = keep[^1] = true;
        var todo = new Stack<(int From, int To)>();
        todo.Push((0, points.Count - 1));
        while (todo.TryPop(out var part)) {
            var start = ToVector(points[part.From]);
            var along = ToVector(points[part.To]) - start;
            var lengthSquared = Vector.Dot(along, along);
            var farthest = tolerance;
            var at = -1;
            for (var i = part.From + 1; i < part.To; ++i) {
                var offset = ToVector(points[i]) - start;
                var fraction = lengthSquared > 0 ? Math.Clamp(Vector.Dot(offset, along) / lengthSquared, 0, 1) : 0;
                var distance = (offset - along * fraction).Length;
                if (distance <= farthest) continue;
                farthest = distance;
                at = i;
            }
            if (at < 0) continue;
            keep[at] = true;
            todo.Push((part.From, at));
            todo.Push((at, part.To));
        }
        return [.. points.Where((_, i) => keep[i])];
    }

    /// <summary>PDF ink has one width per annotation, so the average pressure sets it.</summary>
    public static double Width(double penWidth, double averagePressure) =>
        penWidth * Math.Clamp(averagePressure * 2, MinPressureFactor, MaxPressureFactor);
}
