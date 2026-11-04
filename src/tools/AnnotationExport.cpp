#include "AnnotationExport.h"

QString annotKindName(int type)
{
    switch (type) {
    case PDF_ANNOT_HIGHLIGHT: return QStringLiteral("Highlight");
    case PDF_ANNOT_UNDERLINE: return QStringLiteral("Underline");
    case PDF_ANNOT_STRIKE_OUT: return QStringLiteral("Strike-out");
    case PDF_ANNOT_SQUIGGLY: return QStringLiteral("Squiggly");
    case PDF_ANNOT_TEXT: return QStringLiteral("Note");
    case PDF_ANNOT_FREE_TEXT: return QStringLiteral("Text box");
    case PDF_ANNOT_INK: return QStringLiteral("Drawing");
    default: return QStringLiteral("Annotation");
    }
}

// The same format as the Mac app: one section per page.
QString annotationsMarkdown(const QString& title, const QVector<ListedAnnot>& items)
{
    QString out = QStringLiteral("# Annotations: %1\n").arg(title);
    int lastPage = -1;
    for (const ListedAnnot& item : items) {
        if (item.page != lastPage) {
            lastPage = item.page;
            out += QStringLiteral("\n## Page %1\n\n").arg(item.pageName);
        }
        const QString kind = annotKindName(item.info.type);
        const QString quoted = item.info.quoted.simplified();
        const QString note = item.info.contents.simplified();
        if (quoted.isEmpty() && note.isEmpty()) {
            out += QStringLiteral("- **%1**\n").arg(kind);   // a drawing has no text
        } else if (quoted.isEmpty()) {
            out += QStringLiteral("- **%1:** %2\n").arg(kind, note);
        } else {
            out += QStringLiteral("- **%1:** \"%2\"\n").arg(kind, quoted);
            if (!note.isEmpty()) out += QStringLiteral("  - Note: %1\n").arg(note);
        }
    }
    return out;
}
