#pragma once

#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <atomic>
#include <memory>

class Document;
class PresentationWindow;
class QScreen;

// The presenter's own screen: current and next slide, elapsed time and speaker
// notes (the sticky notes on the page). With no audience window it works alone,
// for rehearsing.
class PresenterWindow : public QWidget {
    Q_OBJECT
public:
    PresenterWindow(std::shared_ptr<Document> doc, int startPage, PresentationWindow* audience, QScreen* screen);
    ~PresenterWindow() override;

    int currentPage() const { return m_page; }

public slots:
    void showPage(int page);

signals:
    void finished(int page);

protected:
    void paintEvent(QPaintEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void closeEvent(QCloseEvent* e) override;

private:
    void drawSlide(QPainter& p, int page, const QRectF& area);

    std::shared_ptr<Document> m_doc;
    QPointer<PresentationWindow> m_audience;
    int m_page = 0;
    QString m_notes;
    QElapsedTimer m_elapsed;
    QTimer m_tick;
    std::shared_ptr<std::atomic<int>> m_generation;
};
