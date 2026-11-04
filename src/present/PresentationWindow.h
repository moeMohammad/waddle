#pragma once

#include <QTimer>
#include <QWidget>

#include <atomic>
#include <memory>

class Document;
class QScreen;

// Full-screen, one page at a time, on a chosen monitor.
class PresentationWindow : public QWidget {
    Q_OBJECT
public:
    PresentationWindow(std::shared_ptr<Document> doc, int startPage, QScreen* screen);
    ~PresentationWindow() override;

    int currentPage() const { return m_page; }

signals:
    void finished(int page);
    void pageChanged(int page);

protected:
    bool event(QEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void closeEvent(QCloseEvent* e) override;

private:
    enum class Blank { None, Black, White };

    void setPage(int page);
    double physicalScale(int page, QRectF* target) const;
    void request(int page, int priority);
    void inhibitScreensaver(bool on);

    std::shared_ptr<Document> m_doc;
    int m_page = 0;
    Blank m_blank = Blank::None;
    QString m_digits;
    bool m_showOverlay = false;
    QTimer m_idleTimer;
    std::shared_ptr<std::atomic<int>> m_generation;
    uint m_inhibitCookie = 0;
};
