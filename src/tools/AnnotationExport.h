#pragma once

#include "mupdf/Document.h"

#include <QString>
#include <QVector>

// One annotation with the page it is on, as listed in the sidebar and exported.
struct ListedAnnot {
    int page = 0;
    QString pageName;   // printed label
    AnnotInfo info;
};

QString annotKindName(int type);        // enum pdf_annot_type
QString annotationsMarkdown(const QString& title, const QVector<ListedAnnot>& items);
