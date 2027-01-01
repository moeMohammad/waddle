using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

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

    public static NativeRenderRequest From(RenderRequest request) => new() {
        Bounds = request.Bounds,
        Scale = request.Scale,
        Rotation = request.Rotation,
        Dark = request.Dark ? 1 : 0,
        TileX = request.Tile.X,
        TileY = request.Tile.Y,
        TileWidth = request.Tile.Width,
        TileHeight = request.Tile.Height,
    };
}

/// <summary>Holds a wdl_box_text, and the strings it points to until it is disposed.</summary>
internal sealed unsafe class NativeBoxText : IDisposable
{
    [StructLayout(LayoutKind.Sequential)]
    public struct Data
    {
        public byte* Plain;
        public byte* Xhtml;
        public byte* Style;
        public byte* Font;
        public float Size;
        public RgbColor Color;
    }

    public Data Value;

    public NativeBoxText(RichText text, TextStyle style)
    {
        Value.Plain = Utf8(text.Plain);
        if (text.IsFormatted) {
            Value.Xhtml = Utf8(text.ToXhtml(style));
            Value.Style = Utf8(RichText.DefaultStyle(style));
        }
        Value.Font = Utf8(style.Font);
        Value.Size = (float)style.Size;
        Value.Color = RgbColor.Parse(style.Color);
    }

    private static byte* Utf8(string text) => (byte*)Marshal.StringToCoTaskMemUTF8(text);

    public void Dispose()
    {
        foreach (var text in new[] { (IntPtr)Value.Plain, (IntPtr)Value.Xhtml, (IntPtr)Value.Style, (IntPtr)Value.Font }) Marshal.FreeCoTaskMem(text);
        Value = default;
    }
}

/// <summary>Matches wdl_char in waddle_core.h.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct PageChar(int CodePoint, int Line, Quad Quad);

/// <summary>Holds the document open. A running call keeps it alive even if it is disposed meanwhile.</summary>
internal sealed class DocumentHandle() : SafeHandleZeroOrMinusOneIsInvalid(ownsHandle: true)
{
    protected override bool ReleaseHandle()
    {
        NativeMethods.wdl_close(handle);
        return true;
    }
}

internal static unsafe partial class NativeMethods
{
    private const string Library = "waddle_core";

    /// <summary>The core still owns this string, so it must not be freed.</summary>
    [LibraryImport(Library)]
    public static partial byte* wdl_last_error();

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
    public static partial Status wdl_is_pdf(DocumentHandle document, out int isPdf);

    [LibraryImport(Library)]
    public static partial Status wdl_page_pixel_size(in PageBounds bounds, double scale, int rotation, out int width, out int height);

    [LibraryImport(Library)]
    public static partial Status wdl_render(DocumentHandle document, int page, in NativeRenderRequest request,
                                            byte* pixels, int width, int height, int stride);

    [LibraryImport(Library)]
    public static partial Status wdl_highlight_selection(DocumentHandle document, int page, PagePoint* a, PagePoint* b,
                                                         Quad* quads, int capacity, out int count);

    [LibraryImport(Library)]
    public static partial Status wdl_copy_selection(DocumentHandle document, int page, PagePoint* a, PagePoint* b, out byte* text);

    [LibraryImport(Library)]
    public static partial Status wdl_page_text(DocumentHandle document, int page, Quad* quads, int capacity, out int count, out byte* text);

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
    public static partial Status wdl_add_markup(DocumentHandle document, int* pages, int* counts, int pageCount,
                                               int kind, Quad* quads, int count, RgbColor color, int replaceLast);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_add_note(DocumentHandle document, int page, PagePoint position, string text, RgbColor color);

    [LibraryImport(Library)]
    public static partial Status wdl_add_free_text(DocumentHandle document, int page, PageBounds rect, in NativeBoxText.Data text);

    [LibraryImport(Library)]
    public static partial Status wdl_edit_free_text(DocumentHandle document, int page, int index, PageBounds rect, NativeBoxText.Data* text);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_char_widths(string font, int bold, int italic, int* codepoints, int count, float* widths);

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    public static partial Status wdl_formatted_height(string xhtml, string style, float fontSize, float width, out float height);

    [LibraryImport(Library)]
    public static partial Status wdl_text_box_open(DocumentHandle document, int page, int index, out TextBoxHandle box, out int rotation, out float padding);

    [LibraryImport(Library)]
    public static partial void wdl_text_box_close(IntPtr box);

    [LibraryImport(Library)]
    public static partial Status wdl_text_box_set(TextBoxHandle box, PageBounds rect, in NativeBoxText.Data text);

    [LibraryImport(Library)]
    public static partial Status wdl_text_box_glyphs(TextBoxHandle box, PageGlyph* glyphs, int capacity, out int count);

    [LibraryImport(Library)]
    public static partial Status wdl_text_box_render(TextBoxHandle box, in NativeRenderRequest request,
                                                     byte* pixels, int width, int height, int stride);

    [LibraryImport(Library)]
    public static partial Status wdl_add_ink(DocumentHandle document, int page, PagePoint* points, int count, float width, RgbColor color);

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
    public static partial Status wdl_hide_annotation(DocumentHandle document, int page, int index);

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
    public static partial Status wdl_print_document(DocumentHandle document, PrintJobHandle job, string title, int pageCount, out int finished);

    [LibraryImport(Library)]
    public static partial void wdl_print_cancel(PrintJobHandle job);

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
            throw new EngineException(Marshal.PtrToStringUTF8((IntPtr)wdl_last_error()) ?? "");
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

public sealed class EngineException(string message) : Exception(message);
