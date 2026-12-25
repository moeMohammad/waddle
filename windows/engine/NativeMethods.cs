using System.Runtime.InteropServices;
using System.Runtime.InteropServices.Marshalling;

namespace Waddle.Engine;

internal enum Status
{
    Ok = 0,
    Error = 1,
    BadArgument = 2,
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

/// <summary>Matches wdl_char in waddle_core.h.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct PageChar(int CodePoint, int Line, Quad Quad);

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

internal static unsafe partial class NativeMethods
{
    private const string Library = "waddle_core";

    [LibraryImport(Library)]
    [return: MarshalUsing(typeof(NativeUtf8Unowned))]
    public static partial string wdl_last_error();

    [LibraryImport(Library)]
    public static partial void wdl_free(byte* memory);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_open(string path, out DocumentHandle document);

    [LibraryImport(Library)]
    public static partial void wdl_close(IntPtr document);

    [LibraryImport(Library)]
    public static partial Status wdl_needs_password(DocumentHandle document, out int needs);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_authenticate(DocumentHandle document, string password, out int ok);

    [LibraryImport(Library)]
    public static partial Status wdl_finish_open(DocumentHandle document);

    [LibraryImport(Library)]
    public static partial Status wdl_page_count(DocumentHandle document, out int count);

    [LibraryImport(Library)]
    public static partial Status wdl_page_bounds(DocumentHandle document, int page, out PageBounds bounds);

    [LibraryImport(Library)]
    public static partial Status wdl_page_label(DocumentHandle document, int page, out byte* label);

    [LibraryImport(Library)]
    public static partial Status wdl_title(DocumentHandle document, out byte* title);

    [LibraryImport(Library)]
    public static partial Status wdl_is_pdf(DocumentHandle document, out int isPdf);

    [LibraryImport(Library)]
    public static partial Status wdl_page_pixel_size(in PageBounds bounds, double scale, int rotation, out int width, out int height);

    [LibraryImport(Library)]
    public static partial Status wdl_render(DocumentHandle document, int page, in NativeRenderRequest request,
                                            byte* pixels, int width, int height, int stride);

    [LibraryImport(Library)]
    public static partial Status wdl_highlight_selection(DocumentHandle document, int page, PagePoint a, PagePoint b,
                                                         Quad* quads, int capacity, out int count);

    [LibraryImport(Library)]
    public static partial Status wdl_copy_selection(DocumentHandle document, int page, PagePoint a, PagePoint b, out byte* text);

    [LibraryImport(Library)]
    public static partial Status wdl_snap_selection(DocumentHandle document, int page, ref PagePoint a, ref PagePoint b, int mode);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_search(DocumentHandle document, int page, string needle, Quad* quads, int* starts,
                                            int capacity, out int count);

    [LibraryImport(Library)]
    public static partial Status wdl_page_chars(DocumentHandle document, int page, PageChar* chars, int capacity, out int count);

    [LibraryImport(Library)]
    public static partial Status wdl_links(DocumentHandle document, int page, out byte* json);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_resolve_link(DocumentHandle document, string uri, out int page, out float x, out float y);

    [LibraryImport(Library)]
    public static partial Status wdl_outline(DocumentHandle document, out byte* json);

    [LibraryImport(Library)]
    public static partial Status wdl_annotations(DocumentHandle document, int page, int withText, out byte* json);

    [LibraryImport(Library)]
    public static partial Status wdl_annotation_at(DocumentHandle document, int page, PagePoint point, float tolerance, out int index);

    [LibraryImport(Library)]
    public static partial Status wdl_add_markup(DocumentHandle document, int page, int kind, Quad* quads, int count, RgbColor color);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_add_note(DocumentHandle document, int page, PagePoint position, string text, RgbColor color);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_add_free_text(DocumentHandle document, int page, PageBounds rect, string text, float fontSize, RgbColor color);

    [LibraryImport(Library)]
    public static partial Status wdl_add_ink(DocumentHandle document, int page, int* strokeSizes, int strokeCount,
                                             PagePoint* points, int pointCount, float width, RgbColor color);

    [LibraryImport(Library)]
    public static partial Status wdl_delete_annotation(DocumentHandle document, int page, int index);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_set_annotation_contents(DocumentHandle document, int page, int index, string text);

    [LibraryImport(Library)]
    public static partial Status wdl_move_annotation(DocumentHandle document, int page, int index, float dx, float dy);

    [LibraryImport(Library)]
    public static partial Status wdl_set_annotation_color(DocumentHandle document, int page, int index, RgbColor color);

    [LibraryImport(Library)]
    public static partial Status wdl_set_annotation_line_width(DocumentHandle document, int page, int index, float width);

    [LibraryImport(Library)]
    public static partial Status wdl_set_annotation_font_size(DocumentHandle document, int page, int index, float size);

    [LibraryImport(Library)]
    public static partial Status wdl_can_undo(DocumentHandle document, out int can);

    [LibraryImport(Library)]
    public static partial Status wdl_can_redo(DocumentHandle document, out int can);

    [LibraryImport(Library)]
    public static partial Status wdl_undo(DocumentHandle document);

    [LibraryImport(Library)]
    public static partial Status wdl_redo(DocumentHandle document);

    [LibraryImport(Library)]
    public static partial Status wdl_has_signatures(DocumentHandle document, out int has);

    [LibraryImport(Library)]
    public static partial Status wdl_save_breaks_signatures(DocumentHandle document, out int breaks);

    [LibraryImport(Library)]
    public static partial Status wdl_changed_on_disk(DocumentHandle document, out int changed);

    [LibraryImport(Library)]
    public static partial Status wdl_save(DocumentHandle document);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_save_as(DocumentHandle document, string path);

    [LibraryImport(Library)]
    public static partial Status wdl_reload(DocumentHandle document);

    [LibraryImport(Library)]
    public static partial Status wdl_print_dialog(IntPtr ownerWindow, int pageCount, int currentPage, out PrintJobHandle job);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_print_open(string printer, string outputFile, int firstPage, int lastPage, out PrintJobHandle job);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_print_document(DocumentHandle document, PrintJobHandle job, string title, int pageCount);

    [LibraryImport(Library)]
    public static partial void wdl_print_close(IntPtr job);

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

    /// <summary>Takes a string the core allocated, and frees it.</summary>
    public static string TakeString(Status status, byte* text)
    {
        Check(status);
        try {
            return Marshal.PtrToStringUTF8((IntPtr)text) ?? "";
        } finally {
            wdl_free(text);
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
