#pragma once

#include "print/DocumentPrinter.h"

#include <QDialog>
#include <QPrinter>

#include <memory>

class Document;
class QAction;
class QComboBox;
class QLabel;
class QPrintPreviewWidget;
class QSpinBox;

class PrintPreviewDialog : public QDialog {
    Q_OBJECT
public:
    PrintPreviewDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title,
                       QWidget* parent = nullptr);

    DocumentPrinter::Result printResult() const { return m_result; }
    QString errorString() const { return m_error; }
    QPrintPreviewWidget* previewWidget() const { return m_preview; }
    QPrinter* printer() { return &m_printer; }

private:
    void renderPreview(QPrinter* printer);
    void syncControls();
    void openPageSetup();
    void openPrintDialog();
    void applyZoomText();

    std::shared_ptr<Document> m_doc;
    int m_initialPage = 0;
    bool m_initialPageApplied = false;
    bool m_rendering = false;
    bool m_syncing = false;
    QString m_title;
    QPrinter m_printer;
    DocumentPrinter::Result m_result = DocumentPrinter::Result::Cancelled;
    QString m_error;

    QPrintPreviewWidget* m_preview = nullptr;
    QAction* m_portrait = nullptr;
    QAction* m_landscape = nullptr;
    QAction* m_fitWidth = nullptr;
    QAction* m_fitPage = nullptr;
    QAction* m_singlePage = nullptr;
    QAction* m_facingPages = nullptr;
    QAction* m_allPages = nullptr;
    QAction* m_firstPage = nullptr;
    QAction* m_prevPage = nullptr;
    QAction* m_nextPage = nullptr;
    QAction* m_lastPage = nullptr;
    QComboBox* m_zoomBox = nullptr;
    QSpinBox* m_pageSpin = nullptr;
    QLabel* m_pageCountLabel = nullptr;
};
