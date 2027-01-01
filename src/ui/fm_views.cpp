#include "fm_views.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include "devices/yamaha4op_fm.hpp"
#include "parameter_widget.hpp"

using namespace synth;

namespace {

QColor faded(QColor color, double alpha)
{
    color.setAlphaF(static_cast<float>(alpha));
    return color;
}

QPainterPath waveformPath(int wave, const QRectF &area)
{
    QPainterPath path;
    constexpr int steps = 64;
    for (int i = 0; i <= steps; ++i)
    {
        const double phase = static_cast<double>(i) / steps;
        const QPointF p(area.left() + phase * area.width(),
                        area.center().y() - fm::waveform(wave, phase) * area.height() / 2);
        i == 0 ? path.moveTo(p) : path.lineTo(p);
    }
    return path;
}

void drawEnvelope(QPainter &painter, const EnvelopeView::Points &points, const QColor &color, double width)
{
    const QPolygonF line(QList<QPointF>(points.begin(), points.end()));
    painter.setPen(Qt::NoPen);
    painter.setBrush(faded(color, 0.25));
    painter.drawPolygon(line);
    painter.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawPolyline(line);
}

void drawArrow(QPainter &painter, const QPointF &from, const QPointF &to)
{
    painter.drawLine(from, to);
    const QLineF line(to, from);
    for (const double angle : {-28.0, 28.0})
    {
        auto side = line;
        side.setLength(6);
        side.setAngle(line.angle() + angle);
        painter.drawLine(side);
    }
}

constexpr double kOpWidth = 42, kOpHeight = 22;

} // namespace

QPixmap waveformPicture(int wave, const QSize &size, const QPalette &palette)
{
    QPixmap picture(size * 2); // sharp on screens with a higher resolution
    picture.setDevicePixelRatio(2);
    picture.fill(Qt::transparent);
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(palette.color(QPalette::Text), 1.3));
    painter.drawPath(waveformPath(wave, QRectF(QPointF(), size).adjusted(1, 2, -1, -2)));
    return picture;
}

AlgorithmView::AlgorithmView(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setToolTip(tr("Filled operators are heard (carriers); the others change their tone (modulators).\n"
                  "Click an operator to edit it."));
    setAlgorithm(0, 0);
}

void AlgorithmView::setAlgorithm(int algorithm, int feedback)
{
    algorithm_ = std::clamp(algorithm, 0, 7);
    feedback_ = feedback;
    QStringList parts;
    for (const auto &l : fm::algorithms()[static_cast<std::size_t>(algorithm_)].links)
        parts << tr("%1 modulates %2").arg(l.from).arg(l.to);
    setAccessibleName(tr("Algorithm %1").arg(algorithm_ + 1));
    setAccessibleDescription(parts.join(", "));
    update();
}

void AlgorithmView::setSelected(int op)
{
    selected_ = op;
    update();
}

QSize AlgorithmView::sizeHint() const
{
    return {260, 176};
}

QSize AlgorithmView::minimumSizeHint() const
{
    return {220, 150};
}

QRectF AlgorithmView::operatorRect(int op) const
{
    const auto &places = fm::algorithms()[static_cast<std::size_t>(algorithm_)].places;
    int columns = 0, rows = 0;
    for (const auto &p : places)
    {
        columns = std::max(columns, p[0]);
        rows = std::max(rows, p[1]);
    }
    // Below the operators: the output line.
    const double rowStep = std::min(46.0, (height() - 24.0) / (rows + 1));
    const double columnStep = 29; // half a column
    const auto &place = places[static_cast<std::size_t>(op - 1)];
    const double x = width() / 2.0 + (place[0] - columns / 2.0) * columnStep;
    const double bottom = (height() + (rows + 1) * rowStep) / 2 - 10;
    return {x - kOpWidth / 2, bottom - rowStep * place[1] - kOpHeight - (rowStep - kOpHeight) / 2, kOpWidth, kOpHeight};
}

