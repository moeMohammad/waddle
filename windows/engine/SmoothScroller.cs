namespace Waddle.Engine;

/// <summary>
/// Glides the scroll position towards a target, so a wheel notch moves the page instead of jumping
/// it. Each frame closes a fixed share of the remaining distance per unit of time, so the speed is
/// the same at any refresh rate, and new wheel notches just move the target.
/// </summary>
public sealed class SmoothScroller
{
    private const double TimeConstantSeconds = 0.07;
    private const double MaxFrameSeconds = 0.05;   // a long stall shouldn't look like a jump
    private const double SnapDistance = 0.5;       // DIPs

    public bool Active { get; private set; }
    public (double X, double Y) Target { get; private set; }

    public void Start((double X, double Y) target)
    {
        Target = target;
        Active = true;
    }

    public void Stop() => Active = false;

    /// <summary>The next position. Stops itself on arrival.</summary>
    public (double X, double Y) Step((double X, double Y) current, double seconds)
    {
        var share = 1 - Math.Exp(-Math.Min(seconds, MaxFrameSeconds) / TimeConstantSeconds);
        var x = current.X + (Target.X - current.X) * share;
        var y = current.Y + (Target.Y - current.Y) * share;
        if (Math.Abs(Target.X - x) < SnapDistance && Math.Abs(Target.Y - y) < SnapDistance) {
            Active = false;
            return Target;
        }
        return (x, y);
    }
}
