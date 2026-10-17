#pragma once

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <QColor>
#include <QHash>
#include <QObject>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>
#include <mutex>

// A quadrilateral in PDF page space (points), as MuPDF reports text runs.
struct QuadF {
    QPointF ul, ur, ll, lr;
    QPolygonF polygon() const { return QPolygonF({ul, ur, lr, ll}); }
    QRectF bounds() const { return polygon().boundingRect(); }
};

struct LinkInfo {
    QRectF rect;   // page space
    QString uri;
};

struct OutlineItem {
    QString title;
    int page = -1;
    QPointF pos;   // page space, NaN if unspecified
    QVector<OutlineItem> children;
};

struct AnnotInfo {
    int index = -1;
    int type = -1;          // enum pdf_annot_type
    QRectF rect;            // page space
    QString contents;
    bool movable = false;
};

enum class MarkupKind { Highlight, Underline, StrikeOut };

// Wraps one fz_document. Every call that touches MuPDF document state takes
// the document mutex, so the object can be shared by the UI thread, render
// workers and the search task. Page geometry, versions and the "modified"
// flag are UI-thread only.
class Document : public QObject, public std::enable_shared_from_this<Document> {
    Q_OBJECT
public:
    ~Document() override;

    static std::shared_ptr<Document> open(const QString& path);   // throws MuError
    bool needsPassword();
    bool authenticate(const QString& password);
    // Call once the document is unlocked: counts pages and measures them.
    void finishOpen();                                               // throws MuError

    QString path() const { return m_path; }
    quint64 uid() const { return m_uid; }   // never reused, unlike the object's address
    QString title();          // metadata title, may be empty
    int pageCount() const { return m_bounds.size(); }
    QRectF pageBounds(int page) const;   // PDF points; origin may be non-zero (CropBox)
    quint64 pageVersion(int page) const;

    // Returns a kept reference (drop with fz_drop_display_list) or nullptr.
    fz_display_list* displayList(int page);

    // Text
    QVector<QuadF> highlightSelection(int page, QPointF a, QPointF b);
    QString copySelection(int page, QPointF a, QPointF b);
    void snapSelection(int page, QPointF& a, QPointF& b, int mode);   // FZ_SELECT_*
    QVector<QVector<QuadF>> search(int page, const QString& needle);

    // Navigation
    QVector<LinkInfo> links(int page);
    bool resolveLink(const QString& uri, int* page, QPointF* pos);
    QVector<OutlineItem> outline();

    // Editing (PDF only)
    bool isPdf() const { return m_pdf != nullptr; }
    bool isModified() const { return m_modified; }
    bool canUndo();
    bool canRedo();
    void undo();
    void redo();

    bool addMarkup(int page, MarkupKind kind, const QVector<QuadF>& quads, const QColor& color);
    bool addNote(int page, QPointF pos, const QString& text, const QColor& color);
    bool addFreeText(int page, const QRectF& rect, const QString& text, float fontSize, const QColor& color);
    bool addInk(int page, const QVector<QVector<QPointF>>& strokes, float width, const QColor& color);
    QVector<AnnotInfo> annotations(int page);
    int annotationAt(int page, QPointF pt, float tolerance);   // index or -1
    bool deleteAnnot(int page, int index);
    bool setAnnotContents(int page, int index, const QString& text);
    bool moveAnnot(int page, int index, QPointF delta);

    void save();                          // throws MuError
    void saveAs(const QString& path);     // throws MuError
    void reload();                        // throws MuError; re-reads the file from disk

    QString lastError() const { return m_lastError; }

signals:
    void pageChanged(int page);           // -1 = every page
    void modifiedChanged(bool modified);
    void pageSizesChanged();
    void undoStateChanged();
    void reloaded();

private:
    Document() = default;
    void openLocked(fz_context* ctx);
    void closeLocked(fz_context* ctx);
    void dropCachesLocked(fz_context* ctx);
    void measurePages();
    fz_stext_page* textPageLocked(fz_context* ctx, int page);
    bool edit(int page, const char* opName, const std::function<void(fz_context*, pdf_page*)>& fn);
    void afterEdit(int page);
    void setModified(bool m);

    QString m_path;
    quint64 m_uid = 0;
    QByteArray m_password;
    bool m_ready = false;   // finishOpen() done
    bool m_usedUndo = false;   // undo/redo since (re)open: forces a full save

    std::mutex m_mutex;
    fz_document* m_doc = nullptr;
    pdf_document* m_pdf = nullptr;

    // caches (guarded by m_mutex), small LRUs keyed by page
    QHash<int, fz_display_list*> m_lists;
    QVector<int> m_listOrder;
    QHash<int, fz_stext_page*> m_texts;
    QVector<int> m_textOrder;
    QHash<int, QVector<LinkInfo>> m_links;

    // UI thread only
    QVector<QRectF> m_bounds;
    QVector<quint64> m_versions;
    bool m_modified = false;
    QString m_lastError;
    quint64 m_measureGeneration = 0;
};
