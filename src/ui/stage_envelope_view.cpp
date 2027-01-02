#include "stage_envelope_view.hpp"

#include <QMouseEvent>
#include <QPainter>

#include <cmath>

#include "parameter_widget.hpp"

namespace {

// Widths as parts of the whole: 6 stages and the held key make 1. Every stage keeps a minimum,
// so that no two points are in the same place.
constexpr double kMinimum = 0.02, kStage = 0.125, kHold = 0.13;

QColor faded(QColor color, double alpha)
{
    color.setAlphaF(static_cast<float>(alpha));
    return color;
}

// The place of a stage among the points; the release of the key is one of them.
std::size_t pointOf(int stage)
{
    return static_cast<std::size_t>(stage <= StageEnvelope::Decay2 ? stage + 1 : stage + 2);
}

} // namespace

double StageEnvelope::zero(const QRectF &area) const
{
    return bipolar ? area.center().y() : area.bottom();
}

StageEnvelope::Points StageEnvelope::points(const QRectF &area) const
{
    const auto y = [&](int level) {
        const double scale = (bipolar ? area.height() / 2 : area.height()) / kMaxLevel;
        return zero(area) - std::clamp(level, bipolar ? -kMaxLevel : 0, kMaxLevel) * scale;
    };
    Points all;
    double x = 0;
    all[0] = {area.left(), y(0)};
    for (int stage = 0; stage < kStages; ++stage)
    {
        const auto i = static_cast<std::size_t>(stage);
        if (stage == Release1)
        {
            x += kHold;
            all[pointOf(stage) - 1] = {area.left() + x * area.width(), y(levels[Decay2])};
        }
        x += kMinimum + kStage * std::clamp(rates[i], 0, kMaxRate) / kMaxRate;
        all[pointOf(stage)] = {area.left() + x * area.width(), y(levels[i])};
    }
    return all;
}

void drawStageEnvelope(QPainter &painter, const StageEnvelope &envelope, const QRectF &area, const QColor &color,
                       double width)
{
    const auto points = envelope.points(area);
    QPolygonF line(QList<QPointF>(points.begin(), points.end()));
    painter.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawPolyline(line);
    line << QPointF(points.back().x(), envelope.zero(area));
    painter.setPen(Qt::NoPen);
    painter.setBrush(faded(color, 0.25));
    painter.drawPolygon(line);
}

StageEnvelopeView::StageEnvelopeView(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setAccessibleName(tr("Envelope"));
    setToolTip(tr("Drag the points: sideways for the rate, up and down for the level. It shows the shape,\n"
                  "not exact times. While the key is held, it stays at the level of decay 2."));
}

void StageEnvelopeView::setEnvelope(const StageEnvelope &envelope)
{
    envelope_ = envelope;
    update();
}

QPointF StageEnvelopeView::point(StageEnvelope::Stage stage) const
{
    return envelope_.points(area())[pointOf(stage)];
}

QSize StageEnvelopeView::sizeHint() const
{
    return {380, 170};
}

QSize StageEnvelopeView::minimumSizeHint() const
{
    return {300, 110};
}

QRectF StageEnvelopeView::area() const
{
    return QRectF(rect()).adjusted(8, 9, -8, -9);
}

// The nearest point, or -1.
int StageEnvelopeView::stageAt(const QPointF &position) const
{
    if (envelope_.factory)
        return -1;
    const auto all = envelope_.points(area());
    int found = -1;
    double nearest = 14;
    for (int stage = 0; stage < StageEnvelope::kStages; ++stage)
        if (const double d = QLineF(all[pointOf(stage)], position).length(); d < nearest)
        {
            nearest = d;
            found = stage;
        }
    return found;
}

void StageEnvelopeView::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (!isEnabled())
        painter.setOpacity(0.9); // the palette has dimmed colours already
    const auto accent = palette().color(QPalette::Highlight);
    const auto text = palette().color(QPalette::Text);
    painter.setPen(faded(text, 0.25));
    painter.setBrush(palette().color(QPalette::Base));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
    if (envelope_.factory)
    {
        painter.setPen(faded(text, 0.7));
        painter.drawText(rect().adjusted(20, 0, -20, 0), Qt::AlignCenter | Qt::TextWordWrap,
                         tr("The instrument's own envelope is used.\nChoose another mode to edit it here."));
        return;
    }

    const auto a = area();
    for (int i = 1; i < 4; ++i)
    {
        painter.setPen(faded(text, envelope_.bipolar && i == 2 ? 0.35 : 0.1));
        painter.drawLine(QPointF(a.left(), a.top() + a.height() * i / 4),
                         QPointF(a.right(), a.top() + a.height() * i / 4));
    }
    const auto all = envelope_.points(a);
    const double off = all[pointOf(StageEnvelope::Release1) - 1].x();
    painter.setPen(QPen(faded(text, 0.4), 1, Qt::DashLine));
    painter.drawLine(QPointF(off, a.top()), QPointF(off, a.bottom()));
    painter.setPen(faded(text, 0.7));
    painter.drawText(QRectF(off + 5, a.top() - 4, 100, 18), Qt::AlignLeft | Qt::AlignVCenter, tr("Key off"));

    drawStageEnvelope(painter, envelope_, a, accent, 2);
    for (int stage = 0; stage < StageEnvelope::kStages; ++stage)
    {
        painter.setPen(QPen(accent, 2));
        painter.setBrush(stage == dragged_ ? accent : palette().color(QPalette::Base));
        painter.drawEllipse(all[pointOf(stage)], 5, 5);
    }
}

void StageEnvelopeView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    dragged_ = stageAt(event->position());
    if (dragged_ < 0)
        return;
    gesture_ = ParameterWidget::newGesture();
    grip_ = envelope_.points(area())[pointOf(dragged_)] - event->position();
    update();
}

void StageEnvelopeView::mouseMoveEvent(QMouseEvent *event)
{
    if (dragged_ < 0)
    {
        setCursor(stageAt(event->position()) >= 0 ? Qt::SizeAllCursor : Qt::ArrowCursor);
        return;
    }
    // The opposite of StageEnvelope::points().
    const auto to = event->position() + grip_;
    const auto a = area();
    const auto before = envelope_.points(a)[pointOf(dragged_) - 1];
    const double rate = ((to.x() - before.x()) / a.width() - kMinimum) / kStage;
    const double level = (envelope_.zero(a) - to.y()) / (envelope_.bipolar ? a.height() / 2 : a.height());
    const int stage = dragged_, gesture = gesture_;
    emit rateEdited(stage, static_cast<int>(std::lround(std::clamp(rate, 0.0, 1.0) * StageEnvelope::kMaxRate)),
                    gesture);
    emit levelEdited(stage,
                     static_cast<int>(std::lround(std::clamp(level, envelope_.bipolar ? -1.0 : 0.0, 1.0) *
                                                  StageEnvelope::kMaxLevel)),
                     gesture);
}

void StageEnvelopeView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    dragged_ = -1;
    update();
}
