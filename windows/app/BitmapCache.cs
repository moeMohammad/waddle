using Microsoft.Graphics.Canvas;
using Waddle.Engine;
using Windows.Graphics.DirectX;

namespace Waddle;

/// <summary>A GPU bitmap that can sit in both caches, and is freed when it has left both.</summary>
internal sealed class SharedBitmap(CanvasBitmap bitmap)
{
    private int _references = 1;

    public CanvasBitmap Bitmap { get; } = bitmap;
    public long Bytes { get; } = PdfDocument.ImageBytes((int)bitmap.SizeInPixels.Width, (int)bitmap.SizeInPixels.Height);

    public SharedBitmap Retain()
    {
        ++_references;
        return this;
    }

    public void Release()
    {
        if (--_references == 0) Bitmap.Dispose();
    }
}

/// <summary>
/// The images shared by every tab. <c>Sharp</c> holds exact renders. <c>Fallback</c> holds the last
/// image of each page at any scale, which is drawn scaled while the sharp one renders. It ignores the
/// page version on purpose, so an edited page shows its old image instead of flashing white.
/// UI thread only, because the LRU caches aren't thread-safe.
/// </summary>
internal static class BitmapCache
{
    public const long SharpBytes = 300L << 20;
    private const long FallbackBytes = 128L << 20;

    private static readonly LruCache<RenderRequest, SharedBitmap> s_sharp = new(SharpBytes, bitmap => bitmap.Release());
    private static readonly LruCache<(long, int, int, bool), SharedBitmap> s_fallback = new(FallbackBytes, bitmap => bitmap.Release());

    private static (long, int, int, bool) FallbackKey(RenderRequest r) => (r.DocumentUid, r.Page, r.Rotation, r.Dark);

    public static void Add(RenderRequest request, RenderedImage image, ICanvasResourceCreator canvas, float dpi)
    {
        var shared = new SharedBitmap(CanvasBitmap.CreateFromBytes(canvas, image.Pixels, image.Width, image.Height,
                                                                   DirectXPixelFormat.B8G8R8A8UIntNormalized, dpi,
                                                                   CanvasAlphaMode.Premultiplied));
        s_sharp.Add(request, shared, shared.Bytes);
        if (request.Tile.IsEmpty) s_fallback.Add(FallbackKey(request), shared.Retain(), shared.Bytes);
    }

    public static void Remove(RenderRequest request) => s_sharp.Remove(request);

    public static CanvasBitmap? Sharp(RenderRequest request) =>
        s_sharp.TryGet(request, out var shared) ? shared.Bitmap : null;

    public static CanvasBitmap? Fallback(RenderRequest request) =>
        s_fallback.TryGet(FallbackKey(request), out var shared) ? shared.Bitmap : null;

    /// <summary>Frees a closed document's images. Ids are never reused, so nothing could use them again.</summary>
    public static void Forget(long documentUid)
    {
        s_sharp.RemoveWhere(request => request.DocumentUid == documentUid);
        s_fallback.RemoveWhere(key => key.Item1 == documentUid);
    }

    /// <summary>Every bitmap belongs to the GPU device, so a lost device takes them all with it.</summary>
    public static void Clear()
    {
        s_sharp.Clear();
        s_fallback.Clear();
    }
}
