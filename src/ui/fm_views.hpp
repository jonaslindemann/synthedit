// fm_views.hpp - drawings for 4-operator FM: algorithm, envelope and operator overview.
#pragma once

#include <QAbstractButton>
#include <QPointF>
#include <QWidget>

#include <array>

// Raw values of one operator.
struct FmOperator {
    int attack = 31, decay1 = 31, decay1Level = 15, decay2 = 0, release = 15;
    int level = 0;
    int waveform = 0;
    QString frequency;
    bool carrier = false;
};

QPixmap waveformPicture(int wave, const QSize &size, const QPalette &palette);

// How the operators are connected. A click on one selects it.
class AlgorithmView : public QWidget {
    Q_OBJECT
public:
    explicit AlgorithmView(QWidget *parent = nullptr);
    void setAlgorithm(int algorithm, int feedback); // raw
    void setSelected(int op);                       // 1-4
    QRectF operatorRect(int op) const;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void operatorClicked(int op);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;

private:
    int algorithm_ = 0, feedback_ = 0, selected_ = 1;
};

// The envelope's shape, with points to drag. Not to scale in time.
class EnvelopeView : public QWidget {
    Q_OBJECT
public:
    enum Parameter {
        Attack,
        Decay1,
        Decay1Level,
        Decay2,
        Release
    };
    // Start, peak, end of decay 1, key off, end.
    using Points = std::array<QPointF, 5>;
    static Points points(const FmOperator &op, const QRectF &area);

    explicit EnvelopeView(QWidget *parent = nullptr);
    void setOperator(const FmOperator &op);
    Points points() const;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void edited(EnvelopeView::Parameter parameter, int raw, int gesture); // gesture: see PatchEditor

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    FmOperator op_;
    int dragged_ = 0; // index into points(), 0 if none
    int gesture_ = 0;
    QPointF grip_; // from the mouse to the point

    QRectF area() const;
    int pointAt(const QPointF &position) const;
};

// Overview of one operator, to select it with.
class OperatorCard : public QAbstractButton {
    Q_OBJECT
public:
    explicit OperatorCard(int op, QWidget *parent = nullptr);
    void setOperator(const FmOperator &op);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    int number_;
    FmOperator op_;
};
