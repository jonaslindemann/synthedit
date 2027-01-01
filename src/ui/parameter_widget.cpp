#include "parameter_widget.hpp"

#include <QEvent>
#include <QHBoxLayout>
#include <QSignalBlocker>

int ParameterWidget::newGesture()
{
    static int gestures = 0;
    return ++gestures;
}

ParameterWidget::ParameterWidget(const synth::ParameterDef &def, Style style, QWidget *parent)
    : QWidget(parent), min_(def.min), displayOffset_(def.displayOffset)
{
    setObjectName(QString::fromStdString(def.id));
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    const auto name = QString::fromStdString(def.group + " " + def.name);

    if (!def.labels.empty())
    {
        combo_ = new QComboBox;
        for (const auto &label : def.labels)
            combo_->addItem(QString::fromStdString(label));
        connect(combo_, &QComboBox::currentIndexChanged, this, [this](int i) { emit edited(min_ + i, 0); });
        layout->addWidget(combo_);
    }
    else
    {
        if (style == Style::SliderAndNumber)
        {
            slider_ = new QSlider(Qt::Horizontal);
            slider_->setRange(def.min, def.max);
            slider_->setMinimumWidth(70);
            connect(slider_, &QSlider::sliderPressed, this, [this] { gesture_ = newGesture(); });
            connect(slider_, &QSlider::sliderReleased, this, [this] { gesture_ = 0; });
            connect(slider_, &QSlider::valueChanged, this, [this](int raw) { emit edited(raw, gesture_); });
            layout->addWidget(slider_, 1);
        }
        spin_ = new QSpinBox;
        spin_->setRange(def.min + displayOffset_, def.max + displayOffset_);
        if (style == Style::Number)
            spin_->setMinimumWidth(62); // less than Qt asks for, enough for three characters
        else
        {
            // Same width for every range, so that the sliders line up.
            QSpinBox widest;
            widest.setRange(-99, 99);
            spin_->setMinimumWidth(widest.sizeHint().width());
        }
        spin_->setKeyboardTracking(false); // typing 80 must not send 8 first
        connect(spin_, &QSpinBox::valueChanged, this, [this](int shown) { emit edited(shown - displayOffset_, 0); });
        layout->addWidget(spin_);
    }
    for (QWidget *w : {static_cast<QWidget *>(combo_), static_cast<QWidget *>(slider_), static_cast<QWidget *>(spin_)})
        if (w)
        {
            w->setAccessibleName(name);
            w->setFocusPolicy(Qt::StrongFocus);
            w->installEventFilter(this);
        }
}

void ParameterWidget::setValue(int raw)
{
    if (combo_)
    {
        const QSignalBlocker block(combo_);
        combo_->setCurrentIndex(raw - min_ < combo_->count() ? raw - min_ : -1);
        return;
    }
    const QSignalBlocker blockSlider(slider_), blockSpin(spin_); // no slider: does nothing
    if (slider_)
        slider_->setValue(raw);
    spin_->setValue(raw + displayOffset_);
}

bool ParameterWidget::eventFilter(QObject *object, QEvent *event)
{
    if (event->type() == QEvent::Wheel && !static_cast<QWidget *>(object)->hasFocus())
    {
        event->ignore();
        return true;
    }
    return QWidget::eventFilter(object, event);
}
