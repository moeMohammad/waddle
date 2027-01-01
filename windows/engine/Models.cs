using System.Globalization;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Waddle.Engine;

/// <summary>A rectangle in PDF page space, in points. Matches wdl_rect in waddle_core.h.</summary>
[StructLayout(LayoutKind.Sequential)]
[JsonConverter(typeof(PageBoundsConverter))]
public readonly record struct PageBounds(float X0, float Y0, float X1, float Y1)
{
    public double Width => X1 - X0;
    public double Height => Y1 - Y0;

    public bool Contains(PagePoint p) => p.X >= X0 && p.X <= X1 && p.Y >= Y0 && p.Y <= Y1;

    public PageBounds Offset(float dx, float dy) => new(X0 + dx, Y0 + dy, X1 + dx, Y1 + dy);

    public static PageBounds Normalized(PagePoint a, PagePoint b) =>
        new(Math.Min(a.X, b.X), Math.Min(a.Y, b.Y), Math.Max(a.X, b.X), Math.Max(a.Y, b.Y));
}

/// <summary>Reads the core's [x0,y0,x1,y1] arrays.</summary>
internal sealed class PageBoundsConverter : JsonConverter<PageBounds>
{
    public override PageBounds Read(ref Utf8JsonReader reader, Type typeToConvert, JsonSerializerOptions options)
    {
        var v = JsonSerializer.Deserialize<float[]>(ref reader, options)!;
        return new PageBounds(v[0], v[1], v[2], v[3]);
    }

    public override void Write(Utf8JsonWriter writer, PageBounds value, JsonSerializerOptions options) =>
        JsonSerializer.Serialize(writer, new[] { value.X0, value.Y0, value.X1, value.Y1 }, options);
}

/// <summary>A point in PDF page space. Matches wdl_point in waddle_core.h.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct PagePoint(float X, float Y);

/// <summary>A quadrilateral in page space, as MuPDF reports text. Matches wdl_quad in waddle_core.h.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct Quad(PagePoint UpperLeft, PagePoint UpperRight, PagePoint LowerLeft, PagePoint LowerRight)
{
    public PageBounds Bounds => new(
        Math.Min(Math.Min(UpperLeft.X, UpperRight.X), Math.Min(LowerLeft.X, LowerRight.X)),
        Math.Min(Math.Min(UpperLeft.Y, UpperRight.Y), Math.Min(LowerLeft.Y, LowerRight.Y)),
        Math.Max(Math.Max(UpperLeft.X, UpperRight.X), Math.Max(LowerLeft.X, LowerRight.X)),
        Math.Max(Math.Max(UpperLeft.Y, UpperRight.Y), Math.Max(LowerLeft.Y, LowerRight.Y)));
}

/// <summary>Matches wdl_color in waddle_core.h.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct RgbColor(float R, float G, float B)
{
    /// <summary>Reads #RRGGBB. Anything else is black.</summary>
    public static RgbColor Parse(string hex)
    {
        if (hex.Length == 7 && hex[0] == '#' && int.TryParse(hex.AsSpan(1), NumberStyles.HexNumber, CultureInfo.InvariantCulture, out var value))
            return new RgbColor(((value >> 16) & 255) / 255f, ((value >> 8) & 255) / 255f, (value & 255) / 255f);
        return new RgbColor(0, 0, 0);
    }
}

public enum MarkupKind
{
    Highlight = 0,
    Underline = 1,
    StrikeOut = 2,
}

public enum SnapMode
{
    Words = 1,
    Lines = 2,
}

/// <summary>Values of MuPDF's enum pdf_annot_type that the app treats specially.</summary>
public static class AnnotationType
{
    public const int Text = 0;
    public const int FreeText = 2;
    public const int Highlight = 8;
    public const int Underline = 9;
    public const int Squiggly = 10;
    public const int StrikeOut = 11;
    public const int Ink = 15;

    /// <summary>Highlights and the like, which have quads on lines of text.</summary>
    public static bool IsMarkup(int type) => type is Highlight or Underline or Squiggly or StrikeOut;

    public static string DisplayName(int type) => type switch {
        Highlight => "Highlight",
        Underline => "Underline",
        StrikeOut => "Strike-out",
        Squiggly => "Squiggly",
        Text => "Note",
        FreeText => "Text box",
        Ink => "Drawing",
        _ => "Annotation",
    };
}

public sealed record LinkInfo(
    [property: JsonPropertyName("rect")] PageBounds Rect,
    [property: JsonPropertyName("uri")] string Uri);

public sealed record OutlineItem(
    [property: JsonPropertyName("title")] string Title,
    [property: JsonPropertyName("page")] int Page,
    [property: JsonPropertyName("x")] float? X,
    [property: JsonPropertyName("y")] float? Y,
    [property: JsonPropertyName("children")] OutlineItem[] Children);

public sealed record AnnotationInfo(
    [property: JsonPropertyName("index")] int Index,
    [property: JsonPropertyName("type")] int Type,
    [property: JsonPropertyName("rect")] PageBounds Rect,
    [property: JsonPropertyName("contents")] string Contents,
    [property: JsonPropertyName("movable")] bool Movable,
    [property: JsonPropertyName("color")] string Color,
    [property: JsonPropertyName("lineWidth")] float LineWidth,
    [property: JsonPropertyName("fontSize")] float FontSize,
    [property: JsonPropertyName("quoted")] string Quoted,
    // The rest is about text boxes.
    [property: JsonPropertyName("font")] string Font = "",
    [property: JsonPropertyName("box")] PageBounds Box = default,        // where the text goes; Rect also covers a callout line
    [property: JsonPropertyName("xhtml")] string Xhtml = "",             // /RC and /DS, if there is formatted text
    [property: JsonPropertyName("xhtmlStyle")] string XhtmlStyle = "")
{
    [JsonIgnore] public RichText BoxText => RichText.Read(Contents, Xhtml, XhtmlStyle);
    [JsonIgnore] public TextStyle BoxStyle => new(Font, FontSize > 0 ? FontSize : TextStyle.DefaultSize, Color);
}

public readonly record struct LinkTarget(int Page, float X, float Y);

public readonly record struct SearchOptions(bool MatchCase = false, bool WholeWord = false);
