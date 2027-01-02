// stage_envelope_view.hpp - E-mu's envelopes of six stages, each with a rate and a level.
#pragma once

#include <QPointF>
#include <QWidget>

#include <array>

// In the order in which they are played. The key is held at the level of Decay2.
struct StageEnvelope {
    enum Stage {
        Attack1,
        Attack2,
        Decay1,
        Decay2,
        Release1,
        Release2
    };
    static constexpr int kStages = 6, kMaxRate = 127, kMaxLevel = 100;
    std::array<int, kStages> rates{}, levels{}; // higher rates are slower
    bool bipolar = false;                       // levels from -100, otherwise from 0
    bool factory = false;                       // the instrument's own is used instead

    // Start, one per stage and the release of the key, which comes after Decay2.
    using Points = std::array<QPointF, kStages + 2>;
    Points points(const QRectF &area) const;
    double zero(const QRectF &area) const; // where level 0 is
};

// Shape in the colour of the accent, for small pictures too.
void drawStageEnvelope(QPainter &painter, const StageEnvelope &envelope, const QRectF &area, const QColor &color,
                       double width);

// The envelope's shape, with points to drag: sideways for the rate, up and down for the level. Not
// to scale in time.
class StageEnvelopeView : public QWidget {
    Q_OBJECT
public:
    explicit StageEnvelopeView(QWidget *parent = nullptr);
    void setEnvelope(const StageEnvelope &envelope);
    QPointF point(StageEnvelope::Stage stage) const;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void rateEdited(int stage, int raw, int gesture); // gesture: see PatchEditor
    void levelEdited(int stage, int raw, int gesture);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    StageEnvelope envelope_;
    int dragged_ = -1; // a stage
    int gesture_ = 0;
    QPointF grip_; // from the mouse to the point

    QRectF area() const;
    int stageAt(const QPointF &position) const;
};
