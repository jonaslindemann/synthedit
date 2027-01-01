#include "fm_page.hpp"

#include <QEvent>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QVBoxLayout>

#include "devices/yamaha4op_fm.hpp"

using namespace synth;

namespace {

std::string operatorId(int op)
{
    return "op" + std::to_string(op) + ".";
}

using Style = ParameterWidget::Style;

constexpr int kGap = 6; // between the boxes, in both directions

// Label and control in a grid with two such pairs side by side.
void place(QGridLayout *grid, int row, int column, const QString &name, QWidget *control, int span = 1)
{
    grid->addWidget(new QLabel(name), row, column * 2);
    grid->addWidget(control, row, column * 2 + 1, 1, span);
}

// A name above its knob.
void placeKnob(QGridLayout *grid, int row, int column, const QString &name, QWidget *control)
{
    grid->addWidget(new QLabel(name), row, column, Qt::AlignHCenter);
    grid->addWidget(control, row + 1, column);
}

QGridLayout *pairs(QWidget *parent)
{
    auto *grid = new QGridLayout(parent);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(4);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(3, 1);
    return grid;
}

} // namespace

FmPage::FmPage(const DeviceDescription &device, QWidget *parent)
    : QWidget(parent), device_(device), values_(device.parameters.size())
{
    for (std::size_t i = 0; i < device.parameters.size(); ++i)
    {
        indices_[device.parameters[i].id] = i;
        values_[i] = device.parameters[i].min;
    }
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 12, 6, 2);
    layout->setSpacing(kGap);
    layout->addWidget(buildVoice());
    auto *right = new QVBoxLayout;
    right->setSpacing(kGap);
    layout->addLayout(right, 1);

    details_ = new QStackedWidget;
    details_->setObjectName("operators");
    right->addWidget(details_, 1);
    auto *cards = new QHBoxLayout;
    cards->setSpacing(kGap);
    right->addLayout(cards);
    cards_ = new QButtonGroup(this);
    for (int op = 1; op <= 4; ++op)
    {
        details_->addWidget(buildOperator(op));
        auto *card = new OperatorCard(op);
        card->setObjectName(QString("card%1").arg(op));
        operators_[static_cast<std::size_t>(op - 1)].card = card;
        cards_->addButton(card, op);
        cards->addWidget(card);
    }
    connect(cards_, &QButtonGroup::idClicked, this, &FmPage::select);
    connect(algorithm_, &AlgorithmView::operatorClicked, this, &FmPage::select);
    drawWaveforms();
    updateAlgorithm();
    select(1);
}

ParameterWidget *FmPage::control(const std::string &id, ParameterWidget::Style style)
{
    const auto index = indices_.at(id);
    auto *widget = new ParameterWidget(device_.parameters[index], style);
    widgets_[index] = widget;
    return widget;
}

int FmPage::value(const std::string &id) const
{
    return values_[indices_.at(id)];
}

QWidget *FmPage::buildVoice()
{
    auto *side = new QWidget;
    side->setFixedWidth(309);
    auto *layout = new QVBoxLayout(side);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kGap);

    auto *algorithm = new QGroupBox(tr("Algorithm"));
    auto *grid = pairs(algorithm);
    place(grid, 0, 0, tr("Number"), control("algorithm"));
    place(grid, 0, 1, tr("Feedback"), control("feedback", Style::KnobAndNumber));
    algorithm_ = new AlgorithmView;
    algorithm_->setObjectName("algorithmView");
    grid->addWidget(algorithm_, 1, 0, 1, 4);
    grid->setRowStretch(1, 1);
    layout->addWidget(algorithm, 1);

    auto *voice = new QGroupBox(tr("Voice"));
    grid = pairs(voice);
    place(grid, 0, 0, tr("Transpose"), control("transpose"));
    place(grid, 0, 1, tr("Reverb"), control("reverb"));
    place(grid, 1, 0, tr("Poly/Mono"), control("monoMode"), 3);
    layout->addWidget(voice);

    auto *lfo = new QGroupBox(tr("LFO"));
    grid = pairs(lfo);
    place(grid, 0, 0, tr("Wave"), control("lfo.wave"));
    place(grid, 0, 1, tr("Key sync"), control("lfo.sync"));
    auto *knobs = new QGridLayout;
    knobs->setVerticalSpacing(2);
    int column = 0;
    for (const auto &[id, name] :
         {std::pair{"lfo.speed", tr("Speed")}, std::pair{"lfo.delay", tr("Delay")},
          std::pair{"lfo.pitchDepth", tr("Pitch depth")}, std::pair{"lfo.ampDepth", tr("Amp depth")}})
    {
        placeKnob(knobs, 0, column, name, control(id, Style::KnobAboveNumber));
        knobs->setColumnStretch(column++, 1);
    }
    grid->addLayout(knobs, 1, 0, 1, 4);
    place(grid, 2, 0, tr("Pitch sens."), control("lfo.pitchSens"));
    place(grid, 2, 1, tr("Amp sens."), control("lfo.ampSens"));
    layout->addWidget(lfo);
    return side;
}

