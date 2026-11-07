namespace Waddle.Engine;

/// <summary>One open document. Every member may be called from any thread.</summary>
public sealed class PdfDocument : IDisposable
{
    private const int BytesPerPixel = 4;
    private static long s_nextUid;

    private readonly DocumentHandle _handle;

    private PdfDocument(string path, DocumentHandle handle)
    {
        Path = path;
        _handle = handle;
    }

    public string Path { get; }

    /// <summary>Never reused, so it is safe in cache keys after a tab closes.</summary>
    public long Uid { get; } = Interlocked.Increment(ref s_nextUid);

    /// <exception cref="EngineException">The file can't be opened.</exception>
    public static PdfDocument Open(string path)
    {
        var fullPath = System.IO.Path.GetFullPath(path);
        var status = NativeMethods.wdl_open(fullPath, out var handle);
        if (status != Status.Ok) {
            // Read the message first, because disposing the empty handle makes a native call.
            var message = NativeMethods.wdl_last_error();
            handle.Dispose();
            throw new EngineException(message.Length > 0 ? message : "Cannot open the file");
        }
        return new PdfDocument(fullPath, handle);
    }

    public bool NeedsPassword
    {
        get {
            NativeMethods.Check(NativeMethods.wdl_needs_password(_handle, out var needs));
            return needs != 0;
        }
    }

    public bool Authenticate(string password)
    {
        NativeMethods.Check(NativeMethods.wdl_authenticate(_handle, password, out var ok));
        return ok != 0;
    }

    public int PageCount
    {
        get {
            NativeMethods.Check(NativeMethods.wdl_page_count(_handle, out var count));
            return count;
        }
    }

    public bool IsPdf
    {
        get {
            NativeMethods.Check(NativeMethods.wdl_is_pdf(_handle, out var isPdf));
            return isPdf != 0;
        }
    }

    /// <summary>The document's own title, or an empty string if it has none.</summary>
    public unsafe string Title
    {
        get {
            NativeMethods.Check(NativeMethods.wdl_title(_handle, null, 0, out var length));
            var buffer = new byte[length];
            fixed (byte* p = buffer)
                NativeMethods.Check(NativeMethods.wdl_title(_handle, p, buffer.Length, out _));
            return System.Text.Encoding.UTF8.GetString(buffer, 0, length - 1).Trim();
        }
    }

    /// <summary>Page size in PDF points. The origin may be non-zero (CropBox).</summary>
    public PageBounds GetPageBounds(int page)
    {
        NativeMethods.Check(NativeMethods.wdl_page_bounds(_handle, page, out var bounds));
        return bounds;
    }

    public static (int Width, int Height) PagePixelSize(PageBounds bounds, double scale, int rotation)
    {
        NativeMethods.Check(NativeMethods.wdl_page_pixel_size(bounds, scale, rotation, out var width, out var height));
        return (width, height);
    }

    /// <summary>Renders to opaque BGRA. Renders of one document run in parallel.</summary>
    public unsafe RenderedImage Render(RenderRequest request)
    {
        var (width, height) = request.OutputSize();
        var stride = width * BytesPerPixel;
        var pixels = new byte[(long)stride * height];
        var native = new NativeRenderRequest {
            Bounds = request.Bounds,
            Scale = request.Scale,
            Rotation = request.Rotation,
            Dark = request.Dark ? 1 : 0,
            TileX = request.Tile.X,
            TileY = request.Tile.Y,
            TileWidth = request.Tile.Width,
            TileHeight = request.Tile.Height,
        };
        fixed (byte* p = pixels)
            NativeMethods.Check(NativeMethods.wdl_render(_handle, request.Page, native, p, width, height, stride));
        return new RenderedImage(pixels, width, height);
    }

    public void Dispose() => _handle.Dispose();
}

/// <summary>A part of a page image, in physical pixels. A zero width means the whole page.</summary>
public readonly record struct PixelRect(int X, int Y, int Width, int Height)
{
    public bool IsEmpty => Width <= 0 || Height <= 0;
}

/// <summary>Also the cache key: two equal requests give the same pixels.</summary>
public readonly record struct RenderRequest(long DocumentUid, int Page, PageBounds Bounds, double Scale,
                                            int Rotation, bool Dark, PixelRect Tile = default)
{
    public (int Width, int Height) OutputSize()
    {
        var (width, height) = PdfDocument.PagePixelSize(Bounds, Scale, Rotation);
        if (Tile.IsEmpty) return (width, height);
        return (Math.Min(Tile.X + Tile.Width, width) - Tile.X, Math.Min(Tile.Y + Tile.Height, height) - Tile.Y);
    }
}

/// <summary>Opaque BGRA pixels with no padding between rows.</summary>
public sealed record RenderedImage(byte[] Pixels, int Width, int Height);
