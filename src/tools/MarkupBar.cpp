#include "MarkupBar.h"

#include <QHBoxLayout>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QToolButton>

namespace {
struct Choice {
    QRgb color;
    const char* name;
};
constexpr Choice kColors[] = {
    {0xffffeb3b, QT_TRANSLATE_NOOP("MarkupBar", "Yellow")}, {0xffa5e65a, QT_TRANSLATE_NOOP("MarkupBar", "Green")},
    {0xff7fdbff, QT_TRANSLATE_NOOP("MarkupBar", "Blue")},   {0xffff9ec4, QT_TRANSLATE_NOOP("MarkupBar", "Pink")},
    {0xffffb74d, QT_TRANSLATE_NOOP("MarkupBar", "Orange")}, {0xffe53935, QT_TRANSLATE_NOOP("MarkupBar", "Red")},
};

QIcon dot(const QColor& color, const QColor& edge, qreal dpr)
{
    QPixmap pm(QSize(16, 16) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(edge, 1));
    p.setBrush(color);
    p.drawEllipse(QRectF(1.5, 1.5, 13, 13));
    return QIcon(pm);
}
}

MarkupBar::MarkupBar(QWidget* parent) : QFrame(parent)
{
    setFrameShape(QFrame::StyledPanel);
    setAutoFillBackground(true);
    setBackgroundRole(QPalette::Window);
    setCursor(Qt::ArrowCursor);
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(4, 3, 4, 3);
    row->setSpacing(1);
    QColor edge = palette().color(QPalette::WindowText);
    edge.setAlpha(110);
    for (const Choice& c : kColors) {
        auto* b = new QToolButton(this);
        b->setAutoRaise(true);
        b->setCheckable(true);
        b->setFocusPolicy(Qt::NoFocus);   // the page keeps it, so that Delete and Esc still work
        b->setIcon(dot(QColor(c.color), edge, devicePixelRatioF()));
        b->setToolTip(tr(c.name));
        b->setAccessibleName(tr(c.name));
        connect(b, &QToolButton::clicked, this, [this, color = QColor(c.color)] { emit colorChosen(color); });
        row->addWidget(b);
        m_colors.append(b);
    }
    row->addSpacing(4);
    m_remove = new QToolButton(this);
    m_remove->setObjectName(QStringLiteral("removeMarkup"));
    m_remove->setAutoRaise(true);
    m_remove->setFocusPolicy(Qt::NoFocus);
    m_remove->setIcon(QIcon::fromTheme(QStringLiteral("edit-delete")));
    m_remove->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(m_remove, &QToolButton::clicked, this, &MarkupBar::removeClicked);
    row->addWidget(m_remove);
}

void MarkupBar::setMarkup(const QString& removeText, const QColor& color)
{
    m_remove->setText(removeText);
    m_remove->setToolTip(tr("%1 (Delete)").arg(removeText));
    for (int i = 0; i < m_colors.size(); ++i) m_colors[i]->setChecked(QColor(kColors[i].color).rgb() == color.rgb());
    adjustSize();
}
