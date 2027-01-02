#include "layer_page.hpp"

#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPainter>
#include <QVBoxLayout>

using namespace synth;

namespace {

using Style = ParameterWidget::Style;

constexpr int kGap = 6; // between the boxes, in both directions

constexpr std::array kEnvelopeIds{"volumeEnv.", "filterEnv.", "auxEnv."};
// In the order of StageEnvelope::Stage.
constexpr std::array kStageIds{"attack1", "attack2", "decay1", "decay2", "release1", "release2"};

std::string layerId(int layer)
{
    return "layer" + std::to_string(layer) + ".";
}

QColor faded(QColor color, double alpha)
{
    color.setAlphaF(static_cast<float>(alpha));
    return color;
}

// Label and control in a grid with two such pairs side by side.
void place(QGridLayout *grid, int row, int column, const QString &name, QWidget *control, int span = 1)
{
    grid->addWidget(new QLabel(name), row, column * 2);
    grid->addWidget(control, row, column * 2 + 1, 1, span);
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

// A list that may be narrower than its longest entry.
ParameterWidget *narrow(ParameterWidget *widget, int characters)
{
    if (auto *list = widget->findChild<QComboBox *>())
    {
        list->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        list->setMinimumContentsLength(characters);
        list->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    return widget;
}

} // namespace

LayerCard::LayerCard(int layer, QWidget *parent) : QAbstractButton(parent), number_(layer)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCheckable(true);
    setFocusPolicy(Qt::TabFocus); // a click leaves the focus, and so the note keys, alone
    setCursor(Qt::PointingHandCursor);
    setText(tr("Layer %1").arg(layer));
}

void LayerCard::setContent(const Content &content)
{
    content_ = content;
    setAccessibleDescription(content.used
                                 ? tr("%1, %2, filter %3").arg(content.instrument, content.volume, content.filter)
                                 : tr("Not used"));
    update();
}

QSize LayerCard::sizeHint() const
{
    return {200, 76};
}

QSize LayerCard::minimumSizeHint() const
{
    return {150, 76};
}

void LayerCard::paintEvent(QPaintEvent *)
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
    painter.drawText(QRectF(inner.left(), inner.top(), inner.width(), line), Qt::AlignLeft, this->text());
    painter.setFont(font());
    painter.setPen(faded(text, 0.7));
    painter.drawText(QRectF(inner.left(), inner.top(), inner.width(), line), Qt::AlignRight,
                     content_.used ? content_.instrument : tr("Not used"));
    if (!content_.used)
        return;
    const double half = inner.width() * 0.55;
    painter.setPen(text);
    painter.drawText(QRectF(inner.left(), inner.top() + line + 5, half, line), Qt::AlignLeft, content_.volume);
    painter.drawText(QRectF(inner.left(), inner.top() + 2 * line + 7, half, line), Qt::AlignLeft,
                     fontMetrics().elidedText(content_.filter, Qt::ElideRight, static_cast<int>(half)));
    const double top = inner.top() + line + 9;
    if (!content_.envelope.factory)
        drawStageEnvelope(painter, content_.envelope,
                          {inner.left() + half + 8, top, inner.width() - half - 8, inner.bottom() - top}, accent, 1.3);
}

LayerPage::LayerPage(const DeviceDescription &device, QWidget *parent) : EditorPage(device, parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 4, 6, 2);
    layout->setSpacing(kGap);
    sections_ = new QTabBar;
    sections_->setObjectName("layerSections");
    for (const auto &name : {tr("Sound"), tr("Ranges and voices"), tr("Patchcords")})
        sections_->addTab(name);
    layout->addWidget(sections_);
    layers_ = new QStackedWidget;
    layers_->setObjectName("layers");
    layout->addWidget(layers_, 1);
    auto *cards = new QHBoxLayout;
    cards->setSpacing(kGap);
    layout->addLayout(cards);
    cards_ = new QButtonGroup(this);
    for (int layer = 1; layer <= kLayers; ++layer)
    {
        const auto i = static_cast<std::size_t>(layer - 1);
        auto *pages = pages_[i] = new QStackedWidget;
        pages->addWidget(buildSound(layer));
        pages->addWidget(buildRanges(layer));
        pages->addWidget(buildCords(layer));
        layers_->addWidget(pages);
        auto *card = parts_[i].card = new LayerCard(layer);
        card->setObjectName(QString("layerCard%1").arg(layer));
        cards_->addButton(card, layer);
        cards->addWidget(card);
    }
    connect(cards_, &QButtonGroup::idClicked, this, &LayerPage::select);
    connect(sections_, &QTabBar::currentChanged, this, [this](int section) {
        for (auto *pages : pages_)
            pages->setCurrentIndex(section);
    });
    for (int layer = 1; layer <= kLayers; ++layer)
        for (int e = 0; e < kEnvelopes; ++e)
            updateEnvelope(layer, e);
    showInstruments({}, false);
    select(1);
}

