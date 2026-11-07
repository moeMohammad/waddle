namespace Waddle.Engine;

public enum RenderPriority
{
    Visible = 0,    // lower numbers run first
    Nearby = 1,
}

/// <summary>Counts how many times a view has changed in a way that makes queued renders useless.</summary>
public sealed class RenderGeneration
{
    private int _value;

    public int Value => Volatile.Read(ref _value);

    public void Advance() => Interlocked.Increment(ref _value);
}

/// <summary>
/// Renders on a few long-lived threads. Each thread keeps its own MuPDF context for its whole life,
/// which is why this doesn't use the thread pool. <paramref name="done"/> runs on a worker with a null
/// image if the render failed, and never runs if the render was skipped as stale.
/// </summary>
public sealed class RenderQueue
{
    public static RenderQueue Shared { get; } = new(Math.Max(2, Environment.ProcessorCount - 1));

    private readonly record struct Job(PdfDocument Document, RenderRequest Request, RenderGeneration Generation,
                                       int RequestedGeneration, Action<RenderedImage?> Done, Action Skipped);

    private readonly PriorityQueue<Job, (RenderPriority, long)> _jobs = new();
    private readonly Lock _lock = new();
    private readonly SemaphoreSlim _available = new(0);
    private long _sequence;

    public RenderQueue(int workers)
    {
        for (var i = 0; i < workers; ++i)
            new Thread(Work) { IsBackground = true, Name = $"Waddle render {i}" }.Start();
    }

    /// <param name="skipped">Runs on a worker when the job is dropped as stale.</param>
    public void Enqueue(PdfDocument document, RenderRequest request, RenderPriority priority,
                        RenderGeneration generation, Action<RenderedImage?> done, Action skipped)
    {
        lock (_lock) {
            // The newest request first, because it matches where the user is now.
            _jobs.Enqueue(new Job(document, request, generation, generation.Value, done, skipped), (priority, -_sequence++));
        }
        _available.Release();
    }

    private void Work()
    {
        while (true) {
            _available.Wait();
            Job job;
            lock (_lock) job = _jobs.Dequeue();

            if (job.Generation.Value != job.RequestedGeneration) {
                job.Skipped();
                continue;
            }

            RenderedImage? image = null;
            try {
                image = job.Document.Render(job.Request);
            } catch (Exception e) when (e is EngineException or ObjectDisposedException or OutOfMemoryException) {
                // A bad page or a closed tab must not stop the worker. The page stays blank.
            }
            job.Done(image);
        }
    }
}
