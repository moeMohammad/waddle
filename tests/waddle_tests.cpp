// Logic tests that need no display: run with QT_QPA_PLATFORM=offscreen (ctest sets it).
// Set WADDLE_SCREENSHOT_DIR to also write screenshots of the main window.

#include "app/MainWindow.h"
#include "app/PreferencesDialog.h"
#include "app/SingleInstance.h"
#include "app/Settings.h"
#include "app/UpdateManager.h"
#include "app/Updater.h"
#include "mupdf/Document.h"
#include "mupdf/MuContext.h"
#include "present/PresentationWindow.h"
#include "print/DocumentPrinter.h"
#include "print/PrintDialog.h"
#include "render/PageCache.h"
#include "render/RenderQueue.h"
#include "tools/MarkupBar.h"
#include "tools/AnnotationController.h"
#include "tools/AnnotationExport.h"
#include "tools/SearchController.h"
#include "tools/StrokeSmoother.h"
#include "view/AnnotationPane.h"
#include "view/DocumentTab.h"
#include "view/DocumentView.h"
#include "view/Sidebar.h"
#include "view/SmoothScroller.h"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPdfWriter>
#include <QPrinter>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextLayout>
#include <QScrollBar>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QWheelEvent>
#include <QtTest>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <functional>
#include <optional>
#include <thread>
#include <sys/resource.h>

namespace {

QByteArray readFile(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// Keeps the inode, like `cp new.pdf old.pdf` or a LaTeX engine.
void rewriteInPlace(const QString& path, const QByteArray& bytes)
{
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(bytes);
}

std::shared_ptr<Document> openDoc(const QString& path)
{
    auto doc = Document::open(path);
    doc->finishOpen();
    return doc;
}

void sendWheel(DocumentView& view, QPoint pixels, QPoint angle, Qt::KeyboardModifiers mods = {},
               Qt::ScrollPhase phase = Qt::NoScrollPhase,
               const QPointingDevice* device = QPointingDevice::primaryPointingDevice(), quint64 timestamp = 0)
{
    const QPointF pos(400, 300);
    QWheelEvent ev(pos, view.viewport()->mapToGlobal(pos), pixels, angle, Qt::NoButton, mods, phase, false,
                   Qt::MouseEventNotSynthesized, device);
    ev.setTimestamp(timestamp);
    QApplication::sendEvent(view.viewport(), &ev);
}

void sendMouse(DocumentView& view, QEvent::Type type, QPointF pos, Qt::MouseButton button, Qt::MouseButtons buttons)
{
    QMouseEvent e(type, pos, view.viewport()->mapToGlobal(pos), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(view.viewport(), &e);
}

// MuPDF repairs a broken cross-reference table when it opens a file, so a
// damaged save can still show every page and annotation.
bool isDamaged(const QString& path)
{
    fz_context* ctx = MuContext::get();
    pdf_document* volatile pdf = nullptr;
    volatile bool damaged = true;
    fz_try(ctx)
    {
        pdf = pdf_open_document(ctx, QFile::encodeName(path).constData());
        for (int i = 0; i < pdf_count_pages(ctx, pdf); ++i) fz_drop_page(ctx, fz_load_page(ctx, &pdf->super, i));
        damaged = pdf_was_repaired(ctx, pdf) || pdf_count_pages(ctx, pdf) == 0;
    }
    fz_always(ctx) { pdf_drop_document(ctx, pdf); }
    fz_catch(ctx) { fz_report_error(ctx); }
    return damaged;
}

int countPixels(const QImage& img, const std::function<bool(QColor)>& matches)
{
    int n = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x) n += matches(img.pixelColor(x, y));
    return n;
}

bool isBlue(QColor c) { return c.blue() > 150 && c.red() < 100 && c.green() < 100; }
bool isColored(QColor c) { return c.saturation() > 30 && c.value() > 30; }
bool isRed(QColor c) { return c.red() > 150 && c.green() < 100 && c.blue() < 100; }

// Makes writes past `bytes` in any file fail, like a full disk.
class FileSizeLimit {
public:
    explicit FileSizeLimit(qint64 bytes)
    {
        m_oldHandler = std::signal(SIGXFSZ, SIG_IGN);   // fail with EFBIG instead of killing the process
        getrlimit(RLIMIT_FSIZE, &m_old);
        const rlimit limit{rlim_t(bytes), m_old.rlim_max};
        setrlimit(RLIMIT_FSIZE, &limit);
    }
    ~FileSizeLimit()
    {
        setrlimit(RLIMIT_FSIZE, &m_old);
        std::signal(SIGXFSZ, m_oldHandler);
    }

private:
    rlimit m_old;
    void (*m_oldHandler)(int);
};

} // namespace

class WaddleTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void openAndMeasure();
    void openOtherFormats();
    void render();
    void textSelectionAndSearch();
    void searchController();
    void annotateSaveReopen();
    void moveDeleteUndo();
    void saveKeepsRenderedPages();
    void pageCachesDropTheOldest();
    void pageCachesFromSeveralThreads();
    void saveAsFullRewrite();
    void encryptedDocument();
    void brokenDocument();
    void coordinateRoundTrip();
    void scrolledPagePixels();
    void reloadUsesFreshRenderKeys();
    void failedRenameKeepsEdits();
    void saveKeepsSymlink();
    void saveRefusesReadOnlyFile();
    void saveAsOverExistingFile();
    void fileRewrittenInPlace();
    void failedSaveForcesFullRewrite();
    void saveAsksBeforeReplacingNewerFile();
    void fallbackCacheIsBounded();
    void imageCacheDropsTheOldest();
    void imageCacheFromSeveralThreads();
    void failedRenderIsNotRepeated();
    void rendersAnswerEveryOwner();
    void thumbnailsKeepTheBiggerPlaceholder();
    void fileWatchSurvivesSlowRebuild();
    void failedReloadKeepsTheDocument();
    void reloadKeepsThePlace();
    void reloadKeepsTheOutlineOpen();
    void reloadRepeatsTheSearch();
    void reloadWaitsForTheUser();
    void changeRightAfterSaveIsReloaded();
    void sidebarFollowsLateLabels();
    void saveCommitsOpenTextBox();
    void leavingTextBoxKeepsTheNewFocus();
    void textBoxContextMenu();
    void textBoxToolEditsExistingBoxes();
    void textBoxClickBesideFinishes();
    void textBoxFromContextMenu();
    void textBoxFollowsScrollingAndZoom();
    void textBoxMoveAndResize();
    void textBoxResizeOnRotatedPage();
    void textBoxGrowsWithItsText();
    void textBoxSizeMatchesTheDrawnText();
    void textBoxEditorMatchesThePage();
    void textBoxLinesBreakAsOnThePage();
    void textBoxDoubleClickInSelectMode();
    void textBoxToolbar();
    void textBoxToolbarOnSelectedBox();
    void richTextRoundTrip();
    void richTextFromOtherPrograms();
    void textBoxFormatting();
    void textBoxLists();
    void formattedTextAfterUndo();
    void textBoxFormatButtons();
    void hiddenAnnotationIsNotDrawn();
    void abandonedMoveLeavesNoOffset();
    void secondMouseButtonDuringStroke();
    void strokeSmoothing();
    void strokeStaysOnScreen_data();
    void strokeStaysOnScreen();
    void strokeRepaintsOnlyAroundThePen();
    void markupStaysOnScreen();
    void thumbnailKeepsItsPicture();
    void newestImageOfAPage();
    void editsKeepThePageContent();
    void tripleClickMarksTheLineOnce();
    void selectionFollowsThePage_data();
    void selectionFollowsThePage();
    void selectionAcrossPages();
    void selectionInScans_data();
    void selectionInScans();
    void highlightShowsWhileDragging();
    void clickedMarkupCanBeRemoved();
    void selectedTextCanBeMarkedFromTheMenu();
    void handToolFollowsLinks();
    void externalLinkSchemes();
    void mouseMoveKeepsStatusMessages();
    void sessionCoversEveryWindow();
    void pageLabels();
    void brokenPageLabels();
    void signatureDetection();
    void searchOptions();
    void searchOptionsIgnoreSpacing();
    void searchOptionsRightToLeft();
    void selectAllText();
    void replacementTextAtTheStartOfAPage_data();
    void replacementTextAtTheStartOfAPage();
    void annotationDetailsAndEdits();
    void textBoxKeepsItsFont();
    void eraserSkipsLinksPopupsAndForms();
    void annotationPaneUpdatesEditedPages();
    void annotationMarkdown();
    void bookmarkToggling();
    void navigationHistory();
    void jumpWithinCurrentPage();
    void destinationsOnRotatedPages();
    void closingSearchBarStopsSearch();
    void previousMatchBeforeTheFirst();
    void thumbnailCells();
    void thumbnailKeepsCurrentPage();
    void annotationPaneIgnoresOutdatedRows();
    void saveAsKeepsBookmarks();
    void failedExportKeepsTheOldFile();
    void readOnlyFormatResetsTheTool();
    void twoPageLayout();
    void tryLinksDoesNotBlock();
    void wheelZoomWithCtrlAndSuper();
    void changingZoomRendersOnlyVisiblePages();
    void smoothScrollerEasing();
    void wheelAndKeysGlide();
    void wheelPhasesAndReversal();
    void wheelSpeedPreference();
    void printDocument();
    void printPreview();
    void savedPdfReplacesTargetOnlyWhenDone();
    void printPreviewWheel();
    void printPreviewOfDamagedPage();
    void printSheetCount();
    void printingBlocksItsDialog();
    void printLayoutOnWidePaper();
    void updateFeedParsing();
    void updateDownloadVerifiesChecksum();
    void updateReplacesAppImage();
    void updateDownloadStoppedByQuitting();
    void updateCheckAskedForDuringAutomaticOne();
    void newWindowRestartsWithItsTabs();
    void forwardedFileNames();
    void presentationKeepsToExistingPages();
    void presentationForgetsTypedNumber();
    void zoomShortcutsAndBox();
    void settingsReachEveryWindow();
    void filesFromLauncher();
    void sidebarActionFollowsRestoredState();
    void ampersandsAndRecentFiles();
    void fullScreenKeepsMaximized();
    void sessionRestoresCurrentTab();
    void unpluggedPresentationScreen();
    void mainWindowScreenshot();
    void updateInstallAndRestart();   // last: it quits every window

private:
    QString makePdf(const QString& name, int pages, bool mixedSizes = false);
    QString writeRawPdf(const QString& name, const QStringList& objects);
    QString writeTextPdf(const QString& name, const QString& content);
    QTemporaryDir m_dir;
};

QString WaddleTests::makePdf(const QString& name, int pages, bool mixedSizes)
{
    const QString path = m_dir.filePath(name);
    QPdfWriter w(path);
    w.setResolution(72);   // 1 unit = 1 pt
    w.setPageSize(QPageSize(QPageSize::A4));
    w.setTitle(QStringLiteral("Waddle Test Document"));
    QPainter p(&w);
    for (int i = 0; i < pages; ++i) {
        if (i > 0) {
            if (mixedSizes && i % 2) w.setPageSize(QPageSize(QPageSize::Letter));
            else w.setPageSize(QPageSize(QPageSize::A4));
            w.newPage();
        }
        QFont f(QStringLiteral("DejaVu Sans"));
        f.setPixelSize(24);
        p.setFont(f);
        p.drawText(QPointF(60, 100), QStringLiteral("Hello Waddle page %1").arg(i + 1));
        f.setPixelSize(12);
        p.setFont(f);
        for (int l = 0; l < 30; ++l)
            p.drawText(QPointF(60, 150 + l * 18),
                       QStringLiteral("Line %1: The quick brown fox jumps over the lazy duck.").arg(l + 1));
        p.setPen(QPen(Qt::blue, 3));
        p.drawRect(QRectF(60, 720, 200, 60));
    }
    p.end();
    return path;
}

// A PDF written by hand, for catalog entries QPdfWriter can't produce.
QString WaddleTests::writeRawPdf(const QString& name, const QStringList& objects)
{
    QByteArray out = "%PDF-1.7\n";
    QVector<int> offsets;
    for (int i = 0; i < objects.size(); ++i) {
        offsets.append(int(out.size()));
        out += QByteArray::number(i + 1) + " 0 obj\n" + objects[i].toLatin1() + "\nendobj\n";
    }
    const int xref = int(out.size());
    out += "xref\n0 " + QByteArray::number(objects.size() + 1) + "\n0000000000 65535 f \n";
    for (int offset : offsets) out += QByteArray::number(offset).rightJustified(10, '0') + " 00000 n \n";
    out += "trailer\n<< /Size " + QByteArray::number(objects.size() + 1) + " /Root 1 0 R >>\nstartxref\n" +
           QByteArray::number(xref) + "\n%%EOF\n";
    const QString path = m_dir.filePath(name);
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(out);
    return path;
}

// One page with this content stream. /F is Helvetica.
QString WaddleTests::writeTextPdf(const QString& name, const QString& content)
{
    return writeRawPdf(name, {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R >>"), QStringLiteral("<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
        QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R "
                       "/Resources << /Font << /F << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> >>"),
        QStringLiteral("<< /Length %1 >>\nstream\n%2\nendstream").arg(content.size()).arg(content)});
}

void WaddleTests::initTestCase()
{
    QVERIFY(m_dir.isValid());
    QCoreApplication::setOrganizationName(QStringLiteral("WaddleTests"));
    QCoreApplication::setApplicationName(QStringLiteral("WaddleTests"));
    QStandardPaths::setTestModeEnabled(true);   // keep the user's real settings untouched
    MuContext::init();
    RenderQueue::instance();
}

void WaddleTests::openAndMeasure()
{
    auto doc = Document::open(makePdf(QStringLiteral("basic.pdf"), 5, true));
    QVERIFY(!doc->needsPassword());
    doc->finishOpen();
    QCOMPARE(doc->pageCount(), 5);
    QVERIFY(doc->isPdf());
    QCOMPARE(doc->title(), QStringLiteral("Waddle Test Document"));
    const QRectF a4 = doc->pageBounds(0);
    QVERIFY(qAbs(a4.width() - 595) < 2 && qAbs(a4.height() - 842) < 2);
    const QRectF letter = doc->pageBounds(1);
    QVERIFY(qAbs(letter.width() - 612) < 2 && qAbs(letter.height() - 792) < 2);
}

void WaddleTests::openOtherFormats()
{
    QImage red(200, 200, QImage::Format_RGB32);
    red.fill(Qt::red);
    QByteArray png;
    QBuffer buffer(&png);
    QVERIFY(buffer.open(QIODevice::WriteOnly) && red.save(&buffer, "PNG"));
    const QByteArray page = "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title></head>"
                            "<body><p><img src=\"red.png\"/></p></body></html>";
    const QByteArray svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"300\" height=\"300\">"
                           "<rect width=\"200\" height=\"200\" fill=\"#ff0000\"/></svg>";
    const QByteArray fb2 = "<?xml version=\"1.0\"?><FictionBook xmlns=\"http://www.gribuser.ru/xml/fictionbook/2.0\" "
                           "xmlns:l=\"http://www.w3.org/1999/xlink\"><body><section><p><image l:href=\"#red\"/></p>"
                           "</section></body><binary id=\"red\" content-type=\"image/png\">" + png.toBase64() +
                           "</binary></FictionBook>";

    using Entries = QVector<QPair<const char*, QByteArray>>;
    const auto writeZip = [&](const QString& name, const Entries& entries) {
        fz_context* ctx = MuContext::get();
        fz_zip_writer* zip = fz_new_zip_writer(ctx, QFile::encodeName(m_dir.filePath(name)).constData());
        for (const auto& [entry, data] : entries) {
            fz_buffer* b = fz_new_buffer_from_copied_data(
                ctx, reinterpret_cast<const unsigned char*>(data.constData()), size_t(data.size()));
            fz_write_zip_entry(ctx, zip, entry, b, 0);
            fz_drop_buffer(ctx, b);
        }
        fz_close_zip_writer(ctx, zip);
        fz_drop_zip_writer(ctx, zip);
    };
    writeZip(QStringLiteral("format.cbz"), {{"1.png", png}});
    writeZip(QStringLiteral("format.epub"), {
        {"mimetype", "application/epub+zip"},
        {"META-INF/container.xml", "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
                                   "<rootfiles><rootfile full-path=\"book.opf\" "
                                   "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"},
        {"book.opf", "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\"><manifest>"
                     "<item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/></manifest>"
                     "<spine><itemref idref=\"a\"/></spine></package>"},
        {"a.xhtml", page},
        {"red.png", png}});
    writeZip(QStringLiteral("format.xps"), {
        {"_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                        "<Relationship Id=\"r\" Type=\"http://schemas.microsoft.com/xps/2005/06/fixedrepresentation\" "
                        "Target=\"/seq.fdseq\"/></Relationships>"},
        {"seq.fdseq", "<FixedDocumentSequence xmlns=\"http://schemas.microsoft.com/xps/2005/06\">"
                      "<DocumentReference Source=\"/doc.fdoc\"/></FixedDocumentSequence>"},
        {"doc.fdoc", "<FixedDocument xmlns=\"http://schemas.microsoft.com/xps/2005/06\">"
                     "<PageContent Source=\"/1.fpage\" Width=\"300\" Height=\"300\"/></FixedDocument>"},
        {"1.fpage", "<FixedPage xmlns=\"http://schemas.microsoft.com/xps/2005/06\" Width=\"300\" Height=\"300\">"
                    "<Path Fill=\"#FFFF0000\" Data=\"M 0,0 L 200,0 200,200 0,200 Z\"/></FixedPage>"}});
    // The image is a file of its own here.
    rewriteInPlace(m_dir.filePath(QStringLiteral("format.html")), page);
    rewriteInPlace(m_dir.filePath(QStringLiteral("red.png")), png);
    rewriteInPlace(m_dir.filePath(QStringLiteral("format.svg")), svg);
    rewriteInPlace(m_dir.filePath(QStringLiteral("format.fb2")), fb2);

    for (const char* name : {"red.png", "format.cbz", "format.epub", "format.xps", "format.html", "format.svg", "format.fb2"}) {
        auto doc = openDoc(m_dir.filePath(QString::fromLatin1(name)));
        QVERIFY2(!doc->isPdf() && doc->pageCount() == 1, name);
        const QImage img = RenderQueue::render(doc.get(), 0, doc->pageBounds(0), 1.0, 0, false, {});
        QVERIFY2(countPixels(img, isRed) > 10000, name);
    }
}

void WaddleTests::render()
{
    auto doc = openDoc(makePdf(QStringLiteral("render.pdf"), 2));
    const QRectF b = doc->pageBounds(0);
    for (int rot : {0, 90, 180, 270}) {
        const QImage img = RenderQueue::render(doc.get(), 0, b, 1.5, rot, false, {});
        QVERIFY(!img.isNull());
        const QSize expected = RenderQueue::pagePixelSize(b, 1.5, rot);
        QCOMPARE(img.size(), expected);
        const QSize a4 = rot % 180 ? QSize(1263, 893) : QSize(893, 1263);   // 595 × 842 pt at 1.5
        QVERIFY(qAbs(img.width() - a4.width()) <= 1 && qAbs(img.height() - a4.height()) <= 1);
        // The blue rectangle at the bottom left of the page goes round clockwise.
        QRect blue;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                if (isBlue(img.pixelColor(x, y))) blue |= QRect(x, y, 1, 1);
        QVERIFY(!blue.isEmpty());
        QCOMPARE(blue.center().x() < img.width() / 2, rot == 0 || rot == 90);
        QCOMPARE(blue.center().y() < img.height() / 2, rot == 90 || rot == 180);
        // Something dark was drawn (the text).
        int dark = 0;
        for (int y = 0; y < img.height(); y += 3)
            for (int x = 0; x < img.width(); x += 3)
                if (qGray(img.pixel(x, y)) < 100) ++dark;
        QVERIFY2(dark > 50, "page appears blank");
    }
    // Tiles: a 512×512 tile at an offset matches the full image there.
    const QImage full = RenderQueue::render(doc.get(), 0, b, 2.0, 0, false, {});
    const QImage tile = RenderQueue::render(doc.get(), 0, b, 2.0, 0, false, QRect(256, 256, 512, 512));
    QCOMPARE(tile.size(), QSize(512, 512));
    QCOMPARE(tile, full.copy(256, 256, 512, 512));
    // Dark mode inverts luminance: the white background becomes dark.
    const QImage darkImg = RenderQueue::render(doc.get(), 0, b, 0.5, 0, true, {});
    QVERIFY(qGray(darkImg.pixel(2, 2)) < 50);
}

void WaddleTests::textSelectionAndSearch()
{
    auto doc = openDoc(makePdf(QStringLiteral("text.pdf"), 3));
    const QRectF b = doc->pageBounds(1);
    const QVector<QuadF> quads = doc->highlightSelection(1, QPointF(50, 70), QPointF(500, 110));
    QVERIFY(!quads.isEmpty());
    const QString text = doc->copySelection(1, QPointF(50, 70), QPointF(500, 110));
    QVERIFY2(text.contains(QStringLiteral("Hello Waddle page 2")), qPrintable(text));

    QPointF a(70, 95), c(70, 95);
    doc->snapSelection(1, a, c, FZ_SELECT_WORDS);
    QCOMPARE(doc->copySelection(1, a, c).trimmed(), QStringLiteral("Hello"));

    const auto hits = doc->search(2, QStringLiteral("lazy duck"));
    QCOMPARE(hits.size(), 30);
    QVERIFY(b.contains(hits.first().first().bounds().center()));
    QCOMPARE(doc->search(0, QStringLiteral("WADDLE")).size(), 1);   // case-insensitive
    QVERIFY(doc->search(0, QStringLiteral("nonexistentword")).isEmpty());
}

void WaddleTests::searchController()
{
    auto doc = openDoc(makePdf(QStringLiteral("search.pdf"), 6));
    SearchController sc(doc);
    QSignalSpy current(&sc, &SearchController::currentChanged);
    sc.start(QStringLiteral("Hello Waddle"), 3);
    QTRY_VERIFY_WITH_TIMEOUT(!sc.isRunning(), 5000);
    QCOMPARE(sc.count(), 6);
    QVERIFY(sc.current());
    QCOMPARE(sc.current()->page, 3);   // first match at/after the starting page
    current.clear();
    sc.next();
    QCOMPARE(current.count(), 1);   // makes the view scroll to the match
    QCOMPARE(sc.current()->page, 4);
    sc.next();
    sc.next();
    QCOMPARE(sc.current()->page, 0);   // wraps
    sc.previous();
    QCOMPARE(sc.current()->page, 5);
}

void WaddleTests::annotateSaveReopen()
{
    const QString path = makePdf(QStringLiteral("annot.pdf"), 2);
    {
        auto doc = openDoc(path);
        QVERIFY(!doc->canUndo());
        const auto quads = doc->highlightSelection(0, QPointF(50, 70), QPointF(500, 110));
        QVERIFY(doc->addMarkup(0, MarkupKind::Highlight, quads, QColor(255, 235, 59)));
        QVERIFY(doc->addMarkup(0, MarkupKind::Underline, quads, Qt::blue));
        QVERIFY(doc->addMarkup(0, MarkupKind::StrikeOut, quads, Qt::red));
        QVERIFY(doc->addNote(0, QPointF(400, 300), QStringLiteral("A sticky note ✓"), QColor(255, 213, 79)));
        QVERIFY(doc->addFreeText(0, QRectF(100, 400, 250, 40), QStringLiteral("Typed text"), {QStringLiteral("Helv"), 14, Qt::black}));
        QVERIFY(doc->addInk(1, {{QPointF(100, 100), QPointF(150, 160), QPointF(220, 120)}}, 2.0f, Qt::red));
        QVERIFY(doc->isModified());
        QCOMPARE(doc->annotations(0).size(), 5);
        QCOMPARE(doc->annotations(1).size(), 1);
        QVERIFY(doc->canUndo());

        doc->undo();
        QCOMPARE(doc->annotations(1).size(), 0);
        QVERIFY(doc->canRedo());
        doc->redo();
        QCOMPARE(doc->annotations(1).size(), 1);

        // The note can be found and edited.
        const auto annots = doc->annotations(0);
        int noteIndex = -1;
        for (const auto& a : annots)
            if (a.type == PDF_ANNOT_TEXT) noteIndex = a.index;
        QVERIFY(noteIndex >= 0);
        QCOMPARE(doc->annotationAt(0, QPointF(410, 310), 1), noteIndex);
        QVERIFY(doc->setAnnotContents(0, noteIndex, QStringLiteral("Edited note")));

        // The ink stroke is hit near the line but not in the empty corner of its bbox.
        QVERIFY(doc->annotationAt(1, QPointF(125, 130), 2) >= 0);
        QCOMPARE(doc->annotationAt(1, QPointF(215, 155), 2), -1);

        doc->save();
        QVERIFY(!doc->isModified());
        // Edit and save again: repeated saves must keep the file valid.
        QVERIFY(doc->addNote(1, QPointF(300, 500), QStringLiteral("after save"), Qt::yellow));
        doc->undo();
        doc->redo();
        doc->save();
        doc->save();
    }
    auto again = openDoc(path);
    const auto annots = again->annotations(0);
    QVector<int> types;
    for (const auto& a : annots) types.append(a.type);
    QCOMPARE(types, QVector<int>({PDF_ANNOT_HIGHLIGHT, PDF_ANNOT_UNDERLINE, PDF_ANNOT_STRIKE_OUT, PDF_ANNOT_TEXT,
                                  PDF_ANNOT_FREE_TEXT}));
    QCOMPARE(again->annotations(1)[0].type, int(PDF_ANNOT_INK));
    QCOMPARE(again->annotations(1).size(), 2);
    bool found = false;
    for (const auto& a : annots)
        if (a.type == PDF_ANNOT_TEXT) found = a.contents == QStringLiteral("Edited note");
    QVERIFY(found);
    // The saved ink stroke is drawn in red.
    const QImage img = RenderQueue::render(again.get(), 1, again->pageBounds(1), 1.0, 0, false, {});
    QVERIFY(img.pixelColor(150, 160).red() > 150 && img.pixelColor(150, 160).green() < 120);

    // Two incremental saves in a row, with an edit before each and no undo.
    for (int y : {600, 700}) {
        QVERIFY(again->addNote(1, QPointF(300, y), QStringLiteral("more"), Qt::yellow));
        again->save();
        QVERIFY(!isDamaged(path));
    }
    auto twice = openDoc(path);
    QCOMPARE(twice->annotations(1).size(), 4);
}

void WaddleTests::moveDeleteUndo()
{
    auto doc = openDoc(makePdf(QStringLiteral("move.pdf"), 1));
    QVERIFY(doc->addNote(0, QPointF(100, 100), QStringLiteral("note"), Qt::yellow));
    QVERIFY(doc->addInk(0, {{QPointF(300, 300), QPointF(350, 350)}}, 3.0f, Qt::red));
    auto before = doc->annotations(0);
    QCOMPARE(before.size(), 2);
    QVERIFY(doc->moveAnnot(0, before[1].index, QPointF(50, -20)));
    auto after = doc->annotations(0);
    QVERIFY(qAbs(after[1].rect.left() - (before[1].rect.left() + 50)) < 1.0);
    QVERIFY(qAbs(after[1].rect.top() - (before[1].rect.top() - 20)) < 1.0);
    QVERIFY(doc->moveAnnot(0, before[0].index, QPointF(10, 10)));
    QVERIFY(qAbs(doc->annotations(0)[0].rect.left() - (before[0].rect.left() + 10)) < 1.0);
    QVERIFY(doc->deleteAnnot(0, before[0].index));
    QCOMPARE(doc->annotations(0).size(), 1);
    QCOMPARE(doc->annotations(0)[0].type, int(PDF_ANNOT_INK));
    doc->undo();
    QCOMPARE(doc->annotations(0).size(), 2);
    QCOMPARE(doc->annotations(0)[0].contents, QStringLiteral("note"));
}

void WaddleTests::saveKeepsRenderedPages()
{
    auto doc = openDoc(makePdf(QStringLiteral("saverender.pdf"), 2));
    const auto renderAll = [&] {
        QVector<QImage> images;
        for (int page = 0; page < 2; ++page)
            images.append(RenderQueue::render(doc.get(), page, doc->pageBounds(page), 1.5, 0, false, {}));
        return images;
    };
    const auto versions = [&] { return QVector<quint64>{doc->pageVersion(0), doc->pageVersion(1)}; };

    const auto quads = doc->highlightSelection(0, QPointF(50, 70), QPointF(500, 110));
    QVERIFY(doc->addMarkup(0, MarkupKind::Highlight, quads, QColor(255, 235, 59)));
    QVERIFY(doc->addNote(0, QPointF(400, 300), QStringLiteral("note"), QColor(255, 213, 79)));
    QVERIFY(doc->addFreeText(0, QRectF(100, 400, 250, 40), QStringLiteral("Typed text"), {QStringLiteral("Helv"), 14, Qt::black}));
    QVERIFY(doc->addInk(1, {{QPointF(100, 100), QPointF(150, 160)}}, 2.0f, Qt::red));

    // Keeping the versions is only right while a saved page looks exactly as it did.
    // Three ways to save: an incremental one, a full rewrite (after undo), and Save As.
    const auto check = [&](const std::function<void()>& save) {
        const auto imagesBefore = renderAll();
        const auto versionsBefore = versions();
        save();
        QCOMPARE(versions(), versionsBefore);
        QCOMPARE(renderAll(), imagesBefore);
    };
    check([&] { doc->save(); });
    QVERIFY(doc->addNote(1, QPointF(300, 500), QStringLiteral("more"), Qt::yellow));
    doc->undo();
    doc->redo();
    check([&] { doc->save(); });
    check([&] { doc->saveAs(m_dir.filePath(QStringLiteral("saverender2.pdf"))); });

    // An edit after a save still gets a version of its own.
    const auto saved = versions();
    QVERIFY(doc->addNote(1, QPointF(100, 600), QStringLiteral("later"), Qt::yellow));
    QCOMPARE(doc->pageVersion(0), saved[0]);
    QVERIFY(doc->pageVersion(1) > saved[1]);
}

void WaddleTests::pageCachesDropTheOldest()
{
    // MuPDF reports the unknown operator every time it reads a page, so the errors count the cache misses.
    constexpr int pages = 60;
    QStringList objects{QStringLiteral("<< /Type /Catalog /Pages 2 0 R >>"), QString()};
    QString kids;
    for (int i = 0; i < pages; ++i) {
        kids += QStringLiteral("%1 0 R ").arg(objects.size() + 1);
        objects << QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %1 0 R >>")
                       .arg(objects.size() + 2)
                << QStringLiteral("<< /Length 6 >>\nstream\nwaddle\nendstream");
    }
    objects[1] = QStringLiteral("<< /Type /Pages /Kids [%1] /Count %2 >>").arg(kids).arg(pages);
    auto doc = openDoc(writeRawPdf(QStringLiteral("counted.pdf"), objects));

    fz_context* ctx = MuContext::get();
    int reads = 0;
    void* oldUser = nullptr;
    fz_error_cb* oldErrors = fz_error_callback(ctx, &oldUser);
    fz_warning_cb* oldWarnings = fz_warning_callback(ctx, nullptr);
    fz_set_error_callback(
        ctx, [](void* n, const char* message) { *static_cast<int*>(n) += strstr(message, "'waddle'") != nullptr; },
        &reads);
    fz_set_warning_callback(ctx, nullptr, nullptr);   // it would log a line per read
    const auto restore = qScopeGuard([&] {
        fz_set_error_callback(ctx, oldErrors, oldUser);
        fz_set_warning_callback(ctx, oldWarnings, nullptr);
    });

    const auto check = [&](int limit, const std::function<void(int)>& read) {
        const auto missed = [&](int page) {
            const int before = reads;
            read(page);
            return reads != before;
        };
        for (int i = 0; i < limit; ++i) QVERIFY(missed(i));
        for (int i = 0; i < limit; ++i) QVERIFY(!missed(i));
        QVERIFY(!missed(0));       // so 1 is now the oldest
        QVERIFY(missed(limit));    // drops 1
        QVERIFY(!missed(limit));
        QVERIFY(!missed(0));
        QVERIFY(missed(1));        // drops 2
        QVERIFY(missed(2));        // drops 3
        QVERIFY(!missed(4));
        // An edit or undo changes annotations only, so nothing is read again.
        QVERIFY(doc->addNote(5, QPointF(50, 50), QStringLiteral("note"), Qt::yellow));
        for (int page : {4, 5, 6, 0, 1, 2, limit}) QVERIFY(!missed(page));
        doc->undo();
        for (int page : {4, 5, 6, 0, 1, 2, limit}) QVERIFY(!missed(page));
    };
    check(48, [&](int page) { fz_drop_display_list(ctx, doc->displayList(page)); });
    check(16, [&](int page) { doc->copySelection(page, {}, {}); });

    // A list still being drawn outlives its place in the cache, and the document.
    fz_display_list* kept = doc->displayList(0);
    for (int i = 1; i < pages; ++i) fz_drop_display_list(ctx, doc->displayList(i));
    doc.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(fz_bound_display_list(ctx, kept).x1, 200.0f);
    fz_drop_display_list(ctx, kept);
}

