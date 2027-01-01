using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace Waddle.Engine;

/// <summary>Matches wdl_glyph in waddle_core.h: one character as it is drawn, and its baseline.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct PageGlyph(int CodePoint, PagePoint Start, PagePoint End);

internal sealed class TextBoxHandle() : SafeHandleZeroOrMinusOneIsInvalid(ownsHandle: true)
{
    protected override bool ReleaseHandle()
    {
        NativeMethods.wdl_text_box_close(handle);
        return true;
    }
}

/// <summary>
/// An open text box, drawn by MuPDF as it will be on the page, so that the text looks the same while it is
/// typed. It doesn't change the document. Use it from one thread.
/// </summary>
public sealed unsafe class TextBoxPreview : IDisposable
{
    private readonly TextBoxHandle _handle;

    internal TextBoxPreview(TextBoxHandle handle, int rotation, double padding)
    {
        _handle = handle;
        Rotation = rotation;
        Padding = padding;
    }

    /// <summary>How far the text is turned on the page, in degrees counterclockwise.</summary>
    public int Rotation { get; }

    /// <summary>The text runs up or down the page, so lines are as long as the box is high.</summary>
    public bool IsSideways => Rotation is 90 or 270;

    /// <summary>Between the box and its text, in points. Boxes from other programs can have a border.</summary>
    public double Padding { get; }

    /// <returns>The characters in the order they are drawn, with the markers of lists.</returns>
    public PageGlyph[] Update(PageBounds rect, RichText text, TextStyle style)
    {
        using var native = new NativeBoxText(text, style);
        NativeMethods.Check(NativeMethods.wdl_text_box_set(_handle, rect, native.Value));
        NativeMethods.Check(NativeMethods.wdl_text_box_glyphs(_handle, null, 0, out var count));
        var glyphs = new PageGlyph[count];
        fixed (PageGlyph* p = glyphs) NativeMethods.Check(NativeMethods.wdl_text_box_glyphs(_handle, p, glyphs.Length, out count));
        return glyphs[..count];
    }

    /// <summary>The part of the page in the request's tile, in premultiplied BGRA. It's see-through where the box is empty.</summary>
    public RenderedImage Render(RenderRequest request)
    {
        var (width, height) = (request.Tile.Width, request.Tile.Height);
        var pixels = new byte[PdfDocument.ImageBytes(width, height)];
        fixed (byte* p = pixels)
            NativeMethods.Check(NativeMethods.wdl_text_box_render(_handle, NativeRenderRequest.From(request), p, width, height, width * 4));
        return new RenderedImage(pixels, width, height);
    }

    public void Dispose() => _handle.Dispose();
}
