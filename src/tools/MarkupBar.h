#pragma once

#include <QColor>
#include <QFrame>

// The small bar next to a highlight, underline or strike-out that was clicked: other colors, and
// a button to remove it.
class MarkupBar : public QFrame {
    Q_OBJECT
public:
    explicit MarkupBar(QWidget* parent);

    void setMarkup(const QString& removeText, const QColor& color);

signals:
    void colorChosen(const QColor& color);
    void removeClicked();

private:
    class QToolButton* m_remove;
    QList<class QToolButton*> m_colors;
};
