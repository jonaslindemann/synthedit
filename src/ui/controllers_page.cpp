#include "controllers_page.hpp"

#include <QAction>
#include <QGridLayout>
#include <QGroupBox>
#include <QSignalBlocker>
#include <QTimer>

using namespace synth;

namespace {

constexpr int kGap = 6, kColumns = 4; // like the synth's four knobs
constexpr int kLayers = 4, kCords = 24, kPresetCords = 12;
constexpr std::size_t kShown = 3; // uses in the box; all are in the tooltip

std::string startId(int controller)
{
    return std::string("controller") + static_cast<char>('A' + controller);
}

std::string cordId(const std::string &layer, int cord)
{
    return layer + "cord" + std::to_string(cord) + ".";
}

// The cord whose amount a destination is, or 0.
int cordOf(const std::string &destination)
{
    return destination.starts_with("Cord ") ? std::atoi(destination.c_str() + 5) : 0;
}

} // namespace

ControllersPage::ControllersPage(const DeviceDescription &device, QWidget *parent) : EditorPage(device, parent)
{
    auto *grid = new QGridLayout(this);
    grid->setContentsMargins(6, 12, 6, 2);
    grid->setSpacing(kGap);
    for (int i = 0; i < kControllers; ++i)
    {
        auto &c = all_[static_cast<std::size_t>(i)];
        const QString name(QChar('A' + i));
        auto *box = new QGroupBox(name);
        box->setObjectName("controllerBox" + name);
        c.box = box;
        auto *layout = new QGridLayout(box);
        layout->setVerticalSpacing(4);
        layout->setHorizontalSpacing(10);
        c.knob = new Knob(0, 127, 0);
        c.knob->setFixedSize(56, 56);
        c.knob->setObjectName("controllerKnob" + name);
        c.knob->setAccessibleName(tr("Controller %1").arg(name));
        c.number = new QSpinBox;
        c.number->setRange(0, 127);
        c.number->setButtonSymbols(QAbstractSpinBox::NoButtons);
        c.number->setAlignment(Qt::AlignCenter);
        c.number->setFixedWidth(56);
        c.number->setKeyboardTracking(false);
        c.number->setObjectName("controllerNumber" + name);
        c.number->setAccessibleName(tr("Controller %1").arg(name));
        c.uses = new QLabel;
        c.uses->setObjectName("controllerUses" + name);
        c.uses->setProperty("headline", true); // for the style sheet
        c.uses->setWordWrap(true);
        c.uses->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        c.uses->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        layout->addWidget(c.knob, 0, 0);
        layout->addWidget(c.number, 1, 0);
        layout->addWidget(c.uses, 0, 1, 2, 2);
        auto *start = new QLabel(tr("Starts at"));
        start->setToolTip(tr("Where the preset puts the controller when it is selected"));
        layout->addWidget(start, 2, 0);
        layout->addWidget(control(startId(i)), 2, 1);
        layout->setColumnStretch(2, 1);
        layout->setRowStretch(3, 1);
        grid->addWidget(box, i / kColumns, i % kColumns);
        grid->setColumnStretch(i % kColumns, 1);
        grid->setRowStretch(i / kColumns, 1);

        const auto turn = [this, i](int value) { setPosition(i, value); };
        connect(c.knob, &QAbstractSlider::valueChanged, this, turn);
        connect(c.number, &QSpinBox::valueChanged, this, turn);
        auto *keep = new QAction(tr("Start at this position"), box);
        keep->setObjectName("keepPosition" + name);
        connect(keep, &QAction::triggered, this,
                [this, i] { emit edited(index(startId(i)), all_[static_cast<std::size_t>(i)].knob->value(), 0); });
        box->addAction(keep);
        box->setContextMenuPolicy(Qt::ActionsContextMenu);
    }
    updateUses();
    setLive(false);
}

void ControllersPage::setLive(bool live)
{
    for (auto &c : all_)
    {
        c.knob->setEnabled(live);
        c.number->setEnabled(live);
    }
}

void ControllersPage::show(int controller, int value)
{
    auto &c = all_[static_cast<std::size_t>(controller)];
    const QSignalBlocker knob(c.knob), number(c.number);
    c.knob->setValue(value);
    c.number->setValue(value);
    emit positionChanged(controller, value);
}

void ControllersPage::setPosition(int controller, int value)
{
    show(controller, value);
    emit turned(controller, value);
}

void ControllersPage::valueShown(const std::string &id)
{
    if (id.starts_with("controller"))
    {
        // -1: stays where it is
        if (const int start = value(id); start >= 0)
            show(id.back() - 'A', start);
        return;
    }
    if (id.find("ord") == std::string::npos && !id.ends_with(".instrument"))
        return;
    if (!std::exchange(outdated_, true)) // once for a whole patch
        QTimer::singleShot(0, this, &ControllersPage::updateUses);
}

void ControllersPage::valueEdited(std::size_t index)
{
    const auto &id = device_.parameters[index].id;
    if (id.starts_with("controller") && value(id) >= 0)
        emit turned(id.back() - 'A', value(id));
}

