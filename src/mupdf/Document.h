#pragma once

#include "PageText.h"
#include "RichText.h"
#include "tools/ToolMode.h"

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <QCache>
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
#include <optional>

#include <sys/stat.h>

struct PageQuads {
    int page;
    QVector<QuadF> quads;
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
    QColor color;
    float lineWidth = 0;    // ink only
    float fontSize = 0;     // text boxes only
    QString font;           // text boxes only: see TextStyle
    QRectF box;             // text boxes only: where the text goes; rect also covers a callout line
    QString xhtml, xhtmlStyle;   // text boxes only: /RC and /DS, if there is formatted text
    QString quoted;         // the page text under a markup; see annotations()

    RichText text() const { return RichText::read(contents, xhtml, xhtmlStyle); }
    TextStyle style() const { return {font, fontSize > 0 ? fontSize : 12.0, color}; }   // text boxes only
};

struct SearchOptions {
    bool matchCase = false;
    bool wholeWord = false;
};

enum class MarkupKind { Highlight, Underline, StrikeOut };
bool isTextMarkup(int type);   // enum pdf_annot_type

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
    QString pageLabel(int page) const;             // printed number, such as "iv"
    int pageForLabel(const QString& text) const;   // a label, else a position; -1 if neither
    QRectF pageBounds(int page) const;   // PDF points; starts at 0,0 except in malformed files, so use its origin
    quint64 pageVersion(int page) const;

    // What the page draws, and the annotations and form fields over it. Separate, because only
    // the second one changes here. Returns a kept reference (drop with fz_drop_display_list) or nullptr.
    fz_display_list* displayList(int page);
    fz_display_list* annotationList(int page);

    // Text. A selection across pages goes on from a point without the second one, and up to a
    // point without the first one.
    QVector<QuadF> highlightSelection(int page, std::optional<QPointF> a, std::optional<QPointF> b);
    QString copySelection(int page, std::optional<QPointF> a, std::optional<QPointF> b);
    QString pageText(int page, QVector<QuadF>* quads);   // all of it, in reading order; one quad per line
    void snapSelection(int page, QPointF& a, QPointF& b, int mode);   // FZ_SELECT_*
    QVector<QVector<QuadF>> search(int page, const QString& needle, SearchOptions options = {});

    // Navigation
    QVector<LinkInfo> links(int page);
    // For mouse moves: false if a worker holds the document. The UI thread must not wait for that.
    bool tryLinks(int page, QVector<LinkInfo>* out);
    bool resolveLink(const QString& uri, int* page, QPointF* pos);
    // http, https and mailto open directly. Anything else a PDF link can name
    // (file:, smb:, custom URL handlers) needs the user's confirmation first.
    static bool isSafeExternalLink(const QString& uri);
    QVector<OutlineItem> outline();

    // Editing (PDF only)
    bool isPdf() const { return m_pdf != nullptr; }
    bool isModified() const { return m_modified; }
    bool canUndo();
    bool canRedo();
    void undo();
    void redo();

    // replaceLast: instead of the annotation that was added to the page last
    bool addMarkup(int page, MarkupKind kind, const QVector<QuadF>& quads, const QColor& color, bool replaceLast = false)
    {
        return addMarkup({{page, quads}}, kind, color, replaceLast);
    }
    // One annotation per page, all in one undo step.
    bool addMarkup(const QVector<PageQuads>& parts, MarkupKind kind, const QColor& color, bool replaceLast = false);
    bool addNote(int page, QPointF pos, const QString& text, const QColor& color);
    bool addFreeText(int page, const QRectF& rect, const RichText& text, const TextStyle& style);
    // One undo step. Writes only what is different, so the rest of a box from another program stays.
    bool editFreeText(int page, int index, const QRectF& rect, const RichText& text, const TextStyle& style);
    // Leaves one annotation out of the rendered page, for example while an editor
    // shows it instead. Lasts until the next edit, undo or reload, or showAnnots().
    void hideAnnot(int page, int index);
    void showAnnots() { hideAnnot(-1, -1); }
    bool addInk(int page, const QVector<QVector<QPointF>>& strokes, float width, const QColor& color);
    // withText also fills AnnotInfo::quoted, which needs the page's text.
    QVector<AnnotInfo> annotations(int page, bool withText = false);
    int annotationAt(int page, QPointF pt, float tolerance);   // index or -1
    bool deleteAnnot(int page, int index);
    bool setAnnotContents(int page, int index, const QString& text);
    bool moveAnnot(int page, int index, QPointF delta);
    bool setAnnotColor(int page, int index, const QColor& color);
    bool setAnnotLineWidth(int page, int index, float width);
    bool setAnnotFontSize(int page, int index, float size);

    bool hasSignatures();                 // the document has signature fields
    bool saveBreaksSignatures();          // save() would rewrite the whole file

    // Another program changed the file since it was opened or last saved, so
    // save() would replace a version the user hasn't seen. False if it's gone.
    bool changedOnDisk();
    void save();                          // throws MuError
    void saveAs(const QString& path);     // throws MuError
    // Reads the file from disk again. If that throws MuError, the open document
    // stays. pageSizesChanged comes first and reloaded last.
    void reload();

    QString lastError() const { return m_lastError; }