void AlgorithmView::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (!isEnabled())
        painter.setOpacity(0.9); // the palette has dimmed colours already
    const auto &algorithm = fm::algorithms()[static_cast<std::size_t>(algorithm_)];
    const auto accent = palette().color(QPalette::Highlight);
    const auto text = palette().color(QPalette::WindowText);

    painter.setPen(QPen(text, 1.3));
    for (const auto &l : algorithm.links)
    {
        const auto from = operatorRect(l.from), to = operatorRect(l.to);
        // Several modulators of one operator arrive side by side.
        const double shift = std::clamp((from.center().x() - to.center().x()) / 4, -12.0, 12.0);
        drawArrow(painter, {from.center().x(), from.bottom()}, {to.center().x() + shift, to.top() - 1});
    }
    // Carriers go to the output.
    double left = width(), right = 0;
    const double output = operatorRect(algorithm.carriers.front()).bottom() + 12;
    for (const int op : algorithm.carriers)
    {
        const auto r = operatorRect(op);
        painter.drawLine(QPointF(r.center().x(), r.bottom()), QPointF(r.center().x(), output));
        left = std::min(left, r.center().x());
        right = std::max(right, r.center().x());
    }
    painter.drawLine(QPointF(left - 16, output), QPointF(right + 16, output));
    painter.drawText(QRectF(right + 20, output - 9, 40, 18), Qt::AlignLeft | Qt::AlignVCenter, tr("Out"));
    // Feedback of operator 4.
    const auto r4 = operatorRect(4);
    painter.setPen(QPen(feedback_ > 0 ? text : faded(text, 0.3), 1.3));
    const double loop = r4.right() + 9;
    painter.drawPolyline(QPolygonF({{r4.right(), r4.center().y() + 6},
                                    {loop, r4.center().y() + 6},
                                    {loop, r4.top() - 6},
                                    {r4.center().x() + 12, r4.top() - 6}}));
    drawArrow(painter, {r4.center().x() + 12, r4.top() - 6}, {r4.center().x() + 12, r4.top() - 1});
    painter.drawText(QRectF(loop + 4, r4.top() - 6, 20, 18), Qt::AlignLeft | Qt::AlignVCenter,
                     QString::number(feedback_));

    for (int op = 1; op <= 4; ++op)
    {
        const bool carrier = algorithm.isCarrier(op);
        const auto r = operatorRect(op);
        painter.setPen(QPen(op == selected_ ? text : accent, op == selected_ ? 2.5 : 1.3));
        painter.setBrush(carrier ? accent : palette().color(QPalette::Base));
        painter.drawRoundedRect(r, 5, 5);
        painter.setPen(palette().color(carrier ? QPalette::HighlightedText : QPalette::Text));
        painter.drawText(r, Qt::AlignCenter, tr("OP%1").arg(op));
    }
}

void AlgorithmView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        for (int op = 1; op <= 4; ++op)
            if (operatorRect(op).contains(event->position()))
                emit operatorClicked(op);
}

void AlgorithmView::mouseMoveEvent(QMouseEvent *event)
{
    bool over = false;
    for (int op = 1; op <= 4; ++op)
        over = over || operatorRect(op).contains(event->position());
    setCursor(over ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

// Widths as parts of the whole. Every segment keeps a minimum, so that no two points
// are in the same place.
namespace {
constexpr double kMinimum = 0.03, kAttack = 0.2, kDecay = 0.25, kHold = 0.22, kRelease = 0.21;
}

EnvelopeView::Points EnvelopeView::points(const FmOperator &op, const QRectF &area)
{
    const auto part = [](int value, int max) { return std::clamp(static_cast<double>(value) / max, 0.0, 1.0); };
    const double attack = kMinimum + kAttack * (1 - part(op.attack, 31));
    const double decay = attack + kMinimum + kDecay * (1 - part(op.decay1, 31));
    const double off = decay + kHold;
    const double end = off + kMinimum + kRelease * (1 - part(op.release - 1, 14));
    const double level = part(op.decay1Level, 15);
    const auto at = [&](double x, double y) {
        return QPointF(area.left() + x * area.width(), area.bottom() - y * area.height());
    };
    return {at(0, 0), at(attack, 1), at(decay, level), at(off, level * (1 - part(op.decay2, 31))), at(end, 0)};
}

EnvelopeView::EnvelopeView(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setAccessibleName(tr("Envelope"));
    setToolTip(tr("Drag the points to change the envelope. It shows the shape, not exact times;\n"
                  "with a rate of 0 the level does not change."));
}

void EnvelopeView::setOperator(const FmOperator &op)
{
    op_ = op;
    update();
}

QSize EnvelopeView::sizeHint() const
{
    return {380, 170};
}

QSize EnvelopeView::minimumSizeHint() const
{
    return {300, 110};
}

QRectF EnvelopeView::area() const
{
    return QRectF(rect()).adjusted(8, 9, -8, -9);
}

EnvelopeView::Points EnvelopeView::points() const
{
    return points(op_, area());
}

// The nearest of the points that can be dragged, or 0.
int EnvelopeView::pointAt(const QPointF &position) const
{
    const auto all = points();
    int found = 0;
    double nearest = 14;
    for (int i = 1; i < 5; ++i)
        if (const double d = QLineF(all[static_cast<std::size_t>(i)], position).length(); d < nearest)
        {
            nearest = d;
            found = i;
        }
    return found;
}

void EnvelopeView::paintEvent(QPaintEvent *)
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

    const auto a = area();
    painter.setPen(faded(text, 0.1));
    for (int i = 1; i < 4; ++i)
        painter.drawLine(QPointF(a.left(), a.top() + a.height() * i / 4),
                         QPointF(a.right(), a.top() + a.height() * i / 4));
    const auto all = points();
    painter.setPen(QPen(faded(text, 0.4), 1, Qt::DashLine));
    painter.drawLine(QPointF(all[3].x(), a.top()), QPointF(all[3].x(), a.bottom()));
    painter.setPen(faded(text, 0.7));
    painter.drawText(QRectF(all[3].x() + 5, a.top() - 4, 100, 18), Qt::AlignLeft | Qt::AlignVCenter, tr("Key off"));

    drawEnvelope(painter, all, accent, 2);
    for (int i = 1; i < 5; ++i)
    {
        painter.setPen(QPen(accent, 2));
        painter.setBrush(i == dragged_ ? accent : palette().color(QPalette::Base));
        painter.drawEllipse(all[static_cast<std::size_t>(i)], 5, 5);
    }
}

void EnvelopeView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    dragged_ = pointAt(event->position());
    if (dragged_ == 0)
        return;
    gesture_ = ParameterWidget::newGesture();
    grip_ = points()[static_cast<std::size_t>(dragged_)] - event->position();
    update();
}