void WaddleTests::pageCachesFromSeveralThreads()
{
    constexpr int pages = 60;   // more than either cache holds
    auto doc = openDoc(makePdf(QStringLiteral("threads.pdf"), pages));
    const QRectF bounds = doc->pageBounds(0);
    std::atomic<int> failures{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t)
        workers.emplace_back([&, t] {
            for (int i = 0; i < 2 * pages; ++i) {
                const int page = (i * (t + 1) + t * 13) % pages;
                failures += RenderQueue::render(doc.get(), page, bounds, 0.1, 0, false, {}).isNull();
                failures += doc->search(page, QStringLiteral("page %1").arg(page + 1)).size() != 1;
            }
        });
    for (int i = 0; i < pages; ++i) {
        QVERIFY(doc->addNote(i, QPointF(50, 50), QStringLiteral("note"), Qt::yellow));
        if (i % 10 == 9) doc->undo();
    }
    for (std::thread& w : workers) w.join();
    QCOMPARE(failures.load(), 0);
}

void WaddleTests::saveAsFullRewrite()
{
    auto doc = openDoc(makePdf(QStringLiteral("orig.pdf"), 2));
    QVERIFY(doc->addNote(0, QPointF(50, 50), QStringLiteral("copy me"), Qt::yellow));
    const QString target = m_dir.filePath(QStringLiteral("copy.pdf"));
    doc->saveAs(target);
    QCOMPARE(doc->path(), target);
    QVERIFY(!doc->isModified());
    // Still usable after the reopen.
    QCOMPARE(doc->annotations(0).size(), 1);
    QVERIFY(doc->addNote(1, QPointF(50, 50), QStringLiteral("second"), Qt::yellow));
    doc->save();
    auto again = openDoc(target);
    QCOMPARE(again->annotations(0).size(), 1);
    QCOMPARE(again->annotations(1).size(), 1);
    // The original stays untouched.
    auto orig = openDoc(m_dir.filePath(QStringLiteral("orig.pdf")));
    QCOMPARE(orig->annotations(0).size(), 0);
}

void WaddleTests::encryptedDocument()
{
    // Encrypt a document with MuPDF itself.
    const QString plain = makePdf(QStringLiteral("plain.pdf"), 1);
    const QString locked = m_dir.filePath(QStringLiteral("locked.pdf"));
    {
        fz_context* ctx = MuContext::get();
        pdf_document* pdf = pdf_open_document(ctx, QFile::encodeName(plain).constData());
        pdf_write_options o = pdf_default_write_options;
        o.do_encrypt = PDF_ENCRYPT_AES_256;
        o.permissions = ~0;
        strcpy(o.upwd_utf8, "duck");
        strcpy(o.opwd_utf8, "owner");
        pdf_save_document(ctx, pdf, QFile::encodeName(locked).constData(), &o);
        pdf_drop_document(ctx, pdf);
    }
    auto doc = Document::open(locked);
    QVERIFY(doc->needsPassword());
    QVERIFY(!doc->authenticate(QStringLiteral("wrong")));
    QVERIFY(doc->authenticate(QStringLiteral("duck")));
    doc->finishOpen();
    QCOMPARE(doc->pageCount(), 1);
    QVERIFY(doc->addNote(0, QPointF(50, 50), QStringLiteral("secret"), Qt::yellow));
    doc->save();
    QVERIFY(Document::open(locked)->needsPassword());
    doc->reload();   // re-authenticates with the remembered password
    QCOMPARE(doc->annotations(0).size(), 1);
    // A full rewrite stays encrypted as well.
    QVERIFY(doc->addNote(0, QPointF(90, 50), QStringLiteral("secret too"), Qt::yellow));
    doc->undo();
    doc->redo();
    doc->save();
    QVERIFY(Document::open(locked)->needsPassword());
    QCOMPARE(doc->annotations(0).size(), 2);
}

void WaddleTests::brokenDocument()
{
    const QString good = makePdf(QStringLiteral("good.pdf"), 3);
    QFile f(good);
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QByteArray bytes = f.readAll();
    const QString broken = m_dir.filePath(QStringLiteral("broken.pdf"));
    QFile out(broken);
    QVERIFY(out.open(QIODevice::WriteOnly));
    out.write(bytes.left(bytes.size() / 3));
    out.close();
    // Must not crash: either it opens (repaired) or throws a MuError.
    try {
        auto doc = Document::open(broken);
        doc->finishOpen();
        for (int i = 0; i < doc->pageCount(); ++i)
            RenderQueue::render(doc.get(), i, doc->pageBounds(i), 0.5, 0, false, {});
    } catch (const std::exception&) {
    }
    QFile garbage(m_dir.filePath(QStringLiteral("garbage.pdf")));
    QVERIFY(garbage.open(QIODevice::WriteOnly));
    garbage.write("this is not a pdf at all");
    garbage.close();
    QVERIFY_THROWS_EXCEPTION(std::exception, {
        auto doc = Document::open(garbage.fileName());
        doc->finishOpen();
    });
}

void WaddleTests::scrolledPagePixels()
{
    auto doc = openDoc(makePdf(QStringLiteral("scroll-pixels.pdf"), 1));
    DocumentView view(doc);
    view.resize(800, 600);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    const double dpr = view.viewport()->devicePixelRatioF();
    for (double zoom : {1.0, 4.0}) {
        view.setZoom(zoom);
        view.horizontalScrollBar()->setValue(0);
        view.verticalScrollBar()->setValue(73);
        const double scale = view.logicalScale() * dpr;
        const QRect tile = zoom == 4.0 ? QRect(0, 0, 1024, 1024) : QRect();
        const QString key = RenderQueue::key(doc.get(), 0, scale, 0, false, doc->pageVersion(0), tile);
        QTRY_VERIFY(PageCache::instance().contains(key));
        const QImage page = PageCache::instance().get(key);
        QImage painted = view.viewport()->grab().toImage().convertToFormat(page.format());
        painted.setDevicePixelRatio(1);   // compare raw pixels with the cache
        const QPointF exactOrigin = view.pageViewRect(0).topLeft() * dpr;
        const QPoint origin = exactOrigin.toPoint();
        QVERIFY2((exactOrigin - origin).manhattanLength() < 1e-6, "the page is between two physical pixels");
        // The visible part must match the cached pixels exactly, even when the
        // page is tiled and on a fractional-scale screen (ctest also runs this at 125%).
        const QRect sample = QRect(origin, page.size()).intersected(painted.rect());
        QVERIFY(!sample.isEmpty());
        QCOMPARE(painted.copy(sample), page.copy(sample.translated(-origin)));
    }
}

void WaddleTests::coordinateRoundTrip()
{
    auto doc = openDoc(makePdf(QStringLiteral("coords.pdf"), 4, true));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    const QPointF samples[] = {{0, 0}, {100, 200}, {595, 842}, {300.5, 400.25}};
    for (int rot : {0, 90, 180, 270}) {
        for (double zoom : {0.5, 1.0, 1.7, 3.0}) {
            view.setRotation(rot);
            view.setZoom(zoom);
            for (int page : {0, 1, 3}) {
                for (QPointF pt : samples) {
                    const QPointF v = view.pageToView(page, pt);
                    const QPointF back = view.viewToPageOn(page, v);
                    QVERIFY2(QLineF(pt, back).length() < 1e-6,
                             qPrintable(QStringLiteral("rot %1 zoom %2 page %3").arg(rot).arg(zoom).arg(page)));
                }
                // The page's own corner maps into its view rectangle.
                const QRectF vr = view.pageViewRect(page);
                const QRectF mapped = view.pageRectToView(page, doc->pageBounds(page));
                QVERIFY(qAbs(mapped.width() - vr.width()) < 1.5 && qAbs(mapped.height() - vr.height()) < 1.5);
                QVERIFY(qAbs(mapped.left() - vr.left()) < 1.0 && qAbs(mapped.top() - vr.top()) < 1.0);
            }
        }
    }
    view.setRotation(0);
    view.setZoomMode(DocumentView::ZoomMode::FitWidth);
    view.goToPage(2);
    QCOMPARE(view.currentPage(), 2);
    int page = -1;
    view.viewToPage(QPointF(450, 30), &page);
    QCOMPARE(page, 2);
}

void WaddleTests::reloadUsesFreshRenderKeys()
{
    const QString path = makePdf(QStringLiteral("reload.pdf"), 2);
    auto doc = openDoc(path);
    const QString before = RenderQueue::key(doc.get(), 0, 1.0, 0, false, doc->pageVersion(0));
    makePdf(QStringLiteral("reload.pdf"), 3);   // the file changes on disk
    doc->reload();
    QCOMPARE(doc->pageCount(), 3);
    // Same uid, page and scale: only the version keeps the old image from being drawn.
    QVERIFY(RenderQueue::key(doc.get(), 0, 1.0, 0, false, doc->pageVersion(0)) != before);
}

void WaddleTests::failedRenameKeepsEdits()
{
    const QString path = makePdf(QStringLiteral("blocked.pdf"), 1);
    auto doc = openDoc(path);
    QVERIFY(doc->addNote(0, QPointF(50, 50), QStringLiteral("keep me"), Qt::yellow));
    doc->undo();
    doc->redo();   // forces a full rewrite, which doesn't need the original path
    // A directory in the file's place makes the final rename fail.
    QVERIFY(QFile::remove(path));
    QVERIFY(QDir().mkdir(path));
    QVERIFY_THROWS_EXCEPTION(std::exception, doc->save());
    QVERIFY(doc->isModified());
    QCOMPARE(doc->annotations(0).size(), 1);
    QVERIFY(!QFile::exists(path + QStringLiteral(".waddle-tmp")));

    QVERIFY(QDir().rmdir(path));
    doc->save();
    QVERIFY(!doc->isModified());
    auto again = openDoc(path);
    QCOMPARE(again->annotations(0).size(), 1);
}

void WaddleTests::saveKeepsSymlink()
{
    const QString real = makePdf(QStringLiteral("real.pdf"), 1);
    const QString link = m_dir.filePath(QStringLiteral("link.pdf"));
    QVERIFY(QFile::link(real, link));
    auto doc = openDoc(link);
    QVERIFY(doc->addNote(0, QPointF(50, 50), QStringLiteral("through the link"), Qt::yellow));
    doc->save();
    QVERIFY(QFileInfo(link).isSymLink());
    auto again = openDoc(real);
    QCOMPARE(again->annotations(0).size(), 1);
}

