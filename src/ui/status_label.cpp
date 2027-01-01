#include "status_label.hpp"

#include <QPainter>

StatusLabel::StatusLabel(QWidget *parent) : QLabel(parent)
{
    setTextFormat(Qt::PlainText);
}

void StatusLabel::show(const QString &text)
{
    set(text, false);
}

void StatusLabel::showProblem(const QString &text)
{
    set(text, true);
}

void StatusLabel::set(const QString &text, bool problem)
{
    problem_ = problem;
    setText(text);
    setToolTip(text);
    update();
}

QSize StatusLabel::minimumSizeHint() const
{
    return {50, fontMetrics().height() + 6};
}

void StatusLabel::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    auto area = contentsRect().adjusted(6, 0, -6, 0);
    painter.setPen(palette().color(problem_ ? QPalette::BrightText : QPalette::WindowText));
    if (problem_)
    {
        const QString sign(QChar(0x26A0)); // warning sign, so that it is not only the colour
        painter.drawText(area, Qt::AlignVCenter, sign);
        area.setLeft(area.left() + fontMetrics().horizontalAdvance(sign) + 6);
    }
    painter.drawText(area, Qt::AlignVCenter, fontMetrics().elidedText(text(), Qt::ElideRight, area.width()));
}
