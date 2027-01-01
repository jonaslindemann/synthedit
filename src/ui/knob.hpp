// knob.hpp - a turning knob that looks the same in both themes.
#pragma once

#include <QDial>
#include <QTimer>

// Dragged up or right to turn it up, with Shift in finer steps. sliderPressed and sliderReleased
// enclose one turn, also with the mouse wheel.
class Knob : public QDial {
    Q_OBJECT
public:
    // center: where the coloured arc starts, for values to both sides of it.
    Knob(int minimum, int maximum, int center, QWidget *parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    int center_;
    QPointF last_;        // where the mouse was
    double position_ = 0; // while dragging: the value with its fraction
    int wheel_ = 0;       // less than a step so far
    QTimer wheelEnd_;
};