QWidget *FmPage::buildOperator(int op)
{
    const auto id = operatorId(op);
    auto &views = operators_[static_cast<std::size_t>(op - 1)];
    auto *content = new QWidget;
    auto *layout = new QHBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kGap);

    auto *envelope = new QGroupBox(tr("Envelope"));
    auto *grid = new QGridLayout(envelope);
    grid->setVerticalSpacing(4);
    views.envelope = new EnvelopeView;
    views.envelope->setObjectName(QString("envelope%1").arg(op));
    grid->addWidget(views.envelope, 0, 0, 1, 5);
    grid->setRowStretch(0, 1);
    // In the order of EnvelopeView::Parameter.
    const std::array<std::pair<std::string, QString>, 5> stages{{{id + "attack", tr("Attack")},
                                                                 {id + "decay1", tr("Decay 1")},
                                                                 {id + "decay1Level", tr("D1 level")},
                                                                 {id + "decay2", tr("Decay 2")},
                                                                 {id + "release", tr("Release")}}};
    std::array<int, 5> indices{};
    for (std::size_t i = 0; i < stages.size(); ++i)
    {
        const int column = static_cast<int>(i);
        placeKnob(grid, 1, column, stages[i].second, control(stages[i].first, Style::KnobAboveNumber));
        grid->setColumnStretch(column, 1);
        indices[i] = static_cast<int>(indices_.at(stages[i].first));
    }
    connect(views.envelope, &EnvelopeView::edited, this,
            [this, indices](EnvelopeView::Parameter parameter, int raw, int gesture) {
                emit edited(indices[static_cast<std::size_t>(parameter)], raw, gesture);
            });
    auto *more = new QHBoxLayout;
    more->setSpacing(8);
    more->addWidget(new QLabel(tr("Rate scaling")));
    more->addWidget(control(id + "rateScaling"));
    more->addStretch(1);
    if (indices_.contains(id + "egShift")) // operator 1 has none
    {
        more->addWidget(new QLabel(tr("EG shift")));
        more->addWidget(control(id + "egShift"));
    }
    grid->addLayout(more, 3, 0, 1, 5);
    layout->addWidget(envelope, 3);

    auto *column = new QVBoxLayout;
    column->setSpacing(kGap);
    layout->addLayout(column, 2);
    views.frequency = new QGroupBox;
    views.frequency->setObjectName(QString("frequency%1").arg(op));
    grid = pairs(views.frequency);
    auto *waveform = control(id + "waveform");
    if (auto *list = waveform->findChild<QComboBox *>())
    {
        waveforms_.push_back(list);
        list->setIconSize({24, 16});
        list->setMinimumWidth(92);
    }
    place(grid, 0, 0, tr("Wave"), waveform);
    place(grid, 0, 1, tr("Mode"), control(id + "fixed"));
    place(grid, 1, 0, tr("Coarse"), control(id + "ratio", Style::KnobAndNumber));
    place(grid, 1, 1, tr("Fine"), control(id + "fine", Style::KnobAndNumber));
    place(grid, 2, 0, tr("Detune"), control(id + "detune"));
    place(grid, 2, 1, tr("Range"), control(id + "fixedRange"));
    column->addWidget(views.frequency);

    auto *level = new QGroupBox(tr("Level"));
    grid = pairs(level);
    place(grid, 0, 0, tr("Output"), control(id + "level", Style::SliderAndNumber), 3);
    place(grid, 1, 0, tr("Scaling"), control(id + "levelScaling"));
    place(grid, 1, 1, tr("Velocity"), control(id + "velocity"));
    place(grid, 2, 0, tr("Amp mod"), control(id + "ampMod"));
    place(grid, 2, 1, tr("EG bias"), control(id + "egBiasSens"));
    column->addWidget(level);
    column->addStretch(1);
    return content;
}

void FmPage::showValue(std::size_t index, int raw)
{
    values_.at(index) = raw;
    const auto &id = device_.parameters[index].id;
    if (id == "algorithm" || id == "feedback")
        updateAlgorithm();
    else if (id.starts_with("op") && id.size() > 3 && id[3] == '.')
        updateOperator(id[2] - '0');
}

void FmPage::select(int op)
{
    details_->setCurrentIndex(op - 1);
    cards_->button(op)->setChecked(true);
    algorithm_->setSelected(op);
    emit selected(op);
}

void FmPage::drawWaveforms()
{
    for (auto *list : waveforms_)
        for (int i = 0; i < list->count(); ++i)
            list->setItemIcon(i, waveformPicture(i, list->iconSize(), QGuiApplication::palette()));
}

void FmPage::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::PaletteChange)
        drawWaveforms();
    QWidget::changeEvent(event);
}

void FmPage::updateAlgorithm()
{
    algorithm_->setAlgorithm(value("algorithm"), value("feedback"));
    for (int op = 1; op <= 4; ++op)
        updateOperator(op);
}

void FmPage::updateOperator(int op)
{
    const auto id = operatorId(op);
    const auto get = [&](const char *name) { return value(id + name); };
    const auto &algorithm = fm::algorithms()[static_cast<std::size_t>(std::clamp(value("algorithm"), 0, 7))];
    const bool fixed = get("fixed") != 0;
    FmOperator o;
    o.attack = get("attack");
    o.decay1 = get("decay1");
    o.decay1Level = get("decay1Level");
    o.decay2 = get("decay2");
    o.release = get("release");
    o.level = get("level");
    o.waveform = get("waveform");
    o.frequency = fixed ? tr("%1 Hz").arg(fm::fixedFrequency(get("ratio"), get("fine"), get("fixedRange")))
                        : tr("x %1").arg(fm::ratio(get("ratio"), get("fine")), 0, 'f', 2);
    o.carrier = algorithm.isCarrier(op);

    const auto &views = operators_[static_cast<std::size_t>(op - 1)];
    views.envelope->setOperator(o);
    views.card->setOperator(o);
    views.frequency->setTitle(fixed ? tr("Frequency: %1").arg(o.frequency) : tr("Frequency: note %1").arg(o.frequency));
    widgets_.at(indices_.at(id + "fixedRange"))->setEnabled(fixed); // has no effect otherwise
}
