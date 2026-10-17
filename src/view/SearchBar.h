#pragma once

#include <QWidget>

#include <functional>

class QLabel;
class QLineEdit;
class QTimer;
class SearchController;

// Find bar shown under the toolbar of a tab: Enter/F3 next, Shift+Enter/Shift+F3 previous, Esc closes.
class SearchBar : public QWidget {
    Q_OBJECT
public:
    explicit SearchBar(QWidget* parent = nullptr);

    void setController(SearchController* controller, std::function<int()> currentPage);
    void activate();   // show + focus + select text
    void next();
    void previous();

signals:
    void closed();

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    void startSearch();
    void updateLabel();

    SearchController* m_controller = nullptr;
    std::function<int()> m_currentPage;
    QLineEdit* m_edit;
    QLabel* m_label;
    QTimer* m_debounce;
};
