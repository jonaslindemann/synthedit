#include "knob.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kSize = 38;
constexpr double kDragLength = 150; // pixels for the whole range
constexpr double kStart = 225;      // degrees, counterclockwise from the right
constexpr double kTurn = 270;

} // namespace

Knob::Knob(int minimum, int maximum, int center, QWidget *parent)
    : QDial(parent), center_(std::clamp(center, minimum, maximum))
{
    setRange(minimum, maximum);
    setPageStep(std::max(1, (maximum - minimum) / 10));
    setFixedSize(sizeHint());
    setToolTip(tr("Drag up or down. Hold Shift for finer steps."));
    wheelEnd_.setSingleShot(true);
    wheelEnd_.setInterval(500);
    connect(&wheelEnd_, &QTimer::timeout, this, [this] { setSliderDown(false); });
}

QSize Knob::sizeHint() const
{
    return {kSize, kSize};
}

QSize Knob::minimumSizeHint() const
{
    return sizeHint();
}

void Knob::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto &colors = palette(); // has the dimmed ones while disabled
    const QRectF ring = QRectF(rect()).adjusted(3, 3, -3, -3);
    const auto angle = [&](int value) {
        return kStart - kTurn * (value - minimum()) / std::max(1, maximum() - minimum());
    };
    const auto arc = [&](const QColor &color, double from, double to) {
        painter.setPen(QPen(color, 3, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(ring, static_cast<int>(std::lround(from * 16)),
                        static_cast<int>(std::lround((to - from) * 16)));
    };
    arc(colors.color(QPalette::Mid), kStart, kStart - kTurn);
    if (value() != center_)
        arc(colors.color(QPalette::Highlight), angle(center_), angle(value()));

    const QRectF body = ring.adjusted(5, 5, -5, -5);
    painter.setPen(hasFocus() ? QPen(colors.color(QPalette::Highlight), 1.2) : QPen(colors.color(QPalette::Mid), 1));
    painter.setBrush(colors.color(QPalette::Button));
    painter.drawEllipse(body);
    auto pointer = QLineF::fromPolar(body.width() / 2 - 2, angle(value()));
    pointer.translate(body.center());
    painter.setPen(QPen(colors.color(QPalette::WindowText), 2, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(pointer.pointAt(0.35), pointer.p2());
}

void Knob::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return event->ignore();
    wheelEnd_.stop();
    setSliderDown(false); // ends a turn with the wheel
    last_ = event->position();
    position_ = value();
    setSliderDown(true);
}

void Knob::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & Qt::LeftButton) || !isSliderDown())
        return event->ignore();
    const auto moved = event->position() - last_;
    last_ = event->position();
    const double fine = event->modifiers() & Qt::ShiftModifier ? 0.2 : 1;
    position_ += (moved.x() - moved.y()) * fine * (maximum() - minimum()) / kDragLength;
    position_ = std::clamp(position_, static_cast<double>(minimum()), static_cast<double>(maximum()));
    setValue(static_cast<int>(std::lround(position_)));
}

void Knob::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        setSliderDown(false);
}

void Knob::wheelEvent(QWheelEvent *event)
{
    event->accept();
    if (event->buttons() != Qt::NoButton)
        return;
    wheel_ += event->angleDelta().y();
    const int steps = wheel_ / QWheelEvent::DefaultDeltasPerStep;
    wheel_ -= steps * QWheelEvent::DefaultDeltasPerStep;
    if (steps == 0)
        return;
    setSliderDown(true);
    setValue(value() + steps);
    wheelEnd_.start();
}
