using System.Text.Json;

namespace Waddle.Engine;

/// <summary>
/// One open document. Every member may be called from any thread, and each one waits for the
/// document lock in the core, so call the slow ones from a worker.
/// </summary>
public sealed unsafe class PdfDocument : IDisposable
{
    private const int BytesPerPixel = 4;
    private const int MaxPageTextQuads = 4000;
    private const int FirstSelectionQuads = 128;
    private const int FirstSearchQuads = 512;   // grows for a page with more
    // The outline is the deepest: two levels for each of the core's kMaxOutlineDepth.
    private static readonly JsonSerializerOptions s_jsonOptions = new() { MaxDepth = 256 };
    private static long s_nextUid;

    private readonly DocumentHandle _handle;

    private PdfDocument(string path, DocumentHandle handle)
    {
        Path = path;
        _handle = handle;
    }

    public string Path { get; private set; }

    /// <summary>Never reused, so it is safe in cache keys after a tab closes.</summary>
    public long Uid { get; } = Interlocked.Increment(ref s_nextUid);

    /// <exception cref="EngineException">The file can't be opened.</exception>
    public static PdfDocument Open(string path)
    {
        var fullPath = System.IO.Path.GetFullPath(path);
        NativeMethods.Check(NativeMethods.wdl_open(fullPath, out var handle));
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

    /// <summary>Call once the document is unlocked. Turns on undo for PDFs.</summary>
    public void FinishOpen() => NativeMethods.Check(NativeMethods.wdl_finish_open(_handle));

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

    /// <summary>Page size in PDF points. The origin may be non-zero (CropBox).</summary>
    public PageBounds GetPageBounds(int page)
    {
        NativeMethods.Check(NativeMethods.wdl_page_bounds(_handle, page, out var bounds));
        return bounds;
    }

    /// <summary>The printed page number, such as "iv". Falls back to the position.</summary>
    public string GetPageLabel(int page)
    {
        var status = NativeMethods.wdl_page_label(_handle, page, out var label);
        return NativeMethods.TakeString(status, label);
    }

    public static (int Width, int Height) PagePixelSize(PageBounds bounds, double scale, int rotation)
    {
        NativeMethods.Check(NativeMethods.wdl_page_pixel_size(bounds, scale, rotation, out var width, out var height));
        return (width, height);
    }

    public static long ImageBytes(int width, int height) => (long)width * height * BytesPerPixel;

    /// <summary>Renders to opaque BGRA. Renders of one document run in parallel.</summary>
    public RenderedImage Render(RenderRequest request)
    {
        var (width, height) = request.OutputSize();
        var stride = width * BytesPerPixel;
        var pixels = new byte[ImageBytes(width, height)];
        fixed (byte* p = pixels)
            NativeMethods.Check(NativeMethods.wdl_render(_handle, request.Page, NativeRenderRequest.From(request), p, width, height, stride));
        return new RenderedImage(pixels, width, height);
    }

    // ---- Text ----------------------------------------------------------------------------

    /// <summary>A missing endpoint means the start or end of this page.</summary>
    public Quad[] HighlightSelection(int page, PagePoint? a, PagePoint? b)
    {
        var (start, end) = (a.GetValueOrDefault(), b.GetValueOrDefault());
        var quads = new Quad[FirstSelectionQuads];
        while (true) {
            int count;
            fixed (Quad* p = quads)
                NativeMethods.Check(NativeMethods.wdl_highlight_selection(_handle, page, a.HasValue ? &start : null,
                    b.HasValue ? &end : null, p, quads.Length, out count));
            if (count <= quads.Length) return quads[..count];
            quads = new Quad[count];
        }
    }

    public string CopySelection(int page, PagePoint? a, PagePoint? b)
    {
        var (start, end) = (a.GetValueOrDefault(), b.GetValueOrDefault());
        var status = NativeMethods.wdl_copy_selection(_handle, page, a.HasValue ? &start : null, b.HasValue ? &end : null, out var text);
        return NativeMethods.TakeString(status, text);
    }

    /// <summary>All of the page's text in reading order, and one quad per line.</summary>
    public (string Text, Quad[] Quads) GetPageText(int page)
    {
        var quads = new Quad[MaxPageTextQuads];
        int count;
        byte* text;
        Status status;
        fixed (Quad* p = quads) status = NativeMethods.wdl_page_text(_handle, page, p, quads.Length, out count, out text);
        return (NativeMethods.TakeString(status, text), quads[..count]);
    }

    public (PagePoint A, PagePoint B) SnapSelection(int page, PagePoint a, PagePoint b, SnapMode mode)
    {
        NativeMethods.Check(NativeMethods.wdl_snap_selection(_handle, page, ref a, ref b, (int)mode));
        return (a, b);
    }

    /// <summary>Every match on the page. A match can span lines, so each one is a list of quads.</summary>
    public List<Quad[]> Search(int page, string needle, SearchOptions options = default)
    {
        if (options.MatchCase || options.WholeWord) return TextSearch.FindExact(GetPageChars(page), needle, options);

        Quad[] quads;
        int[] starts;
        int count;
        var capacity = FirstSearchQuads;
        do {
            quads = new Quad[capacity];
            starts = new int[capacity];
            fixed (Quad* q = quads)
            fixed (int* s = starts)
                NativeMethods.Check(NativeMethods.wdl_search(_handle, page, needle, q, s, capacity, out count));
            capacity *= 4;
        } while (count == quads.Length);   // full, so there may be more

        var matches = new List<Quad[]>();
        var current = new List<Quad>();
        for (var i = 0; i < count; ++i) {
            if (starts[i] != 0 && current.Count > 0) {
                matches.Add([.. current]);
                current.Clear();
            }
            current.Add(quads[i]);
        }
        if (current.Count > 0) matches.Add([.. current]);
        return matches;
    }

    public PageChar[] GetPageChars(int page)
    {
        NativeMethods.Check(NativeMethods.wdl_page_chars(_handle, page, null, 0, out var count));
        var chars = new PageChar[count];
        fixed (PageChar* p = chars)
            NativeMethods.Check(NativeMethods.wdl_page_chars(_handle, page, p, chars.Length, out count));
        return chars[..count];
    }

    // ---- Navigation ----------------------------------------------------------------------

    public LinkInfo[] GetLinks(int page)
    {
        var status = NativeMethods.wdl_links(_handle, page, out var json);
        return Parse<LinkInfo[]>(NativeMethods.TakeString(status, json));
    }

    /// <summary>Null when the link goes outside the document.</summary>
    public LinkTarget? ResolveLink(string uri)
    {
        if (HasScheme(uri)) return null;   // MuPDF would take the page of another file for one of this document
        NativeMethods.Check(NativeMethods.wdl_resolve_link(_handle, uri, out var page, out var x, out var y));
        return page < 0 ? null : new LinkTarget(page, x, y);
    }

    public OutlineItem[] GetOutline()
    {
        var status = NativeMethods.wdl_outline(_handle, out var json);
        return Parse<OutlineItem[]>(NativeMethods.TakeString(status, json));
    }

    private static bool HasScheme(string uri) => uri.IndexOf(':') is > 0 and var colon && Uri.CheckSchemeName(uri[..colon]);

    /// <summary>The file that a link opens, or null if it isn't a file link. Relative paths start at this document's folder.</summary>
    public string? LinkedFile(string uri)
    {
        if (Uri.TryCreate(uri, UriKind.Absolute, out var parsed)) return parsed.IsFile ? parsed.LocalPath : null;
        if (!uri.StartsWith("file:", StringComparison.OrdinalIgnoreCase)) return null;
        var path = Uri.UnescapeDataString(uri["file:".Length..].Split('#')[0]);
        return System.IO.Path.GetFullPath(path, System.IO.Path.GetDirectoryName(Path)!);
    }

    /// <summary>http, https and mailto open directly. Anything else needs the user's confirmation.</summary>
    public static bool IsSafeExternalLink(string uri) =>
        Uri.TryCreate(uri, UriKind.Absolute, out var parsed) && parsed.Scheme is "http" or "https" or "mailto";

    // ---- Annotations ---------------------------------------------------------------------

    /// <param name="withText">Also fills <see cref="AnnotationInfo.Quoted"/>, which needs the page's text.</param>
    public AnnotationInfo[] GetAnnotations(int page, bool withText = false)
    {
        var status = NativeMethods.wdl_annotations(_handle, page, withText ? 1 : 0, out var json);
        return Parse<AnnotationInfo[]>(NativeMethods.TakeString(status, json));
    }

    /// <summary>The topmost annotation at the point, or -1.</summary>
    public int AnnotationAt(int page, PagePoint point, float tolerance)
    {
        NativeMethods.Check(NativeMethods.wdl_annotation_at(_handle, page, point, tolerance, out var index));
        return index;
    }

    /// <param name="replaceLast">Also deletes the annotation that was added to the page last, in the same undo step.</param>
    public void AddMarkup(int page, MarkupKind kind, Quad[] quads, RgbColor color, bool replaceLast = false)
    {
        var count = quads.Length;
        fixed (Quad* q = quads)
            NativeMethods.Check(NativeMethods.wdl_add_markup(_handle, &page, &count, 1, (int)kind, q, count, color, replaceLast ? 1 : 0));
    }

    /// <summary>One annotation per page, all in one undo step.</summary>
    public void AddMarkup(IReadOnlyDictionary<int, Quad[]> parts, MarkupKind kind, RgbColor color, bool replaceLast = false)
    {
        if (parts.Count == 1) {
            var (page, lines) = parts.Single();
            AddMarkup(page, kind, lines, color, replaceLast);
            return;
        }
        var pages = new int[parts.Count];
        var counts = new int[parts.Count];
        var quads = new Quad[parts.Values.Sum(lines => lines.Length)];
        int i = 0, offset = 0;
        foreach (var (page, lines) in parts) {
            pages[i] = page;
            counts[i++] = lines.Length;
            lines.CopyTo(quads, offset);
            offset += lines.Length;
        }
        fixed (int* p = pages, c = counts)
        fixed (Quad* q = quads)
            NativeMethods.Check(NativeMethods.wdl_add_markup(_handle, p, c, pages.Length, (int)kind, q, quads.Length, color, replaceLast ? 1 : 0));
    }

    // WinUI text boxes use \r for line breaks. The other apps read and write \n.
    private static string Stored(string text) => text.ReplaceLineEndings("\n");

    public void AddNote(int page, PagePoint position, string text, RgbColor color) =>
        NativeMethods.Check(NativeMethods.wdl_add_note(_handle, page, position, Stored(text), color));

    public void AddFreeText(int page, PageBounds rect, RichText text, TextStyle style)
    {
        using var native = new NativeBoxText(text, style);
        NativeMethods.Check(NativeMethods.wdl_add_free_text(_handle, page, rect, native.Value));
    }

    /// <summary>One undo step. Leaves alone what stays the same, such as formatting from another program that Waddle doesn't know.</summary>
    public void EditFreeText(int page, AnnotationInfo box, PageBounds rect, RichText text, TextStyle style)
    {
        if (text.Equals(box.BoxText) && style == box.BoxStyle) {
            NativeMethods.Check(NativeMethods.wdl_edit_free_text(_handle, page, box.Index, rect, null));
            return;
        }
        using var native = new NativeBoxText(text, style);
        fixed (NativeBoxText.Data* value = &native.Value)
            NativeMethods.Check(NativeMethods.wdl_edit_free_text(_handle, page, box.Index, rect, value));
    }

    /// <param name="index">An annotation whose border and such the box has, or -1 for a new one.</param>
    public TextBoxPreview OpenTextBox(int page, int index)
    {
        NativeMethods.Check(NativeMethods.wdl_text_box_open(_handle, page, index, out var box, out var rotation, out var padding));
        return new TextBoxPreview(box, rotation, padding);
    }

    internal static float CharWidth(string font, bool bold, bool italic, int codePoint)
    {
        float width;
        NativeMethods.Check(NativeMethods.wdl_char_widths(font, bold ? 1 : 0, italic ? 1 : 0, &codePoint, 1, &width));
        return width;
    }

    internal static double FormattedHeight(string xhtml, string style, double fontSize, double width)
    {
        NativeMethods.Check(NativeMethods.wdl_formatted_height(xhtml, style, (float)fontSize, (float)width, out var height));
        return height;
    }

    private AnnotationInfo? FindAnnotation(int page, int index) => Array.Find(GetAnnotations(page), item => item.Index == index);

    public void AddInk(int page, PagePoint[] stroke, float width, RgbColor color)
    {
        fixed (PagePoint* points = stroke)
            NativeMethods.Check(NativeMethods.wdl_add_ink(_handle, page, points, stroke.Length, width, color));
    }

    public void DeleteAnnotation(int page, int index) =>
        NativeMethods.Check(NativeMethods.wdl_delete_annotation(_handle, page, index));

    public void SetAnnotationContents(int page, int index, string text) =>
        NativeMethods.Check(NativeMethods.wdl_set_annotation_contents(_handle, page, index, Stored(text)));

    public void MoveAnnotation(int page, int index, float dx, float dy) =>
        NativeMethods.Check(NativeMethods.wdl_move_annotation(_handle, page, index, dx, dy));

    /// <param name="color">#RRGGBB</param>
    public void SetAnnotationColor(int page, int index, string color)
    {
        if (FindAnnotation(page, index) is { Type: AnnotationType.FreeText } box)
            EditFreeText(page, box, box.Box, box.BoxText, box.BoxStyle with { Color = color });
        else
            NativeMethods.Check(NativeMethods.wdl_set_annotation_color(_handle, page, index, RgbColor.Parse(color)));
    }

    public void SetAnnotationLineWidth(int page, int index, float width) =>
        NativeMethods.Check(NativeMethods.wdl_set_annotation_line_width(_handle, page, index, width));

    public void SetAnnotationFontSize(int page, int index, double size)
    {
        if (FindAnnotation(page, index) is { Type: AnnotationType.FreeText } box)
            EditFreeText(page, box, box.Box, box.BoxText, box.BoxStyle with { Size = size });
    }

    /// <summary>Leaves one annotation out of the rendered page, for example while an editor shows it instead.
    /// Lasts until the next edit of the page, undo or reload, or <see cref="ShowAnnotations"/>.</summary>
    public void HideAnnotation(int page, int index) => NativeMethods.Check(NativeMethods.wdl_hide_annotation(_handle, page, index));

    public void ShowAnnotations() => HideAnnotation(-1, -1);

    public bool CanUndo
    {
        get {
            NativeMethods.Check(NativeMethods.wdl_can_undo(_handle, out var can));
            return can != 0;
        }
    }

    public bool CanRedo
    {
        get {
            NativeMethods.Check(NativeMethods.wdl_can_redo(_handle, out var can));
            return can != 0;
        }
    }

    public void Undo() => NativeMethods.Check(NativeMethods.wdl_undo(_handle));

    public void Redo() => NativeMethods.Check(NativeMethods.wdl_redo(_handle));

    // ---- Saving --------------------------------------------------------------------------

    public bool HasSignatures
    {
        get {
            NativeMethods.Check(NativeMethods.wdl_has_signatures(_handle, out var has));
            return has != 0;
        }
    }

    /// <summary>True when <see cref="Save"/> would rewrite the whole file, invalidating signatures.</summary>
    public bool SaveBreaksSignatures
    {
        get {
            NativeMethods.Check(NativeMethods.wdl_save_breaks_signatures(_handle, out var breaks));
            return breaks != 0;
        }
    }

    /// <summary>
    /// True when another program has written the file since this document last read or saved it, so
    /// <see cref="Save"/> would replace that version. False if the file is gone.
    /// </summary>
    public bool ChangedOnDisk
    {
        get {
            NativeMethods.Check(NativeMethods.wdl_changed_on_disk(_handle, out var changed));
            return changed != 0;
        }
    }

    /// <summary>
    /// Undo history resets. If this throws, the open document is unchanged, and so is the file
    /// unless only reading it back failed.
    /// </summary>
    public void Save() => NativeMethods.Check(NativeMethods.wdl_save(_handle));

    public void SaveAs(string path)
    {
        var fullPath = System.IO.Path.GetFullPath(path);
        NativeMethods.Check(NativeMethods.wdl_save_as(_handle, fullPath));
        Path = fullPath;
    }

    /// <summary>Discards unsaved changes and reads the file again.</summary>
    public void Reload() => NativeMethods.Check(NativeMethods.wdl_reload(_handle));

    internal bool Print(PrintJobHandle job, string title, int pageCount)
    {
        NativeMethods.Check(NativeMethods.wdl_print_document(_handle, job, title, pageCount, out var finished));
        return finished != 0;
    }

    public void Dispose() => _handle.Dispose();

    private static T Parse<T>(string json) =>
        JsonSerializer.Deserialize<T>(json, s_jsonOptions) ?? throw new EngineException("The core returned bad JSON");
}

/// <summary>A part of a page image, in physical pixels. A zero width means the whole page.</summary>
public readonly record struct PixelRect(int X, int Y, int Width, int Height)
{
    public bool IsEmpty => Width <= 0 || Height <= 0;
}

/// <summary>
/// Also the cache key: two equal requests give the same pixels. <paramref name="Version"/> changes
/// whenever the page does, and must never repeat for a document, or old images get drawn.
/// </summary>
public readonly record struct RenderRequest(long DocumentUid, int Page, PageBounds Bounds, double Scale,
                                            int Rotation, bool Dark, PixelRect Tile = default, long Version = 0)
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