void EnvelopeView::mouseMoveEvent(QMouseEvent *event)
{
    if (dragged_ == 0)
    {
        setCursor(pointAt(event->position()) ? Qt::SizeAllCursor : Qt::ArrowCursor);
        return;
    }
    const auto to = event->position() + grip_;
    const auto a = area();
    const auto before = points()[static_cast<std::size_t>(dragged_ - 1)];
    // The opposite of points(): a slow rate is a long way.
    const auto rate = [&](double width, int min, int max) {
        const double part = ((to.x() - before.x()) / a.width() - kMinimum) / width;
        return max - static_cast<int>(std::lround(std::clamp(part, 0.0, 1.0) * (max - min)));
    };
    const double level = std::clamp((a.bottom() - to.y()) / a.height(), 0.0, 1.0);
    switch (dragged_)
    {
    case 1:
        emit edited(Attack, rate(kAttack, 0, 31), gesture_);
        break;
    case 2: {
        const int decay = rate(kDecay, 0, 31); // before the first edit moves anything
        emit edited(Decay1, decay, gesture_);
        emit edited(Decay1Level, static_cast<int>(std::lround(level * 15)), gesture_);
        break;
    }
    case 3:
        if (op_.decay1Level > 0)
        {
            const double part = std::clamp(level * 15 / op_.decay1Level, 0.0, 1.0);
            emit edited(Decay2, static_cast<int>(std::lround((1 - part) * 31)), gesture_);
        }
        break;
    case 4:
        emit edited(Release, rate(kRelease, 1, 15), gesture_);
        break;
    }
}

void EnvelopeView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    dragged_ = 0;
    update();
}

OperatorCard::OperatorCard(int op, QWidget *parent) : QAbstractButton(parent), number_(op)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); // buttons do not shrink otherwise
    setCheckable(true);
    setFocusPolicy(Qt::TabFocus); // a click leaves the focus, and so the note keys, alone
    setCursor(Qt::PointingHandCursor);
    setText(tr("Operator %1").arg(op));
}

void OperatorCard::setOperator(const FmOperator &op)
{
    op_ = op;
    setAccessibleDescription(
        tr("%1, frequency %2, level %3").arg(op.carrier ? tr("Carrier") : tr("Modulator"), op.frequency).arg(op.level));
    update();
}

QSize OperatorCard::sizeHint() const
{
    return {200, 76};
}

QSize OperatorCard::minimumSizeHint() const
{
    return {150, 76};
}

void OperatorCard::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (!isEnabled())
        painter.setOpacity(0.9); // the palette has dimmed colours already
    const auto accent = palette().color(QPalette::Highlight);
    const auto text = palette().color(QPalette::Text);
    painter.setPen(QPen(isChecked() ? accent : faded(text, 0.25), isChecked() ? 2 : 1));
    painter.setBrush(palette().color(QPalette::Base));
    painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 5, 5);
    if (hasFocus())
    {
        painter.setPen(QPen(text, 1, Qt::DotLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(rect()).adjusted(4, 4, -4, -4), 3, 3);
    }

    const QRectF inner = QRectF(rect()).adjusted(10, 7, -10, -8);
    const double line = fontMetrics().height();
    auto bold = font();
    bold.setWeight(QFont::DemiBold);
    painter.setFont(bold);
    painter.setPen(text);
    painter.drawText(QRectF(inner.left(), inner.top(), 40, line), Qt::AlignLeft, tr("OP%1").arg(number_));
    painter.setFont(font());
    painter.setPen(faded(text, 0.7));
    painter.drawText(QRectF(inner.left(), inner.top(), inner.width(), line), Qt::AlignRight,
                     op_.carrier ? tr("Carrier") : tr("Modulator"));
    painter.setPen(text);
    painter.drawText(QRectF(inner.left(), inner.top() + line + 5, 70, line), Qt::AlignLeft, op_.frequency);
    painter.drawText(QRectF(inner.left(), inner.top() + 2 * line + 7, 70, line), Qt::AlignLeft,
                     tr("Level %1").arg(op_.level));

    const double top = inner.top() + line + 9, height = inner.bottom() - top;
    const double rest = inner.width() - 74;
    painter.setPen(QPen(text, 1.3));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(waveformPath(op_.waveform, {inner.left() + 74, top, rest * 0.35, height}));
    drawEnvelope(painter, EnvelopeView::points(op_, {inner.left() + 74 + rest * 0.45, top, rest * 0.55, height}),
                 accent, 1.3);
}