signals:
    void pageChanged(int page);           // -1 = every page
    void modifiedChanged(bool modified);
    void pageSizesChanged();
    void undoStateChanged();
    void reloaded();

private:
    Document() = default;
    void openLocked(fz_context* ctx, const QString& path);   // throws MuError and keeps what was open
    void closeLocked(fz_context* ctx);
    void dropCachesLocked();
    void writeLocked(fz_context* ctx, const QString& path, bool incremental);
    void afterSave();
    void measurePages();
    struct CachedList;
    fz_display_list* cachedList(QCache<int, CachedList>& cache, int page,
                                const std::function<void(fz_context*, fz_page*, fz_device*)>& run);
    fz_stext_page* textPageLocked(fz_context* ctx, int page);
    const PageText& layoutLocked(fz_context* ctx, int page);
    const PageText& pictureLocked(fz_context* ctx, int page);
    const PageText& textAtLocked(fz_context* ctx, int page, std::optional<QPointF> pt);   // one of the two
    QVector<LinkInfo> linksLocked(fz_context* ctx, int page);
    QVector<QVector<QuadF>> searchExact(int page, const QString& needle, SearchOptions options);
    bool edit(int page, const char* opName, const std::function<void(fz_context*, pdf_page*)>& fn)
    {
        return edit(QVector<int>{page}, opName, [&fn](fz_context* ctx, pdf_page* p, int) { fn(ctx, p); });
    }
    // One undo step. `fn` also gets the position in `pages`.
    bool edit(const QVector<int>& pages, const char* opName, const std::function<void(fz_context*, pdf_page*, int)>& fn);
    bool canStep(int (*can)(fz_context*, pdf_document*));
    void step(void (*fn)(fz_context*, pdf_document*), const char* name);   // undo or redo
    void setModified(bool m);

    QString m_path;
    quint64 m_uid = 0;
    QByteArray m_password;
    bool m_ready = false;   // finishOpen() done
    bool m_needsFullSave = false;   // undo, redo or a failed save since (re)open: no incremental save

    std::mutex m_mutex;
    fz_document* m_doc = nullptr;
    pdf_document* m_pdf = nullptr;
    fz_buffer* m_file = nullptr;   // the bytes m_doc was opened from
    struct stat m_fileId = {};     // what they were read from

    // QCache frees an entry with delete; these hand it to MuPDF.
    struct CachedList {
        fz_display_list* list;
        ~CachedList();
    };
    struct CachedText {
        fz_stext_page* text;
        std::unique_ptr<PageText> layout = {};    // the same text, for selecting it; made when needed
        std::unique_ptr<PageText> picture = {};   // the lines of writing found in the page's picture
        ~CachedText();
    };

    // caches by page (guarded by m_mutex); lists and texts keep the most
    // recently used pages. Edits only touch annotations, so only m_annotLists notices them.
    QCache<int, CachedList> m_lists{48};
    QCache<int, CachedList> m_annotLists{48};
    QCache<int, CachedText> m_texts{16};
    QHash<int, QVector<LinkInfo>> m_links;
    int m_hiddenPage = -1, m_hiddenAnnot = -1;   // see hideAnnot(); guarded by m_mutex

    // UI thread only
    QVector<QRectF> m_bounds;
    QVector<quint64> m_versions;
    QVector<QString> m_labels;   // empty when every label is just the page's position
    bool m_modified = false;
    QString m_lastError;
    quint64 m_measureGeneration = 0;
};
