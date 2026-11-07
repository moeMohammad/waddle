using System.Text;

namespace Waddle.Engine;

public sealed record ListedAnnotation(int Page, string PageLabel, AnnotationInfo Info);

/// <summary>
/// The Markdown export. The format must match byte for byte across apps: see "Markdown export"
/// in docs/shared-spec.md, and AnnotationExport.cpp in the Linux app.
/// </summary>
public static class AnnotationExport
{
    public static string ToMarkdown(string title, IEnumerable<ListedAnnotation> items)
    {
        var output = new StringBuilder($"# Annotations: {title}\n");
        var lastPage = -1;
        foreach (var item in items) {
            if (item.Page != lastPage) {
                lastPage = item.Page;
                output.Append($"\n## Page {item.PageLabel}\n\n");
            }
            var kind = AnnotationType.DisplayName(item.Info.Type);
            var quoted = Simplified(item.Info.Quoted);
            var note = Simplified(item.Info.Contents);
            if (quoted.Length == 0 && note.Length == 0) {
                output.Append($"- **{kind}**\n");   // a drawing has no text
            } else if (quoted.Length == 0) {
                output.Append($"- **{kind}:** {note}\n");
            } else {
                output.Append($"- **{kind}:** \"{quoted}\"\n");
                if (note.Length > 0) output.Append($"  - Note: {note}\n");
            }
        }
        return output.ToString();
    }

    /// <summary>Collapses runs of whitespace to single spaces.</summary>
    public static string Simplified(string text) =>
        string.Join(' ', text.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries));
}