void LayerPage::select(int layer)
{
    layers_->setCurrentIndex(layer - 1);
    cards_->button(layer)->setChecked(true);
    emit selected(layer);
}

void LayerPage::stepInstrument(int step)
{
    const int layer = layers_->currentIndex() + 1;
    const auto id = layerId(layer) + "instrument";
    const auto *bank = instrumentsOf(layer);
    const int last = bank ? bank->size - 1 : parameter(id).max;
    if (const int next = std::clamp(value(id) + step, 0, std::max(last, 0)); next != value(id))
        emit edited(index(id), next, 0);
}

QString LayerPage::instrumentText() const
{
    const int layer = layers_->currentIndex() + 1;
    const auto name = instrumentName(layer);
    return name.isEmpty() ? tr("No. %1").arg(value(layerId(layer) + "instrument")) : name;
}

QWidget *LayerPage::buildSound(int layer)
{
    const auto id = layerId(layer);
    auto *content = new QWidget;
    auto *layout = new QHBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kGap);

    const auto knobs = [this](QGridLayout *grid, int row, const std::vector<std::pair<std::string, QString>> &list) {
        auto *inner = new QGridLayout;
        inner->setVerticalSpacing(2);
        for (std::size_t i = 0; i < list.size(); ++i)
        {
            const int column = static_cast<int>(i);
            inner->addWidget(new QLabel(list[i].second), 0, column, Qt::AlignHCenter);
            inner->addWidget(control(list[i].first, Style::KnobAboveNumber), 1, column);
            inner->setColumnStretch(column, 1);
        }
        grid->addLayout(inner, row, 0, 1, 4);
    };

    auto *left = new QVBoxLayout;
    left->setSpacing(kGap);
    auto *sound = new QGroupBox(tr("Instrument"));
    auto *grid = pairs(sound);
    auto *picker = parts_[static_cast<std::size_t>(layer - 1)].instrument = new NamePicker;
    picker->setObjectName(QString::fromStdString(id + "instrumentName"));
    picker->setAccessibleName(tr("Instrument"));
    connect(picker, &NamePicker::picked, this,
            [this, i = index(id + "instrument")](int number) { emit edited(i, number, 0); });
    connect(picker, &NamePicker::emptyClicked, this, &LayerPage::instrumentNamesWanted);
    grid->addWidget(picker, 0, 0, 1, 4);
    place(grid, 1, 0, tr("Number"), control(id + "instrument"));
    place(grid, 1, 1, tr("ROM"), control(id + "instrumentRom"));
    knobs(grid, 2,
          {{id + "volume", tr("Volume")},
           {id + "pan", tr("Pan")},
           {id + "coarse", tr("Coarse")},
           {id + "fine", tr("Fine")}});
    place(grid, 3, 0, tr("Transpose"), control(id + "transpose"));
    place(grid, 3, 1, tr("Output"), control(id + "output"));
    place(grid, 4, 0, tr("Chorus"), control(id + "chorus"));
    place(grid, 4, 1, tr("Width"), control(id + "chorusWidth"));
    left->addWidget(sound);
    auto *filter = new QGroupBox(tr("Filter"));
    grid = pairs(filter);
    place(grid, 0, 0, tr("Type"), narrow(control(id + "filter.type"), 14), 3);
    knobs(grid, 1, {{id + "filter.frequency", tr("Frequency")}, {id + "filter.resonance", tr("Resonance")}});
    left->addWidget(filter);
    left->addStretch(1);
    layout->addLayout(left, 3);

    layout->addWidget(buildEnvelopes(layer), 5);

    auto *right = new QVBoxLayout;
    right->setSpacing(kGap);
    right->addWidget(buildLfo(id + "lfo1.", tr("LFO 1")));
    right->addWidget(buildLfo(id + "lfo2.", tr("LFO 2")));
    right->addStretch(1);
    layout->addLayout(right, 2);
    return content;
}

