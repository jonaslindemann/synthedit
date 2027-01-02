#include "parameter_widget.hpp"

#include <QEvent>
#include <QHBoxLayout>
#include <QSignalBlocker>

#include "core/midi_session.hpp"
#include "knob.hpp"

// Shows the names that some values have, and units.
class NumberBox : public QSpinBox {
public:
    explicit NumberBox(const synth::ParameterDef &def) : def_(def), scale_(def.scale.get())
    {}
    void setScale(const synth::Scale *scale)
    {
        if (scale == scale_)
            return;
        scale_ = scale;
        setSuffix({}); // writes the text again
    }

protected:
    QString textFromValue(int shown) const override
    {
        return QString::fromStdString(def_.display(shown - def_.displayOffset, scale_));
    }
    int valueFromText(const QString &text) const override
    {
        try
        {
            return synth::parseDisplayValue(def_, text.trimmed().toStdString(), scale_) + def_.displayOffset;
        } catch (const std::invalid_argument &)
        {
            return value();
        }
    }
    QValidator::State validate(QString &text, int &position) const override
    {
        if (def_.names.empty() && !scale_)
            return QSpinBox::validate(text, position);
        try
        {
            synth::parseDisplayValue(def_, text.trimmed().toStdString(), scale_);
            return QValidator::Acceptable;
        } catch (const std::invalid_argument &)
        {
            return QValidator::Intermediate; // perhaps the beginning of a name
        }
    }

private:
    synth::ParameterDef def_;
    const synth::Scale *scale_;
};

namespace {

// Of the longest text that is not just a number.
int textWidth(const synth::ParameterDef &def, const QFontMetrics &metrics)
{
    int width = 0;
    const auto add = [&](const std::string &text) {
        width = std::max(width, metrics.horizontalAdvance(QString::fromStdString(text)));
    };
    for (const auto &[raw, text] : def.names)
        add(text);
    const auto addLast = [&](const synth::Scale &s) { add(s.text(static_cast<int>(s.values.size()) - 1)); };
    if (def.scale)
        addLast(*def.scale);
    for (const auto &[value, scale] : def.scales)
        addLast(*scale);
    return width;
}

} // namespace

int ParameterWidget::newGesture()
{
    static int gestures = 0;
    return ++gestures;
}

ParameterWidget::ParameterWidget(const synth::ParameterDef &def, Style style, QWidget *parent)
    : QWidget(parent), def_(def), displayOffset_(def.displayOffset)
{
    setObjectName(QString::fromStdString(def.id));
    const bool above = style == Style::KnobAboveNumber, knob = above || style == Style::KnobAndNumber;
    auto *layout = new QBoxLayout(above ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, this);
    layout->setContentsMargins(0, 0, 0, 0);
    const auto name = QString::fromStdString(def.group + " " + def.name);

    if (!def.labels.empty())
    {
        combo_ = new QComboBox;
        for (const auto &label : def.labels)
            combo_->addItem(QString::fromStdString(label));
        connect(combo_, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i >= 0)
                emit edited(def_.valueOfLabel(static_cast<std::size_t>(i)), 0);
        });
        layout->addWidget(combo_);
    }
    else
    {
        if (style != Style::Number)
        {
            if (knob)
                slider_ = new Knob(def.min, def.max, -displayOffset_); // what is shown as 0
            else
            {
                slider_ = new QSlider(Qt::Horizontal);
                slider_->setRange(def.min, def.max);
                slider_->setMinimumWidth(70);
            }
            connect(slider_, &QAbstractSlider::sliderPressed, this, [this] { gesture_ = newGesture(); });
            connect(slider_, &QAbstractSlider::sliderReleased, this, [this] { gesture_ = 0; });
            connect(slider_, &QAbstractSlider::valueChanged, this, [this](int raw) { emit edited(raw, gesture_); });
            layout->addWidget(slider_, knob ? 0 : 1, knob ? Qt::AlignCenter : Qt::Alignment());
        }
        spin_ = new NumberBox(def);
        spin_->setRange(def.min + displayOffset_, def.max + displayOffset_);
        if (knob)
        {
            layout->setSpacing(above ? 2 : 6);
            spin_->setButtonSymbols(QAbstractSpinBox::NoButtons);
            spin_->setAlignment(Qt::AlignCenter);
            spin_->setFixedWidth(std::max(40, textWidth(def, spin_->fontMetrics()) + 14));
        }
        else if (style == Style::Number)
            spin_->setMinimumWidth(62); // less than Qt asks for, enough for three characters
        else
        {
            // Same width for every range, so that the sliders line up.
            QSpinBox widest;
            widest.setRange(-99, 99);
            int width = widest.sizeHint().width();
            const int frame = width - widest.fontMetrics().horizontalAdvance("-99");
            spin_->setMinimumWidth(std::max(width, frame + textWidth(def, widest.fontMetrics())));
        }
        spin_->setKeyboardTracking(false); // typing 80 must not send 8 first
        connect(spin_, &QSpinBox::valueChanged, this, [this](int shown) { emit edited(shown - displayOffset_, 0); });
        layout->addWidget(spin_, 0, above ? Qt::AlignHCenter : Qt::Alignment());
        if (style == Style::KnobAndNumber)
            layout->addStretch(1);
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
        const auto i = def_.labelOf(raw);
        combo_->setCurrentIndex(i ? static_cast<int>(*i) : -1);
        return;
    }
    const QSignalBlocker blockSlider(slider_), blockSpin(spin_); // no slider: does nothing
    if (slider_)
        slider_->setValue(raw);
    spin_->setValue(raw + displayOffset_);
}

void ParameterWidget::setScale(const synth::Scale *scale)
{
    if (spin_)
        spin_->setScale(scale);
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
