#include "SearchBar.h"

#include "app/Settings.h"
#include "tools/SearchController.h"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QTimer>
#include <QToolButton>

SearchBar::SearchBar(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 3, 6, 3);
    m_edit = new QLineEdit(this);
    m_edit->setPlaceholderText(tr("Find in document"));
    m_edit->setClearButtonEnabled(true);
    m_edit->setMaximumWidth(360);
    m_label = new QLabel(this);
    m_label->setMinimumWidth(110);

    auto* prevButton = new QToolButton(this);
    prevButton->setIcon(QIcon::fromTheme("go-up"));
    prevButton->setToolTip(tr("Previous match (Shift+F3)"));
    auto* nextButton = new QToolButton(this);
    nextButton->setIcon(QIcon::fromTheme("go-down"));
    nextButton->setToolTip(tr("Next match (F3)"));
    m_matchCase = new QToolButton(this);
    m_matchCase->setText(QStringLiteral("Aa"));
    m_matchCase->setToolTip(tr("Match case"));
    m_matchCase->setCheckable(true);
    m_matchCase->setChecked(Settings::searchMatchCase());
    m_wholeWord = new QToolButton(this);
    m_wholeWord->setText(tr("Word"));
    m_wholeWord->setToolTip(tr("Whole words only"));
    m_wholeWord->setCheckable(true);
    m_wholeWord->setChecked(Settings::searchWholeWord());
    auto* closeButton = new QToolButton(this);
    closeButton->setIcon(QIcon::fromTheme("window-close"));
    closeButton->setToolTip(tr("Close (Esc)"));
    closeButton->setAutoRaise(true);

    layout->addWidget(m_edit);
    layout->addWidget(prevButton);
    layout->addWidget(nextButton);
    layout->addWidget(m_matchCase);
    layout->addWidget(m_wholeWord);
    layout->addWidget(m_label);
    layout->addStretch();
    layout->addWidget(closeButton);

    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(250);
    connect(m_debounce, &QTimer::timeout, this, &SearchBar::startSearch);
    connect(m_edit, &QLineEdit::textEdited, m_debounce, qOverload<>(&QTimer::start));
    connect(m_edit, &QLineEdit::returnPressed, this, [this] {
        if (QGuiApplication::keyboardModifiers() & Qt::ShiftModifier) return previous();
        if (m_debounce->isActive() || !m_controller || m_controller->needle() != m_edit->text()) {
            m_debounce->stop();
            startSearch();
        } else {
            next();
        }
    });
    connect(m_matchCase, &QToolButton::toggled, this, [this](bool on) {
        Settings::setSearchMatchCase(on);
        if (!m_edit->text().isEmpty()) startSearch();
    });
    connect(m_wholeWord, &QToolButton::toggled, this, [this](bool on) {
        Settings::setSearchWholeWord(on);
        if (!m_edit->text().isEmpty()) startSearch();
    });
    connect(prevButton, &QToolButton::clicked, this, &SearchBar::previous);
    connect(nextButton, &QToolButton::clicked, this, &SearchBar::next);
    connect(closeButton, &QToolButton::clicked, this, [this] {
        hide();
        if (m_controller) m_controller->clear();
        emit closed();
    });
}

void SearchBar::setController(SearchController* controller, std::function<int()> currentPage)
{
    m_controller = controller;
    m_currentPage = std::move(currentPage);
    connect(controller, &SearchController::resultsChanged, this, &SearchBar::updateLabel);
}

void SearchBar::activate()
{
    show();
    m_edit->setFocus();
    m_edit->selectAll();
}

void SearchBar::startSearch()
{
    if (!m_controller) return;
    SearchOptions options;
    options.matchCase = m_matchCase->isChecked();
    options.wholeWord = m_wholeWord->isChecked();
    m_controller->start(m_edit->text(), m_currentPage ? m_currentPage() : 0, options);
}

void SearchBar::next()
{
    if (!m_controller) return;
    if (m_controller->needle() != m_edit->text()) return startSearch();
    m_controller->next();
}

void SearchBar::previous()
{
    if (!m_controller) return;
    if (m_controller->needle() != m_edit->text()) return startSearch();
    m_controller->previous();
}

void SearchBar::updateLabel()
{
    if (!m_controller || m_controller->needle().isEmpty()) {
        m_label->clear();
        return;
    }
    const int n = m_controller->count();
    QString text;
    if (n == 0)
        text = m_controller->isRunning() ? tr("Searching…") : tr("No matches");
    else
        text = tr("%1 of %2").arg(m_controller->currentIndex() + 1).arg(n) + (m_controller->isRunning() ? QStringLiteral("…") : QString());
    m_label->setText(text);
}

void SearchBar::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape) {
        hide();
        if (m_controller) m_controller->clear();
        emit closed();
        return;
    }
    QWidget::keyPressEvent(e);
}
