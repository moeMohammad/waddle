using System.Runtime.InteropServices;
using System.Runtime.InteropServices.Marshalling;

namespace Waddle.Engine;

internal enum Status
{
    Ok = 0,
    Error = 1,
    BadArgument = 2,
}

/// <summary>Matches wdl_rect in waddle_core.h.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct PageBounds(float X0, float Y0, float X1, float Y1)
{
    public double Width => X1 - X0;
    public double Height => Y1 - Y0;
}

/// <summary>Matches wdl_render_request in waddle_core.h.</summary>
[StructLayout(LayoutKind.Sequential)]
internal struct NativeRenderRequest
{
    public PageBounds Bounds;
    public double Scale;
    public int Rotation;
    public int Dark;
    public int TileX;
    public int TileY;
    public int TileWidth;
    public int TileHeight;
}

/// <summary>Holds the document open. A running call keeps it alive even if it is disposed meanwhile.</summary>
internal sealed class DocumentHandle : SafeHandle
{
    public DocumentHandle() : base(IntPtr.Zero, ownsHandle: true) { }

    public override bool IsInvalid => handle == IntPtr.Zero;

    protected override bool ReleaseHandle()
    {
        NativeMethods.wdl_close(handle);
        return true;
    }
}

internal static partial class NativeMethods
{
    private const string Library = "waddle_core";

    [LibraryImport(Library)]
    [return: MarshalUsing(typeof(NativeUtf8Unowned))]
    public static partial string wdl_last_error();

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_open(string path, out DocumentHandle document);

    [LibraryImport(Library)]
    public static partial void wdl_close(IntPtr document);

    [LibraryImport(Library)]
    public static partial Status wdl_needs_password(DocumentHandle document, out int needs);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_authenticate(DocumentHandle document, string password, out int ok);

    [LibraryImport(Library)]
    public static partial Status wdl_page_count(DocumentHandle document, out int count);

    [LibraryImport(Library)]
    public static partial Status wdl_page_bounds(DocumentHandle document, int page, out PageBounds bounds);

    [LibraryImport(Library)]
    public static unsafe partial Status wdl_title(DocumentHandle document, byte* buffer, int capacity, out int length);

    [LibraryImport(Library)]
    public static partial Status wdl_is_pdf(DocumentHandle document, out int isPdf);

    [LibraryImport(Library)]
    public static partial Status wdl_page_pixel_size(in PageBounds bounds, double scale, int rotation, out int width, out int height);

    [LibraryImport(Library)]
    public static unsafe partial Status wdl_render(DocumentHandle document, int page, in NativeRenderRequest request,
                                                   byte* pixels, int width, int height, int stride);

    public static void Check(Status status)
    {
        switch (status) {
        case Status.Ok:
            return;
        case Status.BadArgument:
            throw new ArgumentException("Bad argument to waddle_core");
        default:
            throw new EngineException(wdl_last_error());
        }
    }
}

/// <summary>Reads a UTF-8 string that the native side still owns, so nothing is freed.</summary>
[CustomMarshaller(typeof(string), MarshalMode.ManagedToUnmanagedOut, typeof(NativeUtf8Unowned))]
internal static class NativeUtf8Unowned
{
    public static unsafe string ConvertToManaged(byte* value) => Marshal.PtrToStringUTF8((IntPtr)value) ?? "";
}

public sealed class EngineException(string message) : Exception(message);