QGroupBox *LayerPage::buildLfo(const std::string &id, const QString &title)
{
    auto *box = new QGroupBox(title);
    auto *grid = new QGridLayout(box);
    grid->setVerticalSpacing(4);
    grid->addWidget(new QLabel(tr("Shape")), 0, 0);
    grid->addWidget(narrow(control(id + "shape"), 8), 0, 1, 1, 2);
    grid->addWidget(new QLabel(tr("Sync")), 1, 0);
    grid->addWidget(narrow(control(id + "sync"), 8), 1, 1, 1, 2);
    int column = 0;
    for (const auto &[name, text] :
         {std::pair{"rate", tr("Rate")}, std::pair{"delay", tr("Delay")}, std::pair{"variation", tr("Variation")}})
    {
        grid->addWidget(new QLabel(text), 2, column, Qt::AlignHCenter);
        grid->addWidget(control(id + name, Style::KnobAboveNumber), 3, column);
        grid->setColumnStretch(column++, 1);
    }
    return box;
}

QGroupBox *LayerPage::buildEnvelopes(int layer)
{
    auto &part = parts_[static_cast<std::size_t>(layer - 1)];
    auto *box = new QGroupBox(tr("Envelopes"));
    auto *layout = new QVBoxLayout(box);
    layout->setSpacing(4);
    auto *tabs = part.envelopeTabs = new QTabBar;
    tabs->setObjectName(QString("envelopes%1").arg(layer));
    for (const auto &name : {tr("Volume"), tr("Filter"), tr("Auxiliary")})
        tabs->addTab(name);
    layout->addWidget(tabs);
    auto *pages = new QStackedWidget;
    for (int e = 0; e < kEnvelopes; ++e)
        pages->addWidget(buildEnvelope(layer, e));
    layout->addWidget(pages, 1);
    connect(tabs, &QTabBar::currentChanged, pages, &QStackedWidget::setCurrentIndex);
    connect(tabs, &QTabBar::currentChanged, this, [this](int current) {
        for (const auto &other : parts_)
            if (other.envelopeTabs)
                other.envelopeTabs->setCurrentIndex(current);
    });
    return box;
}

QWidget *LayerPage::buildEnvelope(int layer, int envelope)
{
    const auto e = static_cast<std::size_t>(envelope);
    const auto id = layerId(layer) + kEnvelopeIds[e];
    auto *content = new QWidget;
    auto *grid = new QGridLayout(content);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setVerticalSpacing(4);
    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    head->addWidget(new QLabel(tr("Mode")));
    head->addWidget(control(id + "mode"));
    if (has(id + "repeat")) // not for the volume
    {
        head->addSpacing(8);
        head->addWidget(new QLabel(tr("Repeat")));
        head->addWidget(control(id + "repeat"));
    }
    head->addStretch(1);
    grid->addLayout(head, 0, 0, 1, 7);

    auto *view = parts_[static_cast<std::size_t>(layer - 1)].envelopes[e] = new StageEnvelopeView;
    view->setObjectName(QString::fromStdString(id + "view"));
    grid->addWidget(view, 1, 0, 1, 7);
    grid->setRowStretch(1, 1);
    grid->addWidget(new QLabel(tr("Rate")), 3, 0);
    grid->addWidget(new QLabel(tr("Level")), 4, 0);
    const std::array names{tr("Attack 1"), tr("Attack 2"),  tr("Decay 1"),
                           tr("Decay 2"),  tr("Release 1"), tr("Release 2")};
    std::array<int, StageEnvelope::kStages> rates{}, levels{};
    for (std::size_t i = 0; i < kStageIds.size(); ++i)
    {
        const int column = static_cast<int>(i) + 1;
        const auto rate = id + kStageIds[i] + "Rate", level = id + kStageIds[i] + "Level";
        grid->addWidget(new QLabel(names[i]), 2, column, Qt::AlignHCenter);
        grid->addWidget(control(rate, Style::KnobAboveNumber), 3, column);
        grid->addWidget(control(level, Style::KnobAboveNumber), 4, column);
        grid->setColumnStretch(column, 1);
        rates[i] = index(rate);
        levels[i] = index(level);
    }
    connect(view, &StageEnvelopeView::rateEdited, this, [this, rates](int stage, int raw, int gesture) {
        emit edited(rates[static_cast<std::size_t>(stage)], raw, gesture);
    });
    connect(view, &StageEnvelopeView::levelEdited, this, [this, levels](int stage, int raw, int gesture) {
        emit edited(levels[static_cast<std::size_t>(stage)], raw, gesture);
    });
    return content;
}

