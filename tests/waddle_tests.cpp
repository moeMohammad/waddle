// Logic tests that need no display: run with QT_QPA_PLATFORM=offscreen (ctest sets it).
// Set WADDLE_SCREENSHOT_DIR to also write screenshots of the main window.

#include "app/MainWindow.h"
#include "mupdf/Document.h"
#include "mupdf/MuContext.h"
#include "render/PageCache.h"
#include "render/RenderQueue.h"
#include "tools/SearchController.h"
#include "view/DocumentTab.h"
#include "view/DocumentView.h"

#include <QFile>
#include <QPainter>
#include <QPdfWriter>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

class WaddleTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void openAndMeasure();
    void render();
    void textSelectionAndSearch();
    void searchController();
    void annotateSaveReopen();
    void moveDeleteUndo();
    void saveAsFullRewrite();
    void encryptedDocument();
    void brokenDocument();
    void coordinateRoundTrip();
    void mainWindowScreenshot();

private:
    QString makePdf(const QString& name, int pages, bool mixedSizes = false);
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

void WaddleTests::render()
{
    auto doc = Document::open(makePdf(QStringLiteral("render.pdf"), 2));
    doc->finishOpen();
    const QRectF b = doc->pageBounds(0);
    for (int rot : {0, 90, 180, 270}) {
        const QImage img = RenderQueue::render(doc.get(), 0, b, 1.5, rot, false, {});
        QVERIFY(!img.isNull());
        const QSize expected = RenderQueue::pagePixelSize(b, 1.5, rot);
        QCOMPARE(img.size(), expected);
        if (rot % 180) QVERIFY(img.width() > img.height());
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
    QCOMPARE(tile.pixel(100, 100), full.pixel(356, 356));
    // Dark mode inverts luminance: the white background becomes dark.
    const QImage darkImg = RenderQueue::render(doc.get(), 0, b, 0.5, 0, true, {});
    QVERIFY(qGray(darkImg.pixel(2, 2)) < 50);
}

void WaddleTests::textSelectionAndSearch()
{
    auto doc = Document::open(makePdf(QStringLiteral("text.pdf"), 3));
    doc->finishOpen();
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
    auto doc = Document::open(makePdf(QStringLiteral("search.pdf"), 6));
    doc->finishOpen();
    SearchController sc(doc);
    QSignalSpy current(&sc, &SearchController::currentChanged);
    sc.start(QStringLiteral("Hello Waddle"), 3);
    QTRY_VERIFY_WITH_TIMEOUT(!sc.isRunning(), 5000);
    QCOMPARE(sc.count(), 6);
    QVERIFY(sc.current());
    QCOMPARE(sc.current()->page, 3);   // first match at/after the starting page
    sc.next();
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
        auto doc = Document::open(path);
        doc->finishOpen();
        QVERIFY(!doc->canUndo());
        const auto quads = doc->highlightSelection(0, QPointF(50, 70), QPointF(500, 110));
        QVERIFY(doc->addMarkup(0, MarkupKind::Highlight, quads, QColor(255, 235, 59)));
        QVERIFY(doc->addMarkup(0, MarkupKind::Underline, quads, Qt::blue));
        QVERIFY(doc->addMarkup(0, MarkupKind::StrikeOut, quads, Qt::red));
        QVERIFY(doc->addNote(0, QPointF(400, 300), QStringLiteral("A sticky note ✓"), QColor(255, 213, 79)));
        QVERIFY(doc->addFreeText(0, QRectF(100, 400, 250, 40), QStringLiteral("Typed text"), 14, Qt::black));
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
    auto again = Document::open(path);
    again->finishOpen();
    const auto annots = again->annotations(0);
    QCOMPARE(annots.size(), 5);
    QCOMPARE(again->annotations(1).size(), 2);
    bool found = false;
    for (const auto& a : annots)
        if (a.type == PDF_ANNOT_TEXT) found = a.contents == QStringLiteral("Edited note");
    QVERIFY(found);
    // Rendered output now differs from an unannotated page (the highlight is visible).
    const QImage img = RenderQueue::render(again.get(), 1, again->pageBounds(1), 1.0, 0, false, {});
    QVERIFY(img.pixelColor(150, 160).red() > 150 && img.pixelColor(150, 160).green() < 120);
}

void WaddleTests::moveDeleteUndo()
{
    auto doc = Document::open(makePdf(QStringLiteral("move.pdf"), 1));
    doc->finishOpen();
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
    doc->undo();
    QCOMPARE(doc->annotations(0).size(), 2);
}

void WaddleTests::saveAsFullRewrite()
{
    auto doc = Document::open(makePdf(QStringLiteral("orig.pdf"), 2));
    doc->finishOpen();
    QVERIFY(doc->addNote(0, QPointF(50, 50), QStringLiteral("copy me"), Qt::yellow));
    const QString target = m_dir.filePath(QStringLiteral("copy.pdf"));
    doc->saveAs(target);
    QCOMPARE(doc->path(), target);
    QVERIFY(!doc->isModified());
    // Still usable after the reopen.
    QCOMPARE(doc->annotations(0).size(), 1);
    QVERIFY(doc->addNote(1, QPointF(50, 50), QStringLiteral("second"), Qt::yellow));
    doc->save();
    auto again = Document::open(target);
    again->finishOpen();
    QCOMPARE(again->annotations(0).size(), 1);
    QCOMPARE(again->annotations(1).size(), 1);
    // The original stays untouched.
    auto orig = Document::open(m_dir.filePath(QStringLiteral("orig.pdf")));
    orig->finishOpen();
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
    doc->reload();   // re-authenticates with the remembered password
    QCOMPARE(doc->annotations(0).size(), 1);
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

void WaddleTests::coordinateRoundTrip()
{
    auto doc = Document::open(makePdf(QStringLiteral("coords.pdf"), 4, true));
    doc->finishOpen();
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
    tabs->setCurrentIndex(1);
    auto* tab = qobject_cast<DocumentTab*>(tabs->currentWidget());
    QVERIFY(tab);
    if (tab->document()->isPdf()) {
        const auto q = tab->document()->highlightSelection(0, QPointF(0, 0), QPointF(600, 160));
        tab->document()->addMarkup(0, MarkupKind::Highlight, q, QColor(255, 235, 59));
    }
    tab->showSearch();
    tab->view()->search()->start(QStringLiteral("the"), 0);
    // Let renders arrive.
    QTest::qWait(1500);
    if (!outDir.isEmpty()) {
        w.grab().save(outDir + QStringLiteral("/waddle-main.png"));
        tab->view()->setDarkMode(true);
        QTest::qWait(1000);
        w.grab().save(outDir + QStringLiteral("/waddle-dark.png"));
        tab->view()->setDarkMode(false);
    }
    // Close without the prompt: drop the change.
    if (tab->document()->isPdf())
        while (tab->document()->canUndo()) tab->document()->undo();
}

QTEST_MAIN(WaddleTests)
#include "waddle_tests.moc"
