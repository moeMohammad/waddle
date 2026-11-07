using Waddle.Engine;

namespace Waddle;

public enum ToolMode
{
    Hand,
    Select,
    Highlight,
    Underline,
    StrikeOut,
    Note,
    FreeText,
    Pen,
    Eraser,
}

internal static class ToolModes
{
    /// <summary>Tools that change the file, so non-PDF documents can't use them.</summary>
    public static bool NeedsPdf(this ToolMode tool) => tool is not (ToolMode.Hand or ToolMode.Select);

    public static bool HasColor(this ToolMode tool) => tool.NeedsPdf() && tool != ToolMode.Eraser;

    public static bool IsMarkup(this ToolMode tool) => tool is ToolMode.Highlight or ToolMode.Underline or ToolMode.StrikeOut;

    public static MarkupKind MarkupKind(this ToolMode tool) => tool switch {
        ToolMode.Underline => Engine.MarkupKind.Underline,
        ToolMode.StrikeOut => Engine.MarkupKind.StrikeOut,
        _ => Engine.MarkupKind.Highlight,
    };

    public static string Color(this ToolMode tool)
    {
        var tools = App.Settings.Tools;
        return tool switch {
            ToolMode.Highlight => tools.HighlightColor,
            ToolMode.Underline => tools.UnderlineColor,
            ToolMode.StrikeOut => tools.StrikeOutColor,
            ToolMode.Note => tools.NoteColor,
            ToolMode.FreeText => tools.TextColor,
            ToolMode.Pen => tools.PenColor,
            _ => "#000000",
        };
    }

    public static void SetColor(this ToolMode tool, string color)
    {
        var tools = App.Settings.Tools;
        switch (tool) {
        case ToolMode.Highlight: tools.HighlightColor = color; break;
        case ToolMode.Underline: tools.UnderlineColor = color; break;
        case ToolMode.StrikeOut: tools.StrikeOutColor = color; break;
        case ToolMode.Note: tools.NoteColor = color; break;
        case ToolMode.FreeText: tools.TextColor = color; break;
        case ToolMode.Pen: tools.PenColor = color; break;
        }
    }
}