void ControllersPage::sendStartValues()
{
    for (int i = 0; i < kControllers; ++i)
        if (const int start = value(startId(i)); start >= 0)
        {
            show(i, start);
            emit turned(i, start);
        }
}

std::string ControllersPage::label(const std::string &id) const
{
    return parameter(id).display(value(id));
}

// What the cord's destination is in the end; empty: nothing. Cords can change each other's amount.
std::string ControllersPage::cordTarget(const std::string &layer, int cord, int depth) const
{
    const auto target = label(cordId(layer, cord) + "destination");
    if (target == "Off")
        return {};
    const int next = cordOf(target);
    if (!next || next > kCords || depth == 0)
        return target;
    const auto source = label(cordId(layer, next) + "source");
    const auto rest = source == "Off" ? std::string() : cordTarget(layer, next, depth - 1);
    return rest.empty() ? rest : source + " \u2192 " + rest;
}

void ControllersPage::updateUses()
{
    outdated_ = false;
    struct Use {
        std::string target;
        std::vector<int> layers, amounts;
    };
    std::array<std::vector<Use>, kControllers> uses;
    // layer 0: the cords of the whole preset
    const auto add = [&](const std::string &source, const std::string &target, int layer, int amount) {
        if (!source.starts_with("MIDI ") || source.size() != 6 || target.empty() || source[5] < 'A' || source[5] > 'L')
            return;
        auto &list = uses[static_cast<std::size_t>(source[5] - 'A')];
        auto it = std::find_if(list.begin(), list.end(),
                               [&](const Use &u) { return u.target == target && (u.layers[0] == 0) == (layer == 0); });
        if (it == list.end())
            it = list.insert(list.end(), {target, {}, {}});
        it->layers.push_back(layer);
        it->amounts.push_back(amount);
    };
    int used = 0;
    for (int layer = 1; layer <= kLayers; ++layer)
    {
        const auto id = "layer" + std::to_string(layer) + ".";
        if (value(id + "instrument") <= 0)
            continue;
        ++used;
        std::set<int> changing; // cords whose amount another one changes
        for (int cord = 1; cord <= kCords; ++cord)
            if (value(cordId(id, cord) + "amount") != 0 && label(cordId(id, cord) + "source") != "Off")
                changing.insert(cordOf(label(cordId(id, cord) + "destination")));
        for (int cord = 1; cord <= kCords; ++cord)
            if (const int amount = value(cordId(id, cord) + "amount"); amount != 0 || changing.contains(cord))
                add(label(cordId(id, cord) + "source"), cordTarget(id, cord, 3), layer, amount);
    }
    for (int cord = 1; cord <= kPresetCords; ++cord)
    {
        const auto id = "presetCord" + std::to_string(cord) + ".";
        const auto target = label(id + "destination");
        if (const int amount = value(id + "amount"); amount != 0 && target != "Off")
            add(label(id + "source"), target, 0, amount);
    }

    for (std::size_t i = 0; i < all_.size(); ++i)
    {
        QStringList lines, details;
        for (const auto &u : uses[i])
        {
            const auto signedText = [](int amount) { return (amount > 0 ? "+" : "") + QString::number(amount); };
            const auto target = QString::fromStdString(u.target);
            QStringList layers;
            for (const int layer : std::set<int>(u.layers.begin(), u.layers.end()))
                if (layer)
                    layers << QString::number(layer);
            auto line = target;
            if (std::all_of(u.amounts.begin(), u.amounts.end(), [&](int a) { return a == u.amounts[0]; }))
                line += ' ' + signedText(u.amounts[0]);
            if (!layers.isEmpty() && layers.size() < used)
                line += ' ' + (layers.size() == 1 ? tr("(layer %1)") : tr("(layers %1)")).arg(layers.join(", "));
            lines << line;
            for (std::size_t k = 0; k < u.layers.size(); ++k)
                details << (u.layers[k] ? tr("Layer %1: %2 %3").arg(u.layers[k]) : tr("Preset: %2 %3"))
                               .arg(target, signedText(u.amounts[k]));
        }
        if (lines.size() > static_cast<qsizetype>(kShown))
        {
            const auto more = lines.size() - static_cast<qsizetype>(kShown) + 1;
            lines = lines.mid(0, static_cast<qsizetype>(kShown) - 1) << tr("and %1 more").arg(more);
        }
        // Where the first one ends, without the cords in between.
        auto use = uses[i].empty() ? std::string() : uses[i][0].target;
        if (const auto at = use.rfind("\u2192 "); at != std::string::npos)
            use.erase(0, at + std::string("\u2192 ").size());
        emit useChanged(static_cast<int>(i), use);
        all_[i].uses->setText(lines.isEmpty() ? tr("Not used") : lines.join('\n'));
        all_[i].uses->setEnabled(!lines.isEmpty());
        all_[i].uses->setToolTip(details.join('\n'));
    }
}
