#pragma once

#include "print/DocumentPrinter.h"

#include <QDialog>
#include <QPageLayout>
#include <QPageSize>
#include <QVector>

#include <memory>

class Document;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QToolButton;
class PrintPreviewCanvas;

class PrintDialog : public QDialog {
    Q_OBJECT
public:
    PrintDialog(const std::shared_ptr<Document>& doc, int currentPage, const QString& title, QWidget* parent = nullptr);

    DocumentPrinter::Result printResult() const { return m_result; }
    QString errorString() const { return m_error; }

    // Exposed for tests to inspect and drive the live preview without blocking on CUPS.
    QWidget* previewWidget() const;
    bool hasRenderedPreview() const;
    QComboBox* destinationCombo() const { return m_destination; }
    QComboBox* pagesCombo() const { return m_pagesMode; }
    QLineEdit* customRangeEdit() const { return m_customRange; }
    QComboBox* orientationCombo() const { return m_orientation; }
    QComboBox* paperSizeCombo() const { return m_paperSize; }
    QComboBox* marginsCombo() const { return m_margins; }
    QComboBox* scaleCombo() const { return m_scale; }
    QComboBox* colorCombo() const { return m_color; }
    QCheckBox* reverseCheck() const { return m_reverse; }
    QPushButton* printButton() const { return m_printBtn; }
    int previewPageCount() const { return int(m_selectedPages.size()); }
    int currentPreviewIndex() const { return m_previewIndex; }
    void setCurrentPreviewIndex(int index);

    // Executes the current settings into a PDF file directly (used by both Save as PDF and tests).
    bool printToPdfFile(const QString& path, QString* error = nullptr);

private:
    void populateDestinations(const QVector<DocumentPrinter::PrinterEntry>& printers, bool fromDiscovery);
    void populatePaperSizes();
    void updateDuplexAvailability();
    void updateSelectedPages(bool keepCurrentDocPage = true);
    void updatePreview();
    void updateNavigationUi();
    void onPrintClicked();
    void onSystemDialogClicked();

    bool isSaveAsPdf() const;
    const DocumentPrinter::PrinterEntry* selectedPrinter() const;
    QPageSize currentPageSize() const;
    QMarginsF currentMarginsPt() const;
    DocumentPrinter::OrientationMode currentOrientation() const;
    DocumentPrinter::ScaleMode currentScaleMode() const;
    QPageLayout::Orientation effectivePaperOrientation() const;
    DocumentPrinter::PrintOptions currentOptions() const;
    QVector<int> buildPrintPageSequence(bool supportsNativeCopies) const;
    void applyPrinterLayout(QPrinter& printer) const;

    std::shared_ptr<Document> m_doc;
    int m_initialPage = 0;
    QString m_title;
    QPageLayout::Orientation m_autoBaseOrient = QPageLayout::Portrait;

    QVector<DocumentPrinter::PrinterEntry> m_printers;
    bool m_userPickedDestination = false;
    bool m_syncing = false;

    QVector<int> m_selectedPages;   // 0-based document page indices to preview & print
    int m_previewIndex = 0;         // 0-based index into m_selectedPages

    DocumentPrinter::Result m_result = DocumentPrinter::Result::Cancelled;
    QString m_error;

    // Preview side
    PrintPreviewCanvas* m_canvas = nullptr;
    QLabel* m_sheetInfo = nullptr;
    QToolButton* m_prevBtn = nullptr;
    QToolButton* m_nextBtn = nullptr;
    QSpinBox* m_pageSpin = nullptr;
    QLabel* m_pageTotalLabel = nullptr;
    QToolButton* m_zoomOutBtn = nullptr;
    QToolButton* m_zoomFitBtn = nullptr;
    QToolButton* m_zoomInBtn = nullptr;

    // Controls sidebar
    QComboBox* m_destination = nullptr;
    QLabel* m_printerStatus = nullptr;
    QComboBox* m_pagesMode = nullptr;
    QLineEdit* m_customRange = nullptr;
    QLabel* m_rangeError = nullptr;
    QSpinBox* m_copies = nullptr;
    QCheckBox* m_collate = nullptr;
    QComboBox* m_orientation = nullptr;
    QComboBox* m_paperSize = nullptr;
    QComboBox* m_margins = nullptr;
    QComboBox* m_scale = nullptr;
    QComboBox* m_color = nullptr;
    QLabel* m_duplexLabel = nullptr;
    QComboBox* m_duplex = nullptr;
    QCheckBox* m_reverse = nullptr;
    QPushButton* m_systemDlgBtn = nullptr;
    QPushButton* m_printBtn = nullptr;
};