// What is set up once rather than played with. In the order of the description.
QWidget *LayerPage::buildRanges(int layer)
{
    const auto id = layerId(layer);
    auto *content = new QWidget;
    auto *layout = new QHBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kGap);
    const auto box = [&](QVBoxLayout *column, const QString &title, const std::vector<const char *> &names) {
        auto *group = new QGroupBox(title);
        auto *form = new QFormLayout(group);
        for (const auto *name : names)
            form->addRow(QString::fromStdString(parameter(id + name).name), control(id + name, Style::SliderAndNumber));
        column->addWidget(group);
    };
    const auto column = [&] {
        auto *c = new QVBoxLayout;
        c->setSpacing(kGap);
        layout->addLayout(c, 1);
        return c;
    };
    auto *c = column();
    box(c, tr("Key range"), {"keyLow", "keyLowFade", "keyHigh", "keyHighFade"});
    box(c, tr("Velocity range"), {"velocityLow", "velocityLowFade", "velocityHigh", "velocityHighFade"});
    c->addStretch(1);
    c = column();
    box(c, tr("Realtime crossfade"), {"realtimeLow", "realtimeLowFade", "realtimeHigh", "realtimeHighFade"});
    box(c, tr("Sample"), {"delay", "startOffset", "loop"});
    c->addStretch(1);
    c = column();
    box(c, tr("Pitch"), {"bend", "glideRate", "glideCurve", "fixedPitch"});
    box(c, tr("Voices"), {"solo", "group"});
    c->addStretch(1);
    return content;
}

// All 24 in two columns, one line each.
QWidget *LayerPage::buildCords(int layer)
{
    constexpr int kCords = 24, kRows = kCords / 2;
    auto *content = new QWidget;
    auto *layout = new QHBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kGap);
    for (int first = 1; first <= kCords; first += kRows)
    {
        auto *box = new QGroupBox(tr("Cords %1-%2").arg(first).arg(first + kRows - 1));
        auto *grid = new QGridLayout(box);
        grid->setVerticalSpacing(3);
        grid->setHorizontalSpacing(6);
        grid->addWidget(new QLabel(tr("Source")), 0, 1);
        grid->addWidget(new QLabel(tr("Destination")), 0, 2);
        grid->addWidget(new QLabel(tr("Amount")), 0, 3);
        for (int i = 0; i < kRows; ++i)
        {
            const auto id = layerId(layer) + "cord" + std::to_string(first + i) + ".";
            grid->addWidget(new QLabel(QString::number(first + i)), i + 1, 0, Qt::AlignRight | Qt::AlignVCenter);
            grid->addWidget(narrow(control(id + "source"), 10), i + 1, 1);
            grid->addWidget(narrow(control(id + "destination"), 10), i + 1, 2);
            grid->addWidget(control(id + "amount", Style::SliderAndNumber), i + 1, 3);
        }
        grid->setColumnStretch(1, 1);
        grid->setColumnStretch(2, 1);
        grid->setRowStretch(kRows + 1, 1);
        layout->addWidget(box, 1);
    }
    return content;
}

StageEnvelope LayerPage::envelope(int layer, int envelope) const
{
    const auto id = layerId(layer) + kEnvelopeIds[static_cast<std::size_t>(envelope)];
    StageEnvelope e;
    for (std::size_t i = 0; i < kStageIds.size(); ++i)
    {
        e.rates[i] = value(id + kStageIds[i] + "Rate");
        e.levels[i] = value(id + kStageIds[i] + "Level");
    }
    e.bipolar = parameter(id + "attack1Level").min < 0;
    e.factory = parameter(id + "mode").display(value(id + "mode")) == "Factory";
    return e;
}

