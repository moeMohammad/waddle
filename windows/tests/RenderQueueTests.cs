using Waddle.Engine;

namespace Waddle.Tests;

public class RenderQueueTests : IDisposable
{
    private static readonly TimeSpan s_timeout = TimeSpan.FromSeconds(30);

    private readonly TempFolder _folder = new();

    public void Dispose() => _folder.Dispose();

    private PdfDocument Open() => PdfDocument.Open(_folder.Write($"{Guid.NewGuid()}.pdf", TestPdf.Create([(400, 300)])));

    private static RenderRequest Request(PdfDocument document, int page = 0) =>
        new(document.Uid, page, new PageBounds(0, 0, 400, 300), 1, 0, false);

    /// <summary>Keeps a worker busy until the returned event is set.</summary>
    private static (ManualResetEventSlim Release, Task Started) HoldWorker(RenderQueue queue, PdfDocument document)
    {
        var release = new ManualResetEventSlim();
        var started = new TaskCompletionSource();
        queue.Enqueue(document, Request(document), RenderPriority.Visible, new RenderGeneration(), _ => {
            started.SetResult();
            release.Wait();
        }, () => { });
        return (release, started.Task);
    }

    [Fact]
    public async Task RendersOnAWorker()
    {
        using var document = Open();
        var done = new TaskCompletionSource<(RenderedImage? Image, int Thread)>();

        new RenderQueue(1).Enqueue(document, Request(document), RenderPriority.Visible, new RenderGeneration(),
                                   image => done.SetResult((image, Environment.CurrentManagedThreadId)),
                                   () => done.SetException(new Exception("skipped")));

        var result = await done.Task.WaitAsync(s_timeout);
        Assert.NotNull(result.Image);
        Assert.NotEqual(Environment.CurrentManagedThreadId, result.Thread);
    }

    [Fact]
    public async Task StaleJobIsSkipped()
    {
        using var document = Open();
        var generation = new RenderGeneration();
        var skipped = new TaskCompletionSource();
        var queue = new RenderQueue(1);

        // Hold the only worker, so the second job is still queued when the generation moves on.
        var (release, started) = HoldWorker(queue, document);
        await started.WaitAsync(s_timeout);
        queue.Enqueue(document, Request(document), RenderPriority.Visible, generation,
                      _ => skipped.SetException(new Exception("rendered")), skipped.SetResult);
        generation.Advance();
        release.Set();

        await skipped.Task.WaitAsync(s_timeout);
    }

    [Fact]
    public async Task FailedRenderReportsNoImageAndTheWorkerSurvives()
    {
        using var document = Open();
        var queue = new RenderQueue(1);
        var failed = new TaskCompletionSource<RenderedImage?>();
        var next = new TaskCompletionSource<RenderedImage?>();

        queue.Enqueue(document, Request(document, page: 99), RenderPriority.Visible, new RenderGeneration(),
                      failed.SetResult, () => { });
        Assert.Null(await failed.Task.WaitAsync(s_timeout));

        queue.Enqueue(document, Request(document), RenderPriority.Visible, new RenderGeneration(),
                      next.SetResult, () => { });
        Assert.NotNull(await next.Task.WaitAsync(s_timeout));
    }

    [Fact]
    public async Task ClosedDocumentReportsNoImage()
    {
        var document = Open();
        var done = new TaskCompletionSource<RenderedImage?>();
        var request = Request(document);
        document.Dispose();

        new RenderQueue(1).Enqueue(document, request, RenderPriority.Visible, new RenderGeneration(),
                                   done.SetResult, () => { });

        Assert.Null(await done.Task.WaitAsync(s_timeout));
    }

    [Fact]
    public async Task VisiblePagesRunBeforeNearbyOnes()
    {
        using var document = Open();
        var queue = new RenderQueue(1);
        var order = new List<string>();
        var finished = new TaskCompletionSource();

        var (release, started) = HoldWorker(queue, document);
        await started.WaitAsync(s_timeout);
        // The nearby one is newer, so only its priority puts it last.
        queue.Enqueue(document, Request(document), RenderPriority.Visible, new RenderGeneration(), _ => order.Add("visible"), () => { });
        queue.Enqueue(document, Request(document), RenderPriority.Nearby, new RenderGeneration(), _ => {
            order.Add("nearby");
            finished.SetResult();
        }, () => { });
        release.Set();

        await finished.Task.WaitAsync(s_timeout);
        Assert.Equal(["visible", "nearby"], order);
    }

    [Fact]
    public void GenerationCounts()
    {
        var generation = new RenderGeneration();
        var before = generation.Value;
        generation.Advance();
        Assert.Equal(before + 1, generation.Value);
    }
}

public class LruCacheTests
{
    [Fact]
    public void EvictsTheLeastRecentlyUsed()
    {
        var evicted = new List<string>();
        var cache = new LruCache<int, string>(30, evicted.Add);

        cache.Add(1, "one", 10);
        cache.Add(2, "two", 10);
        cache.Add(3, "three", 10);
        Assert.True(cache.TryGet(1, out _));   // now 2 is the oldest
        cache.Add(4, "four", 10);

        Assert.Equal(["two"], evicted);
        Assert.False(cache.TryGet(2, out _));
        Assert.Equal(30, cache.TotalCost);
    }

    [Fact]
    public void ReplacingAKeyReleasesTheOldValue()
    {
        var evicted = new List<string>();
        var cache = new LruCache<int, string>(100, evicted.Add);

        cache.Add(1, "old", 10);
        cache.Add(1, "new", 20);

        Assert.Equal(["old"], evicted);
        Assert.Equal(1, cache.Count);
        Assert.Equal(20, cache.TotalCost);
    }

    [Fact]
    public void KeepsOneEntryThatIsOverTheLimit()
    {
        var cache = new LruCache<int, string>(10, null);
        cache.Add(1, "big", 100);
        Assert.True(cache.TryGet(1, out var value));
        Assert.Equal("big", value);
    }

    [Fact]
    public void RemoveWhereReleasesOnlyTheMatches()
    {
        var evicted = new List<string>();
        var cache = new LruCache<(int Document, int Page), string>(100, evicted.Add);
        cache.Add((1, 0), "one", 10);
        cache.Add((2, 0), "two", 20);
        cache.Add((1, 1), "one again", 30);

        cache.RemoveWhere(key => key.Document == 1);

        Assert.Equal(["one", "one again"], evicted.Order());
        Assert.False(cache.TryGet((1, 0), out _));
        Assert.True(cache.TryGet((2, 0), out _));
        Assert.Equal(20, cache.TotalCost);
    }

    [Fact]
    public void ClearReleasesEverything()
    {
        var evicted = new List<string>();
        var cache = new LruCache<int, string>(100, evicted.Add);
        cache.Add(1, "one", 10);
        cache.Add(2, "two", 10);

        cache.Clear();

        Assert.Equal(2, evicted.Count);
        Assert.Equal(0, cache.TotalCost);
    }
}