void WaddleTests::saveRefusesReadOnlyFile()
{
    const QString path = makePdf(QStringLiteral("readonly.pdf"), 1);
    auto read = [&path] {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    const QByteArray original = read();
    QVERIFY(!original.isEmpty());
    QVERIFY(QFile::setPermissions(path, QFile::ReadOwner));
    auto doc = openDoc(path);
    QVERIFY(doc->addNote(0, QPointF(50, 50), QStringLiteral("nope"), Qt::yellow));
    QVERIFY_THROWS_EXCEPTION(std::exception, doc->save());
    QVERIFY(doc->isModified());
    QCOMPARE(doc->annotations(0).size(), 1);
    QCOMPARE(read(), original);
}

void WaddleTests::saveAsOverExistingFile()
{
    const QString existing = makePdf(QStringLiteral("existing.pdf"), 1);
    const auto permissions = QFile::ReadOwner | QFile::WriteOwner;
    QVERIFY(QFile::setPermissions(existing, permissions));
    auto doc = openDoc(makePdf(QStringLiteral("source.pdf"), 2));
    QVERIFY(doc->addNote(0, QPointF(50, 50), QStringLiteral("replaced"), Qt::yellow));
    doc->saveAs(existing);
    QCOMPARE(doc->path(), existing);
    QVERIFY(!QFile::exists(existing + QStringLiteral(".waddle-tmp")));
    QVERIFY(QFile::permissions(existing).testFlags(permissions));
    QVERIFY(!QFile::permissions(existing).testFlag(QFile::ReadOther));
    auto again = openDoc(existing);
    QCOMPARE(again->pageCount(), 2);
    QCOMPARE(again->annotations(0).size(), 1);
}

void WaddleTests::fileRewrittenInPlace()
{
    const QString path = makePdf(QStringLiteral("inplace.pdf"), 2);
    const QByteArray newer = readFile(writeRawPdf(QStringLiteral("inplace-newer.pdf"), {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R >>"), QStringLiteral("<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
        QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] >>")}));
    for (bool usedUndo : {false, true}) {   // an incremental save and a full rewrite
        makePdf(QStringLiteral("inplace.pdf"), 2);
        auto untouched = openDoc(path);
        const QImage page = RenderQueue::render(untouched.get(), 1, untouched->pageBounds(1), 1.0, 0, false, {});

        auto doc = openDoc(path);
        QVERIFY(doc->addNote(0, QPointF(50, 50), QStringLiteral("keep me"), Qt::yellow));
        if (usedUndo) {
            doc->undo();
            doc->redo();
        }
        rewriteInPlace(path, newer);
        // Page 2 is read for the first time here, after the file changed.
        QCOMPARE(RenderQueue::render(doc.get(), 1, doc->pageBounds(1), 1.0, 0, false, {}), page);
        doc->save();
        QVERIFY(!isDamaged(path));
        auto again = openDoc(path);
        QCOMPARE(again->pageCount(), 2);
        QCOMPARE(again->annotations(0).size(), 1);
        QCOMPARE(RenderQueue::render(again.get(), 1, again->pageBounds(1), 1.0, 0, false, {}), page);
    }
}

void WaddleTests::failedSaveForcesFullRewrite()
{
    // The changes fail to be written only when the file is closed, or on the way.
    for (int length : {10, 50000}) {
        const QString path = makePdf(QStringLiteral("diskfull.pdf"), 2);
        const QByteArray original = readFile(path);
        auto doc = openDoc(path);
        QVERIFY(doc->addNote(0, QPointF(50, 50), QString(length, QLatin1Char('x')), Qt::yellow));
        {
            FileSizeLimit full(original.size() + 10);   // room for a copy, not for the changes
            QVERIFY_THROWS_EXCEPTION(std::exception, doc->save());
        }
        QVERIFY(doc->isModified());
        QCOMPARE(readFile(path), original);
        QVERIFY(!QFile::exists(path + QStringLiteral(".waddle-tmp")));
        QVERIFY(doc->addNote(0, QPointF(90, 50), QStringLiteral("after the failure"), Qt::yellow));
        doc->save();
        QVERIFY(!doc->isModified());
        QVERIFY(!isDamaged(path));

        // The document survives a failed Save As as well.
        QVERIFY(doc->addNote(1, QPointF(50, 50), QStringLiteral("second page"), Qt::yellow));
        const QString other = m_dir.filePath(QStringLiteral("diskfull-copy.pdf"));
        {
            FileSizeLimit full(1000);
            QVERIFY_THROWS_EXCEPTION(std::exception, doc->saveAs(other));
        }
        QCOMPARE(doc->path(), path);
        QVERIFY(!QFile::exists(other) && !QFile::exists(other + QStringLiteral(".waddle-tmp")));
        doc->save();
        QVERIFY(!isDamaged(path));
        auto again = openDoc(path);
        QCOMPARE(again->annotations(0).size(), 2);
        QCOMPARE(again->annotations(0)[0].contents.size(), length);
        QCOMPARE(again->annotations(1).size(), 1);
    }
}

void WaddleTests::saveAsksBeforeReplacingNewerFile()
{
    const QString path = makePdf(QStringLiteral("conflict.pdf"), 2);
    const QByteArray newer = readFile(makePdf(QStringLiteral("conflict-newer.pdf"), 5));
    const QString copy = m_dir.filePath(QStringLiteral("conflict-copy.pdf"));

    // Answers the dialogs that open: the button with this role, and `copy` for a file dialog.
    QVector<QMessageBox::ButtonRole> answers;
    QStringList asked;
    QTimer clicker;
    clicker.setInterval(20);
    connect(&clicker, &QTimer::timeout, this, [&] {
        QWidget* dialog = QApplication::activeModalWidget();
        if (auto* files = qobject_cast<QFileDialog*>(dialog)) {
            files->findChild<QLineEdit*>()->setText(copy);
            QMetaObject::invokeMethod(files, "accept");
        } else if (auto* box = qobject_cast<QMessageBox*>(dialog)) {
            asked << box->windowTitle();
            const auto role = answers.isEmpty() ? QMessageBox::RejectRole : answers.takeFirst();
            for (QAbstractButton* b : box->buttons())
                if (box->buttonRole(b) == role) return b->click();
            box->reject();
        }
    });
    clicker.start();

    const auto openWithNote = [&] {
        makePdf(QStringLiteral("conflict.pdf"), 2);
        std::unique_ptr<DocumentTab> tab(DocumentTab::open(path, nullptr));
        tab->document()->addNote(0, QPointF(50, 50), QStringLiteral("mine"), Qt::yellow);
        return tab;
    };

    // Nothing changed on disk: no question.
    auto tab = openWithNote();
    QVERIFY(tab->save());
    QCOMPARE(asked, QStringList());
    // Our own save is not a change either.
    QVERIFY(tab->document()->addNote(0, QPointF(90, 50), QStringLiteral("mine too"), Qt::yellow));
    QVERIFY(tab->save());
    QCOMPARE(asked, QStringList());

    // Cancel leaves both the newer file and the edits alone.
    tab = openWithNote();
    rewriteInPlace(path, newer);
    answers = {QMessageBox::RejectRole};
    QVERIFY(!tab->save());
    QCOMPARE(asked.size(), 1);
    QCOMPARE(readFile(path), newer);
    QVERIFY(tab->isModified());

    // Cancel after choosing Save in the close prompt keeps the tab open.
    asked.clear();
    answers = {QMessageBox::AcceptRole, QMessageBox::RejectRole};
    QVERIFY(!tab->maybeSave());
    QCOMPARE(asked.size(), 2);
    QCOMPARE(readFile(path), newer);
    QVERIFY(tab->isModified());

    // Save As leaves the newer file and moves the tab to the new one.
    asked.clear();
    answers = {QMessageBox::AcceptRole};
    QVERIFY(tab->save());
    QCOMPARE(asked.size(), 1);
    QCOMPARE(readFile(path), newer);
    QCOMPARE(tab->path(), copy);
    QVERIFY(!isDamaged(copy));

    // Overwrite, with a file that was replaced by a rename this time.
    asked.clear();
    tab = openWithNote();
    const QString replacement = m_dir.filePath(QStringLiteral("conflict-replacement.pdf"));
    rewriteInPlace(replacement, newer);
    QVERIFY(QFile::remove(path) && QFile::rename(replacement, path));
    answers = {QMessageBox::DestructiveRole};
    QVERIFY(tab->save());
    QCOMPARE(asked.size(), 1);
    QCOMPARE(tab->document()->pageCount(), 2);
    QCOMPARE(tab->document()->annotations(0).size(), 1);
    QVERIFY(!isDamaged(path));

    // Only different contents count, not a new time or inode.
    const QByteArray saved = readFile(path);
    QTest::qWait(20);   // file times are only this exact
    rewriteInPlace(path, saved);
    QVERIFY(!tab->document()->changedOnDisk());
    rewriteInPlace(path, QByteArray(saved.size(), 'x'));
    QVERIFY(tab->document()->changedOnDisk());
    rewriteInPlace(path, saved);

    // A file that is gone has nothing to lose: the save puts it back.
    asked.clear();
    QVERIFY(tab->document()->addNote(1, QPointF(50, 50), QStringLiteral("again"), Qt::yellow));
    QVERIFY(QFile::remove(path));
    QVERIFY(tab->save());
    QCOMPARE(asked, QStringList());
    QVERIFY(!isDamaged(path));
}

void WaddleTests::fallbackCacheIsBounded()
{
    PageCache& cache = PageCache::instance();
    const QString prefix = QStringLiteral("999999:");
    auto key = [&prefix](int page) { return prefix + QStringLiteral("%1:0:0:fallback").arg(page); };
    QImage page(1200, 1200, QImage::Format_RGB32);   // 1.44 MP: stays this size, about 6 MB
    page.fill(Qt::white);
    for (int i = 0; i < 200; ++i) {
        cache.setFallback(key(i), page);
        QVERIFY(cache.fallbackBytes() <= PageCache::kFallbackBudget);
    }
    QVERIFY(cache.fallback(key(0)).isNull());
    QVERIFY(!cache.fallback(key(199)).isNull());
    // Replacing an entry doesn't count it twice.
    const qint64 bytes = cache.fallbackBytes();
    cache.setFallback(key(199), page);
    QCOMPARE(cache.fallbackBytes(), bytes);
    cache.removeDocument(999999);
    QVERIFY(cache.fallback(key(199)).isNull());
    QVERIFY(cache.fallbackBytes() < bytes);
}

void WaddleTests::imageCacheDropsTheOldest()
{
    PageCache& cache = PageCache::instance();
    const auto key = [](int i) { return QStringLiteral("999998:%1").arg(i); };
    const auto held = [&](int count) {
        QVector<int> out;
        for (int i = 0; i < count; ++i)
            if (cache.contains(key(i))) out << i;
        return out;
    };
    const QImage tenth(2560, 3072, QImage::Format_RGB32);   // exactly a tenth of the budget
    QCOMPARE(tenth.sizeInBytes() * 10, PageCache::kBudget);
    for (int i = 0; i < 10; ++i) cache.insert(key(i), tenth);
    QCOMPARE(held(10), QVector<int>({0, 1, 2, 3, 4, 5, 6, 7, 8, 9}));
    cache.insert(key(5), tenth);   // replacing an image needs no extra room
    QCOMPARE(held(10), QVector<int>({0, 1, 2, 3, 4, 5, 6, 7, 8, 9}));

    // Reading an image makes it recent. Asking whether it's there doesn't.
    QVERIFY(!cache.get(key(0)).isNull());
    QVERIFY(cache.contains(key(1)));
    cache.insert(key(10), tenth);
    QCOMPARE(held(11), QVector<int>({0, 2, 3, 4, 5, 6, 7, 8, 9, 10}));
    for (int i = 11; i < 18; ++i) cache.insert(key(i), tenth);
    QCOMPARE(held(18), QVector<int>({0, 5, 10, 11, 12, 13, 14, 15, 16, 17}));

    // An image over the whole budget is still kept until the next one, or the
    // view that needs it would render it again and again.
    const QImage oversized(2560, 32000, QImage::Format_RGB32);
    QVERIFY(oversized.sizeInBytes() > PageCache::kBudget);
    cache.insert(key(18), oversized);
    QCOMPARE(held(19), QVector<int>({18}));
    QCOMPARE(cache.get(key(18)).size(), oversized.size());
    cache.insert(key(18), oversized);
    QCOMPARE(held(19), QVector<int>({18}));
    cache.insert(key(19), tenth);
    QCOMPARE(held(20), QVector<int>({19}));

    // Closing a document drops its images only: 99999 isn't 999998.
    cache.insert(QStringLiteral("99999:0"), tenth);
    cache.removeDocument(99999);
    QVERIFY(!cache.contains(QStringLiteral("99999:0")));
    QCOMPARE(held(20), QVector<int>({19}));
    cache.removeDocument(999998);
    QCOMPARE(held(20), QVector<int>());
}

void WaddleTests::imageCacheFromSeveralThreads()
{
    PageCache& cache = PageCache::instance();
    std::atomic<int> failures{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t)
        workers.emplace_back([&, t] {
            QImage image(1000, 1000, QImage::Format_RGB32);   // 4 MB, so the threads evict each other's
            image.fill(QColor(t, t, t));
            for (int i = 0; i < 500; ++i) {
                const QString key = QStringLiteral("%1:%2").arg(999990 + t).arg(i % 50);
                cache.insert(key, image);
                cache.setFallback(key, image);
                for (const QImage& got : {cache.get(key), cache.fallback(key)})
                    failures += !got.isNull() && got.pixelColor(999, 999) != QColor(t, t, t);
                if (i % 100 == 99) cache.removeDocument(999990 + t);
            }
        });
    for (std::thread& w : workers) w.join();
    QCOMPARE(failures.load(), 0);
    QVERIFY(cache.fallbackBytes() <= PageCache::kFallbackBudget);
}

void WaddleTests::failedRenderIsNotRepeated()
{
    // The page tree claims a page that doesn't exist.
    auto doc = openDoc(writeRawPdf(QStringLiteral("missing-page.pdf"), {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R >>"), QStringLiteral("<< /Type /Pages /Kids [3 0 R] /Count 2 >>"),
        QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>")}));
    QCOMPARE(doc->pageCount(), 2);
    static std::atomic<int> failures;
    failures = 0;
    const QtMessageHandler old = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& message) {
        failures += message.startsWith(QLatin1String("Cannot load page 2"));
    });
    DocumentView view(doc);
    view.resize(800, 600);
    view.show();
    view.goToPage(1);
    QTest::qWait(500);
    qInstallMessageHandler(old);
    QVERIFY(failures > 0);
    QVERIFY2(failures <= 3, qPrintable(QString::number(failures)));   // one per zoom the view had while opening
}

void WaddleTests::rendersAnswerEveryOwner()
{
    auto doc = openDoc(makePdf(QStringLiteral("owners.pdf"), 1));
    RenderQueue::Request r;
    r.doc = doc;
    r.boundsPt = doc->pageBounds(0);
    r.scale = 4;
    r.version = doc->pageVersion(0);
    QObject first, second;
    int answers = 0;
    // A presentation that closes while its page renders, and the next one.
    r.generation = std::make_shared<std::atomic<int>>(0);
    RenderQueue::instance().request(r, &first, [] {});
    ++*r.generation;
    r.generation = std::make_shared<std::atomic<int>>(0);
    RenderQueue::instance().request(r, &second, [&] { ++answers; });
    QTRY_COMPARE(answers, 1);
}

void WaddleTests::thumbnailsKeepTheBiggerPlaceholder()
{
    auto doc = openDoc(makePdf(QStringLiteral("placeholder.pdf"), 1));
    QObject owner;
    const auto render = [&](double scale, int priority) {
        RenderQueue::Request r;
        r.doc = doc;
        r.boundsPt = doc->pageBounds(0);
        r.scale = scale;
        r.version = doc->pageVersion(0);
        r.priority = priority;
        r.generation = std::make_shared<std::atomic<int>>(0);
        bool done = false;
        RenderQueue::instance().request(r, &owner, [&] { done = true; });
        return QTest::qWaitFor([&] { return done; });
    };
    const auto width = [&] {
        return PageCache::instance().fallback(RenderQueue::pageKey(doc.get(), 0, 0, false)).width();
    };
    QVERIFY(render(0.2, RenderQueue::Thumbnail));
    QCOMPARE(width(), 119);   // better than nothing
    QVERIFY(render(1, RenderQueue::Visible));
    QCOMPARE(width(), 595);
    QVERIFY(render(0.21, RenderQueue::Thumbnail));
    QCOMPARE(width(), 595);
}

void WaddleTests::fileWatchSurvivesSlowRebuild()
{
    const QString path = makePdf(QStringLiteral("rebuilt.pdf"), 2);
    QScopedPointer<DocumentTab> tab(DocumentTab::open(path, nullptr));
    QVERIFY(tab);
    QVERIFY(QFile::remove(path));
    QTest::qWait(2500);   // the file stays away for longer than a single retry
    makePdf(QStringLiteral("rebuilt.pdf"), 3);
    QTRY_COMPARE_WITH_TIMEOUT(tab->document()->pageCount(), 3, 5000);
}

void WaddleTests::failedReloadKeepsTheDocument()
{
    const QString path = makePdf(QStringLiteral("halfwritten.pdf"), 2);
    const QByteArray good = readFile(path);
    auto doc = openDoc(path);
    const QImage page = RenderQueue::render(doc.get(), 1, doc->pageBounds(1), 1.0, 0, false, {});
    const QByteArray noPages = readFile(writeRawPdf(QStringLiteral("nopages.pdf"), {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R >>"), QStringLiteral("<< /Type /Pages /Kids [] /Count 0 >>")}));
    for (const QByteArray& bad : {QByteArray(), good.left(300), noPages}) {
        rewriteInPlace(path, bad);
        QVERIFY_THROWS_EXCEPTION(std::exception, doc->reload());
        QCOMPARE(doc->pageCount(), 2);
        QCOMPARE(RenderQueue::render(doc.get(), 1, doc->pageBounds(1), 1.0, 0, false, {}), page);
        QVERIFY(doc->changedOnDisk());   // saving still asks
    }
    QVERIFY(doc->addNote(0, QPointF(50, 50), QStringLiteral("note"), Qt::yellow));
    doc->save();
    QVERIFY(!isDamaged(path));
    QCOMPARE(openDoc(path)->annotations(0).size(), 1);
}

void WaddleTests::reloadKeepsThePlace()
{
    const QString outlined = m_dir.filePath(QStringLiteral("place.pdf"));
    const auto write = [&](int pages) {
        QStringList objects{QStringLiteral("<< /Type /Catalog /Pages 2 0 R /Outlines 3 0 R >>"), QString(),
                            QStringLiteral("<< /First 4 0 R /Last 4 0 R /Count 1 >>"),
                            QStringLiteral("<< /Title (Chapter) /Parent 3 0 R /Dest [5 0 R /Fit] >>")};
        QString kids;
        for (int i = 0; i < pages; ++i) {
            kids += QStringLiteral("%1 0 R ").arg(i + 5);
            objects << QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>");
        }
        objects[1] = QStringLiteral("<< /Type /Pages /Kids [%1] /Count %2 >>").arg(kids).arg(pages);
        writeRawPdf(QStringLiteral("place.pdf"), objects);
    };
    write(5);
    std::unique_ptr<DocumentTab> tab(DocumentTab::open(outlined, nullptr));
    auto* sidebar = tab->findChild<QTabWidget*>();
    QCOMPARE(sidebar->currentIndex(), 1);   // the outline, at first
    sidebar->setCurrentIndex(0);
    tab->resize(1000, 600);
    tab->show();
    QVERIFY(QTest::qWaitForWindowExposed(tab.get()));
    tab->view()->goToPage(2);
    QScrollBar* bar = tab->view()->verticalScrollBar();
    bar->setValue(bar->value() + 300);
    const int place = bar->value();
    write(6);   // the tab notices
    QTRY_COMPARE(tab->document()->pageCount(), 6);
    QCOMPARE(bar->value(), place);
    QCOMPARE(sidebar->currentIndex(), 0);
    write(2);
    QTRY_COMPARE(tab->document()->pageCount(), 2);
    QCOMPARE(tab->view()->currentPage(), 1);   // page 3 is gone: the last one
}

void WaddleTests::reloadKeepsTheOutlineOpen()
{
    // Chapters with two sections of the same name, which have one entry each.
    const auto write = [&](const QStringList& chapters) {
        const int n = int(chapters.size());
        QStringList objects{QStringLiteral("<< /Type /Catalog /Pages 2 0 R /Outlines 4 0 R >>"),
                            QStringLiteral("<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
                            QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>"),
                            QStringLiteral("<< /First 5 0 R /Last %1 0 R /Count %2 >>").arg(5 * n).arg(n)};
        for (int i = 0; i < n; ++i) {
            const int at = 5 + 5 * i;   // the chapter, its sections, and what is in them
            const auto entry = [&](const QString& title, int parent, int next, int first, int last) {
                QString o = QStringLiteral("<< /Title (%1) /Parent %2 0 R /Dest [3 0 R /Fit]").arg(title).arg(parent);
                if (next) o += QStringLiteral(" /Next %1 0 R").arg(next);
                if (first) o += QStringLiteral(" /First %1 0 R /Last %2 0 R /Count -1").arg(first).arg(last);
                return o + QStringLiteral(" >>");
            };
            objects << entry(chapters[i], 4, i + 1 < n ? at + 5 : 0, at + 1, at + 2)
                    << entry(QStringLiteral("Section"), at, at + 2, at + 3, at + 3)
                    << entry(QStringLiteral("Section"), at, 0, at + 4, at + 4)
                    << entry(QStringLiteral("Detail"), at + 1, 0, 0, 0) << entry(QStringLiteral("Detail"), at + 2, 0, 0, 0);
        }
        return writeRawPdf(QStringLiteral("outline.pdf"), objects);
    };
    QStringList chapters;
    for (int i = 0; i < 40; ++i) chapters << QStringLiteral("Chapter %1").arg(i);
    std::unique_ptr<DocumentTab> tab(DocumentTab::open(write(chapters), nullptr));
    tab->resize(1000, 400);
    tab->show();
    QVERIFY(QTest::qWaitForWindowExposed(tab.get()));
    auto* tree = tab->findChild<QTreeView*>();
    const auto entry = [&](const QString& chapter, int section) {
        for (int row = 0; row < tree->model()->rowCount(); ++row) {
            const QModelIndex i = tree->model()->index(row, 0);
            if (i.data().toString() == chapter) return section < 0 ? i : tree->model()->index(section, 0, i);
        }
        return QModelIndex();
    };
    QCOMPARE(tree->model()->rowCount(), 40);
    QVERIFY(!tree->isExpanded(entry(QStringLiteral("Chapter 3"), -1)));
    tree->expand(entry(QStringLiteral("Chapter 3"), -1));
    tree->expand(entry(QStringLiteral("Chapter 3"), 1));
    tree->setCurrentIndex(entry(QStringLiteral("Chapter 3"), 1));
    tree->verticalScrollBar()->setValue(7);

    chapters.insert(20, QStringLiteral("New"));
    write(chapters);
    tab->document()->reload();
    QCOMPARE(tree->model()->rowCount(), 41);
    QVERIFY(tree->isExpanded(entry(QStringLiteral("Chapter 3"), -1)));
    QVERIFY(!tree->isExpanded(entry(QStringLiteral("Chapter 3"), 0)));
    QVERIFY(tree->isExpanded(entry(QStringLiteral("Chapter 3"), 1)));
    QVERIFY(!tree->isExpanded(entry(QStringLiteral("Chapter 4"), -1)));
    QVERIFY(!tree->isExpanded(entry(QStringLiteral("New"), -1)));
    QCOMPARE(tree->currentIndex(), entry(QStringLiteral("Chapter 3"), 1));
    QCOMPARE(tree->verticalScrollBar()->value(), 7);

    // The chapters of a short outline start open. One that was closed stays closed.
    tab.reset(DocumentTab::open(write(chapters.mid(0, 4)), nullptr));
    tree = tab->findChild<QTreeView*>();
    QVERIFY(tree->isExpanded(entry(QStringLiteral("Chapter 1"), -1)));
    QVERIFY(!tree->isExpanded(entry(QStringLiteral("Chapter 1"), 0)));
    tree->collapse(entry(QStringLiteral("Chapter 1"), -1));
    write(chapters.mid(0, 6));
    tab->document()->reload();
    QVERIFY(!tree->isExpanded(entry(QStringLiteral("Chapter 1"), -1)));
    QVERIFY(tree->isExpanded(entry(QStringLiteral("Chapter 2"), -1)));
    QVERIFY(tree->isExpanded(entry(QStringLiteral("Chapter 5"), -1)));
}

void WaddleTests::reloadRepeatsTheSearch()
{
    const QString path = makePdf(QStringLiteral("research.pdf"), 6);
    std::unique_ptr<DocumentTab> tab(DocumentTab::open(path, nullptr));
    tab->resize(1000, 600);
    tab->show();
    QVERIFY(QTest::qWaitForWindowExposed(tab.get()));
    SearchController* search = tab->view()->search();
    search->start(QStringLiteral("hello waddle"), 0);
    QTRY_VERIFY(!search->isRunning());
    QCOMPARE(search->count(), 6);
    tab->view()->goToPage(2);
    const int place = tab->view()->verticalScrollBar()->value() + 100;
    tab->view()->verticalScrollBar()->setValue(place);
    makePdf(QStringLiteral("research.pdf"), 4);
    tab->document()->reload();
    QTRY_VERIFY(!search->isRunning());
    QCOMPARE(search->count(), 4);
    QCOMPARE(search->current()->page, 2);
    QCOMPARE(tab->view()->verticalScrollBar()->value(), place);
    // No search is started by a reload after the bar was closed.
    search->clear();
    tab->document()->reload();
    QVERIFY(!search->isRunning());
}

void WaddleTests::reloadWaitsForTheUser()
{
    const QString path = makePdf(QStringLiteral("busy.pdf"), 1);
    {
        auto doc = openDoc(path);
        QVERIFY(doc->addNote(0, QPointF(100, 100), QStringLiteral("old"), Qt::yellow));
        doc->save();
    }
    std::unique_ptr<DocumentTab> tab(DocumentTab::open(path, nullptr));
    AnnotationController* annots = tab->view()->annotations();

    // A note is being edited while another program rewrites the file.
    annots->selectAnnotation(0, 0);
    QTimer::singleShot(0, this, [&] {
        makePdf(QStringLiteral("busy.pdf"), 3);
        QTest::qWait(1000);
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        dialog->findChild<QPlainTextEdit*>()->setPlainText(QStringLiteral("new"));
        dialog->accept();
    });
    annots->editSelectedNote();
    QTest::qWait(1000);   // modified now, so it isn't reloaded either
    QCOMPARE(tab->document()->pageCount(), 1);
    QCOMPARE(tab->document()->annotations(0)[0].contents, QStringLiteral("new"));

    // A text box that is still open, then given up.
    tab.reset(DocumentTab::open(path, nullptr));
    annots = tab->view()->annotations();
    annots->beginTextBox(0, QPointF(100, 100));
    annots->endTextBox();
    makePdf(QStringLiteral("busy.pdf"), 2);
    QTest::qWait(1000);
    QVERIFY(annots->isEditingTextBox());
    QCOMPARE(tab->document()->pageCount(), 3);
    annots->cancelTextBox();
    QTRY_COMPARE(tab->document()->pageCount(), 2);

    // A mouse button that is held down.
    tab->resize(900, 700);
    tab->show();
    QVERIFY(QTest::qWaitForWindowExposed(tab.get()));
    QWidget* viewport = tab->view()->viewport();
    const QPoint pos = viewport->mapTo(tab.get(), viewport->rect().center());
    QTest::mousePress(tab->windowHandle(), Qt::LeftButton, {}, pos);
    makePdf(QStringLiteral("busy.pdf"), 4);
    QTest::qWait(1000);
    QCOMPARE(tab->document()->pageCount(), 2);
    QTest::mouseRelease(tab->windowHandle(), Qt::LeftButton, {}, pos);
    QTRY_COMPARE(tab->document()->pageCount(), 4);

    // A press whose release went to a dialog.
    sendMouse(*tab->view(), QEvent::MouseButtonPress, viewport->rect().center(), Qt::LeftButton, Qt::LeftButton);
    makePdf(QStringLiteral("busy.pdf"), 5);
    QTRY_COMPARE(tab->document()->pageCount(), 5);
}

void WaddleTests::changeRightAfterSaveIsReloaded()
{
    const QString path = makePdf(QStringLiteral("quick.pdf"), 2);
    const QByteArray newer = readFile(makePdf(QStringLiteral("quick-newer.pdf"), 5));
    std::unique_ptr<DocumentTab> tab(DocumentTab::open(path, nullptr));
    QSignalSpy reloaded(tab->document(), &Document::reloaded);
    QVERIFY(tab->document()->addNote(0, QPointF(50, 50), QStringLiteral("note"), Qt::yellow));
    QVERIFY(tab->save());
    QTest::qWait(700);
    QCOMPARE(reloaded.count(), 0);   // our own save is no reason to reload
    rewriteInPlace(path, newer);
    QTRY_COMPARE(tab->document()->pageCount(), 5);
}

void WaddleTests::sidebarFollowsLateLabels()
{
    // Over 300 pages, the labels are read in the background.
    QStringList objects{QStringLiteral("<< /Type /Catalog /Pages 2 0 R /Outlines 313 0 R "
                                       "/PageLabels << /Nums [0 << /S /r >> 16 << /S /D >>] >> >>"),
                        QString()};
    QString kids;
    for (int i = 0; i < 310; ++i) {
        kids += QStringLiteral("%1 0 R ").arg(i + 3);
        objects << QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>");
    }
    objects[1] = QStringLiteral("<< /Type /Pages /Kids [%1] /Count 310 >>").arg(kids);
    objects << QStringLiteral("<< /First 314 0 R /Last 314 0 R /Count 1 >>")
            << QStringLiteral("<< /Title (Intro) /Parent 313 0 R /Dest [19 0 R /Fit] >>");
    const QString path = writeRawPdf(QStringLiteral("late-labels.pdf"), objects);
    Settings::setBookmarks(path, {16});
    std::unique_ptr<DocumentTab> tab(DocumentTab::open(path, nullptr));
    auto* sidebar = tab->findChild<QTabWidget*>();
    QTRY_COMPARE(qobject_cast<QListWidget*>(sidebar->widget(2))->item(0)->text(), QStringLiteral("Page 1"));
    const QAbstractItemModel* outline = qobject_cast<QTreeView*>(sidebar->widget(1))->model();
    QCOMPARE(outline->index(0, 0).data(Qt::ToolTipRole).toString(), QStringLiteral("Intro (page 1)"));
}

void WaddleTests::saveCommitsOpenTextBox()
{
    const QString path = makePdf(QStringLiteral("textbox.pdf"), 1);
    QScopedPointer<DocumentTab> tab(DocumentTab::open(path, nullptr));
    QVERIFY(tab);
    AnnotationController* annots = tab->view()->annotations();
    annots->beginTextBox(0, QPointF(100, 100));
    annots->updateTextBox(QPointF(300, 160));
    annots->endTextBox();
    auto* editor = tab->view()->viewport()->findChild<QTextEdit*>();
    QVERIFY(editor);
    editor->setPlainText(QStringLiteral("still being typed"));
    QVERIFY(!tab->isModified());
    QVERIFY(tab->hasUnsavedWork());
    QVERIFY(tab->save());
    QVERIFY(!tab->hasUnsavedWork());
    auto again = openDoc(path);
    const auto saved = again->annotations(0);
    QCOMPARE(saved.size(), 1);
    QCOMPARE(saved[0].contents, QStringLiteral("still being typed"));

    // Saving leaves the view where it was.
    tab->resize(800, 600);
    tab->show();
    QVERIFY(QTest::qWaitForWindowExposed(tab.get()));
    tab->view()->verticalScrollBar()->setValue(100);
    QVERIFY(tab->document()->addNote(0, QPointF(50, 50), QStringLiteral("note"), Qt::yellow));
    QVERIFY(tab->save());
    QCOMPARE(tab->view()->verticalScrollBar()->value(), 100);
}

void WaddleTests::leavingTextBoxKeepsTheNewFocus()
{
    std::unique_ptr<DocumentTab> tab(DocumentTab::open(makePdf(QStringLiteral("focus.pdf"), 1), nullptr));
    tab->resize(1000, 700);
    tab->show();
    QVERIFY(QTest::qWaitForWindowActive(tab.get()));
    AnnotationController* annots = tab->view()->annotations();
    const auto type = [&] {
        annots->beginTextBox(0, QPointF(100, 100));
        annots->endTextBox();
        auto* editor = qobject_cast<QTextEdit*>(QApplication::focusWidget());
        QVERIFY(editor);
        editor->setPlainText(QStringLiteral("text"));
    };
    type();
    tab->showSearch();
    QVERIFY(!annots->isEditingTextBox());
    QCOMPARE(tab->document()->annotations(0).size(), 1);
    QVERIFY(qobject_cast<QLineEdit*>(QApplication::focusWidget()));

    type();
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(tab->document()->annotations(0).size(), 2);
    QCOMPARE(QApplication::focusWidget(), tab->view());
}

void WaddleTests::textBoxContextMenu()
{
    DocumentView view(openDoc(makePdf(QStringLiteral("boxmenu.pdf"), 1)));
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    AnnotationController* annots = view.annotations();
    annots->beginTextBox(0, QPointF(100, 100));
    annots->endTextBox();
    QGuiApplication::clipboard()->setText(QStringLiteral("pasted"));
    QWidget* editor = view.viewport()->findChild<QTextEdit*>();
    QTimer::singleShot(100, this, [] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        QVERIFY(menu);
        for (QAction* a : menu->actions())
            if (a->objectName() == QLatin1String("edit-paste")) a->trigger();
        menu->close();
    });
    const QPoint pos(5, 5);
    QWidget* target = qobject_cast<QTextEdit*>(editor)->viewport();
    QContextMenuEvent open(QContextMenuEvent::Mouse, pos, target->mapToGlobal(pos));
    QApplication::sendEvent(target, &open);
    QTest::qWait(300);
    QVERIFY(annots->isEditingTextBox());
    QCOMPARE(qobject_cast<QTextEdit*>(editor)->toPlainText(), QStringLiteral("pasted"));

    // Any other menu still ends the editing.
    QMenu other(&view);
    other.addAction(QStringLiteral("Other"));
    other.popup(QPoint(10, 10));
    QVERIFY(!annots->isEditingTextBox());
    other.close();
    QCOMPARE(view.document()->annotations(0).size(), 1);
}

namespace {
const TextStyle kHelv14{QStringLiteral("Helv"), 14, Qt::black};

// Through the window, like a real mouse, because Qt moves the focus on the way.
void dragMouse(QWidget& window, const DocumentView& view, QPointF from, QPointF to)
{
    const auto at = [&](QPointF p) { return view.viewport()->mapTo(&window, p.toPoint()); };
    QTest::mousePress(window.windowHandle(), Qt::LeftButton, {}, at(from));
    QTest::mouseMove(window.windowHandle(), at((from + to) / 2));
    QTest::mouseMove(window.windowHandle(), at(to));
    QTest::mouseRelease(window.windowHandle(), Qt::LeftButton, {}, at(to));
}

void clickMouse(QWidget& window, const DocumentView& view, QPointF pos)
{
    QTest::mouseClick(window.windowHandle(), Qt::LeftButton, {}, view.viewport()->mapTo(&window, pos.toPoint()));
}

QTextEdit* openTextBox(const DocumentView& view)
{
    return view.annotations()->isEditingTextBox() ? qobject_cast<QTextEdit*>(QApplication::focusWidget()) : nullptr;
}

bool near(const QRectF& a, const QRectF& b, double tolerance = 1.5)
{
    return std::abs(a.left() - b.left()) < tolerance && std::abs(a.top() - b.top()) < tolerance &&
           std::abs(a.right() - b.right()) < tolerance && std::abs(a.bottom() - b.bottom()) < tolerance;
}
}

void WaddleTests::textBoxToolEditsExistingBoxes()
{
    auto doc = openDoc(makePdf(QStringLiteral("boxedit.pdf"), 1));
    QVERIFY(doc->addFreeText(0, QRectF(300, 40, 150, 30), QStringLiteral("First"), kHelv14));
    doc->save();
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    view.setTool(ToolMode::FreeText);
    const QPointF onBox = view.pageToView(0, QPointF(310, 50));

    // Looking at a box changes nothing.
    clickMouse(view, view, onBox);
    QVERIFY(openTextBox(view));
    QCOMPARE(openTextBox(view)->toPlainText(), QStringLiteral("First"));
    QTest::keyClick(openTextBox(view), Qt::Key_Return, Qt::ControlModifier);
    QVERIFY(!doc->isModified());

    clickMouse(view, view, onBox);
    QTest::keyClick(openTextBox(view), Qt::Key_End, Qt::ControlModifier);
    QTest::keyClicks(openTextBox(view), QStringLiteral(" box"));
    QTest::keyClick(openTextBox(view), Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(doc->annotations(0).size(), 1);
    QCOMPARE(doc->annotations(0)[0].contents, QStringLiteral("First box"));
    QCOMPARE(doc->annotations(0)[0].box, QRectF(300, 40, 150, 30));
    doc->undo();   // one step
    QCOMPARE(doc->annotations(0)[0].contents, QStringLiteral("First"));
    QVERIFY(!doc->canUndo());

    // Escape gives the edit up.
    clickMouse(view, view, onBox);
    QTest::keyClicks(openTextBox(view), QStringLiteral("nothing"));
    QTest::keyClick(openTextBox(view), Qt::Key_Escape);
    QCOMPARE(doc->annotations(0)[0].contents, QStringLiteral("First"));

    // A box without text goes away.
    clickMouse(view, view, onBox);
    openTextBox(view)->clear();
    QTest::keyClick(openTextBox(view), Qt::Key_Return, Qt::ControlModifier);
    QVERIFY(doc->annotations(0).isEmpty());
}

void WaddleTests::textBoxClickBesideFinishes()
{
    auto doc = openDoc(makePdf(QStringLiteral("boxbeside.pdf"), 1));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    view.setTool(ToolMode::FreeText);
    const QPointF a = view.pageToView(0, QPointF(80, 50)), b = view.pageToView(0, QPointF(80, 300));
    clickMouse(view, view, a);
    QVERIFY(openTextBox(view));
    clickMouse(view, view, b);   // nothing typed yet: the box goes where the user wants it
    QVERIFY(openTextBox(view));
    QVERIFY(openTextBox(view)->geometry().contains(b.toPoint()));
    QTest::keyClicks(openTextBox(view), QStringLiteral("text"));
    clickMouse(view, view, a);
    QVERIFY(!view.annotations()->isEditingTextBox());
    QCOMPARE(doc->annotations(0).size(), 1);
    clickMouse(view, view, a);
    QVERIFY(openTextBox(view));
}

void WaddleTests::textBoxFromContextMenu()
{
    auto doc = openDoc(makePdf(QStringLiteral("boxfrommenu.pdf"), 1));
    QVERIFY(doc->addFreeText(0, QRectF(300, 40, 150, 30), QStringLiteral("Menu"), kHelv14));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    QTimer::singleShot(100, this, [] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        QVERIFY(menu);
        for (QAction* a : menu->actions())
            if (a->text() == QStringLiteral("Edit Text…")) menu->setActiveAction(a);
        QTest::keyClick(menu, Qt::Key_Return);
    });
    const QPoint pos = view.pageToView(0, QPointF(320, 55)).toPoint();
    QContextMenuEvent open(QContextMenuEvent::Mouse, pos, view.viewport()->mapToGlobal(pos));
    QApplication::sendEvent(view.viewport(), &open);
    QTest::qWait(50);
    QVERIFY(openTextBox(view));
    QCOMPARE(openTextBox(view)->toPlainText(), QStringLiteral("Menu"));
}

void WaddleTests::textBoxFollowsScrollingAndZoom()
{
    auto doc = openDoc(makePdf(QStringLiteral("boxfollows.pdf"), 2));
    const QRectF box(100, 250, 200, 40);
    QVERIFY(doc->addFreeText(0, box, QStringLiteral("Follow"), kHelv14));
    doc->save();
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    view.annotations()->editTextBox(0, 0);
    QTextEdit* editor = openTextBox(view);
    const auto offset = [&] {
        return std::abs((editor->geometry().bottomLeft() - view.pageRectToView(0, box).bottomLeft()).manhattanLength());
    };
    QVERIFY(offset() < 4);
    // The wheel over the editor scrolls the page.
    const QPoint pos = editor->mapTo(&view, editor->rect().center());
    QTest::wheelEvent(view.windowHandle(), pos, {0, -120});
    QTRY_VERIFY_WITH_TIMEOUT(view.verticalScrollBar()->value() > 100, 2000);
    QTest::qWait(300);
    QVERIFY(offset() < 4);
    view.setZoom(1.9);
    QVERIFY(offset() < 4);
    QCOMPARE(openTextBox(view), editor);
    view.annotations()->commitTextBox();
    QVERIFY(!doc->isModified());
}

void WaddleTests::textBoxMoveAndResize()
{
    auto doc = openDoc(makePdf(QStringLiteral("boxmove.pdf"), 1));
    const QRectF start(200, 200, 150, 60);
    QVERIFY(doc->addFreeText(0, start, QStringLiteral("Move me"), kHelv14));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    view.setTool(ToolMode::FreeText);
    const double scale = view.logicalScale();
    const auto box = [&] { return doc->annotations(0)[0].box; };
    const auto frame = [&](const QRectF& r) { return view.pageRectToView(0, r).adjusted(-4, -4, 4, 4); };
    const auto finish = [&] { QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return, Qt::ControlModifier); };

    // Drag a closed box: it opens and moves.
    const QPointF inside = view.pageToView(0, start.center());
    dragMouse(view, view, inside, inside + QPointF(40, 30) * scale);
    QVERIFY(openTextBox(view));
    finish();
    QVERIFY(near(box(), start.translated(40, 30)));

    // By the frame of the open box, which stays open.
    QRectF now = box();
    clickMouse(view, view, view.pageToView(0, now.center()));
    QPointF edge(frame(now).left() + frame(now).width() / 4, frame(now).top());
    dragMouse(view, view, edge, edge - QPointF(20, 20) * scale);
    QVERIFY(openTextBox(view));
    now.translate(-20, -20);
    // And by the tab above it.
    const QPointF grip = frame(now).topLeft() + QPointF(15, -13);
    dragMouse(view, view, grip, grip + QPointF(10, 0) * scale);
    now.translate(10, 0);

    // Corners and sides.
    dragMouse(view, view, frame(now).bottomRight(), frame(now).bottomRight() + QPointF(50, 25) * scale);
    now.adjust(0, 0, 50, 25);
    dragMouse(view, view, frame(now).topLeft(), frame(now).topLeft() + QPointF(-10, -10) * scale);
    now.adjust(-10, -10, 0, 0);
    const QPointF right(frame(now).right(), frame(now).center().y());
    dragMouse(view, view, right, right + QPointF(-30, 40) * scale);
    now.adjust(0, 0, -30, 0);
    QVERIFY(openTextBox(view));
    finish();
    QVERIFY(near(box(), now, 3));
    QCOMPARE(doc->annotations(0).size(), 1);

    // No further than the page, and no smaller than the text.
    now = box();
    clickMouse(view, view, view.pageToView(0, now.center()));
    dragMouse(view, view, frame(now).bottomRight(), frame(now).topLeft() - QPointF(50, 50));
    finish();
    const QSizeF needed = RichText(QStringLiteral("Move me")).size(kHelv14, box().width());
    QVERIFY(box().width() >= needed.width() - 0.01);
    QVERIFY(box().height() >= needed.height() - 0.01);
    QVERIFY(near(QRectF(box().topLeft(), QSizeF()), QRectF(now.topLeft(), QSizeF())));
    clickMouse(view, view, view.pageToView(0, box().center()));
    const QPointF tab = frame(box()).topLeft() + QPointF(15, -13);
    dragMouse(view, view, tab, QPointF(-60, -60));
    finish();
    QCOMPARE(box().topLeft(), QPointF(0, 0));
}

void WaddleTests::textBoxResizeOnRotatedPage()
{
    auto doc = openDoc(makePdf(QStringLiteral("boxrotated.pdf"), 1));
    const QRectF start(200, 200, 150, 60);
    QVERIFY(doc->addFreeText(0, start, QStringLiteral("Turned"), kHelv14));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    view.setRotation(90);
    view.scrollToRect(0, start);
    view.annotations()->editTextBox(0, 0);
    // The page's top is on the right now.
    const QRectF r = view.pageRectToView(0, start).adjusted(-4, -4, 4, 4);
    const QPointF handle(r.right(), r.center().y());
    sendMouse(view, QEvent::MouseButtonPress, handle, Qt::LeftButton, Qt::LeftButton);
    sendMouse(view, QEvent::MouseMove, handle + QPointF(20 * view.logicalScale(), 0), Qt::NoButton, Qt::LeftButton);
    sendMouse(view, QEvent::MouseButtonRelease, handle + QPointF(20 * view.logicalScale(), 0), Qt::LeftButton, Qt::NoButton);
    view.annotations()->commitTextBox();
    QVERIFY(near(doc->annotations(0)[0].box, start.adjusted(0, -20, 0, 0)));
}

void WaddleTests::textBoxGrowsWithItsText()
{
    auto doc = openDoc(makePdf(QStringLiteral("boxgrows.pdf"), 1));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    AnnotationController* annots = view.annotations();
    annots->beginTextBox(0, QPointF(100, 830));   // at the bottom of the page
    annots->updateTextBox(QPointF(160, 840));
    annots->endTextBox();
    openTextBox(view)->setPlainText(QStringLiteral("one two three four five six\nLonger-than-the-box-was-drawn"));
    // The editor shows all of it, in the same place as the page will.
    QVERIFY(openTextBox(view)->verticalScrollBar()->maximum() == 0);
    annots->commitTextBox();
    const AnnotInfo a = doc->annotations(0)[0];
    const QSizeF needed = a.text().size(a.style(), a.box.width());
    QVERIFY(a.box.width() >= needed.width() - 0.01);
    QVERIFY(a.box.width() > 60);
    QVERIFY(std::abs(a.box.height() - needed.height()) < 0.01);
    QVERIFY(doc->pageBounds(0).adjusted(-0.01, -0.01, 0.01, 0.01).contains(a.box));
}

void WaddleTests::textBoxSizeMatchesTheDrawnText()
{
    const QString words = QStringLiteral("The quick brown fox jumps over the lazy dog and runs on ");
    const QString arabic = QStringLiteral("مرحبا بالعالم هذا نص طويل لاختبار الصندوق");
    RichText formatted(QStringLiteral("a\n\n") + words + QStringLiteral("\n") + words + QStringLiteral("\nself-explanatory g"));
    formatted.paragraphs[2].runs[0].bold = true;
    formatted.paragraphs[3].list = ListKind::Bulleted;
    formatted.paragraphs[4].list = ListKind::Numbered;
    formatted.paragraphs[4].number = 10;
    const RichText texts[] = {QStringLiteral("gjpq"), words.repeated(3), QStringLiteral("a\n\n") + words + QStringLiteral("\nend g"),
                              QStringLiteral("self-explanatory well-known up-to-date g"), arabic, formatted};
    for (const char* font : {"Helv", "TiRo", "Cour"}) {
        for (const RichText& text : texts) {
            auto doc = openDoc(writeTextPdf(QStringLiteral("boxsize.pdf"), QString()));
            const TextStyle style{QString::fromLatin1(font), 14, Qt::black};
            const QSizeF needed = text.size(style, 123);
            const auto drawn = [&] {   // the lowest row with any of it
                const QImage img = RenderQueue::render(doc.get(), 0, doc->pageBounds(0), 2, 0, false, QRect());
                for (int y = img.height() - 1; y >= 0; --y)
                    for (int x = 0; x < img.width(); ++x)
                        if (img.pixelColor(x, y).value() < 160) return y;
                return 0;
            };
            // A box of that size shows as much as one that is far bigger.
            QVERIFY(doc->addFreeText(0, QRectF(50, 50, 123, 600), text, style));
            const int all = drawn();
            QVERIFY(all > 100);
            doc->undo();
            QVERIFY(doc->addFreeText(0, QRectF(50, 50, 123, needed.height()), text, style));
            QVERIFY2(std::abs(drawn() - all) <= 1, qPrintable(text.plain()));
            doc->undo();
            if (text == RichText(arabic)) continue;   // the width of Arabic is a guess
            QVERIFY(doc->addFreeText(0, QRectF(50, 50, 123, needed.height() - 16.8), text, style));
            QVERIFY2(drawn() < all - 5, qPrintable(text.plain()));
        }
    }
}

void WaddleTests::textBoxEditorMatchesThePage()
{
    const RichText plain(QStringLiteral("Typing_looks_like_the_result"));
    RichText bold = plain, numbered = plain;
    bold.paragraphs[0].runs[0].bold = bold.paragraphs[0].runs[0].italic = true;
    numbered.paragraphs[0].list = ListKind::Numbered;
    numbered.paragraphs[0].number = 3;
    auto doc = openDoc(writeTextPdf(QStringLiteral("boxlook.pdf"), QString()));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    // Where the text is in the viewport.
    const auto ink = [&] {
        const QImage img = view.viewport()->grab().toImage();
        const double dpr = img.devicePixelRatio();
        QRect r;
        const QRect box = view.pageRectToView(0, QRectF(100, 100, 300, 30)).toAlignedRect();
        for (int y = int(box.top() * dpr); y < int(box.bottom() * dpr); ++y)
            for (int x = int(box.left() * dpr); x < int(box.right() * dpr); ++x)
                if (isRed(img.pixelColor(x, y))) r |= QRect(x, y, 1, 1);
        return QRectF(QPointF(r.topLeft()) / dpr, QSizeF(r.size()) / dpr);
    };
    for (const char* font : {"Helv", "TiRo", "Cour"}) {
        for (const auto& [text, zoom] : {std::pair(plain, 0.9), std::pair(plain, 1.0), std::pair(plain, 1.27),
                                         std::pair(bold, 1.27), std::pair(numbered, 1.27)}) {
            const QByteArray what = QByteArray(font) + ' ' + QByteArray::number(zoom) + ' ' + text.plain().toUtf8();
            view.setZoom(zoom);
            view.goToPage(0);
            QVERIFY(doc->addFreeText(0, QRectF(100, 100, 300, 30), text, {QString::fromLatin1(font), 14, Qt::red}));
            QRectF page;
            QTRY_VERIFY2((page = ink()).width() > 100, what);
            view.annotations()->editTextBox(0, 0);
            QTest::qWait(300);
            openTextBox(view)->setCursorWidth(0);
            const QRectF typed = ink();
            view.annotations()->cancelTextBox();
            QVERIFY2(near(typed, page, 2.1), what + qPrintable(QDebug::toString(typed) + QDebug::toString(page)));
            QVERIFY(doc->deleteAnnot(0, 0));
        }
    }
}

void WaddleTests::textBoxLinesBreakAsOnThePage()
{
    const QString text = QStringLiteral("A well-known up-to-date self-explanatory https://a.io/some/path and/or either/neither "
                                        "one\u2014two three\u2013four ab\nlast-line of-it ends-here\n\nMum");
    auto doc = openDoc(writeTextPdf(QStringLiteral("boxlines.pdf"), QString()));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    for (const char* font : {"Helv", "TiRo", "Cour"}) {
        for (const auto& [width, zoom] : {std::pair(190.0, 1.0), std::pair(230.0, 1.27), std::pair(301.5, 0.9)}) {
            const TextStyle style{QString::fromLatin1(font), 14, Qt::red};
            const QRectF box(100, 100, width, RichText(text).size(style, width).height());
            const int lines = qRound(box.height() / (1.2 * style.size));
            view.setZoom(zoom);
            view.goToPage(0);
            // Where each line starts and ends in the viewport.
            const auto ink = [&] {
                const QImage img = view.viewport()->grab().toImage();
                const double dpr = img.devicePixelRatio();
                QVector<QPointF> ends;
                for (int i = 0; i < lines; ++i) {
                    const QRect row = view.pageRectToView(0, QRectF(90, box.top() + (i + 0.1) * 1.2 * style.size, 480, 0.8 * style.size)).toRect();
                    QPointF end(1e9, -1);
                    for (int y = int(row.top() * dpr); y < int(row.bottom() * dpr); ++y)
                        for (int x = int(row.left() * dpr); x < int(row.right() * dpr); ++x)
                            if (isRed(img.pixelColor(x, y))) end = {std::min(end.x(), x / dpr), std::max(end.y(), x / dpr)};
                    ends.append(end);
                }
                return ends;
            };
            QVERIFY(doc->addFreeText(0, box, text, style));
            QVector<QPointF> page;
            QTRY_VERIFY((page = ink())[0].y() > 0);
            view.annotations()->editTextBox(0, 0);
            QTest::qWait(100);
            QTextEdit* editor = openTextBox(view);
            QVERIFY(editor->cursorWidth() > 0);
            QVERIFY(!editor->document()->isUndoAvailable());   // it would take out the text
            editor->setCursorWidth(0);
            const QVector<QPointF> typed = ink();
            for (int i = 0; i < lines; ++i) {
                const QString what = QStringLiteral("%1 %2, line %3: %4 to %5, %6 to %7").arg(QLatin1String(font)).arg(width).arg(i)
                    .arg(page[i].x()).arg(page[i].y()).arg(typed[i].x()).arg(typed[i].y());
                QVERIFY2(std::abs(typed[i].x() - page[i].x()) < 2.1 && std::abs(typed[i].y() - page[i].y()) < 2.6, qPrintable(what));
            }
            // The caret goes where the user clicks, and can go on after a space at the end.
            int last = 0;
            for (QTextBlock b = editor->document()->firstBlock(); b.isValid(); b = b.next()) {
                for (int i = 0; i < b.layout()->lineCount(); ++i) {
                    const int start = b.position() + b.layout()->lineAt(i).textStart();
                    QCOMPARE(editor->cursorForPosition(QPoint(1, int((last + 0.5) * 1.2 * style.size * view.logicalScale()))).position(), start);
                    ++last;
                }
            }
            QCOMPARE(last, lines);
            editor->moveCursor(QTextCursor::End);
            const int before = editor->cursorRect().x();
            QTest::keyClicks(editor, QStringLiteral("  "));
            QVERIFY(editor->cursorRect().x() > before + 4);
            QTest::keyClick(editor, Qt::Key_Z, Qt::ControlModifier);
            QCOMPARE(editor->toPlainText(), text);
            // What an input method composes takes part in the line breaks.
            const int length = editor->document()->lastBlock().layout()->lineCount();
            QInputMethodEvent compose(QStringLiteral(" composed-text").repeated(6),
                                      {{QInputMethodEvent::Cursor, 3, 1, {}}});
            QApplication::sendEvent(editor, &compose);
            QVERIFY(editor->document()->lastBlock().layout()->lineCount() > length);
            QCOMPARE(editor->toPlainText(), text);
            view.viewport()->grab();
            QInputMethodEvent commit;
            commit.setCommitString(QStringLiteral(" done"));
            QApplication::sendEvent(editor, &commit);
            QCOMPARE(editor->toPlainText(), text + QStringLiteral(" done"));
            QCOMPARE(editor->document()->lastBlock().layout()->lineCount(), length);
            view.annotations()->cancelTextBox();
            QVERIFY(doc->deleteAnnot(0, 0));
        }
    }
}

void WaddleTests::textBoxDoubleClickInSelectMode()
{
    auto doc = openDoc(makePdf(QStringLiteral("boxselect.pdf"), 1));
    const QRectF start(300, 40, 150, 60);
    QVERIFY(doc->addFreeText(0, start, QStringLiteral("Select"), kHelv14));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    const QPointF pos = view.pageToView(0, start.center());
    clickMouse(view, view, pos);
    QCOMPARE(view.annotations()->selectedType(), int(PDF_ANNOT_FREE_TEXT));
    QVERIFY(!view.annotations()->isEditingTextBox());
    sendMouse(view, QEvent::MouseButtonDblClick, pos, Qt::LeftButton, Qt::LeftButton);
    sendMouse(view, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
    QVERIFY(openTextBox(view));
    view.annotations()->commitTextBox();

    // A selected box has handles too.
    QTest::qWait(QApplication::doubleClickInterval() + 50);
    clickMouse(view, view, pos);
    const QPointF corner = view.pageRectToView(0, start).adjusted(-4, -4, 4, 4).bottomRight();
    dragMouse(view, view, corner, corner + QPointF(30, 30) * view.logicalScale());
    view.annotations()->commitTextBox();
    QVERIFY(near(doc->annotations(0)[0].box, start.adjusted(0, 0, 30, 30)));
}

void WaddleTests::textBoxToolbar()
{
    const TextStyle before = ToolOptions::instance().textStyle();
    MainWindow w;
    w.resize(1900, 800);   // without icons the toolbar is wide
    w.show();
    QVERIFY(QTest::qWaitForWindowActive(&w));
    QVERIFY(w.openFile(makePdf(QStringLiteral("boxbar.pdf"), 1)));
    QTest::qWait(50);
    auto* bar = w.findChild<QToolBar*>();
    auto* size = bar->findChild<QDoubleSpinBox*>();
    QComboBox* font = nullptr;
    for (QComboBox* c : bar->findChildren<QComboBox*>())
        if (c->findData(QStringLiteral("TiRo")) >= 0) font = c;
    QVERIFY(font);
    QVERIFY(font->isHidden());
    for (QAction* a : w.actions())
        if (a->shortcut() == QKeySequence(Qt::Key_T)) a->trigger();
    QTRY_VERIFY(!font->isHidden());

    DocumentView& view = *w.findChild<DocumentView*>();
    clickMouse(w, view, view.pageToView(0, QPointF(100, 40)));
    QVERIFY(openTextBox(view));
    QTest::keyClicks(openTextBox(view), QStringLiteral("Styled"));

    // Typing a size, then Enter to go on with the text.
    size->setFocus();
    size->selectAll();
    QTest::keyClicks(size, QStringLiteral("30"));
    QVERIFY(view.annotations()->isEditingTextBox());
    QTest::keyClick(size, Qt::Key_Return);
    QVERIFY(openTextBox(view));
    // A font from the list, with the mouse.
    font->setFocus();
    font->showPopup();
    QTest::qWait(50);
    QVERIFY(view.annotations()->isEditingTextBox());
    font->view()->setCurrentIndex(font->model()->index(1, 0));
    QTest::keyClick(font->view(), Qt::Key_Return);
    QTRY_VERIFY(openTextBox(view));
    // A color from the menu.
    QToolButton* color = nullptr;
    for (QToolButton* b : bar->findChildren<QToolButton*>())
        if (b->menu() && b->toolTip() == QStringLiteral("Text color")) color = b;
    QVERIFY(color);
    QTimer::singleShot(100, this, [&] {
        QVERIFY(view.annotations()->isEditingTextBox());
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        QVERIFY(menu);
        menu->actions().at(2)->trigger();   // red
        menu->close();
    });
    color->showMenu();
    QVERIFY(openTextBox(view));
    QCOMPARE(openTextBox(view)->toPlainText(), QStringLiteral("Styled"));
    view.annotations()->commitTextBox();
    const AnnotInfo a = view.document()->annotations(0).value(0);
    QCOMPARE(a.contents, QStringLiteral("Styled"));
    QCOMPARE(a.font, QStringLiteral("TiRo"));
    QCOMPARE(a.fontSize, 30.0f);
    QCOMPARE(a.color, QColor(229, 57, 53));
    QVERIFY(a.box.height() >= 36 - 0.01);

    // The next box looks the same. Undo with a box open gives up that box only.
    QCOMPARE(ToolOptions::instance().textStyle(), (TextStyle{QStringLiteral("TiRo"), 30, QColor(229, 57, 53)}));
    clickMouse(w, view, view.pageToView(0, QPointF(100, 200)));
    QVERIFY(openTextBox(view));
    QTest::keyClicks(openTextBox(view), QStringLiteral("x"));
    for (QAction* act : w.actions())
        if (act->shortcut() == QKeySequence(QKeySequence::Undo)) act->trigger();
    QVERIFY(!view.annotations()->isEditingTextBox());
    QCOMPARE(view.document()->annotations(0).size(), 1);

    view.document()->undo();
    ToolOptions::instance().setTextStyle(before);
    Settings::saveToolOptions();
}

void WaddleTests::textBoxToolbarOnSelectedBox()
{
    const TextStyle before = ToolOptions::instance().textStyle();
    const QString path = makePdf(QStringLiteral("boxbarselect.pdf"), 1);
    {
        auto doc = openDoc(path);
        QVERIFY(doc->addFreeText(0, QRectF(300, 40, 150, 30), QStringLiteral("Green"), {QStringLiteral("Cour"), 20, Qt::green}));
        doc->save();
    }
    MainWindow w;
    w.resize(1900, 800);
    w.show();
    QVERIFY(QTest::qWaitForWindowActive(&w));
    QVERIFY(w.openFile(path));
    QTest::qWait(50);
    DocumentView& view = *w.findChild<DocumentView*>();
    auto* size = w.findChild<QToolBar*>()->findChild<QDoubleSpinBox*>();
    QVERIFY(!size->isEnabled());
    clickMouse(w, view, view.pageToView(0, QPointF(400, 55)));
    QVERIFY(size->isEnabled());
    QCOMPARE(size->value(), 20.0);

    // Three steps of the size are one change to undo.
    size->setFocus();
    for (int i = 0; i < 3; ++i) size->stepUp();
    QCOMPARE(QApplication::focusWidget(), size);
    clickMouse(w, view, view.pageToView(0, QPointF(300, 200)));
    AnnotInfo a = view.document()->annotations(0)[0];
    QCOMPARE(a.fontSize, 23.0f);
    QCOMPARE(a.font, QStringLiteral("Cour"));   // the rest is as it was
    QCOMPARE(a.color, QColor(Qt::green));
    QVERIFY(!size->isEnabled());
    view.document()->undo();
    QCOMPARE(view.document()->annotations(0)[0].fontSize, 20.0f);
    QVERIFY(!view.document()->canUndo());
    ToolOptions::instance().setTextStyle(before);
    Settings::saveToolOptions();
}

void WaddleTests::richTextRoundTrip()
{
    RichText text(QStringLiteral("a <b> & \"c\"\n\none\ntwo\ntail  end"));
    text.paragraphs[0].add({QStringLiteral(" bold"), true});
    text.paragraphs[0].add({QStringLiteral(" all"), true, true, true});
    text.paragraphs[2].list = ListKind::Bulleted;
    text.paragraphs[3].list = ListKind::Numbered;
    text.paragraphs[3].number = 12;
    text.paragraphs[3].runs[0].underline = true;
    QCOMPARE(text.plain(), QStringLiteral("a <b> & \"c\" bold all\n\n\u2022 one\n12. two\ntail  end"));
    const RichText back = RichText::read(text.plain(), text.xhtml(kHelv14), RichText::defaultStyle(kHelv14));
    QVERIFY2(back == text, qPrintable(back.xhtml(kHelv14)));

    QVERIFY(!RichText(QStringLiteral("\u2022 typed\n1. by hand")).isFormatted());
    QCOMPARE(RichText(QStringLiteral("a\r\nb\rc")).plain(), QStringLiteral("a\nb\nc"));
    QVERIFY(text.has(TextFormat::Bold) == false);
    RichText bullets(QStringLiteral("x\n\ny"));
    bullets.paragraphs[0].list = bullets.paragraphs[2].list = ListKind::Bulleted;
    QVERIFY(bullets.has(TextFormat::BulletedList));   // the empty line doesn't count
    QVERIFY(!bullets.has(TextFormat::NumberedList));
}

void WaddleTests::richTextFromOtherPrograms()
{
    // As Acrobat writes it.
    const QString style = QStringLiteral("font: bold Helvetica,sans-serif 12.0pt; text-align:left; color:#E52237 ");
    const QString xhtml = QStringLiteral(
        "<?xml version=\"1.0\"?><body xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:xfa=\"http://www.xfa.org/schema/xfa-data/1.0/\" "
        "xfa:APIVersion=\"Acrobat:11.0.0\" xfa:spec=\"2.0.2\">\n<p dir=\"ltr\"><span style=\"font-weight:normal\">one </span>"
        "<span style=\"font-style:italic;text-decoration:underline\">two</span></p>\n<p>three<br/>four</p></body>");
    const QString contents = QStringLiteral("one two\rthree\rfour");
    const RichText text = RichText::read(contents, xhtml, style);
    QCOMPARE(text.plain(), QStringLiteral("one two\nthree\nfour"));
    QCOMPARE(text.paragraphs[0].runs, (QVector<TextRun>{{QStringLiteral("one ")}, {QStringLiteral("two"), true, true, true}}));
    QCOMPARE(text.paragraphs[2].runs, (QVector<TextRun>{{QStringLiteral("four"), true}}));
    // The plain text wins if the other one is broken or out of date.
    QVERIFY(RichText::read(contents, xhtml.chopped(10), style) == RichText(contents));
    QVERIFY(RichText::read(QStringLiteral("new"), xhtml, style) == RichText(QStringLiteral("new")));

    QString body = xhtml;
    body.replace(u'(', QLatin1String("\\(")).replace(u')', QLatin1String("\\)"));
    auto doc = openDoc(writeRawPdf(QStringLiteral("acrobatbox.pdf"), {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R >>"), QStringLiteral("<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
        QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R] >>"),
        QStringLiteral("<< /Type /Annot /Subtype /FreeText /Rect [72 600 272 680] /Contents (one two\\rthree\\rfour) "
                       "/DA (/Helv 12 Tf 0 g) /DS (%1) /RC (%2) >>").arg(style, body)}));
    // Moving it in the editor leaves the formatted text as it is, even what Waddle doesn't know.
    AnnotInfo a = doc->annotations(0)[0];
    QCOMPARE(a.xhtml, xhtml);
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    view.annotations()->editTextBox(0, 0);
    view.annotations()->moveOpenBox(view.pageToView(0, QPointF(100, 150)));
    view.annotations()->updateBoxDrag(view.pageToView(0, QPointF(120, 150)));
    view.annotations()->commitTextBox();
    const AnnotInfo moved = doc->annotations(0)[0];
    QVERIFY(near(moved.box, a.box.translated(20, 0)));
    QCOMPARE(moved.xhtml, xhtml);
    QCOMPARE(moved.xhtmlStyle, a.xhtmlStyle);
}

void WaddleTests::textBoxFormatting()
{
    const QString path = writeTextPdf(QStringLiteral("boxformat.pdf"), QString());
    auto doc = openDoc(path);
    {
        DocumentView view(doc);
        view.resize(900, 700);
        view.show();
        QVERIFY(QTest::qWaitForWindowActive(&view));
        AnnotationController* annots = view.annotations();
        annots->beginTextBox(0, QPointF(100, 100));
        annots->updateTextBox(QPointF(300, 140));
        annots->endTextBox();
        QTextEdit* editor = openTextBox(view);
        // For what is typed next.
        QTest::keyClicks(editor, QStringLiteral("plain "));
        QTest::keyClick(editor, Qt::Key_B, Qt::ControlModifier);
        QVERIFY(annots->hasTextFormat(TextFormat::Bold));
        QTest::keyClicks(editor, QStringLiteral("bold"));
        QTest::keyClick(editor, Qt::Key_B, Qt::ControlModifier);
        QTest::keyClicks(editor, QStringLiteral(" word"));
        QVERIFY(!annots->hasTextFormat(TextFormat::Bold));
        // For the word around the caret.
        QTest::keyClick(editor, Qt::Key_Left);
        QTest::keyClick(editor, Qt::Key_I, Qt::ControlModifier);
        QVERIFY(annots->hasTextFormat(TextFormat::Italic));
        // For the selection.
        QTest::keyClick(editor, Qt::Key_Home);
        QTest::keyClick(editor, Qt::Key_Right, Qt::ControlModifier | Qt::ShiftModifier);
        QTest::keyClick(editor, Qt::Key_U, Qt::ControlModifier);
        QVERIFY(annots->hasTextFormat(TextFormat::Underline));
        QVERIFY(!annots->hasTextFormat(TextFormat::Italic));
        annots->commitTextBox();
        doc->save();
    }
    const QVector<TextRun> expected{{QStringLiteral("plain "), false, false, true}, {QStringLiteral("bold"), true},
                                    {QStringLiteral(" ")}, {QStringLiteral("word"), false, true}};
    doc = openDoc(path);
    AnnotInfo a = doc->annotations(0)[0];
    QCOMPARE(a.contents, QStringLiteral("plain bold word"));
    QCOMPARE(a.text().paragraphs[0].runs, expected);

    // A new color, size or font keeps it, and opening the box without a change keeps the document clean.
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    view.annotations()->editTextBox(0, 0);
    view.annotations()->commitTextBox();
    QVERIFY(!doc->canUndo());
    QVERIFY(doc->setAnnotColor(0, 0, Qt::red));
    QVERIFY(doc->setAnnotFontSize(0, 0, 20));
    view.annotations()->editTextBox(0, 0);
    TextStyle style = *view.annotations()->textStyle();
    style.font = QStringLiteral("TiRo");
    view.annotations()->setTextStyle(style);
    view.annotations()->commitTextBox();
    a = doc->annotations(0)[0];
    QCOMPARE(a.text().paragraphs[0].runs, expected);
    QCOMPARE(a.style(), (TextStyle{QStringLiteral("TiRo"), 20, Qt::red}));
    QCOMPARE(a.xhtmlStyle, QStringLiteral("font-family:Times;font-size:20.00pt;color:#ff0000"));

    // A selected box: all of its text. Without formatting it is a plain box again.
    for (TextFormat f : {TextFormat::Bold, TextFormat::Italic, TextFormat::Underline}) {
        view.annotations()->selectAnnotation(0, 0);
        QVERIFY(!view.annotations()->hasTextFormat(f));
        view.annotations()->toggleTextFormat(f);
        view.annotations()->commitTextBox();
        view.annotations()->selectAnnotation(0, 0);
        QVERIFY(view.annotations()->hasTextFormat(f));
        view.annotations()->toggleTextFormat(f);
        view.annotations()->commitTextBox();
    }
    a = doc->annotations(0)[0];
    QCOMPARE(a.contents, QStringLiteral("plain bold word"));
    QVERIFY(a.xhtml.isEmpty());
    QVERIFY(a.xhtmlStyle.isEmpty());
    doc->undo();   // one step for all that happened while it was open
    QVERIFY(doc->annotations(0)[0].text().has(TextFormat::Underline));
}

void WaddleTests::textBoxLists()
{
    auto doc = openDoc(writeTextPdf(QStringLiteral("boxlists.pdf"), QString()));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowActive(&view));
    AnnotationController* annots = view.annotations();
    annots->beginTextBox(0, QPointF(100, 100));
    annots->updateTextBox(QPointF(300, 140));
    annots->endTextBox();
    QTextEdit* editor = openTextBox(view);
    annots->toggleTextFormat(TextFormat::NumberedList);
    QVERIFY(annots->isTextBoxBlank());
    QTest::keyClicks(editor, QStringLiteral("one"));
    QTest::keyClick(editor, Qt::Key_Return);   // goes on with the list
    QVERIFY(annots->hasTextFormat(TextFormat::NumberedList));
    QTest::keyClicks(editor, QStringLiteral("three"));
    QTest::keyClick(editor, Qt::Key_Home);
    QTest::keyClicks(editor, QStringLiteral("two"));
    QTest::keyClick(editor, Qt::Key_Return);
    QTest::keyClick(editor, Qt::Key_End);
    QTest::keyClick(editor, Qt::Key_Return);
    QTest::keyClick(editor, Qt::Key_Return);   // on an empty item it ends the list
    QVERIFY(!annots->hasTextFormat(TextFormat::NumberedList));
    QTest::keyClicks(editor, QStringLiteral("after"));
    annots->commitTextBox();
    QCOMPARE(doc->annotations(0)[0].contents, QStringLiteral("1. one\n2. two\n3. three\nafter"));
    QCOMPARE(annotationsMarkdown(QStringLiteral("t"), {{0, QStringLiteral("1"), doc->annotations(0)[0]}}),
             QStringLiteral("# Annotations: t\n\n## Page 1\n\n- **Text box:** 1. one 2. two 3. three after\n"));

    annots->editTextBox(0, 0);
    editor = openTextBox(view);
    QCOMPARE(editor->toPlainText(), QStringLiteral("one\ntwo\nthree\nafter"));   // the numbers aren't text
    // Backspace at the start of an item takes it out of the list, which goes on after it.
    QTest::keyClick(editor, Qt::Key_Home, Qt::ControlModifier);
    QTest::keyClick(editor, Qt::Key_Down);
    QTest::keyClick(editor, Qt::Key_Backspace);
    annots->commitTextBox();
    QCOMPARE(doc->annotations(0)[0].contents, QStringLiteral("1. one\ntwo\n2. three\nafter"));
    annots->editTextBox(0, 0);
    annots->commitTextBox();
    QCOMPARE(doc->annotations(0)[0].contents, QStringLiteral("1. one\ntwo\n2. three\nafter"));

    // Lines that are selected, from one kind to the other, and back to none.
    annots->editTextBox(0, 0);
    openTextBox(view)->selectAll();
    annots->toggleTextFormat(TextFormat::BulletedList);
    QVERIFY(annots->hasTextFormat(TextFormat::BulletedList));
    QTest::keyClick(openTextBox(view), Qt::Key_Z, Qt::ControlModifier);
    QVERIFY(!annots->hasTextFormat(TextFormat::BulletedList));
    openTextBox(view)->selectAll();
    annots->toggleTextFormat(TextFormat::BulletedList);
    annots->commitTextBox();
    QCOMPARE(doc->annotations(0)[0].contents, QStringLiteral("\u2022 one\n\u2022 two\n\u2022 three\n\u2022 after"));
    annots->selectAnnotation(0, 0);
    annots->toggleTextFormat(TextFormat::BulletedList);
    annots->commitTextBox();
    QCOMPARE(doc->annotations(0)[0].contents, QStringLiteral("one\ntwo\nthree\nafter"));
    QVERIFY(doc->annotations(0)[0].xhtml.isEmpty());

    // Only the marker is left: nothing to keep.
    annots->editTextBox(0, 0);
    openTextBox(view)->clear();
    annots->toggleTextFormat(TextFormat::BulletedList);
    annots->commitTextBox();
    QVERIFY(doc->annotations(0).isEmpty());
}

void WaddleTests::formattedTextAfterUndo()
{
    RichText text(QStringLiteral("The quick brown fox"));
    text.paragraphs[0].runs[0].bold = true;
    const TextStyle courier{QStringLiteral("Cour"), 20, Qt::black};
    const QRectF box(50, 50, 400, 30);
    const auto render = [](Document* doc) { return RenderQueue::render(doc, 0, doc->pageBounds(0), 1, 0, false, QRect()); };
    auto fresh = openDoc(writeTextPdf(QStringLiteral("fontfresh.pdf"), QString()));
    QVERIFY(fresh->addFreeText(0, box, text, courier));
    const QImage expected = render(fresh.get());

    auto doc = openDoc(writeTextPdf(QStringLiteral("fontundo.pdf"), QString()));
    QVERIFY(doc->addFreeText(0, box, text, courier));
    doc->undo();
    // Takes the object numbers that the fonts had.
    QVERIFY(doc->addFreeText(0, QRectF(50, 400, 400, 30), text, {QStringLiteral("TiRo"), 20, Qt::white}));
    QVERIFY(doc->addFreeText(0, box, text, courier));
    QCOMPARE(render(doc.get()), expected);
    doc->undo();
    doc->redo();
    QCOMPARE(render(doc.get()), expected);
}

void WaddleTests::textBoxFormatButtons()
{
    const QString path = makePdf(QStringLiteral("boxbuttons.pdf"), 1);
    {
        auto doc = openDoc(path);
        QVERIFY(doc->addFreeText(0, QRectF(300, 40, 150, 30), QStringLiteral("Buttons"), kHelv14));
        doc->save();
    }
    MainWindow w;
    w.resize(1900, 800);
    w.show();
    QVERIFY(QTest::qWaitForWindowActive(&w));
    QVERIFY(w.openFile(path));
    QTest::qWait(50);
    auto* bar = w.findChild<QToolBar*>();
    const QList<QAction*> all = bar->actions();
    DocumentView& view = *w.findChild<DocumentView*>();
    QVector<QAction*> formats;
    for (const char* name : {"Bold", "Italic", "Underline", "Bulleted List", "Numbered List"})
        for (QAction* a : all)
            if (a->text() == QLatin1String(name)) formats.append(a);
    QCOMPARE(formats.size(), 5);
    const auto visible = [&] { return std::count_if(formats.begin(), formats.end(), [](QAction* a) { return a->isVisible(); }); };
    QCOMPARE(visible(), 0);
    for (QAction* a : w.actions())
        if (a->shortcut() == QKeySequence(Qt::Key_T)) a->trigger();
    QCOMPARE(visible(), 0);   // not for the tool alone

    clickMouse(w, view, view.pageToView(0, QPointF(320, 50)));
    QVERIFY(openTextBox(view));
    QCOMPARE(visible(), 5);
    openTextBox(view)->selectAll();
    QTest::mouseClick(bar->widgetForAction(formats[0]), Qt::LeftButton);
    QVERIFY(openTextBox(view));
    QVERIFY(formats[0]->isChecked());
    QVERIFY(!formats[1]->isChecked());
    QTest::mouseClick(bar->widgetForAction(formats[3]), Qt::LeftButton);
    QVERIFY(formats[3]->isChecked());
    // Ctrl+B is the text's here, and sets no bookmark.
    QTest::keyClick(w.windowHandle(), Qt::Key_B, Qt::ControlModifier);
    QVERIFY(!formats[0]->isChecked());
    QVERIFY(Settings::bookmarks(path).isEmpty());

    // In a narrower window other buttons make room, and come back afterwards.
    int needed = 0;
    for (QAction* a : bar->actions()) {
        needed = std::max(needed, bar->widgetForAction(a)->geometry().right());
        if (a == formats[4]) break;
    }
    w.resize(needed - 60, 800);
    QTest::qWait(50);
    QVERIFY(bar->actions().size() < all.size());
    for (QAction* a : formats) {
        const QWidget* button = bar->widgetForAction(a);
        QVERIFY(button->isVisible());
        QVERIFY(button->geometry().right() < bar->width());
    }
    QVERIFY(openTextBox(view));

    // Down to the width of the text controls alone, and the same again on the way back.
    const auto inView = [&](QAction* a) {
        const QWidget* button = bar->widgetForAction(a);
        return button && button->isVisible() && button->geometry().right() < bar->width();
    };
    QVector<QAction*> controls = formats;
    for (QAction* a : all)
        if (auto* box = bar->widgetForAction(a); box && box->property(AnnotationController::kKeepsTextBoxOpen).toBool()) controls.append(a);
    QCOMPARE(controls.size(), 8);
    int narrow = 80;
    for (QAction* a : controls) narrow += bar->widgetForAction(a)->width();
    QVERIFY(narrow < needed / 2);
    QVector<QList<QAction*>> steps;
    for (int width = needed; width >= narrow; width -= 90) {
        w.resize(width, 800);
        QTest::qWait(20);
        QCOMPARE(w.width(), width);
        QVERIFY(std::all_of(controls.begin(), controls.end(), inView));
        steps.append(bar->actions());
    }
    w.resize(narrow, 800);
    QTest::qWait(20);
    QVERIFY(std::all_of(controls.begin(), controls.end(), inView));
    for (int width = needed - 90 * int(steps.size() - 1); !steps.isEmpty(); width += 90) {
        w.resize(width, 800);
        QTest::qWait(20);
        QCOMPARE(bar->actions(), steps.takeLast());
    }
    w.resize(narrow, 800);
    QVERIFY(openTextBox(view));
    view.annotations()->commitTextBox();
    QCOMPARE(visible(), 0);
    QCOMPARE(bar->actions(), all);
    w.resize(1900, 800);
    QTest::qWait(20);
    for (QWidget* box : QList<QWidget*>{bar->findChild<QLineEdit*>(), bar->findChild<QLabel*>()}) QVERIFY(box && box->isVisible());
    QCOMPARE(view.document()->annotations(0)[0].contents, QStringLiteral("\u2022 Buttons"));
    view.document()->undo();
}

void WaddleTests::hiddenAnnotationIsNotDrawn()
{
    auto doc = openDoc(writeTextPdf(QStringLiteral("hidden.pdf"), QString()));
    QVERIFY(doc->addInk(0, {{QPointF(100, 100), QPointF(200, 100)}}, 6, Qt::red));
    QVERIFY(doc->addInk(0, {{QPointF(100, 200), QPointF(200, 200)}}, 6, Qt::blue));
    const auto count = [&](bool (*matches)(QColor)) {
        return countPixels(RenderQueue::render(doc.get(), 0, doc->pageBounds(0), 1, 0, false, QRect()), matches);
    };
    const quint64 version = doc->pageVersion(0);
    doc->hideAnnot(0, 0);
    QVERIFY(doc->pageVersion(0) != version);
    QCOMPARE(count(isRed), 0);
    QVERIFY(count(isBlue) > 100);
    doc->showAnnots();
    QVERIFY(count(isRed) > 100);
    doc->hideAnnot(0, 0);
    QVERIFY(doc->addNote(0, QPointF(400, 400), QStringLiteral("edit"), Qt::yellow));   // shows it again
    QVERIFY(count(isRed) > 100);
}

void WaddleTests::abandonedMoveLeavesNoOffset()
{
    auto doc = openDoc(makePdf(QStringLiteral("abandoned.pdf"), 1));
    QVERIFY(doc->addNote(0, QPointF(200, 300), QStringLiteral("note"), Qt::yellow));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    AnnotationController* annots = view.annotations();
    const auto selected = [&] {
        annots->selectAnnotation(0, 0);
        QImage outline(900, 700, QImage::Format_ARGB32_Premultiplied);
        outline.fill(Qt::transparent);
        QPainter p(&outline);
        annots->paintOverlay(p, 0);
        return outline;
    };
    const QImage outline = selected();
    annots->beginMove(QPointF(210, 310));
    annots->updateMove(QPointF(260, 360));
    annots->clearSelection();   // Escape
    annots->endMove();
    QCOMPARE(selected(), outline);
}

void WaddleTests::secondMouseButtonDuringStroke()
{
    auto doc = openDoc(makePdf(QStringLiteral("buttons.pdf"), 1));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setTool(ToolMode::Pen);
    for (Qt::MouseButton other : {Qt::RightButton, Qt::MiddleButton}) {
        sendMouse(view, QEvent::MouseButtonPress, {300, 300}, Qt::LeftButton, Qt::LeftButton);
        sendMouse(view, QEvent::MouseMove, {350, 300}, Qt::NoButton, Qt::LeftButton);
        sendMouse(view, QEvent::MouseButtonPress, {350, 300}, other, Qt::LeftButton | other);
        sendMouse(view, QEvent::MouseButtonRelease, {350, 300}, other, Qt::LeftButton);
        sendMouse(view, QEvent::MouseMove, {400, 300}, Qt::NoButton, Qt::LeftButton);
        sendMouse(view, QEvent::MouseButtonRelease, {400, 300}, Qt::LeftButton, Qt::NoButton);
    }
    const auto strokes = doc->annotations(0);
    QCOMPARE(strokes.size(), 2);
    for (const AnnotInfo& a : strokes) QVERIFY(a.rect.width() * view.logicalScale() >= 100);
}

void WaddleTests::strokeSmoothing()
{
    // A circle on whole pixels, as a slow mouse gives it.
    QVector<QPointF> raw;
    for (int i = 0; i <= 300; ++i) {
        const QPointF p(std::round(100 + 60 * std::cos(i * 0.02)), std::round(100 + 60 * std::sin(i * 0.02)));
        if (raw.isEmpty() || raw.last() != p) raw.append(p);
    }
    const auto roughness = [](const QVector<QPointF>& line) {   // how far it is from the circle at most
        double worst = 0;
        for (QPointF p : line.mid(10, line.size() - 20))   // the ends stay on whole pixels
            worst = std::max(worst, std::abs(std::hypot(p.x() - 100, p.y() - 100) - 60));
        return worst;
    };
    const QVector<QPointF> line = smoothStroke(raw, 1);
    QVERIFY2(roughness(line) < 0.6 * roughness(raw), qPrintable(QString::number(roughness(line))));
    // A circle bends the same everywhere, so what changes from point to point is wobble.
    double wobble = 0;
    const auto bend = [&line](int i) {
        const double turn = QLineF(line[i - 1], line[i]).angleTo(QLineF(line[i], line[i + 1]));
        return turn > 180 ? turn - 360 : turn;
    };
    for (int i = 10; i < line.size() - 11; ++i) wobble += std::abs(bend(i + 1) - bend(i)) / (line.size() - 21);
    QVERIFY2(wobble < 0.6, qPrintable(QString::number(wobble)));
    QCOMPARE(line.first(), raw.first());
    QCOMPARE(line.last(), raw.last());

    // A fast pen leaves points far apart. They become a curve, not a polygon.
    QVector<QPointF> sparse;
    for (int i = 0; i <= 12; ++i) sparse.append({100 + 60 * std::cos(i * 0.5), 100 + 60 * std::sin(i * 0.5)});
    const QVector<QPointF> curve = smoothStroke(sparse, 1);
    for (int i = 2; i < curve.size(); ++i) {
        const double turn = QLineF(curve[i - 2], curve[i - 1]).angleTo(QLineF(curve[i - 1], curve[i]));
        QVERIFY2(std::min(turn, 360 - turn) < 6, qPrintable(QString::number(turn)));
    }

    // A new point leaves all but the end of the line as it was.
    const QVector<QPointF> shorter = smoothStroke(raw.first(raw.size() - 1), 1);
    for (int i = 0; i < shorter.size() - 30; ++i) QVERIFY(QLineF(shorter[i], line[i]).length() < 1e-6);

    // Far fewer points in the file, for the same line.
    const QVector<QPointF> stored = simplifiedStroke(line, 0.05);
    QVERIFY(stored.size() < line.size() / 2);
    for (QPointF p : line) {
        double nearest = 1e9;
        for (int i = 1; i < stored.size(); ++i) {
            const QPointF a = stored[i - 1], ab = stored[i] - a;
            const double f = std::clamp(QPointF::dotProduct(p - a, ab) / QPointF::dotProduct(ab, ab), 0.0, 1.0);
            nearest = std::min(nearest, QLineF(p, a + ab * f).length());
        }
        QVERIFY(nearest <= 0.0501);
    }

    // Small letters keep their size.
    QVector<QPointF> loops;
    for (int i = 0; i < 200; ++i) loops.append({i * 0.3 + 4 * std::cos(i * 0.25), 4 * std::sin(i * 0.25)});
    const QVector<QPointF> small = smoothStroke(loops, 1);
    QVERIFY(QPolygonF(small).boundingRect().height() > 0.88 * 8);

    QCOMPARE(smoothStroke({{1, 2}}, 1), (QVector<QPointF>{{1, 2}}));
    QCOMPARE(smoothStroke({{1, 2}, {1, 2}, {1, 2}}, 1), (QVector<QPointF>{{1, 2}}));
    QCOMPARE(smoothStroke({{1, 2}, {5, 2}}, 1), (QVector<QPointF>{{1, 2}, {5, 2}}));
}

namespace {
// Pixels that differ clearly. An edge that is antialiased differently doesn't count.
int differentPixels(QImage a, QImage b)
{
    a.convertTo(QImage::Format_RGB32);
    b.convertTo(QImage::Format_RGB32);
    int n = 0;
    for (int y = 0; y < a.height(); ++y) {
        const auto* c = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        const auto* d = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        for (int x = 0; x < a.width(); ++x)
            n += std::abs(qRed(c[x]) - qRed(d[x])) + std::abs(qGreen(c[x]) - qGreen(d[x])) + std::abs(qBlue(c[x]) - qBlue(d[x])) > 150;
    }
    return n;
}

void waitForRenders(const DocumentView& view)
{
    QImage last;
    QTRY_VERIFY_WITH_TIMEOUT([&] {
        const QImage now = view.viewport()->grab().toImage();
        const bool same = now == last;
        last = now;
        QTest::qWait(150);
        return same;
    }(), 10000);
}
}

void WaddleTests::strokeStaysOnScreen_data()
{
    QTest::addColumn<double>("zoom");
    QTest::addColumn<bool>("dark");
    QTest::newRow("page") << 1.0 << false;
    QTest::newRow("dark page") << 1.0 << true;
    QTest::newRow("tiles") << 6.0 << false;
}

// From the last move of the pen until the page is rendered again, nothing on screen may change.
void WaddleTests::strokeStaysOnScreen()
{
    QFETCH(double, zoom);
    QFETCH(bool, dark);
    auto doc = openDoc(makePdf(QStringLiteral("staystroke.pdf"), 1));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setZoom(zoom);
    view.setDarkMode(dark);
    view.setTool(ToolMode::Pen);
    waitForRenders(view);
    const QImage empty = view.viewport()->grab().toImage();
    for (int stroke = 0; stroke < 3; ++stroke) {   // the next one starts before the last one is rendered
        QPointF pos(200 + 60 * stroke, 150);
        sendMouse(view, QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton);
        for (int i = 0; i < 40; ++i) {
            pos += QPointF(6 * std::cos(i * 0.4), 7);
            sendMouse(view, QEvent::MouseMove, pos, Qt::NoButton, Qt::LeftButton);
        }
        const QImage drawing = view.viewport()->grab().toImage();
        sendMouse(view, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
        QCOMPARE(differentPixels(drawing, view.viewport()->grab().toImage()), 0);
        if (stroke < 2) continue;
        QVERIFY(differentPixels(drawing, empty) > 1000);
        for (int i = 0; i < 30; ++i) {
            QTest::qWait(5);
            const int changed = differentPixels(drawing, view.viewport()->grab().toImage());
            QVERIFY2(changed < 15, qPrintable(QString::number(changed)));
        }
    }
    QCOMPARE(doc->annotations(0).size(), 3);
    // The strokes that were shown meanwhile are gone: an undo takes the line away.
    waitForRenders(view);
    for (int i = 0; i < 3; ++i) doc->undo();
    waitForRenders(view);
    QCOMPARE(differentPixels(empty, view.viewport()->grab().toImage()), 0);
}

void WaddleTests::strokeRepaintsOnlyAroundThePen()
{
    struct Watcher : QObject {
        QRect painted;
        bool eventFilter(QObject*, QEvent* e) override
        {
            if (e->type() == QEvent::Paint) painted |= static_cast<QPaintEvent*>(e)->rect();
            return false;
        }
    } watcher;
    DocumentView view(openDoc(makePdf(QStringLiteral("penarea.pdf"), 1)));
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setTool(ToolMode::Pen);
    waitForRenders(view);
    sendMouse(view, QEvent::MouseButtonPress, {200, 100}, Qt::LeftButton, Qt::LeftButton);
    for (int x = 205; x <= 500; x += 5) sendMouse(view, QEvent::MouseMove, QPointF(x, 100), Qt::NoButton, Qt::LeftButton);
    QCoreApplication::processEvents();
    view.viewport()->installEventFilter(&watcher);
    sendMouse(view, QEvent::MouseMove, {505, 104}, Qt::NoButton, Qt::LeftButton);
    QCoreApplication::processEvents();
    QVERIFY(watcher.painted.contains(QPoint(505, 104)));
    QVERIFY2(watcher.painted.width() < 60 && watcher.painted.height() < 40, qPrintable(QDebug::toString(watcher.painted)));
    sendMouse(view, QEvent::MouseButtonRelease, {505, 104}, Qt::LeftButton, Qt::NoButton);
}

void WaddleTests::markupStaysOnScreen()
{
    for (bool dark : {false, true}) {
        for (ToolMode tool : {ToolMode::Highlight, ToolMode::Underline, ToolMode::StrikeOut}) {
            auto doc = openDoc(makePdf(QStringLiteral("staymarkup.pdf"), 1));
            DocumentView view(doc);
            view.resize(900, 700);
            view.show();
            QVERIFY(QTest::qWaitForWindowExposed(&view));
            view.setDarkMode(dark);
            view.setTool(tool);
            waitForRenders(view);
            const QImage before = view.viewport()->grab().toImage();
            QVERIFY(view.annotations()->addMarkup(tool, {{0, doc->highlightSelection(0, QPointF(60, 80), QPointF(300, 105))}}));
            const QImage first = view.viewport()->grab().toImage();
            QVERIFY(first != before);
            waitForRenders(view);
            const QImage rendered = view.viewport()->grab().toImage();
            QVERIFY(rendered != before);
            const int changed = differentPixels(first, rendered);
            QVERIFY2(changed < 60, qPrintable(QStringLiteral("%1 %2 %3").arg(changed).arg(int(tool)).arg(dark)));
        }
    }
}

void WaddleTests::thumbnailKeepsItsPicture()
{
    const QString path = makePdf(QStringLiteral("staythumb.pdf"), 1);
    MainWindow w;
    w.show();
    QVERIFY(w.openFile(path));
    QListView* list = nullptr;
    for (QListView* l : w.findChild<Sidebar*>()->findChildren<QListView*>())
        if (!qobject_cast<QListWidget*>(l)) list = l;   // not the bookmarks or annotations
    QVERIFY(list);
    const auto picture = [&] {
        return list->model()->index(0, 0).data(Qt::DecorationRole).value<QPixmap>().toImage();
    };
    const auto isBlank = [](const QImage& img) {
        return countPixels(img, [](QColor c) { return c != QColor(Qt::white); }) == 0;
    };
    QTRY_VERIFY(!isBlank(picture()));
    auto* doc = w.findChild<DocumentView*>()->document();
    const QImage before = picture();
    QVERIFY(doc->addInk(0, {{QPointF(100, 400), QPointF(500, 400)}}, 20, Qt::red));
    QCOMPARE(picture(), before);
    QTRY_VERIFY(countPixels(picture(), [](QColor c) { return isRed(c); }) > 0);
    doc->undo();
    QVERIFY(!isBlank(picture()));
}

void WaddleTests::newestImageOfAPage()
{
    auto doc = openDoc(makePdf(QStringLiteral("newest.pdf"), 1));
    PageCache& cache = PageCache::instance();
    RenderQueue::Request r;
    r.doc = doc;
    r.boundsPt = doc->pageBounds(0);
    r.version = doc->pageVersion(0);
    r.generation = std::make_shared<std::atomic<int>>(0);
    const auto render = [&](const RenderQueue::Request& request) {
        bool done = false;
        RenderQueue::instance().request(request, this, [&] { done = true; });
        return QTest::qWaitFor([&] { return done; });
    };
    quint64 version = 99;
    QVERIFY(RenderQueue::newest(r, &version).isNull());
    QCOMPARE(version, 0u);
    QVERIFY(render(r));
    RenderQueue::Request next = r;
    ++next.version;
    QVERIFY(!RenderQueue::newest(next, &version).isNull());
    QCOMPARE(version, r.version);
    // The new one takes the place of the old one, which can't come back.
    QVERIFY(render(next));
    QVERIFY(!RenderQueue::newest(next, &version).isNull());
    QCOMPARE(version, next.version);
    QVERIFY(!cache.contains(RenderQueue::key(r)));
    QVERIFY(render(r));
    QVERIFY(!cache.contains(RenderQueue::key(r)));
}

void WaddleTests::editsKeepThePageContent()
{
    auto doc = openDoc(makePdf(QStringLiteral("keepcontent.pdf"), 1));
    fz_context* ctx = MuContext::get();
    fz_display_list* content = doc->displayList(0);
    fz_display_list* annots = doc->annotationList(0);
    QVERIFY(doc->addInk(0, {{QPointF(100, 100), QPointF(200, 100)}}, 6, Qt::red));
    fz_display_list* contentAfter = doc->displayList(0);
    fz_display_list* annotsAfter = doc->annotationList(0);
    QCOMPARE(contentAfter, content);
    QVERIFY(annotsAfter != annots);
    for (fz_display_list* l : {content, annots, contentAfter, annotsAfter}) fz_drop_display_list(ctx, l);
}

void WaddleTests::selectionFollowsThePage_data()
{
    // What the file draws, a drag, and the text it should get.
    QTest::addColumn<QString>("content");
    QTest::addColumn<QString>("box");
    QTest::addColumn<QPointF>("from");
    QTest::addColumn<QPointF>("to");
    QTest::addColumn<QString>("text");
    const QStringList words{"alpha", "bravo", "charlie", "delta", "echo", "foxtrot", "golf", "hotel"};
    const auto word = [&](int row, int k) { return words[(row * 3 + k * (row % 2 ? 5 : 1)) % 8] + QString::number(row); };
    const auto draw = [](double x, double y, const QString& t) {
        return QStringLiteral("BT /F 10 Tf %1 %2 Td (%3) Tj ET\n").arg(x).arg(800 - y).arg(t);
    };
    const auto line = [&](int row) { return QStringList{word(row, 0), word(row, 1), word(row, 2), word(row, 3)}.join(' '); };
    const QString page = QStringLiteral("0 0 600 800");

    QString shuffled;
    for (int i = 0; i < 20; ++i) shuffled += draw(50, 100 + 14 * ((i * 7) % 20), line((i * 7) % 20));
    const QString threeLines = line(3) + '\n' + line(4) + '\n' + line(5);
    QTest::newRow("lines in any order") << shuffled << page << QPointF(45, 139) << QPointF(400, 167) << threeLines;
    QTest::newRow("upwards") << shuffled << page << QPointF(400, 167) << QPointF(45, 139) << threeLines;

    QFont helvetica(QStringLiteral("Helvetica"));
    helvetica.setPixelSize(10);
    QStringList pieces;
    for (int row = 0; row < 20; ++row) {
        double x = 50;
        for (int k = 0; k < 4; ++k) {
            pieces.append(draw(x, 100 + 14 * row, word(row, k)));
            x += QFontMetricsF(helvetica).horizontalAdvance(word(row, k)) + 4;
        }
    }
    QString mixed;
    for (int i = 0; i < 80; ++i) mixed += pieces[(i * 37) % 80];
    QTest::newRow("words in any order") << mixed << page << QPointF(45, 139) << QPointF(400, 167) << threeLines;

    QString rows, columns;
    for (int row = 0; row < 20; ++row) {
        rows += draw(50, 100 + 14 * row, line(row)) + draw(300, 100 + 14 * row, QStringLiteral("right ") + line(row));
        columns += draw(50, 100 + 14 * row, line(row));
    }
    for (int row = 0; row < 20; ++row) columns += draw(300, 97 + 14 * row, QStringLiteral("right ") + line(row));
    QTest::newRow("columns drawn row by row") << rows << page << QPointF(45, 139) << QPointF(260, 167) << threeLines;
    QTest::newRow("end beside the column") << columns << page << QPointF(45, 139) << QPointF(283, 167) << threeLines;
    QTest::newRow("along one row") << rows << page << QPointF(45, 139) << QPointF(560, 139)
                                   << line(3) + QStringLiteral(" right ") + line(3);

    // MuPDF leaves out letters that are narrower than a point.
    QTest::newRow("tiny page") << QStringLiteral("0.1 0 0 0.1 0 0 cm\n") + shuffled << QStringLiteral("0 0 60 80")
                               << QPointF(4.5, 13.9) << QPointF(40, 16.7) << threeLines;
}

void WaddleTests::selectionFollowsThePage()
{
    QFETCH(QString, content);
    QFETCH(QString, box);
    QFETCH(QPointF, from);
    QFETCH(QPointF, to);
    QFETCH(QString, text);
    auto doc = openDoc(writeRawPdf(QStringLiteral("order.pdf"), {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R >>"), QStringLiteral("<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
        QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [%1] /Contents 4 0 R /Resources << /Font << /F << "
                       "/Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> >>").arg(box),
        QStringLiteral("<< /Length %1 >>\nstream\n%2\nendstream").arg(content.size()).arg(content)}));
    QCOMPARE(doc->copySelection(0, from, to), text);
    const auto quads = doc->highlightSelection(0, from, to);
    const double size = std::abs(from.y() - to.y()) < 1 ? 10 : std::abs(from.y() - to.y()) / 2.8;
    const double top = std::min(from.y(), to.y()) - size, bottom = std::max(from.y(), to.y()) + size;
    for (const QuadF& q : quads) {
        QVERIFY(q.bounds().top() > top && q.bounds().bottom() < bottom);
        QVERIFY(q.bounds().height() > size * 0.8 && q.bounds().height() < size * 1.6);
    }
    // The export and the sidebar find the same text again.
    QVERIFY(doc->addMarkup(0, MarkupKind::Highlight, quads, Qt::yellow));
    QCOMPARE(doc->annotations(0, true)[0].quoted, text);
}

void WaddleTests::selectionAcrossPages()
{
    auto doc = openDoc(makePdf(QStringLiteral("pages.pdf"), 3));
    DocumentView view(doc);
    view.resize(900, 900);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setZoom(0.25);   // all of them are in view
    QVERIFY(view.pageAt(view.pageToView(2, QPointF(300, 800))) == 2);
    const auto drag = [&](int page, QPointF from, int toPage, QPointF to) {
        const QPointF a = view.pageToView(page, from), b = view.pageToView(toPage, to);
        sendMouse(view, QEvent::MouseButtonPress, a, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 4; ++i) sendMouse(view, QEvent::MouseMove, a + (b - a) * i / 4, Qt::NoButton, Qt::LeftButton);
        sendMouse(view, QEvent::MouseButtonRelease, b, Qt::LeftButton, Qt::NoButton);
    };
    const auto copied = [&] {
        QGuiApplication::clipboard()->clear();
        view.copySelection();
        return QGuiApplication::clipboard()->text().split(u'\n');
    };
    const auto line = [](int i) { return QStringLiteral("Line %1: The quick brown fox jumps over the lazy duck.").arg(i); };
    const auto y = [](int i) { return 156 + 18 * (i - 1); };   // of that line, with the page's margin

    // From line 29 on the first page to line 2 on the last one, both ways.
    QStringList wanted{line(29), line(30), QStringLiteral("Hello Waddle page 2")};
    for (int i = 1; i <= 30; ++i) wanted += line(i);
    wanted += {QStringLiteral("Hello Waddle page 3"), line(1), line(2)};
    view.setTool(ToolMode::Select);
    drag(0, QPointF(50, y(29)), 2, QPointF(500, y(2)));
    QCOMPARE(copied(), wanted);
    drag(2, QPointF(500, y(2)), 0, QPointF(50, y(29)));
    QCOMPARE(copied(), wanted);
    // Up to the next page's margin there is nothing of it, and nothing of this page from its lower margin.
    drag(0, QPointF(50, y(30)), 1, QPointF(300, 20));
    QCOMPARE(copied(), QStringList(line(30)));
    drag(0, QPointF(300, 830), 1, QPointF(500, 100));
    QCOMPARE(copied(), QStringList(QStringLiteral("Hello Waddle page 2")));
    // Back on the first page it is as if the drag had never left it.
    const QPointF from = view.pageToView(0, QPointF(50, y(3))), there = view.pageToView(1, QPointF(300, y(5)));
    const QPointF back = view.pageToView(0, QPointF(500, y(4)));
    sendMouse(view, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    for (QPointF pos : {there, back}) sendMouse(view, QEvent::MouseMove, pos, Qt::NoButton, Qt::LeftButton);
    sendMouse(view, QEvent::MouseButtonRelease, back, Qt::LeftButton, Qt::NoButton);
    QCOMPARE(copied(), QStringList({line(3), line(4)}));

    // Each page gets a mark of its own, and they are one step to undo.
    view.setTool(ToolMode::Highlight);
    const QPointF start = view.pageToView(0, QPointF(50, y(29))), end = view.pageToView(2, QPointF(500, y(2)));
    waitForRenders(view);
    const QImage before = view.viewport()->grab().toImage();
    sendMouse(view, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    sendMouse(view, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
    const QImage dragging = view.viewport()->grab().toImage();
    QVERIFY(differentPixels(before, dragging) > 5000);
    sendMouse(view, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
    QStringList quoted;
    for (int page = 0; page < 3; ++page) {
        const auto annots = doc->annotations(page, true);
        QCOMPARE(annots.size(), 1);
        quoted += annots[0].quoted.split(u'\n');
    }
    QCOMPARE(quoted, wanted);
    waitForRenders(view);
    QVERIFY(differentPixels(dragging, view.viewport()->grab().toImage()) < 500);
    doc->undo();
    for (int page = 0; page < 3; ++page) QVERIFY(doc->annotations(page).isEmpty());
    QVERIFY(!doc->canUndo());
    doc->redo();
    for (int page = 0; page < 3; ++page) QCOMPARE(doc->annotations(page).size(), 1);
    doc->save();
    QVERIFY(!isDamaged(doc->path()));
    for (int page = 0; page < 3; ++page) QCOMPARE(doc->annotations(page).size(), 1);

    // If one page can't be marked, none is.
    const QVector<QuadF> quads = doc->highlightSelection(0, QPointF(50, y(1)), QPointF(500, y(1)));
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("^Highlight failed")));
    QVERIFY(!doc->addMarkup({{0, quads}, {99, quads}}, MarkupKind::Highlight, Qt::yellow));
    QCOMPARE(doc->annotations(0).size(), 1);
}

void WaddleTests::selectionInScans_data()
{
    QTest::addColumn<int>("turn");
    QTest::newRow("upright") << 0;
    QTest::newRow("lines run down the page") << 90;
    QTest::newRow("lines run up the page") << -90;
}

// A page that is only a picture, and not quite straight.
void WaddleTests::selectionInScans()
{
    QFETCH(int, turn);
    QImage scan(1654, 2339, QImage::Format_RGB32);   // A4 at 200 dpi
    scan.fill(QColor(238, 235, 228));
    {
        QPainter p(&scan);
        p.scale(200 / 72.0, 200 / 72.0);
        p.rotate(0.6);
        QFont f(QStringLiteral("DejaVu Serif"));
        f.setPixelSize(11);
        p.setFont(f);
        p.setPen(QColor(50, 50, 60));
        for (int row = 0; row < 20; ++row) {
            p.drawText(QPointF(60, 100 + 16 * row), QStringLiteral("The scanned words of the left"));
            p.drawText(QPointF(330, 100 + 16 * row), QStringLiteral("and those of the right column"));
        }
    }
    const QString path = m_dir.filePath(QStringLiteral("scan.pdf"));
    {
        QPdfWriter w(path);
        w.setResolution(72);
        w.setPageSize(QPageSize(QPageSize::A4));
        w.setPageMargins({});
        if (turn) w.setPageOrientation(QPageLayout::Landscape);
        QPainter p(&w);
        p.drawImage(turn ? QRectF(0, 0, 842, 595) : QRectF(0, 0, 595, 842), turn ? scan.transformed(QTransform().rotate(turn)) : scan);
    }
    auto doc = openDoc(path);
    // From the upright page to the turned one.
    const QTransform onPage = turn > 0   ? QTransform(0, 1, -1, 0, 842, 0)
                              : turn < 0 ? QTransform(0, -1, 1, 0, 0, 595)
                                         : QTransform();
    const auto at = [&](double x, double y) { return onPage.map(QPointF(x, y)); };
    const auto upright = [&](const QuadF& q) {
        const QTransform back = onPage.inverted();
        return QRectF(back.map(q.ul), back.map(q.lr));   // the corners must be the right ones, for underlines
    };
    const auto quads = doc->highlightSelection(0, at(55, 128), at(300, 163));   // rows 2 to 4
    QCOMPARE(quads.size(), 3);
    for (int i = 0; i < 3; ++i) {
        const QRectF r = upright(quads[i]);
        QVERIFY2(std::abs(r.center().y() - (129 + 16 * i + 1.5)) < 3.5, qPrintable(QString::number(r.center().y())));
        QVERIFY(r.left() > 50 && r.left() < 66 && r.right() > 200 && r.right() < 300);
        QVERIFY(r.height() > 8 && r.height() < 18);
    }
    QVERIFY(doc->copySelection(0, at(55, 128), at(300, 163)).isEmpty());
    QPointF a = at(100, 97), b = a;
    doc->snapSelection(0, a, b, FZ_SELECT_WORDS);   // "scanned"
    const auto word = doc->highlightSelection(0, a, b);
    QCOMPARE(word.size(), 1);
    const double width = upright(word[0]).width();
    QVERIFY2(width > 35 && width < 60, qPrintable(QString::number(width)));
    QVERIFY(doc->highlightSelection(0, at(55, 800), at(56, 800)).size() <= 1);
}

void WaddleTests::highlightShowsWhileDragging()
{
    for (bool dark : {false, true}) {
        for (ToolMode tool : {ToolMode::Highlight, ToolMode::Underline, ToolMode::StrikeOut}) {
            auto doc = openDoc(makePdf(QStringLiteral("dragmark.pdf"), 1));
            DocumentView view(doc);
            view.resize(900, 700);
            view.show();
            QVERIFY(QTest::qWaitForWindowExposed(&view));
            view.setDarkMode(dark);
            view.setTool(tool);
            waitForRenders(view);
            const QImage before = view.viewport()->grab().toImage();
            const QPointF from = view.pageToView(0, QPointF(100, 146)), to = view.pageToView(0, QPointF(250, 182));
            sendMouse(view, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            sendMouse(view, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
            const int half = differentPixels(before, view.viewport()->grab().toImage());
            QVERIFY(dark || tool != ToolMode::Highlight || half > 500);   // on a dark page it is dimmer
            sendMouse(view, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
            const QImage dragging = view.viewport()->grab().toImage();
            QVERIFY(dragging != before && differentPixels(before, dragging) >= half);
            sendMouse(view, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
            QCOMPARE(doc->annotations(0).size(), 1);
            waitForRenders(view);
            const int changed = differentPixels(dragging, view.viewport()->grab().toImage());
            QVERIFY2(changed < 150, qPrintable(QStringLiteral("%1 %2 %3").arg(changed).arg(int(tool)).arg(dark)));
        }
    }
}

void WaddleTests::clickedMarkupCanBeRemoved()
{
    auto doc = openDoc(makePdf(QStringLiteral("unmark.pdf"), 1));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    const auto click = [&](QPointF pt) {
        const QPointF pos = view.pageToView(0, pt);
        sendMouse(view, QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton);
        sendMouse(view, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
    };
    const QPointF marked(150, 92), elsewhere(150, 400);
    const auto bar = [&] { return view.viewport()->findChild<MarkupBar*>(); };
    for (ToolMode tool : {ToolMode::Highlight, ToolMode::Underline, ToolMode::Select}) {
        view.setTool(tool);
        QVERIFY(doc->addMarkup(0, MarkupKind::Highlight, doc->highlightSelection(0, QPointF(60, 92), QPointF(300, 92)), Qt::yellow));
        click(elsewhere);
        QVERIFY(!bar() || !bar()->isVisible());
        click(marked);
        QCOMPARE(doc->annotations(0).size(), 1);   // a click doesn't mark anything
        QVERIFY(bar() && bar()->isVisible());
        QVERIFY(view.viewport()->rect().contains(bar()->geometry()));
        QVERIFY(!bar()->geometry().contains(view.pageToView(0, marked).toPoint()));
        click(elsewhere);
        QVERIFY(!bar()->isVisible());

        click(marked);
        auto* green = bar()->findChildren<QToolButton*>().at(1);
        green->click();
        QVERIFY(bar()->isVisible() && green->isChecked());
        QCOMPARE(doc->annotations(0)[0].color.name(), QStringLiteral("#a5e65a"));
        const QPoint at = bar()->pos();
        view.verticalScrollBar()->setValue(view.verticalScrollBar()->value() + 10);
        QCOMPARE(at.y() - bar()->y(), 10);   // stays with the text
        view.verticalScrollBar()->setValue(view.verticalScrollBar()->value() - 10);

        bar()->findChild<QToolButton*>(QStringLiteral("removeMarkup"))->click();
        QVERIFY(doc->annotations(0).isEmpty());
        QVERIFY(!bar()->isVisible());
        doc->undo();
        QCOMPARE(doc->annotations(0).size(), 1);
        click(marked);
        QTest::keyClick(&view, Qt::Key_Delete);
        QVERIFY(doc->annotations(0).isEmpty());

        // A double click on a highlight doesn't put a second one on top.
        doc->undo();
        QTest::qWait(QApplication::doubleClickInterval() + 50);
        if (toolMarksText(tool)) {
            click(marked);
            sendMouse(view, QEvent::MouseButtonDblClick, view.pageToView(0, marked), Qt::LeftButton, Qt::LeftButton);
            sendMouse(view, QEvent::MouseButtonRelease, view.pageToView(0, marked), Qt::LeftButton, Qt::NoButton);
            QCOMPARE(doc->annotations(0).size(), 1);
        }
        view.annotations()->clearSelection();
        QVERIFY(doc->deleteAnnot(0, 0));
    }
}

void WaddleTests::selectedTextCanBeMarkedFromTheMenu()
{
    auto doc = openDoc(makePdf(QStringLiteral("menumark.pdf"), 1));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setTool(ToolMode::Select);
    // Right-clicks the text and chooses `item`. Returns what the menu offered.
    const auto choose = [&](const QString& item) {
        QStringList offered;
        QTimer::singleShot(0, &view, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) return;
            QAction* chosen = nullptr;
            for (QAction* a : menu->actions()) {
                offered += a->text();
                if (a->text() == item) chosen = a;
            }
            if (chosen) chosen->trigger();
            menu->close();
        });
        const QPointF pos = view.pageToView(0, QPointF(100, 92));
        sendMouse(view, QEvent::MouseButtonPress, pos, Qt::RightButton, Qt::RightButton);
        QContextMenuEvent open(QContextMenuEvent::Mouse, pos.toPoint(), view.viewport()->mapToGlobal(pos.toPoint()));
        QApplication::sendEvent(view.viewport(), &open);
        sendMouse(view, QEvent::MouseButtonRelease, pos, Qt::RightButton, Qt::NoButton);
        return offered;
    };
    const auto select = [&] {
        const QPointF from = view.pageToView(0, QPointF(58, 92)), to = view.pageToView(0, QPointF(400, 92));
        sendMouse(view, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        sendMouse(view, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        sendMouse(view, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    };
    QVERIFY(!choose({}).contains(QStringLiteral("Highlight")));   // nothing is selected
    const QVector<std::tuple<QString, int, ToolMode>> items{
        {QStringLiteral("Highlight"), PDF_ANNOT_HIGHLIGHT, ToolMode::Highlight},
        {QStringLiteral("Underline"), PDF_ANNOT_UNDERLINE, ToolMode::Underline},
        {QStringLiteral("Strike Out"), PDF_ANNOT_STRIKE_OUT, ToolMode::StrikeOut}};
    for (const auto& [item, type, tool] : items) {
        select();
        QVERIFY(choose({}).contains(item));
        QVERIFY(doc->annotations(0).isEmpty());   // closing the menu changes nothing
        QVERIFY(choose(item).contains(QStringLiteral("Copy")));
        const auto annots = doc->annotations(0, true);
        QCOMPARE(annots.size(), 1);
        QCOMPARE(annots[0].type, type);
        QCOMPARE(annots[0].quoted, QStringLiteral("Hello Waddle page 1"));
        QCOMPARE(annots[0].color.name(), ToolOptions::instance().color(tool).name());
        const QStringList after = choose({});
        QVERIFY(!after.contains(item));   // the selection is gone, and the mark can be removed
        QVERIFY(after.contains(AnnotationController::removeText(type)));
        view.annotations()->clearSelection();
        doc->undo();
        QVERIFY(doc->annotations(0).isEmpty());
    }
}

void WaddleTests::tripleClickMarksTheLineOnce()
{
    auto doc = openDoc(makePdf(QStringLiteral("triple.pdf"), 1));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setTool(ToolMode::Highlight);
    const QPointF word = view.pageToView(0, QPointF(100, 95));
    const auto clicks = [&](int count) {
        for (int i = 1; i <= count; ++i) {
            sendMouse(view, i == 2 ? QEvent::MouseButtonDblClick : QEvent::MouseButtonPress, word, Qt::LeftButton, Qt::LeftButton);
            sendMouse(view, QEvent::MouseButtonRelease, word, Qt::LeftButton, Qt::NoButton);
        }
    };
    clicks(2);
    QCOMPARE(doc->annotations(0, true).size(), 1);
    QCOMPARE(doc->annotations(0, true)[0].quoted.trimmed(), QStringLiteral("Hello"));
    doc->undo();
    QTest::qWait(QApplication::doubleClickInterval() + 50);

    QVERIFY(doc->addNote(0, QPointF(300, 300), QStringLiteral("other"), Qt::yellow));
    clicks(3);
    const auto annots = doc->annotations(0, true);
    QCOMPARE(annots.size(), 2);
    QCOMPARE(annots[0].type, int(PDF_ANNOT_TEXT));
    QCOMPARE(annots[1].quoted.trimmed(), QStringLiteral("Hello Waddle page 1"));
    doc->undo();   // back to the word
    QCOMPARE(doc->annotations(0, true)[1].quoted.trimmed(), QStringLiteral("Hello"));
    doc->undo();
    QCOMPARE(doc->annotations(0).size(), 1);
}

void WaddleTests::handToolFollowsLinks()
{
    auto doc = openDoc(writeRawPdf(QStringLiteral("handlink.pdf"), {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R >>"), QStringLiteral("<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>"),
        QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots ["
                       "<< /Type /Annot /Subtype /Link /Rect [100 650 300 750] /Dest [4 0 R /Fit] >>] >>"),
        QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots ["
                       "<< /Type /Annot /Subtype /Link /Rect [0 0 612 792] /Dest [3 0 R /Fit] >>] >>")}));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setTool(ToolMode::Browse);
    const QPoint link = view.pageToView(0, QPointF(200, 100)).toPoint();
    const QPoint above = link - QPoint(0, 40);
    sendMouse(view, QEvent::MouseButtonPress, link, Qt::LeftButton, Qt::LeftButton);   // a drag only pans
    sendMouse(view, QEvent::MouseMove, above, Qt::NoButton, Qt::LeftButton);
    sendMouse(view, QEvent::MouseButtonRelease, above, Qt::LeftButton, Qt::NoButton);
    QCOMPARE(view.currentPage(), 0);
    view.goToPage(0);
    QTest::mouseClick(view.viewport(), Qt::MiddleButton, {}, link);
    QCOMPARE(view.currentPage(), 0);
    QTest::mouseClick(view.viewport(), Qt::LeftButton, {}, link);
    QCOMPARE(view.currentPage(), 1);
    // The second half of a double click doesn't follow the link that is there now.
    sendMouse(view, QEvent::MouseButtonDblClick, link, Qt::LeftButton, Qt::LeftButton);
    sendMouse(view, QEvent::MouseButtonRelease, link, Qt::LeftButton, Qt::NoButton);
    QCOMPARE(view.currentPage(), 1);
}

void WaddleTests::externalLinkSchemes()
{
    for (const char* uri : {"http://example.com", "https://example.com/a?b=c", "HTTPS://EXAMPLE.COM",
                            "mailto:duck@example.com"})
        QVERIFY2(Document::isSafeExternalLink(QString::fromLatin1(uri)), uri);
    for (const char* uri : {"file:///etc/passwd", "smb://host/share", "ftp://example.com", "javascript:alert(1)",
                            "custom-handler:run", ""})
        QVERIFY2(!Document::isSafeExternalLink(QString::fromLatin1(uri)), uri);
}

void WaddleTests::mouseMoveKeepsStatusMessages()
{
    auto doc = openDoc(makePdf(QStringLiteral("status.pdf"), 1));   // has no links
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QSignalSpy spy(&view, &DocumentView::statusMessage);
    const QPointF pos(300, 300);
    QMouseEvent move(QEvent::MouseMove, pos, view.viewport()->mapToGlobal(pos), Qt::NoButton, Qt::NoButton,
                     Qt::NoModifier);
    QApplication::sendEvent(view.viewport(), &move);
    QCOMPARE(spy.count(), 0);   // an empty message here would clear "Saved", "Reloaded"…
}

void WaddleTests::sessionCoversEveryWindow()
{
    const QString a = makePdf(QStringLiteral("window-a.pdf"), 1);
    const QString b = makePdf(QStringLiteral("window-b.pdf"), 1);
    MainWindow first, second;
    first.show();
    second.show();
    QVERIFY(first.openFile(a));
    QVERIFY(second.openFile(b));
    MainWindow::saveSession();
    QStringList paths;
    for (const auto& entry : Settings::session()) paths << entry.path;
    QCOMPARE(paths.size(), 2);
    QVERIFY(paths.contains(a) && paths.contains(b));

    // An independent --new-window instance leaves the saved session alone.
    Settings::setSession({}, 0);
    MainWindow::setSessionSavingEnabled(false);
    MainWindow::saveSession();
    MainWindow::setSessionSavingEnabled(true);
    QVERIFY(Settings::session().isEmpty());
}

void WaddleTests::pageLabels()
{
    const QString page = QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>");
    auto doc = openDoc(writeRawPdf(QStringLiteral("labels.pdf"), {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R /PageLabels << /Nums [0 << /S /r >> 2 << /S /D >>] >> >>"),
        QStringLiteral("<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 >>"), page, page, page}));
    QCOMPARE(doc->pageLabel(0), QStringLiteral("i"));
    QCOMPARE(doc->pageLabel(1), QStringLiteral("ii"));
    QCOMPARE(doc->pageLabel(2), QStringLiteral("1"));
    QCOMPARE(doc->pageForLabel(QStringLiteral("II")), 1);
    QCOMPARE(doc->pageForLabel(QStringLiteral("1")), 2);   // a printed label wins
    QCOMPARE(doc->pageForLabel(QStringLiteral("3")), 2);   // a position still works
    QCOMPARE(doc->pageForLabel(QStringLiteral("nine")), -1);

    auto plain = openDoc(makePdf(QStringLiteral("nolabels.pdf"), 2));
    QCOMPARE(plain->pageLabel(1), QStringLiteral("2"));
    QCOMPARE(plain->pageForLabel(QStringLiteral("2")), 1);
}

void WaddleTests::brokenPageLabels()
{
    const auto open = [&](const QString& name, const QString& labels) {
        const QString page = QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>");
        return openDoc(writeRawPdf(name, {
            QStringLiteral("<< /Type /Catalog /Pages 2 0 R /PageLabels 5 0 R >>"),
            QStringLiteral("<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>"), page, page, labels}));
    };
    // MuPDF recurses without end into a tree that contains itself.
    for (const char* labels : {"<< /Kids [5 0 R] >>", "<< /Kids [5 0 R 5 0 R] /Nums [0 << /S /r >>] >>"}) {
        auto doc = open(QStringLiteral("labels-loop.pdf"), QString::fromLatin1(labels));
        QCOMPARE(doc->pageCount(), 2);
        QCOMPARE(doc->pageLabel(1), QStringLiteral("2"));
    }
    // A label of nothing but a byte order mark.
    auto doc = open(QStringLiteral("labels-bom.pdf"), QStringLiteral("<< /Nums [0 << /P <FEFFFEFF> >> 1 << /S /r >>] >>"));
    QCOMPARE(doc->pageLabel(0), QStringLiteral("1"));
    QCOMPARE(doc->pageLabel(1), QStringLiteral("i"));
}

void WaddleTests::signatureDetection()
{
    auto doc = openDoc(writeRawPdf(QStringLiteral("signed.pdf"), {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R /AcroForm << /SigFlags 3 /Fields [] >> >>"),
        QStringLiteral("<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
        QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>")}));
    QVERIFY(doc->hasSignatures());
    QVERIFY(!doc->saveBreaksSignatures());   // an incremental save keeps them valid
    QVERIFY(doc->addNote(0, QPointF(50, 50), QStringLiteral("note"), Qt::yellow));
    doc->undo();
    doc->redo();
    QVERIFY(doc->saveBreaksSignatures());    // after undo, save() rewrites the file

    auto plain = openDoc(makePdf(QStringLiteral("unsigned.pdf"), 1));
    QVERIFY(!plain->hasSignatures());
}

void WaddleTests::searchOptions()
{
    const QString path = m_dir.filePath(QStringLiteral("words.pdf"));
    {
        QPdfWriter w(path);
        w.setResolution(72);
        QPainter p(&w);
        QFont f(QStringLiteral("DejaVu Sans"));
        f.setPixelSize(16);
        p.setFont(f);
        p.drawText(QPointF(60, 100), QStringLiteral("The cat sat. A Cat concatenated caterpillars."));
        p.end();
    }
    auto doc = openDoc(path);
    const QString cat = QStringLiteral("cat");
    QCOMPARE(doc->search(0, cat).size(), 4);
    SearchOptions exact;
    exact.matchCase = true;
    QCOMPARE(doc->search(0, cat, exact).size(), 3);
    SearchOptions word;
    word.wholeWord = true;
    QCOMPARE(doc->search(0, cat, word).size(), 2);
    SearchOptions both;
    both.matchCase = true;
    both.wholeWord = true;
    const auto hits = doc->search(0, cat, both);
    QCOMPARE(hits.size(), 1);
    QCOMPARE(hits[0].size(), 1);
    QVERIFY(hits[0][0].bounds().width() > 5);
    QCOMPARE(doc->search(0, QStringLiteral("nothing"), both).size(), 0);
}

void WaddleTests::searchOptionsIgnoreSpacing()
{
    // The first line ends in a space, and the second has two in a row.
    auto doc = openDoc(writeTextPdf(QStringLiteral("spacing.pdf"), QStringLiteral(
        "BT /F 12 Tf 72 700 Td (see the lazy ) Tj 0 -14 Td (duck  today) Tj ET")));
    SearchOptions exact;
    exact.matchCase = exact.wholeWord = true;
    for (const SearchOptions& options : {SearchOptions(), exact}) {
        QCOMPARE(doc->search(0, QStringLiteral("lazy duck"), options).size(), 1);
        QCOMPARE(doc->search(0, QStringLiteral("duck today"), options).size(), 1);
        QCOMPARE(doc->search(0, QStringLiteral("lazy  duck"), options).size(), 1);
        QCOMPARE(doc->search(0, QStringLiteral("lazyduck"), options).size(), 0);
    }
    QCOMPARE(doc->search(0, QStringLiteral("lazy duck"), exact)[0].size(), 2);   // a quad on each line
    QCOMPARE(doc->search(0, QStringLiteral(" duck "), exact).size(), 1);
}

void WaddleTests::searchOptionsRightToLeft()
{
    const QString path = m_dir.filePath(QStringLiteral("hebrew.pdf"));
    const QString word = QString::fromUtf8("שלום");
    {
        QPdfWriter w(path);
        w.setResolution(72);
        QPainter p(&w);
        QFont f(QStringLiteral("DejaVu Sans"));
        f.setPixelSize(24);
        p.setFont(f);
        p.drawText(QPointF(60, 100), word);
        p.end();
    }
    auto doc = openDoc(path);
    SearchOptions options;
    options.wholeWord = true;
    const auto exact = doc->search(0, word, options);
    QCOMPARE(exact.size(), 1);
    QRectF whole;   // plain search reports the letters one by one
    const auto plain = doc->search(0, word);
    for (const QuadF& q : plain.value(0)) whole |= q.bounds();
    QCOMPARE(exact[0].size(), 1);
    QVERIFY(whole.width() > 30);
    QVERIFY(qAbs(exact[0][0].bounds().width() - whole.width()) < 1);
}

void WaddleTests::selectAllText()
{
    const auto line = [](int x, int y, const char* text) {
        return QStringLiteral("BT /F 12 Tf %1 %2 Td (%3) Tj ET\n").arg(x).arg(y).arg(QString::fromLatin1(text));
    };
    const auto selected = [&](const QString& name, const QString& content) {
        DocumentView view(openDoc(writeTextPdf(name, content)));
        view.selectAll();
        QGuiApplication::clipboard()->clear();
        view.copySelection();
        return QGuiApplication::clipboard()->text().split(QLatin1Char('\n'));
    };
    // Two columns, the right one shorter, and nothing above them.
    QCOMPARE(selected(QStringLiteral("columns.pdf"),
                      line(72, 700, "left one") + line(72, 686, "left two") + line(72, 672, "left three") +
                          line(330, 700, "right one") + line(330, 686, "right two")),
             QStringList({"left one", "left two", "left three", "right one", "right two"}));
    // The page number comes first in the file.
    QCOMPARE(selected(QStringLiteral("number-first.pdf"),
                      line(300, 40, "7") + line(72, 700, "body one") + line(72, 686, "body two")),
             QStringList({"7", "body one", "body two"}));
}

void WaddleTests::replacementTextAtTheStartOfAPage_data()
{
    QTest::addColumn<QString>("content");
    QTest::addColumn<QString>("text");
    // The first two crash MuPDF 1.26.
    QTest::newRow("same end") << "/Span <</ActualText (xab)>> BDC (ab) Tj EMC" << "ab";
    QTest::newRow("nested") << "/Span <</ActualText (xy)>> BDC /Span <</ActualText (z)>> BDC (ab) Tj EMC EMC" << "ab";
    QTest::newRow("after text") << "(one) Tj /Span <</ActualText (xab)>> BDC (ab) Tj EMC" << "onexab";
    QTest::newRow("after invisible text") << "3 Tr (one) Tj /Span <</ActualText (xyz)>> BDC (abc) Tj EMC" << "onexyz";
    QTest::newRow("empty first") << "/Span <</ActualText (x)>> BDC EMC (one) Tj /Span <</ActualText (xyz)>> BDC (abc) Tj EMC (!) Tj"
                                 << "onexyz!";
}

void WaddleTests::replacementTextAtTheStartOfAPage()
{
    QFETCH(QString, content);
    QFETCH(QString, text);
    auto doc = openDoc(writeTextPdf(QStringLiteral("actualtext.pdf"), QStringLiteral("BT /F 20 Tf 72 700 Td %1 ET").arg(content)));
    QVector<QuadF> quads;
    QCOMPARE(doc->pageText(0, &quads), text);
    QCOMPARE(doc->search(0, text).size(), 1);
}

void WaddleTests::annotationDetailsAndEdits()
{
    const QString path = makePdf(QStringLiteral("details.pdf"), 1);
    {
        auto doc = openDoc(path);
        const auto quads = doc->highlightSelection(0, QPointF(60, 80), QPointF(300, 105));
        QVERIFY(doc->addMarkup(0, MarkupKind::Highlight, quads, Qt::yellow));
        QVERIFY(doc->addInk(0, {{QPointF(300, 300), QPointF(350, 350)}}, 2.0f, Qt::red));
        QVERIFY(doc->addFreeText(0, QRectF(60, 500, 200, 40), QStringLiteral("box"), {QStringLiteral("Helv"), 12, Qt::black}));

        auto annots = doc->annotations(0, true);
        QCOMPARE(annots.size(), 3);
        QVERIFY(annots[0].quoted.contains(QStringLiteral("Hello Waddle")));
        QCOMPARE(annots[1].lineWidth, 2.0f);
        QCOMPARE(annots[2].fontSize, 12.0f);

        QVERIFY(doc->setAnnotColor(0, annots[1].index, QColor(0, 0, 255)));
        QVERIFY(doc->setAnnotLineWidth(0, annots[1].index, 6));
        QVERIFY(doc->setAnnotColor(0, annots[2].index, QColor(255, 0, 0)));
        QVERIFY(doc->setAnnotFontSize(0, annots[2].index, 18));
        doc->save();
    }
    auto again = openDoc(path);
    const auto saved = again->annotations(0);
    QCOMPARE(saved.size(), 3);
    QCOMPARE(saved[1].color, QColor(0, 0, 255));
    QCOMPARE(saved[1].lineWidth, 6.0f);
    QCOMPARE(saved[2].color, QColor(255, 0, 0));
    QCOMPARE(saved[2].fontSize, 18.0f);
}

void WaddleTests::textBoxKeepsItsFont()
{
    const QString path = writeRawPdf(QStringLiteral("times.pdf"), {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R >>"), QStringLiteral("<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
        QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R] >>"),
        QStringLiteral("<< /Type /Annot /Subtype /FreeText /Rect [72 600 272 640] /Contents (text) /DA (/TiRo 12 Tf 0 g) >>")});
    auto doc = openDoc(path);
    QVERIFY(doc->setAnnotColor(0, 0, Qt::red));
    QVERIFY(doc->setAnnotFontSize(0, 0, 20));
    const AnnotInfo box = doc->annotations(0)[0];
    QCOMPARE(box.color, QColor(Qt::red));
    QCOMPARE(box.fontSize, 20.0f);
    doc->save();
    const QByteArray saved = readFile(path);
    QVERIFY(saved.contains("/TiRo 20 Tf 1 0 0 rg"));
    QVERIFY(!saved.contains("/Helv"));
}

void WaddleTests::eraserSkipsLinksPopupsAndForms()
{
    // One row of 20 pt squares, 30 pt apart. The last two widgets spell their subtype in odd but legal ways.
    const QStringList subtypes{QStringLiteral("/Link"), QStringLiteral("/Text"), QStringLiteral("/Popup"),
                               QStringLiteral("/Widget"), QStringLiteral("/Square"), QStringLiteral("/W#69dget"),
                               QStringLiteral("4 0 R")};
    QStringList objects{QStringLiteral("<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [] >> >>"),
                        QStringLiteral("<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
                        QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 240 200] "
                                       "/Annots [5 0 R 6 0 R 7 0 R 8 0 R 9 0 R 10 0 R 11 0 R] >>"),
                        QStringLiteral("/Widget")};
    for (int i = 0; i < subtypes.size(); ++i)
        objects << QStringLiteral("<< /Type /Annot /Subtype %1 /Rect [%2 170 %3 190] /FT /Tx /T (field%4) "
                                  "/A << /S /URI /URI (https://example.org) >> >>")
                       .arg(subtypes[i]).arg(10 + 30 * i).arg(30 + 30 * i).arg(i);
    const QString path = writeRawPdf(QStringLiteral("form.pdf"), objects);
    const auto savedSubtypes = [&] {
        fz_context* ctx = MuContext::get();
        pdf_document* pdf = pdf_open_document(ctx, QFile::encodeName(path).constData());
        pdf_obj* list = pdf_dict_get(ctx, pdf_lookup_page_obj(ctx, pdf, 0), PDF_NAME(Annots));
        QStringList out;
        for (int i = 0; i < pdf_array_len(ctx, list); ++i)
            out << QString::fromUtf8(pdf_to_name(ctx, pdf_dict_get(ctx, pdf_array_get(ctx, list, i), PDF_NAME(Subtype))));
        pdf_drop_document(ctx, pdf);
        return out;
    };
    QCOMPARE(savedSubtypes().size(), 7);

    QScopedPointer<DocumentTab> tab(DocumentTab::open(path, nullptr));
    QVERIFY(tab);
    Document* doc = tab->document();
    const auto listed = [&] {
        QVector<int> types;
        for (const AnnotInfo& a : doc->annotations(0, true)) types << a.type;
        return types;
    };
    QCOMPARE(listed(), QVector<int>({PDF_ANNOT_TEXT, PDF_ANNOT_SQUARE}));
    QVERIFY(doc->addNote(0, QPointF(100, 100), QStringLiteral("note"), Qt::yellow));
    doc->undo();
    QCOMPARE(listed(), QVector<int>({PDF_ANNOT_TEXT, PDF_ANNOT_SQUARE}));

    const auto sweep = [&] {
        for (int x = 0; x < 240; x += 5) tab->view()->annotations()->eraseAt(0, QPointF(x, 20), 4);
    };
    sweep();
    QCOMPARE(listed(), QVector<int>());
    sweep();   // nothing left that it may erase
    doc->save();
    QCOMPARE(savedSubtypes(), QStringList({QStringLiteral("Link"), QStringLiteral("Popup"), QStringLiteral("Widget"),
                                           QStringLiteral("Widget"), QStringLiteral("Widget")}));
    QCOMPARE(doc->links(0).size(), 1);
}

void WaddleTests::annotationPaneUpdatesEditedPages()
{
    auto doc = openDoc(makePdf(QStringLiteral("pane.pdf"), 4));
    AnnotationPane pane(doc);
    pane.resize(200, 400);
    pane.show();
    QVERIFY(QTest::qWaitForWindowExposed(&pane));
    auto* list = pane.findChild<QListWidget*>();
    QVERIFY(list);
    const auto rows = [&] {
        QStringList out;
        for (int i = 0; i < list->count(); ++i) out << list->item(i)->text().section(QLatin1Char('\n'), -1);
        return out;
    };
    const auto note = [&](int page, const QString& text) {
        return doc->addNote(page, QPointF(100, 100), text, Qt::yellow);
    };
    QTRY_COMPARE(rows(), QStringList{QStringLiteral("No annotations")});

    // Rows stay in page order, whatever order the pages are edited in.
    QVERIFY(note(2, QStringLiteral("c1")));
    QTRY_COMPARE(rows(), QStringList{QStringLiteral("c1")});
    QListWidgetItem* untouched = list->item(0);
    QVERIFY(note(0, QStringLiteral("a1")));
    QVERIFY(note(3, QStringLiteral("d1")));
    QTRY_COMPARE(rows(), (QStringList{QStringLiteral("a1"), QStringLiteral("c1"), QStringLiteral("d1")}));
    QCOMPARE(list->item(1), untouched);   // page 3 wasn't edited, so it wasn't listed again
    QVERIFY(note(0, QStringLiteral("a2")));
    QTRY_COMPARE(rows(), (QStringList{QStringLiteral("a1"), QStringLiteral("a2"), QStringLiteral("c1"), QStringLiteral("d1")}));
    QCOMPARE(list->item(2), untouched);

    // Deleting a page's last annotation removes its row.
    QVERIFY(doc->deleteAnnot(3, doc->annotations(3)[0].index));
    QTRY_COMPARE(rows(), (QStringList{QStringLiteral("a1"), QStringLiteral("a2"), QStringLiteral("c1")}));

    // Undo doesn't say which page changed, so everything is listed again.
    doc->undo();
    QTRY_COMPARE(rows(), (QStringList{QStringLiteral("a1"), QStringLiteral("a2"), QStringLiteral("c1"), QStringLiteral("d1")}));

    // Edits made while the list is hidden show up when it comes back.
    pane.hide();
    for (int page : {0, 0, 2, 3}) QVERIFY(doc->deleteAnnot(page, doc->annotations(page)[0].index));
    pane.show();
    QTRY_COMPARE(rows(), QStringList{QStringLiteral("No annotations")});
}

void WaddleTests::annotationMarkdown()
{
    AnnotInfo highlight;
    highlight.type = PDF_ANNOT_HIGHLIGHT;
    highlight.quoted = QStringLiteral("some  quoted\ntext");
    highlight.contents = QStringLiteral("why it matters");
    AnnotInfo note;
    note.type = PDF_ANNOT_TEXT;
    note.contents = QStringLiteral("Check this");
    AnnotInfo drawing;
    drawing.type = PDF_ANNOT_INK;
    const QString md = annotationsMarkdown(QStringLiteral("paper.pdf"), {{0, QStringLiteral("iv"), highlight},
                                                                         {0, QStringLiteral("iv"), note},
                                                                         {3, QStringLiteral("2"), drawing}});
    QCOMPARE(md, QStringLiteral("# Annotations: paper.pdf\n\n## Page iv\n\n"
                                "- **Highlight:** \"some quoted text\"\n  - Note: why it matters\n"
                                "- **Note:** Check this\n\n## Page 2\n\n- **Drawing**\n"));
}

void WaddleTests::bookmarkToggling()
{
    QCOMPARE(Settings::toggledBookmark({1, 5}, 3), QVector<int>({1, 3, 5}));
    QCOMPARE(Settings::toggledBookmark({1, 3, 5}, 5), QVector<int>({1, 3}));
    const QString path = makePdf(QStringLiteral("marked.pdf"), 1);
    Settings::setBookmarks(path, {2, 7});
    QCOMPARE(Settings::bookmarks(path), QVector<int>({2, 7}));
}

void WaddleTests::navigationHistory()
{
    auto doc = openDoc(makePdf(QStringLiteral("history.pdf"), 6));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QVERIFY(!view.canGoBack());
    view.jumpToPage(4);
    QCOMPARE(view.currentPage(), 4);
    QVERIFY(view.canGoBack());
    view.jumpToPage(2);
    view.goBack();
    QCOMPARE(view.currentPage(), 4);
    view.goBack();
    QCOMPARE(view.currentPage(), 0);
    QVERIFY(!view.canGoBack());
    view.goForward();
    QCOMPARE(view.currentPage(), 4);
    view.jumpToPage(1);                // a new jump drops what was ahead
    QVERIFY(!view.canGoForward());
}

void WaddleTests::jumpWithinCurrentPage()
{
    DocumentView view(openDoc(makePdf(QStringLiteral("home.pdf"), 3)));
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QScrollBar* bar = view.verticalScrollBar();
    const int top = bar->value();
    bar->setValue(top + 200);
    QCOMPARE(view.currentPage(), 0);
    QTest::keyClick(&view, Qt::Key_Home);
    const int home = bar->value();
    QVERIFY(home <= 12);
    QVERIFY(view.canGoBack());
    view.goBack();
    QVERIFY(qAbs(bar->value() - top - 200) <= 1);
    view.jumpToPage(0);
    while (view.canGoBack()) view.goBack();
    bar->setValue(home);
    view.jumpToPage(0);   // nothing moves, so there is nothing to go back to
    QVERIFY(!view.canGoBack());
}

void WaddleTests::destinationsOnRotatedPages()
{
    const QString page = QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>");
    const auto entry = [](const char* dest, int next) {
        return QStringLiteral("<< /Title (t) /Parent 3 0 R /Dest [8 0 R %1] %2 >>").arg(QString::fromLatin1(dest),
            next ? QStringLiteral("/Next %1 0 R").arg(next) : QString());
    };
    auto doc = openDoc(writeRawPdf(QStringLiteral("destinations.pdf"), {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R /Outlines 3 0 R >>"),
        QStringLiteral("<< /Type /Pages /Kids [7 0 R 8 0 R 9 0 R] /Count 3 >>"),
        QStringLiteral("<< /First 4 0 R /Last 6 0 R /Count 3 >>"),
        entry("/FitH 300", 5), entry("/XYZ null 300 null", 6), entry("/XYZ 72 300 null", 0), page, page, page}));
    QVERIFY(doc->addNote(1, QPointF(300, 700), QStringLiteral("note"), Qt::yellow));
    DocumentView view(doc);
    view.resize(900, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    const QVector<OutlineItem> outline = doc->outline();
    QCOMPARE(outline.size(), 3);
    const QRectF window = view.viewport()->rect();
    for (int rotation : {0, 90, 180, 270}) {
        view.setRotation(rotation);
        for (const OutlineItem& item : outline) {
            view.goToPage(0);
            view.goToLocation(item.page, item.pos);
            QCOMPARE(view.currentPage(), 1);
            const QPointF pt = view.pageToView(1, QPointF(72, 492));   // 300 from the bottom
            QVERIFY(window.contains(pt));
            if (rotation == 0) QVERIFY(pt.y() < 20);
        }
        view.goToPage(0);
        view.revealAnnotation(1, 0);
        QVERIFY(window.contains(view.pageRectToView(1, doc->annotations(1)[0].rect)));
    }
}

void WaddleTests::closingSearchBarStopsSearch()
{
    std::unique_ptr<DocumentTab> tab(DocumentTab::open(makePdf(QStringLiteral("closebar.pdf"), 1), nullptr));
    tab->show();
    QVERIFY(QTest::qWaitForWindowActive(tab.get()));
    tab->showSearch();
    QWidget* field = QApplication::focusWidget();
    QTest::keyClicks(field, QStringLiteral("hello"));
    QTest::keyClick(field, Qt::Key_Escape);
    QTest::qWait(400);
    QCOMPARE(tab->view()->search()->needle(), QString());

    // Find Next searches at once, and the typing delay doesn't start it over.
    tab->showSearch();
    QTest::keyClicks(QApplication::focusWidget(), QStringLiteral("o"));
    tab->findNext();
    SearchController* search = tab->view()->search();
    QTRY_VERIFY(!search->isRunning());
    tab->findNext();
    const int current = search->currentIndex();
    QVERIFY(current > 0);
    QTest::qWait(400);
    QCOMPARE(search->currentIndex(), current);
}

void WaddleTests::previousMatchBeforeTheFirst()
{
    SearchController search(openDoc(makePdf(QStringLiteral("previous.pdf"), 5)));
    int picked = -1;
    connect(&search, &SearchController::resultsChanged, this, [&] {
        if (picked >= 0 || search.count() != 3) return;
        QCOMPARE(search.currentIndex(), -1);   // still before the page the search starts from
        picked = 0;
        search.previous();
        picked = search.currentIndex();
    });
    search.start(QStringLiteral("Hello Waddle"), 4);
    QTRY_VERIFY(!search.isRunning());
    QCOMPARE(picked, 2);
}

void WaddleTests::thumbnailCells()
{
    const auto open = [&](const QString& name, const QString& lastBox) {
        const QString page = QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>");
        const QString path = writeRawPdf(name, {
            QStringLiteral("<< /Type /Catalog /Pages 2 0 R >>"),
            QStringLiteral("<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 >>"), page, page,
            QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [%1] >>").arg(lastBox)});
        std::unique_ptr<DocumentTab> tab(DocumentTab::open(path, nullptr));
        tab->resize(1000, 700);
        tab->show();
        return tab;
    };
    const auto imageSize = [](QListView* list, int page) {
        return list->model()->index(page, 0).data(Qt::DecorationRole).value<QPixmap>().deviceIndependentSize();
    };
    for (const char* lastBox : {"0 0 792 612", "0 0 612 792", "0 0 100 792"}) {
        auto tab = open(QStringLiteral("cells.pdf"), QString::fromLatin1(lastBox));
        QVERIFY(QTest::qWaitForWindowExposed(tab.get()));
        auto* list = qobject_cast<QListView*>(tab->findChild<QTabWidget*>()->widget(0));
        const QSize cell = list->visualRect(list->model()->index(0, 0)).size();
        for (int page : {0, 2}) {
            QVERIFY(imageSize(list, page).height() > 90);
            QVERIFY(cell.width() >= imageSize(list, page).width());
            QVERIFY(cell.height() >= imageSize(list, page).height() + list->fontMetrics().height());
        }
    }
    auto tab = open(QStringLiteral("strip.pdf"), QStringLiteral("0 0 2 14400"));
    auto* list = qobject_cast<QListView*>(tab->findChild<QTabWidget*>()->widget(0));
    QVERIFY(imageSize(list, 2).height() > 100);
    QVERIFY(imageSize(list, 2).height() <= ThumbnailModel::kMaxHeight + 1);
}

void WaddleTests::thumbnailKeepsCurrentPage()
{
    const QString path = makePdf(QStringLiteral("current.pdf"), 5);
    std::unique_ptr<DocumentTab> tab(DocumentTab::open(path, nullptr));
    tab->resize(1000, 700);
    tab->show();
    QVERIFY(QTest::qWaitForWindowExposed(tab.get()));
    auto* list = qobject_cast<QListView*>(tab->findChild<QTabWidget*>()->widget(0));
    const auto highlighted = [&] {
        const QModelIndexList rows = list->selectionModel()->selectedIndexes();
        return rows.size() == 1 ? rows[0].row() : -1;
    };
    tab->view()->goToPage(3);
    QCOMPARE(highlighted(), 3);
    QVERIFY(tab->document()->addNote(3, QPointF(50, 50), QStringLiteral("note"), Qt::yellow));
    tab->document()->undo();
    QCOMPARE(highlighted(), 3);
    QVERIFY(tab->save());
    QCOMPARE(highlighted(), 3);
    tab->document()->reload();
    QCOMPARE(highlighted(), 3);
}

void WaddleTests::annotationPaneIgnoresOutdatedRows()
{
    auto doc = openDoc(makePdf(QStringLiteral("outdated.pdf"), 1));
    for (const char* text : {"a", "b", "c"}) QVERIFY(doc->addNote(0, QPointF(50, 50), QString::fromLatin1(text), Qt::yellow));
    AnnotationPane pane(doc);
    pane.resize(200, 400);
    pane.show();
    QVERIFY(QTest::qWaitForWindowExposed(&pane));
    auto* list = pane.findChild<QListWidget*>();
    QTRY_COMPARE(list->count(), 3);
    QSignalSpy activated(&pane, &AnnotationPane::activated);
    const auto click = [&](int row) {
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(row)).center());
    };
    click(1);
    QCOMPARE(activated.count(), 1);
    QVERIFY(doc->deleteAnnot(0, 0));
    click(1);   // still shows b, but index 1 is c now
    QCOMPARE(activated.count(), 1);
    QTRY_COMPARE(list->count(), 2);
    click(1);
    QCOMPARE(activated.count(), 2);
    doc->save();
    QTest::qWait(500);   // listed again
    click(1);
    QCOMPARE(activated.count(), 3);
}

// While it exists, answers file dialogs with `path`, replaces an existing file and closes other message boxes.
class FileDialogAnswer {
public:
    explicit FileDialogAnswer(const QString& path)
    {
        QObject::connect(&m_timer, &QTimer::timeout, [path] {
            QWidget* dialog = QApplication::activeModalWidget();
            if (auto* files = qobject_cast<QFileDialog*>(dialog)) {
                files->findChild<QLineEdit*>()->setText(path);
                // Queued: the timer doesn't fire again inside its own slot, where the next question would open.
                QMetaObject::invokeMethod(files, "accept", Qt::QueuedConnection);
            } else if (auto* box = qobject_cast<QMessageBox*>(dialog)) {
                if (QAbstractButton* yes = box->button(QMessageBox::Yes)) yes->click();
                else box->reject();
            }
        });
        m_timer.start(20);
    }

private:
    QTimer m_timer;
};

void WaddleTests::saveAsKeepsBookmarks()
{
    const QString path = makePdf(QStringLiteral("kept-marks.pdf"), 3);
    Settings::setBookmarks(path, {0, 2});
    std::unique_ptr<DocumentTab> tab(DocumentTab::open(path, nullptr));
    auto* bookmarks = qobject_cast<QListWidget*>(tab->findChild<QTabWidget*>()->widget(2));
    QCOMPARE(bookmarks->count(), 2);
    const QString copy = m_dir.filePath(QStringLiteral("kept-marks-copy.pdf"));
    FileDialogAnswer answer(copy);
    QVERIFY(tab->saveAs());
    QCOMPARE(tab->path(), copy);
    QCOMPARE(bookmarks->count(), 2);
    QCOMPARE(Settings::bookmarks(copy), QVector<int>({0, 2}));
    QCOMPARE(Settings::bookmarks(path), QVector<int>({0, 2}));
}

void WaddleTests::failedExportKeepsTheOldFile()
{
    const QString target = m_dir.filePath(QStringLiteral("export.md"));
    rewriteInPlace(target, "older export");
    std::unique_ptr<DocumentTab> tab(DocumentTab::open(makePdf(QStringLiteral("export.pdf"), 1), nullptr));
    QVERIFY(tab->document()->addNote(0, QPointF(50, 50), QStringLiteral("a note longer than the limit"), Qt::yellow));
    QSignalSpy status(tab.get(), &DocumentTab::statusMessage);
    FileDialogAnswer answer(target);
    {
        FileSizeLimit full(20);
        tab->exportAnnotations();
    }
    QCOMPARE(status.count(), 0);
    QCOMPARE(readFile(target), QByteArray("older export"));
    tab->exportAnnotations();
    QCOMPARE(status.count(), 1);
    QVERIFY(readFile(target).contains("a note longer than the limit"));
}

void WaddleTests::readOnlyFormatResetsTheTool()
{
    const QString image = m_dir.filePath(QStringLiteral("picture.png"));
    QImage red(200, 200, QImage::Format_RGB32);
    red.fill(Qt::red);
    QVERIFY(red.save(image));
    MainWindow w;
    w.show();
    const auto tool = [&](const char* text) {
        for (QAction* a : w.actions())
            if (a->text().remove(QLatin1Char('&')) == QLatin1String(text)) return a;
        return static_cast<QAction*>(nullptr);
    };
    QVERIFY(w.openFile(makePdf(QStringLiteral("tools.pdf"), 1)));
    QVERIFY(tool("Highlight") && tool("Select"));
    tool("Highlight")->trigger();
    QVERIFY(tool("Highlight")->isChecked());
    QVERIFY(w.openFile(image));
    QVERIFY(!tool("Highlight")->isEnabled());
    QVERIFY(tool("Select")->isChecked());
}

void WaddleTests::twoPageLayout()
{
    auto doc = openDoc(makePdf(QStringLiteral("spread.pdf"), 5, true));
    DocumentView view(doc);
    view.resize(1000, 700);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setTwoPage(true);
    view.setZoom(0.5);
    view.goToPage(0);
    const QRectF left = view.pageViewRect(0), right = view.pageViewRect(1);
    QCOMPARE(left.top(), right.top());
    QVERIFY(left.right() < right.left());
    QVERIFY(view.pageViewRect(2).top() >= std::max(left.bottom(), right.bottom()));
    QCOMPARE(view.pageAt(left.center()), 0);
    QCOMPARE(view.pageAt(right.center()), 1);
    int page = -1;
    view.viewToPage(right.center(), &page);
    QCOMPARE(page, 1);
    view.nextPage();
    QCOMPARE(view.currentPage(), 2);
    view.setZoomMode(DocumentView::ZoomMode::FitWidth);
    QVERIFY(view.pageViewRect(0).right() <= view.pageViewRect(1).left());
    QVERIFY(view.pageViewRect(1).right() <= view.viewport()->width());
    view.setTwoPage(false);
    QVERIFY(view.pageViewRect(1).top() > view.pageViewRect(0).top());
}

void WaddleTests::tryLinksDoesNotBlock()
{
    auto doc = openDoc(makePdf(QStringLiteral("trylinks.pdf"), 1));
    QVector<LinkInfo> links;
    QVERIFY(doc->tryLinks(0, &links));
    QVERIFY(links.isEmpty());

    // While a worker keeps the document busy, it gives up instead of waiting.
    std::atomic<bool> stop{false};
    std::thread worker([&] {
        while (!stop) doc->search(0, QStringLiteral("lazy duck"));
    });
    bool gaveUp = false;
    QElapsedTimer timer;
    timer.start();
    while (!gaveUp && timer.elapsed() < 3000) gaveUp = !doc->tryLinks(0, &links);
    stop = true;
    worker.join();
    QVERIFY(gaveUp);
}

void WaddleTests::wheelZoomWithCtrlAndSuper()
{
    auto doc = openDoc(makePdf(QStringLiteral("wheelzoom.pdf"), 2));
    DocumentView view(doc);
    view.resize(800, 600);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setZoom(1.0);

    const auto wheel = [&](int angle, Qt::KeyboardModifiers mods) { sendWheel(view, {}, {0, angle}, mods); };

    // Plain wheel scrolls without zooming.
    wheel(120, Qt::NoModifier);
    QCOMPARE(view.zoom(), 1.0);

    // Ctrl+wheel zooms in and out.
    wheel(120, Qt::ControlModifier);
    QVERIFY(qAbs(view.zoom() - 1.1) < 1e-4);
    wheel(-120, Qt::ControlModifier);
    QVERIFY(qAbs(view.zoom() - 1.0) < 1e-4);

    // Super (Meta)+wheel zooms in and out.
    wheel(120, Qt::MetaModifier);
    QVERIFY(qAbs(view.zoom() - 1.1) < 1e-4);
    wheel(-120, Qt::MetaModifier);
    QVERIFY(qAbs(view.zoom() - 1.0) < 1e-4);
}

void WaddleTests::changingZoomRendersOnlyVisiblePages()
{
    auto doc = openDoc(makePdf(QStringLiteral("settle.pdf"), 6));
    DocumentView view(doc);   // fit width, so every new width is a new zoom
    view.resize(800, 600);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    const auto cached = [&](int page, double zoom) {
        const double scale = zoom * 96.0 / 72.0 * view.viewport()->devicePixelRatioF();
        return PageCache::instance().contains(
            RenderQueue::key(doc.get(), page, scale, 0, false, doc->pageVersion(page)));
    };
    // At rest, the page after the visible one is rendered too.
    QTRY_VERIFY(cached(0, view.zoom()) && cached(1, view.zoom()));

    QVector<double> passing;
    const auto step = [&](const std::function<void()>& change) {
        change();
        view.grab();   // paints, which is what requests renders
        passing.append(view.zoom());
    };
    for (int width : {780, 760, 740, 720}) step([&] { view.resize(width, 600); });
    for (double zoom : {1.3, 1.4, 1.5}) step([&] { view.setZoom(zoom); });
    const double last = passing.takeLast();

    QTRY_VERIFY(cached(0, last) && cached(1, last));
    for (double zoom : passing) {
        QVERIFY(!qFuzzyCompare(zoom, last));
        QVERIFY2(!cached(1, zoom), "an off-screen page was rendered at a zoom that was only passed through");
    }
}

void WaddleTests::smoothScrollerEasing()
{
    const double frame = 1.0 / 60;
    constexpr double distance = 160;
    // A single notch eases in from rest and settles without overshooting.
    {
        SmoothScroller sc;
        sc.start({}, QPointF(0, distance));
        QPointF pos;
        int frames = 0;
        double firstStep = 0;
        while (sc.active() && frames < 30) {
            const QPointF next = sc.step(frame);
            QVERIFY(next.y() >= pos.y() && next.y() <= distance);
            if (frames == 0) {
                firstStep = next.y();
                QVERIFY(firstStep > 0 && firstStep < 8);
            }
            if (frames == 1) QVERIFY(next.y() - pos.y() > firstStep);
            if (frames == 5) QVERIFY(next.y() > distance * 0.5 && next.y() < distance * 0.7);
            pos = next;
            ++frames;
        }
        QVERIFY(!sc.active());
        QCOMPARE(pos, QPointF(0, distance));
        QVERIFY(frames >= 10 && frames <= 12);
    }
    // Another notch must not abruptly change the speed at the next frame.
    {
        SmoothScroller sc;
        sc.start({}, QPointF(0, 120));
        QPointF pos;
        for (int i = 0; i < 10; ++i) pos = sc.step(0.007);
        const QPointF next = sc.step(0.007);
        sc.start(next, QPointF(0, 240));
        const double step = sc.step(0.007).y() - next.y();
        QVERIFY(step > 0.7 * (next.y() - pos.y()));
        QVERIFY(step < 1.5 * (next.y() - pos.y()));
    }
    // Reversing a moving view must not carry forward velocity into the
    // new direction. The other axis keeps moving towards its original goal.
    {
        SmoothScroller sc;
        sc.start({}, QPointF(200, 300));
        sc.step(0.035);
        QPointF pos = sc.step(0.035);
        sc.start(pos, QPointF(200, 0));
        for (int i = 0; i < 30 && sc.active(); ++i) {
            const QPointF next = sc.step(0.009);
            QVERIFY(next.x() >= pos.x() && next.x() <= 200);
            QVERIFY(next.y() <= pos.y() && next.y() >= 0);
            pos = next;
        }
        QCOMPARE(pos, QPointF(200, 0));
    }
    // A steady roll at 100 ms intervals should not slow to a crawl
    // between notches. It must also stop promptly after the last one.
    {
        SmoothScroller sc;
        QPointF pos;
        for (int notch = 1; notch <= 6; ++notch) {
            sc.start(pos, QPointF(0, distance * notch));
            double slowest = 1e9, fastest = 0;
            for (int i = 0; i < 10; ++i) {
                const QPointF next = sc.step(0.010);
                slowest = std::min(slowest, next.y() - pos.y());
                fastest = std::max(fastest, next.y() - pos.y());
                pos = next;
            }
            if (notch >= 3) QVERIFY(slowest > fastest * 0.75);
        }
        for (int i = 0; i < 10 && sc.active(); ++i) pos = sc.step(0.010);
        QVERIFY(!sc.active());
        QCOMPARE(pos, QPointF(0, distance * 6));
    }
    // The speed doesn't depend on the refresh rate.
    {
        auto after = [](int fps) {
            SmoothScroller sc;
            sc.start({}, QPointF(0, 1000));
            QPointF pos;
            for (int i = 0; i < fps / 10; ++i) pos = sc.step(1.0 / fps);
            return pos.y();
        };
        QVERIFY(qAbs(after(60) - after(240)) < 1.0);
    }
    // A stall doesn't jump.
    {
        SmoothScroller sc;
        sc.start({}, QPointF(0, 1000));
        const double y = sc.step(5).y();
        QVERIFY(y > 1 && y < 650);
    }
}

void WaddleTests::wheelAndKeysGlide()
{
    auto doc = openDoc(makePdf(QStringLiteral("glide.pdf"), 6));
    DocumentView view(doc);
    view.resize(800, 600);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setZoom(1.0);
    QScrollBar* v = view.verticalScrollBar();
    v->setValue(0);

    const auto wheel = [&](int angle, quint64 timestamp) {
        sendWheel(view, {}, {0, angle}, {}, Qt::NoScrollPhase, QPointingDevice::primaryPointingDevice(), timestamp);
    };
    const double notch = 160.0 * std::max(1, QApplication::wheelScrollLines()) / 3;

    // A notch glides there instead of jumping.
    wheel(-120, 700);
    QVERIFY(v->value() < notch);
    QTRY_COMPARE(v->value(), qRound(notch));

    // Keys glide too.
    QTest::keyClick(&view, Qt::Key_Down);
    QTRY_COMPARE(v->value(), qRound(notch) + 50);
    QTest::keyClick(&view, Qt::Key_Up);
    QTRY_COMPARE(v->value(), qRound(notch));

    // Turning the wheel fast doesn't make a notch travel farther.
    // High-resolution deltas also add up to a single notch.
    v->setValue(0);
    for (int i = 0; i < 6; ++i) wheel(-120, 2000 + i * 50);
    QTRY_COMPARE(v->value(), qRound(6 * notch));
    v->setValue(0);
    for (int i = 0; i < 4; ++i) wheel(-30, 2500 + i * 8);
    QTRY_COMPARE(v->value(), qRound(notch));

    // A jump during a glide wins: the glide stops instead of pulling the view back.
    QTest::keyClick(&view, Qt::Key_PageDown);
    view.goToPage(4);
    const int jumped = v->value();
    QTest::qWait(250);
    QCOMPARE(v->value(), jumped);

    // A touchpad's pixel deltas move the view at once.
    const int before = v->value();
    sendWheel(view, {0, -37}, {0, -30}, {}, Qt::ScrollUpdate);
    QCOMPARE(v->value(), before + 37);
}

void WaddleTests::wheelPhasesAndReversal()
{
    auto doc = openDoc(makePdf(QStringLiteral("wheel-phases.pdf"), 6));
    DocumentView view(doc);
    view.resize(800, 600);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QScrollBar* v = view.verticalScrollBar();
    v->setValue(0);
    const double notch = 160.0 * std::max(1, QApplication::wheelScrollLines()) / 3;
    QPointingDevice mouse(QStringLiteral("Mouse"), 41, QInputDevice::DeviceType::Mouse,
                          QPointingDevice::PointerType::Generic, QInputDevice::Capability::Position, 1, 3);
    const auto wheel = [&](int angle, int pixels, Qt::ScrollPhase phase) {
        sendWheel(view, {0, pixels}, {0, angle}, {}, phase, &mouse);
    };

    // A discrete mouse notch can carry both deltas. The end marker must
    // neither jump the view nor discard the distance still to travel.
    QSignalSpy changes(v, &QScrollBar::valueChanged);
    wheel(-120, -15, Qt::ScrollUpdate);
    wheel(0, 0, Qt::ScrollEnd);
    QCOMPARE(v->value(), 0);
    QTRY_COMPARE(v->value(), qRound(notch));
    QVERIFY(changes.size() >= 5);

    // Reverse before a burst has reached its target. No more downward
    // movement is allowed, even when several notches are pending.
    for (int i = 0; i < 5; ++i) wheel(-120, 0, Qt::NoScrollPhase);
    wheel(120, 0, Qt::NoScrollPhase);
    QTRY_COMPARE(v->value(), 0);

    // A high-resolution wheel can also finish with an empty phase event.
    wheel(-60, 0, Qt::ScrollUpdate);
    wheel(0, 0, Qt::ScrollEnd);
    const int halfNotch = qRound(notch / 2);
    QTRY_COMPARE(v->value(), halfNotch);

    // A touchpad gesture stays precise even if its angle
    // happens to equal a full wheel notch.
    QPointingDevice pad(QStringLiteral("Touchpad"), 42, QInputDevice::DeviceType::TouchPad,
                        QPointingDevice::PointerType::Finger, QInputDevice::Capability::Position, 5, 0);
    sendWheel(view, {0, -15}, {0, -120}, {}, Qt::ScrollUpdate, &pad);
    QCOMPARE(v->value(), halfNotch + 15);

    // Qt Wayland can use the same device for an ordinary, unphased notch.
    sendWheel(view, {0, -15}, {0, -120}, {}, Qt::NoScrollPhase, &pad);
    QCOMPARE(v->value(), halfNotch + 15);
    QTRY_COMPARE(v->value(), halfNotch + 15 + qRound(notch));

    sendWheel(view, {0, -8}, {0, -20}, {}, Qt::NoScrollPhase, &pad);
    QCOMPARE(v->value(), halfNotch + 15 + qRound(notch) + 8);
}

void WaddleTests::wheelSpeedPreference()
{
    auto doc = openDoc(makePdf(QStringLiteral("wheel-speed.pdf"), 4));
    DocumentView view(doc);
    view.resize(800, 600);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.verticalScrollBar()->setValue(0);

    PreferencesDialog dlg;
    auto* speed = dlg.findChild<QSpinBox*>();
    QVERIFY(speed);
    QCOMPARE(speed->value(), 100);
    speed->setValue(150);
    QCOMPARE(Settings::wheelSpeedPercent(), 100);
    dlg.accept();
    QCOMPARE(QSettings().value(QStringLiteral("wheelSpeedPercent")).toInt(), 150);
    PreferencesDialog reopened;
    QCOMPARE(reopened.findChild<QSpinBox*>()->value(), 150);

    // Apply to an already-open document without reopening the tab.
    sendWheel(view, {}, {0, -120});
    Settings::setWheelSpeedPercent(100);
    QTRY_COMPARE(view.verticalScrollBar()->value(), 80 * std::max(1, QApplication::wheelScrollLines()));
}

void WaddleTests::printDocument()
{
    // Page collection: all, current, range, reverse order and manual copies (PDF output doesn't do native copies).
    {
        QPrinter p(QPrinter::HighResolution);
        p.setOutputFormat(QPrinter::PdfFormat);
        p.setPrintRange(QPrinter::AllPages);
        QCOMPARE(DocumentPrinter::collectPages(p, 4, 1), QVector<int>({0, 1, 2, 3}));

        p.setPrintRange(QPrinter::CurrentPage);
        QCOMPARE(DocumentPrinter::collectPages(p, 4, 2), QVector<int>({2}));

        p.setPrintRange(QPrinter::PageRange);
        p.setFromTo(2, 3);
        QCOMPARE(DocumentPrinter::collectPages(p, 4, 0), QVector<int>({1, 2}));

        p.setPageOrder(QPrinter::LastPageFirst);
        QCOMPARE(DocumentPrinter::collectPages(p, 4, 0), QVector<int>({2, 1}));

        p.setPageOrder(QPrinter::FirstPageFirst);
        p.setCopyCount(2);
        p.setCollateCopies(true);
        QCOMPARE(DocumentPrinter::collectPages(p, 4, 0), QVector<int>({1, 2, 1, 2}));
        p.setCollateCopies(false);
        QCOMPARE(DocumentPrinter::collectPages(p, 4, 0), QVector<int>({1, 1, 2, 2}));
    }

    // QVERIFY can't be used here: it returns void. Returns null on failure instead.
    auto printToPdf = [&](Document* doc, const QString& name, const QVector<int>& pages) -> std::shared_ptr<Document> {
        const QString out = m_dir.filePath(name);
        QPrinter printer(QPrinter::HighResolution);
        printer.setOutputFormat(QPrinter::PdfFormat);
        printer.setOutputFileName(out);
        QString err;
        if (!DocumentPrinter::printPages(doc, printer, pages, {}, {}, &err)) {
            qWarning() << "printPages failed:" << err;
            return {};
        }
        return openDoc(out);
    };

    const QString srcPath = makePdf(QStringLiteral("print-src.pdf"), 4, true);
    auto doc = openDoc(srcPath);

    auto all = printToPdf(doc.get(), QStringLiteral("printed-all.pdf"), {0, 1, 2, 3});
    QVERIFY(all);
    QCOMPARE(all->pageCount(), 4);
    const QImage firstImg = RenderQueue::render(all.get(), 0, all->pageBounds(0), 1.0, 0, false, {});
    QVERIFY(!firstImg.isNull());
    bool hasInk = false;
    for (int y = 0; y < firstImg.height() && !hasInk; y += 2)
        for (int x = 0; x < firstImg.width() && !hasInk; x += 2)
            if (firstImg.pixelColor(x, y) != QColor(255, 255, 255)) hasInk = true;
    QVERIFY(hasInk);

    auto range = printToPdf(doc.get(), QStringLiteral("printed-range.pdf"), {1, 2});
    QVERIFY(range);
    QCOMPARE(range->pageCount(), 2);
    const auto printedPage = [](Document* d, int page) {
        return RenderQueue::render(d, page, d->pageBounds(page), 1.0, 0, false, {});
    };
    QCOMPARE(printedPage(range.get(), 0), printedPage(all.get(), 1));
    QCOMPARE(printedPage(range.get(), 1), printedPage(all.get(), 2));
    QVERIFY(printedPage(range.get(), 0) != printedPage(range.get(), 1));

    // Grayscale comes from the options, even on a printer set to color.
    {
        const QString out = m_dir.filePath(QStringLiteral("printed-gray.pdf"));
        QPrinter printer(QPrinter::HighResolution);
        printer.setOutputFormat(QPrinter::PdfFormat);
        printer.setOutputFileName(out);
        DocumentPrinter::PrintOptions options;
        options.grayscale = true;
        QString err;
        QVERIFY2(DocumentPrinter::printPages(doc.get(), printer, {1}, options, {}, &err), qPrintable(err));
        auto gray = openDoc(out);
        QVERIFY(countPixels(printedPage(all.get(), 1), isColored) > 0);
        QCOMPARE(countPixels(printedPage(gray.get(), 0), isColored), 0);
    }

    // Annotations must appear in the printed output.
    const QString plainPath = makePdf(QStringLiteral("print-plain.pdf"), 1);
    auto plain = openDoc(plainPath);
    auto marked = openDoc(plainPath);
    QVERIFY(marked->addFreeText(0, QRectF(80, 250, 350, 80), QStringLiteral("Printed annotation"), {QStringLiteral("Helv"), 32, Qt::blue}));

    auto printedPlain = printToPdf(plain.get(), QStringLiteral("out-plain.pdf"), {0});
    auto printedMarked = printToPdf(marked.get(), QStringLiteral("out-marked.pdf"), {0});
    QVERIFY(printedPlain && printedMarked);
    const QImage imgPlain = RenderQueue::render(printedPlain.get(), 0, printedPlain->pageBounds(0), 1.0, 0, false, {});
    const QImage imgMarked = RenderQueue::render(printedMarked.get(), 0, printedMarked->pageBounds(0), 1.0, 0, false, {});
    QVERIFY(imgPlain != imgMarked);

    // Cancelling via the progress callback aborts cleanly without reporting an error.
    {
        QPrinter printer(QPrinter::HighResolution);
        printer.setOutputFormat(QPrinter::PdfFormat);
        printer.setOutputFileName(m_dir.filePath(QStringLiteral("printed-cancel.pdf")));
        QString err;
        const bool ok = DocumentPrinter::printPages(doc.get(), printer, {0, 1, 2}, {}, [](int, int) { return false; }, &err);
        QVERIFY(!ok);
        QVERIFY(err.isEmpty());
    }
}

void WaddleTests::printPreview()
{
    // Custom page range parser covers singles, ranges, open bounds, reverse ranges and rejects bad input.
    {
        QVector<int> pages;
        QString err;
        QVERIFY(DocumentPrinter::parsePageRange(QStringLiteral("1-3, 5"), 6, pages, &err));
        QCOMPARE(pages, QVector<int>({0, 1, 2, 4}));

        QVERIFY(DocumentPrinter::parsePageRange(QStringLiteral("4-2"), 6, pages, &err));
        QCOMPARE(pages, QVector<int>({3, 2, 1}));

        QVERIFY(DocumentPrinter::parsePageRange(QStringLiteral("-2, 5-"), 6, pages, &err));
        QCOMPARE(pages, QVector<int>({0, 1, 4, 5}));

        for (const QString& bad : {QString(), QStringLiteral("0"), QStringLiteral("7"), QStringLiteral("abc"),
                                   QStringLiteral("1-2-3"), QStringLiteral("1,"), QStringLiteral("-")}) {
            QVERIFY2(!DocumentPrinter::parsePageRange(bad, 6, pages, &err), qPrintable(bad));
            QVERIFY(!err.isEmpty());
        }
    }

    // Pure layout math: auto-rotate vs explicit orientation vs actual size.
    {
        const QSizeF a4(595.0, 842.0);
        const QMarginsF m(18.0, 18.0, 18.0, 18.0);
        const auto pAuto = DocumentPrinter::computePageLayout(
            QRectF(0, 0, 800, 500), a4, m, DocumentPrinter::OrientationMode::Auto, DocumentPrinter::ScaleMode::Fit);
        QCOMPARE(pAuto.rotation, 90);

        const auto pPortrait = DocumentPrinter::computePageLayout(
            QRectF(0, 0, 800, 500), a4, m, DocumentPrinter::OrientationMode::Portrait, DocumentPrinter::ScaleMode::Fit);
        QCOMPARE(pPortrait.rotation, 0);
        QVERIFY(pPortrait.paperPt.width() < pPortrait.paperPt.height());

        const auto pActual = DocumentPrinter::computePageLayout(
            QRectF(0, 0, 300, 400), a4, m, DocumentPrinter::OrientationMode::Portrait,
            DocumentPrinter::ScaleMode::ActualSize);
        QCOMPARE(pActual.scale, 1.0);
        QCOMPARE(pActual.destPt.size(), QSizeF(300.0, 400.0));
    }

    // The dialog opens fast, before the printers are found. (A CUPS query that
    // blocks only shows up here as a slow open, on a machine where CUPS is slow.)
    const QString srcPath = makePdf(QStringLiteral("preview-src.pdf"), 4, true);
    auto doc = openDoc(srcPath);
    QVERIFY(doc->addFreeText(2, QRectF(80, 250, 350, 80), QStringLiteral("Preview annotation"), {QStringLiteral("Helv"), 32, Qt::red}));
    const bool printersKnown = !DocumentPrinter::cachedPrinters().isEmpty();

    QElapsedTimer openTimer;
    openTimer.start();
    PrintDialog dlg(doc, 2, QStringLiteral("preview-src.pdf"));
    dlg.show();
    const qint64 openMs = openTimer.elapsed();
    QVERIFY2(openMs < 400, qPrintable(QStringLiteral("PrintDialog took %1 ms to open").arg(openMs)));
    const auto labels = dlg.findChildren<QLabel*>();
    QCOMPARE(std::any_of(labels.cbegin(), labels.cend(), [](const QLabel* l) {
        return l->isVisible() && l->text() == QStringLiteral("Searching for printers…");
    }), !printersKnown);
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    QCOMPARE(dlg.previewPageCount(), 4);
    QCOMPARE(dlg.currentPreviewIndex(), 2);

    // Wait for the async preview canvas to finish rendering page 3.
    QTRY_VERIFY(dlg.hasRenderedPreview());
    const QImage shot = dlg.previewWidget()->grab().toImage();
    QVERIFY(!shot.isNull());
    QVERIFY(countPixels(shot, isRed) > 0);   // the annotation: nothing else on the page is red

    const QString outDir = qEnvironmentVariable("WADDLE_SCREENSHOT_DIR");
    if (!outDir.isEmpty()) {
        QDir().mkpath(outDir);
        dlg.grab().save(outDir + QStringLiteral("/print-dialog.png"));
    }

    // Pages mode: Current page, Custom range, invalid range validation, Reverse order.
    dlg.pagesCombo()->setCurrentIndex(1);   // Current page
    QCOMPARE(dlg.previewPageCount(), 1);
    dlg.pagesCombo()->setCurrentIndex(2);   // Custom
    dlg.customRangeEdit()->setText(QStringLiteral("1, 3-4"));
    QCOMPARE(dlg.previewPageCount(), 3);
    QVERIFY(dlg.printButton()->isEnabled());
    dlg.customRangeEdit()->setText(QStringLiteral("99"));
    QVERIFY(!dlg.printButton()->isEnabled());
    dlg.customRangeEdit()->setText(QStringLiteral("2-3"));
    QCOMPARE(dlg.previewPageCount(), 2);
    QVERIFY(dlg.printButton()->isEnabled());
    QCOMPARE(dlg.currentPreviewIndex(), 0);
    dlg.reverseCheck()->setChecked(true);
    QCOMPARE(dlg.previewPageCount(), 2);
    QCOMPARE(dlg.currentPreviewIndex(), 1);   // still showing page 2, which now comes last

    // Grayscale & Landscape export to PDF works cleanly without touching CUPS.
    dlg.orientationCombo()->setCurrentIndex(2);   // Landscape
    dlg.colorCombo()->setCurrentIndex(1);         // Grayscale
    const QString outPdf = m_dir.filePath(QStringLiteral("dialog-saved.pdf"));
    QString err;
    QVERIFY2(dlg.printToPdfFile(outPdf, &err), qPrintable(err));
    auto saved = openDoc(outPdf);
    QCOMPARE(saved->pageCount(), 2);
    QVERIFY(saved->pageBounds(0).width() > saved->pageBounds(0).height());
    for (int i = 0; i < 2; ++i) {
        const QImage img = RenderQueue::render(saved.get(), i, saved->pageBounds(i), 1.0, 0, false, {});
        QVERIFY(countPixels(img, [](QColor c) { return c.red() < 200; }) > 0);
        QCOMPARE(countPixels(img, isColored), 0);
    }
    dlg.close();
}

void WaddleTests::savedPdfReplacesTargetOnlyWhenDone()
{
    const QString path = makePdf(QStringLiteral("print-self.pdf"), 3);
    const auto permissions = QFile::ReadOwner | QFile::WriteOwner;
    QVERIFY(QFile::setPermissions(path, permissions));
    const QString link = m_dir.filePath(QStringLiteral("print-link.pdf"));
    QVERIFY(QFile::link(path, link));
    const QByteArray original = readFile(path);
    auto doc = openDoc(path);

    const auto print = [&](const QString& target, int stopAt, QString* error) {
        QPrinter printer(QPrinter::HighResolution);
        printer.setOutputFormat(QPrinter::PdfFormat);
        printer.setOutputFileName(target);
        return DocumentPrinter::printPages(doc.get(), printer, {0, 1, 2}, {},
                                           [stopAt](int done, int) { return done != stopAt; }, error);
    };
    const auto leftovers = [&] {
        return QDir(m_dir.path()).entryList({QStringLiteral("*.waddle-tmp")});
    };

    // Cancelled halfway, and out of disk space: the old file is still there.
    QString error;
    QVERIFY(!print(path, 1, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(readFile(path), original);
    {
        FileSizeLimit full(5000);
        QVERIFY(!print(path, -1, &error));
    }
    QVERIFY(!error.isEmpty());
    QCOMPARE(readFile(path), original);
    QCOMPARE(leftovers(), QStringList());

    // Onto the open document itself, through the dialog and a symlink.
    PrintDialog dlg(doc, 0, QStringLiteral("print-self.pdf"));
    QVERIFY2(dlg.printToPdfFile(link, &error), qPrintable(error));
    QVERIFY(QFileInfo(link).isSymLink());
    QCOMPARE(QFile::permissions(path) & (QFile::ReadOther | QFile::ReadGroup), QFile::Permissions());
    QCOMPARE(leftovers(), QStringList());
    QVERIFY(!isDamaged(path));
    auto printed = openDoc(path);
    QCOMPARE(printed->pageCount(), 3);
    for (int i = 0; i < 3; ++i) {
        const QImage img = RenderQueue::render(printed.get(), i, printed->pageBounds(i), 1.0, 0, false, {});
        QImage blank(img.size(), img.format());
        blank.fill(Qt::white);
        QVERIFY2(img != blank, qPrintable(QStringLiteral("page %1 is blank").arg(i + 1)));
    }
}

void WaddleTests::printPreviewWheel()
{
    PrintDialog dlg(openDoc(makePdf(QStringLiteral("print-wheel.pdf"), 5)), 0, QStringLiteral("print-wheel.pdf"));
    const auto wheel = [&](int dy) {
        const QPointF pos(100, 100);
        QWheelEvent ev(pos, dlg.previewWidget()->mapToGlobal(pos), {}, {0, dy}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
        QApplication::sendEvent(dlg.previewWidget(), &ev);
    };
    wheel(-120);
    QCOMPARE(dlg.currentPreviewIndex(), 1);
    // A touchpad sends a notch in small steps.
    for (int i = 0; i < 8; ++i) wheel(-15);
    QCOMPARE(dlg.currentPreviewIndex(), 2);
    for (int i = 0; i < 8; ++i) wheel(15);
    QCOMPARE(dlg.currentPreviewIndex(), 1);
}

void WaddleTests::printPreviewOfDamagedPage()
{
    // The page tree claims a page that doesn't exist.
    PrintDialog dlg(openDoc(writeRawPdf(QStringLiteral("print-missing-page.pdf"), {
        QStringLiteral("<< /Type /Catalog /Pages 2 0 R >>"), QStringLiteral("<< /Type /Pages /Kids [3 0 R] /Count 2 >>"),
        QStringLiteral("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>")})), 0, QStringLiteral("missing-page.pdf"));
    dlg.resize(980, 680);
    dlg.show();
    QTRY_VERIFY(dlg.hasRenderedPreview());
    dlg.setCurrentPreviewIndex(1);
    const QImage rendering = dlg.previewWidget()->grab().toImage();
    QTRY_VERIFY(dlg.previewWidget()->grab().toImage() != rendering);   // no longer "Rendering preview…"
    QVERIFY(!dlg.hasRenderedPreview());
}

void WaddleTests::printSheetCount()
{
    PrintDialog dlg(openDoc(makePdf(QStringLiteral("print-sheets.pdf"), 3)), 0, QStringLiteral("print-sheets.pdf"));
    const auto sheets = [&](const QString& text) {
        const auto labels = dlg.findChildren<QLabel*>();
        return std::any_of(labels.cbegin(), labels.cend(), [&](const QLabel* l) { return l->text().endsWith(text); });
    };
    QVERIFY(sheets(QStringLiteral("· 3 sheets")));
    for (QSpinBox* spin : dlg.findChildren<QSpinBox*>())
        if (spin->maximum() == 999) spin->setValue(2);   // copies
    QVERIFY(sheets(QStringLiteral("· 6 sheets")));
}

void WaddleTests::printingBlocksItsDialog()
{
    PrintDialog dlg(openDoc(makePdf(QStringLiteral("print-twice.pdf"), 2)), 0, QStringLiteral("print-twice.pdf"));
    dlg.show();
    std::optional<bool> enabled, progressEnabled;
    QTimer::singleShot(0, &dlg, [&] {
        enabled = dlg.printButton()->isEnabled();
        progressEnabled = dlg.findChild<QProgressDialog*>()->isEnabled();
    });
    QString error;
    QVERIFY2(dlg.printToPdfFile(m_dir.filePath(QStringLiteral("print-twice-out.pdf")), &error), qPrintable(error));
    QCOMPARE(enabled, false);
    QCOMPARE(progressEnabled, true);
    QVERIFY(dlg.printButton()->isEnabled());
}

void WaddleTests::printLayoutOnWidePaper()
{
    // Ledger is 17 × 11 in even in portrait.
    const QSizeF sheet = QPageLayout(QPageSize(QPageSize::Ledger), QPageLayout::Portrait, {}).fullRectPoints().size();
    const auto place = DocumentPrinter::computePageLayout(QRectF(0, 0, 1224, 792), sheet, {},
                                                          DocumentPrinter::OrientationMode::Portrait,
                                                          DocumentPrinter::ScaleMode::Fit);
    QCOMPARE(place.paperPt, QSizeF(1224, 792));
    QCOMPARE(place.destPt, QRectF(0, 0, 1224, 792));
}

void WaddleTests::zoomShortcutsAndBox()
{
    MainWindow w;
    w.show();
    QVERIFY(QTest::qWaitForWindowActive(&w));
    QVERIFY(w.openFile(makePdf(QStringLiteral("zoom.pdf"), 1)));
    QTest::qWait(50);   // the saved state is applied from the event loop
    DocumentView* view = w.findChild<DocumentView*>();
    for (const Qt::Key key : {Qt::Key_Plus, Qt::Key_Equal}) {
        view->setZoom(1.0);
        QTest::keyClick(view, key, Qt::ControlModifier);
        QVERIFY2(view->zoom() > 1.0, qPrintable(QKeySequence(key).toString()));
    }

    auto* box = w.findChild<QComboBox*>();
    const auto type = [&](const QString& text) {
        box->setFocus();
        box->lineEdit()->selectAll();
        QTest::keyClicks(box->lineEdit(), text);
        QTest::keyClick(box->lineEdit(), Qt::Key_Return);
    };
    for (const int percent : {20, 12, 110}) {
        type(QString::number(percent));
        QCOMPARE(qRound(view->zoom() * 100), percent);
        QCOMPARE(box->currentText(), QStringLiteral("%1%").arg(percent));
    }
    // What can't be applied as typed shows the zoom that is really used.
    type(QStringLiteral("9999"));
    QCOMPARE(box->currentText(), QStringLiteral("800%"));
    type(QStringLiteral("abc"));
    QCOMPARE(box->currentText(), QStringLiteral("800%"));
    type(QStringLiteral("fit p"));   // completed to Fit Page
    QCOMPARE(view->zoomMode(), DocumentView::ZoomMode::FitPage);
}

static QAction* actionWithText(const QWidget& w, const QString& text)
{
    for (QAction* a : w.actions())
        if (a->text().remove(QLatin1Char('&')) == text) return a;
    return nullptr;
}

void WaddleTests::settingsReachEveryWindow()
{
    MainWindow a, b;
    a.show();
    b.show();
    QAction* darkA = actionWithText(a, QStringLiteral("Dark Pages"));
    QAction* darkB = actionWithText(b, QStringLiteral("Dark Pages"));
    QVERIFY(!darkB->isChecked());
    darkA->trigger();
    QVERIFY(darkB->isChecked());
    darkB->trigger();
    QVERIFY(!darkA->isChecked());

    actionWithText(a, QStringLiteral("Pen"))->setEnabled(true);   // disabled without a document
    actionWithText(b, QStringLiteral("Pen"))->setEnabled(true);
    actionWithText(a, QStringLiteral("Pen"))->trigger();
    actionWithText(b, QStringLiteral("Pen"))->trigger();
    auto* widthA = a.findChild<QDoubleSpinBox*>();
    auto* widthB = b.findChild<QDoubleSpinBox*>();
    const double before = widthA->value();
    widthA->setValue(before + 5);
    QCOMPARE(widthB->value(), before + 5);
    widthB->setValue(before);
    QCOMPARE(widthA->value(), before);
}

void WaddleTests::filesFromLauncher()
{
    const QString a = makePdf(QStringLiteral("launched-a.pdf"), 1);
    const QString b = makePdf(QStringLiteral("launched-b.pdf"), 1);
    auto* first = new MainWindow;
    first->show();
    QVERIFY(first->openFile(a));
    Settings::setOpenInNewWindow(true);
    MainWindow::openFromLauncher({a}, {});   // already open: no empty window
    QCOMPARE(MainWindow::windows().size(), 1);
    MainWindow::openFromLauncher({b}, {});
    QCOMPARE(MainWindow::windows().size(), 2);
    Settings::setOpenInNewWindow(false);

    // The window that has the file comes forward, not the last one.
    QTRY_VERIFY(MainWindow::windows().last()->isActiveWindow());
    MainWindow::openFromLauncher({a}, {});
    QTRY_VERIFY(first->isActiveWindow());
    for (MainWindow* w : MainWindow::windows()) delete w;
}

void WaddleTests::sidebarActionFollowsRestoredState()
{
    const QString path = makePdf(QStringLiteral("sidebar.pdf"), 1);
    Settings::FileState hidden;
    hidden.valid = true;
    hidden.sidebarVisible = false;
    Settings::setFileState(path, hidden);
    MainWindow w;
    w.show();
    QVERIFY(w.openFile(path));
    auto* tab = w.findChild<DocumentTab*>();
    QTRY_VERIFY(!tab->sidebarVisible());
    QAction* action = actionWithText(w, QStringLiteral("Show Sidebar"));
    QVERIFY(!action->isChecked());
    action->trigger();
    QVERIFY(tab->sidebarVisible());
}

void WaddleTests::ampersandsAndRecentFiles()
{
    const QString path = makePdf(QStringLiteral("R&D.pdf"), 1);
    MainWindow w;
    w.show();
    QVERIFY(w.openFile(path));
    auto* tabs = w.findChild<QTabWidget*>();
    QCOMPARE(tabs->tabText(0), QStringLiteral("R&&D.pdf"));
    QVERIFY(w.windowTitle().contains(QStringLiteral("R&D.pdf")));

    QMenu* recent = nullptr;
    for (QMenu* m : w.findChildren<QMenu*>())
        if (m->title() == QStringLiteral("Open &Recent")) recent = m;
    QVERIFY(recent);
    emit recent->aboutToShow();
    QCOMPARE(recent->actions().first()->text(), QStringLiteral("R&&D.pdf"));
    QCOMPARE(recent->actions().first()->toolTip(), path);
    QVERIFY(recent->toolTipsVisible());
}

void WaddleTests::fullScreenKeepsMaximized()
{
    auto* w = new MainWindow;
    w->showMaximized();
    QVERIFY(QTest::qWaitForWindowExposed(w));
    QAction* fullScreen = actionWithText(*w, QStringLiteral("Full Screen"));
    fullScreen->trigger();
    QVERIFY(w->isFullScreen());
    fullScreen->trigger();
    QVERIFY(!w->isFullScreen());
    QVERIFY(w->isMaximized());
    fullScreen->trigger();
    w->close();   // the next window starts maximized, not in full screen
    MainWindow next;
    QVERIFY(next.isMaximized());
    QVERIFY(!next.isFullScreen());
    next.showNormal();
    next.close();
}

void WaddleTests::sessionRestoresCurrentTab()
{
    const QString b = makePdf(QStringLiteral("session-b.pdf"), 1);
    const QString c = makePdf(QStringLiteral("session-c.pdf"), 1);
    Settings::setSession({{m_dir.filePath(QStringLiteral("deleted.pdf")), {}}, {b, {}}, {c, {}}}, 1);
    MainWindow w;
    w.show();
    w.restoreSession();
    auto* tabs = w.findChild<QTabWidget*>();
    QCOMPARE(tabs->count(), 2);
    QCOMPARE(tabs->tabText(tabs->currentIndex()), QStringLiteral("session-b.pdf"));
    Settings::setSession({}, 0);
}

void WaddleTests::unpluggedPresentationScreen()
{
    Settings::setPresentationScreen(QStringLiteral("HDMI-9"));
    PreferencesDialog dlg;
    dlg.accept();
    QCOMPARE(Settings::presentationScreen(), QStringLiteral("HDMI-9"));
    Settings::setPresentationScreen(QString());
}

void WaddleTests::mainWindowScreenshot()
{
    const QString outDir = qEnvironmentVariable("WADDLE_SCREENSHOT_DIR");
    MainWindow w;
    w.resize(1280, 860);
    w.show();
    QVERIFY(QTest::qWaitForWindowExposed(&w));
    const QString a = makePdf(QStringLiteral("first.pdf"), 8);
    const QString b = qEnvironmentVariable("WADDLE_SAMPLE_PDF", makePdf(QStringLiteral("second.pdf"), 3));
    QVERIFY(w.openFile(a));
    QVERIFY(w.openFile(b));
    QVERIFY(w.openFile(a));   // already open: switches instead of duplicating
    auto* tabs = w.findChild<QTabWidget*>();
    QCOMPARE(tabs->count(), 2);
    QCOMPARE(tabs->currentIndex(), 0);
    tabs->setCurrentIndex(1);
    auto* tab = qobject_cast<DocumentTab*>(tabs->currentWidget());
    QVERIFY(tab);
    if (tab->document()->isPdf()) {
        const auto q = tab->document()->highlightSelection(0, QPointF(0, 0), QPointF(600, 160));
        tab->document()->addMarkup(0, MarkupKind::Highlight, q, QColor(255, 235, 59));
    }
    tab->showSearch();
    SearchController* search = tab->view()->search();
    search->start(QStringLiteral("the"), 0);
    QTRY_VERIFY_WITH_TIMEOUT(!search->isRunning(), 60000);   // WADDLE_SAMPLE_PDF can be a long manual
    if (!qEnvironmentVariableIsSet("WADDLE_SAMPLE_PDF")) {
        QCOMPARE(search->count(), 180);   // "The" and "the" on 30 lines of 3 pages
        for (int i = 0; i < 5; ++i) search->next();   // below the highlight, on white
        // Translucent orange on white, painted over the current match only.
        QTRY_VERIFY(countPixels(tab->view()->viewport()->grab().toImage(), [](QColor c) {
            return c.red() > 250 && qAbs(c.green() - 192) < 5 && qAbs(c.blue() - 115) < 5;
        }) > 100);
    }
    if (!outDir.isEmpty()) {
        QVERIFY(QDir().mkpath(outDir));
        QTest::qWait(1500);   // let renders arrive
        QVERIFY(w.grab().save(outDir + QStringLiteral("/waddle-main.png")));
        tab->view()->setDarkMode(true);
        QTest::qWait(1000);
        QVERIFY(w.grab().save(outDir + QStringLiteral("/waddle-dark.png")));
        tab->view()->setDarkMode(false);
        // An open text box, and the same box on the page.
        AnnotationController* annots = tab->view()->annotations();
        for (QAction* act : w.actions())
            if (act->shortcut() == QKeySequence(Qt::Key_T)) act->trigger();
        annots->beginTextBox(0, QPointF(300, 130));
        annots->updateTextBox(QPointF(500, 190));
        annots->endTextBox();
        auto* editor = qobject_cast<QTextEdit*>(QApplication::focusWidget());
        QTest::keyClicks(editor, QStringLiteral("A text box with enough words to need a few lines, "));
        QTest::keyClick(editor, Qt::Key_B, Qt::ControlModifier);
        QTest::keyClicks(editor, QStringLiteral("gjpqy"));
        QTest::keyClick(editor, Qt::Key_Return);
        annots->toggleTextFormat(TextFormat::NumberedList);
        QTest::keyClicks(editor, QStringLiteral("Bold first item"));
        QTest::keyClick(editor, Qt::Key_Return);
        QTest::keyClick(editor, Qt::Key_B, Qt::ControlModifier);
        QTest::keyClick(editor, Qt::Key_U, Qt::ControlModifier);
        QTest::keyClicks(editor, QStringLiteral("Underlined second item"));
        QTest::keyClick(editor, Qt::Key_Return);
        annots->toggleTextFormat(TextFormat::BulletedList);
        QTest::keyClick(editor, Qt::Key_U, Qt::ControlModifier);
        QTest::keyClick(editor, Qt::Key_I, Qt::ControlModifier);
        QTest::keyClicks(editor, QStringLiteral("Italic point"));
        QTest::qWait(200);
        QVERIFY(w.grab().save(outDir + QStringLiteral("/waddle-textbox-open.png")));
        annots->commitTextBox();
        QTest::qWait(1000);
        QVERIFY(w.grab().save(outDir + QStringLiteral("/waddle-textbox.png")));
    }
}

void WaddleTests::updateFeedParsing()
{
    QVERIFY(Update::isNewer(QStringLiteral("0.3.0"), QStringLiteral("0.2.0")));
    QVERIFY(Update::isNewer(QStringLiteral("v0.10.0"), QStringLiteral("0.9.9")));   // numeric, not text
    QVERIFY(Update::isNewer(QStringLiteral("1.0.0"), QStringLiteral("0.99.99")));
    QVERIFY(!Update::isNewer(QStringLiteral("0.2.0"), QStringLiteral("0.2.0")));
    QVERIFY(!Update::isNewer(QStringLiteral("0.1.9"), QStringLiteral("0.2.0")));
    QVERIFY(!Update::isNewer(QStringLiteral("0.3.0-beta"), QStringLiteral("0.2.0")));
    QVERIFY(!Update::isNewer(QStringLiteral("nightly"), QStringLiteral("0.2.0")));

    const QByteArray json = R"({
        "tag_name": "v0.3.0",
        "html_url": "https://github.com/moeMohammad/waddle/releases/tag/v0.3.0",
        "body": "### Added\r\n\r\n- Updates.\r\n\r\n## Downloads\r\n\r\n| Platform | File |",
        "assets": [
            {"name": "Waddle-0.3.0-x86_64.AppImage", "browser_download_url": "https://example.com/a", "size": 42},
            {"name": "SHA256SUMS", "browser_download_url": "https://example.com/s", "size": 100}
        ]
    })";
    QString error;
    const auto r = Update::parseRelease(json, &error);
    QVERIFY2(r, qPrintable(error));
    QCOMPARE(r->version, QStringLiteral("0.3.0"));
    QCOMPARE(r->notes, QStringLiteral("### Added\n\n- Updates."));
    QCOMPARE(r->page.toString(), QStringLiteral("https://github.com/moeMohammad/waddle/releases/tag/v0.3.0"));
    QCOMPARE(r->assets.size(), 2);
    const Update::Asset* a = r->asset(Update::appImageAssetName(r->version));
    QVERIFY(a);
    QCOMPARE(a->size, qint64(42));
    QVERIFY(!r->asset(QStringLiteral("Waddle-0.3.0-macos-arm64.dmg")));

    QVERIFY(!Update::parseRelease("not json", &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!Update::parseRelease(R"({"tag_name": "latest"})"));

    const QByteArray sums = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  Waddle-0.3.0-x86_64.AppImage\n"
                            "FEDCBA9876543210FEDCBA9876543210FEDCBA9876543210FEDCBA9876543210 *SHA256SUMS.txt\n";
    QCOMPARE(Update::sha256For(sums, QStringLiteral("Waddle-0.3.0-x86_64.AppImage")),
             QStringLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
    QCOMPARE(Update::sha256For(sums, QStringLiteral("SHA256SUMS.txt")),
             QStringLiteral("fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210"));
    QVERIFY(Update::sha256For(sums, QStringLiteral("Waddle-0.3.0")).isEmpty());

    QVERIFY(!Update::cannotSelfUpdateReason(QString()).isEmpty());   // not an AppImage
}

// The whole check-and-download path, with file:// URLs instead of GitHub.
void WaddleTests::updateDownloadVerifiesChecksum()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QByteArray payload = QByteArray("new waddle ").repeated(5000);
    auto write = [&](const QString& name, const QByteArray& data) { rewriteInPlace(dir.filePath(name), data); };
    const QString asset = Update::appImageAssetName(QStringLiteral("9.0.0"));
    write(asset, payload);
    const QByteArray hash = QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex();
    write(QStringLiteral("SHA256SUMS"), hash + "  " + asset.toUtf8() + "\n");
    write(QStringLiteral("BADSUMS"), QByteArray(64, 'a') + "  " + asset.toUtf8() + "\n");
    auto url = [&](const QString& name) { return QUrl::fromLocalFile(dir.filePath(name)).toString(); };
    const QString feed = QStringLiteral(R"({"tag_name": "v9.0.0", "html_url": "https://example.com", "body": "",
        "assets": [{"name": "%1", "browser_download_url": "%2", "size": %3},
                   {"name": "SHA256SUMS", "browser_download_url": "%4", "size": 1}]})")
                             .arg(asset, url(asset)).arg(payload.size()).arg(url(QStringLiteral("SHA256SUMS")));
    write(QStringLiteral("release.json"), feed.toUtf8());

    UpdateChecker checker(QUrl::fromLocalFile(dir.filePath(QStringLiteral("release.json"))));
    QSignalSpy checked(&checker, &UpdateChecker::finished);
    checker.start();
    QVERIFY(checked.wait(5000));
    QVERIFY2(checked.first().at(1).toString().isEmpty(), qPrintable(checked.first().at(1).toString()));
    Update::Release release = checked.first().at(0).value<Update::Release>();
    QCOMPARE(release.version, QStringLiteral("9.0.0"));

    const QString dest = dir.filePath(QStringLiteral("download.part"));
    {
        UpdateDownloader dl(release, asset, dest);
        QSignalSpy done(&dl, &UpdateDownloader::finished);
        dl.start();
        QVERIFY(done.wait(5000));
        QVERIFY2(done.first().at(0).toString().isEmpty(), qPrintable(done.first().at(0).toString()));
        QFile f(dest);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), payload);
    }
    QFile::remove(dest);

    // A checksum mismatch fails and leaves nothing behind.
    for (Update::Asset& a : release.assets)
        if (a.name == QLatin1String("SHA256SUMS")) a.url = QUrl(url(QStringLiteral("BADSUMS")));
    {
        UpdateDownloader dl(release, asset, dest);
        QSignalSpy done(&dl, &UpdateDownloader::finished);
        dl.start();
        QVERIFY(done.wait(5000));
        QVERIFY(!done.first().at(0).toString().isEmpty());
        QVERIFY(!QFile::exists(dest));
    }

    // So does a release without the asset.
    {
        UpdateDownloader dl(release, QStringLiteral("Waddle-9.0.0-other.bin"), dest);
        QSignalSpy done(&dl, &UpdateDownloader::finished);
        dl.start();
        QVERIFY(done.count() == 1 || done.wait(5000));
        QVERIFY(!done.first().at(0).toString().isEmpty());
    }
}

void WaddleTests::updateReplacesAppImage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString target = dir.filePath(QStringLiteral("Waddle.AppImage"));
    const QString part = dir.filePath(QStringLiteral(".Waddle.part"));
    rewriteInPlace(target, "old");
    rewriteInPlace(part, "new");
    QVERIFY(Update::cannotSelfUpdateReason(target).isEmpty());
    QString error;
    QVERIFY2(Update::replaceFile(part, target, &error), qPrintable(error));
    QVERIFY(!QFile::exists(part));
    QFile f(target);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), QByteArray("new"));
    QVERIFY(QFileInfo(target).isExecutable());
}

void WaddleTests::updateDownloadStoppedByQuitting()
{
    QTcpServer server;   // sends the start of the file, and then nothing
    QVERIFY(server.listen(QHostAddress::LocalHost));
    connect(&server, &QTcpServer::newConnection, &server, [&server] {
        QTcpSocket* socket = server.nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, socket, [socket] {
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\nstart");
        });
    });
    const QString sums = m_dir.filePath(QStringLiteral("quit-SHA256SUMS"));
    rewriteInPlace(sums, QByteArray(64, 'a') + "  file\n");
    Update::Release release;
    release.version = QStringLiteral("9.0.0");
    release.assets = {{QStringLiteral("file"), QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()))},
                      {QStringLiteral("SHA256SUMS"), QUrl::fromLocalFile(sums)}};
    const QString dest = m_dir.filePath(QStringLiteral("quit.part"));
    auto* downloader = new UpdateDownloader(release, QStringLiteral("file"), dest);
    downloader->start();
    QTRY_VERIFY(QFile::exists(dest));
    delete downloader;
    QVERIFY(!QFile::exists(dest));
}

void WaddleTests::updateCheckAskedForDuringAutomaticOne()
{
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    qputenv("WADDLE_UPDATE_FEED", QByteArray("http://127.0.0.1:") + QByteArray::number(server.serverPort()));
    UpdateManager::instance()->automaticCheck();
    QTRY_VERIFY(server.hasPendingConnections());
    QTcpSocket* socket = server.nextPendingConnection();
    QByteArray request;
    QTRY_VERIFY((request += socket->readAll()).endsWith("\r\n\r\n"));
    // Nothing about the user: Qt adds the system's language unless it is set.
    QVERIFY2(request.toLower().contains("\r\naccept-language: en\r\n"), request.constData());

    MainWindow w;
    w.show();
    UpdateManager::instance()->checkNow(&w);
    QString shown;
    QTimer closer;
    connect(&closer, &QTimer::timeout, this, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            shown = box->text();
            box->accept();
        }
    });
    closer.start(20);
    socket->write("HTTP/1.1 500 Error\r\nContent-Length: 0\r\n\r\n");
    QTRY_VERIFY(shown.startsWith(QStringLiteral("Couldn't check for updates.")));
    qunsetenv("WADDLE_UPDATE_FEED");
}

void WaddleTests::newWindowRestartsWithItsTabs()
{
    const QStringList files{makePdf(QStringLiteral("restart-a.pdf"), 1), makePdf(QStringLiteral("restart-b.pdf"), 1)};
    MainWindow w;
    w.openFiles(files);
    QCOMPARE(MainWindow::restartArguments(), QStringList{QStringLiteral("--restore-session")});
    MainWindow::setSessionSavingEnabled(false);
    const QStringList args = MainWindow::restartArguments();
    MainWindow::setSessionSavingEnabled(true);
    QCOMPARE(args, QStringList{QStringLiteral("--new-window")} + files);
}

void WaddleTests::forwardedFileNames()
{
    const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
    QTemporaryDir dir;
    qputenv("XDG_RUNTIME_DIR", QFile::encodeName(dir.path()));
    SingleInstance instance;
    instance.listen();
    QSignalSpy received(&instance, &SingleInstance::filesReceived);
    const QStringList files{QStringLiteral("/a dir/50% ü.pdf"), QStringLiteral("/a dir/50%\n#ü.pdf")};
    QVERIFY(SingleInstance::forwardToRunningInstance(files));
    QVERIFY(received.count() == 1 || received.wait(5000));
    QCOMPARE(received.first().at(0).toStringList(), files);
    qputenv("XDG_RUNTIME_DIR", runtime);
}

void WaddleTests::presentationKeepsToExistingPages()
{
    const QString path = makePdf(QStringLiteral("present-shrinks.pdf"), 5);
    auto doc = openDoc(path);
    PresentationWindow window(doc, 4, QGuiApplication::primaryScreen());
    window.show();
    rewriteInPlace(path, readFile(makePdf(QStringLiteral("present-short.pdf"), 2)));
    doc->reload();
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    QSignalSpy finished(&window, &PresentationWindow::finished);
    window.close();
    QCOMPARE(finished.first().at(0).toInt(), 1);
}

void WaddleTests::presentationForgetsTypedNumber()
{
    PresentationWindow window(openDoc(makePdf(QStringLiteral("present-digits.pdf"), 9)), 0,
                              QGuiApplication::primaryScreen());
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    QSignalSpy finished(&window, &PresentationWindow::finished);
    QTest::keyClicks(&window, QStringLiteral("5"));
    QTest::keyClick(&window, Qt::Key_Right);
    QTest::keyClick(&window, Qt::Key_Return);   // the next page, not page 5
    window.close();
    QCOMPARE(finished.takeFirst().at(0).toInt(), 2);
    window.show();
    QTest::keyClicks(&window, QStringLiteral("7"));
    QTest::keyClick(&window, Qt::Key_Return);
    window.close();
    QCOMPARE(finished.first().at(0).toInt(), 6);
}

// Help → Check for Updates… through Install and Restart, offscreen: a local feed,
// a fake $APPIMAGE, and a "new version" that is a script leaving a marker file.
void WaddleTests::updateInstallAndRestart()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString marker = dir.filePath(QStringLiteral("relaunched"));
    const QByteArray script = "#!/bin/sh\necho \"$@\" > '" + QFile::encodeName(marker) + "'\n";
    const QString asset = Update::appImageAssetName(QStringLiteral("99.0.0"));
    auto write = [&](const QString& name, const QByteArray& data) { rewriteInPlace(dir.filePath(name), data); };
    write(QStringLiteral("srv-") + asset, script);
    write(QStringLiteral("SHA256SUMS"),
          QCryptographicHash::hash(script, QCryptographicHash::Sha256).toHex() + "  " + asset.toUtf8() + "\n");
    auto url = [&](const QString& name) { return QUrl::fromLocalFile(dir.filePath(name)).toString(); };
    write(QStringLiteral("release.json"),
          QStringLiteral(R"({"tag_name": "v99.0.0", "html_url": "https://example.com", "body": "### Added\n\n- Things.",
              "assets": [{"name": "%1", "browser_download_url": "%2", "size": %3},
                         {"name": "SHA256SUMS", "browser_download_url": "%4", "size": 1}]})")
              .arg(asset, url(QStringLiteral("srv-") + asset)).arg(script.size()).arg(url(QStringLiteral("SHA256SUMS")))
              .toUtf8());
    const QString appImage = dir.filePath(QStringLiteral("Waddle.AppImage"));
    write(QStringLiteral("Waddle.AppImage"), "old version");

    qputenv("WADDLE_UPDATE_FEED", url(QStringLiteral("release.json")).toUtf8());
    qputenv("APPIMAGE", QFile::encodeName(appImage));
    QApplication::setQuitOnLastWindowClosed(false);

    QPointer<MainWindow> w = new MainWindow;
    w->show();
    QStringList seen;
    QTimer clicker;
    clicker.setInterval(20);
    connect(&clicker, &QTimer::timeout, this, [&] {
        QWidget* modal = QApplication::activeModalWidget();
        if (!modal) return;
        for (QPushButton* b : modal->findChildren<QPushButton*>()) {
            if (b->text() == QLatin1String("Install and Restart")) {
                seen << modal->windowTitle();
                b->click();
                return;
            }
        }
    });
    clicker.start();
    UpdateManager::instance()->checkNow(w);
    QTRY_VERIFY_WITH_TIMEOUT(w.isNull(), 10000);   // quit closed (and deleted) the window
    clicker.stop();
    QCOMPARE(seen, QStringList{QStringLiteral("Update Available")});

    QFile f(appImage);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), script);
    QVERIFY(QFileInfo(appImage).isExecutable());
    QVERIFY(!QFile::exists(dir.filePath(QStringLiteral(".") + asset + QStringLiteral(".part"))));

    UpdateManager::relaunchIfRequested();
    auto relaunchArgs = [&] {
        QFile m(marker);
        return m.open(QIODevice::ReadOnly) ? QString::fromUtf8(m.readAll()).trimmed() : QString();
    };
    QTRY_COMPARE_WITH_TIMEOUT(relaunchArgs(), QStringLiteral("--restore-session"), 5000);

    qunsetenv("WADDLE_UPDATE_FEED");
    qunsetenv("APPIMAGE");
}

QTEST_MAIN(WaddleTests)
#include "waddle_tests.moc"