void LayerPage::updateEnvelope(int layer, int which)
{
    const auto e = envelope(layer, which);
    const auto id = layerId(layer) + kEnvelopeIds[static_cast<std::size_t>(which)];
    parts_[static_cast<std::size_t>(layer - 1)].envelopes[static_cast<std::size_t>(which)]->setEnvelope(e);
    for (const auto *stage : kStageIds) // without effect otherwise
        for (const auto *part : {"Rate", "Level"})
            widget(id + stage + part)->setEnabled(!e.factory);
    if (which == 0)
        updateCard(layer);
}

void LayerPage::showInstruments(const std::vector<BankDef> &banks, bool reading)
{
    instruments_ = banks;
    readingInstruments_ = reading;
    for (int layer = 1; layer <= kLayers; ++layer)
    {
        updateInstrument(layer);
        updateCard(layer);
    }
}

const BankDef *LayerPage::instrumentsOf(int layer) const
{
    const int rom = value(layerId(layer) + "instrumentRom");
    const auto it = std::find_if(instruments_.begin(), instruments_.end(), [&](const auto &b) { return b.rom == rom; });
    return it == instruments_.end() ? nullptr : &*it;
}

QString LayerPage::instrumentName(int layer) const
{
    const auto number = static_cast<std::size_t>(value(layerId(layer) + "instrument"));
    if (number == 0)
        return tr("None");
    const auto *bank = instrumentsOf(layer);
    return bank && number < bank->voices.size() ? QString::fromStdString(bank->voices[number]) : QString();
}

void LayerPage::updateInstrument(int layer)
{
    auto *picker = parts_[static_cast<std::size_t>(layer - 1)].instrument;
    const auto id = layerId(layer);
    const int number = value(id + "instrument");
    const auto *bank = instrumentsOf(layer);
    const bool elsewhere = !bank && !instruments_.empty(); // in a ROM that the synth does not have
    QStringList names;
    if (bank && bank->complete())
        for (std::size_t i = 0; i < bank->voices.size(); ++i)
            names << QString("%1  %2").arg(i, 4, 10, QChar('0')).arg(QString::fromStdString(bank->voices[i]));
    picker->setNames(names);
    picker->setCurrent(number);
    picker->setEnabled(!elsewhere && (!names.isEmpty() || !readingInstruments_));
    const auto name = instrumentName(layer);
    if (!name.isEmpty() && (elsewhere || readingInstruments_ || !names.isEmpty()))
        picker->setFullText(name);
    else if (elsewhere)
        picker->setFullText(tr("ROM %1 is not in the synth").arg(value(id + "instrumentRom")));
    else if (!names.isEmpty())
        picker->setFullText(tr("Unknown"));
    else
        picker->setFullText(readingInstruments_ ? tr("Reading the names...") : tr("Read instrument names"));
}

void LayerPage::updateCard(int layer)
{
    const auto id = layerId(layer);
    LayerCard::Content c;
    c.used = value(id + "instrument") > 0;
    c.instrument = instrumentName(layer);
    if (c.instrument.isEmpty())
        c.instrument = tr("No. %1").arg(value(id + "instrument"));
    c.volume = tr("%1 dB").arg(value(id + "volume"));
    c.filter = QString::fromStdString(parameter(id + "filter.type").display(value(id + "filter.type")));
    c.envelope = envelope(layer, 0);
    parts_[static_cast<std::size_t>(layer - 1)].card->setContent(c);
}

void LayerPage::valueShown(const std::string &id)
{
    if (!id.starts_with("layer") || id.size() < 8)
        return;
    const int layer = id[5] - '0';
    const auto name = std::string_view(id).substr(7);
    for (int e = 0; e < kEnvelopes; ++e)
        if (name.starts_with(kEnvelopeIds[static_cast<std::size_t>(e)]))
            return updateEnvelope(layer, e);
    if (name == "instrument" || name == "instrumentRom")
        updateInstrument(layer);
    if (name == "instrument" || name == "instrumentRom" || name == "volume" || name == "filter.type")
        updateCard(layer);
}
