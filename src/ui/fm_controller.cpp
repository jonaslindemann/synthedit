#include "fm_controller.hpp"

#include <algorithm>
#include <cmath>

#include "devices/yamaha4op_fm.hpp"
#include "parameter_widget.hpp"

using namespace synth;

namespace {

constexpr lcxl3::Color kCarrier{0, 127, 60}, kModulator{127, 60, 0}, kOther{60, 60, 90}, kOff{};

lcxl3::Color dimmed(lcxl3::Color c)
{
    const auto part = [](std::uint8_t v) { return static_cast<std::uint8_t>(v / 5); };
    return {part(c.red), part(c.green), part(c.blue)};
}

// Keys for messages of which only the newest matters.
int textKey(int target, int line)
{
    return 0x100 + target * 4 + line;
}

int layoutKey(int target)
{
    return 0x1000 + target;
}

std::string operatorName(int op)
{
    return "OP" + std::to_string(op);
}

enum LowerButton {
    Compare = 4, // after the four operators
    Undo,
    Redo,
    Read
};

} // namespace

FmController::FmController(const DeviceDescription &device, QObject *parent)
    : QObject(parent), device_(device), values_(device.parameters.size())
{
    for (std::size_t i = 0; i < values_.size(); ++i)
        values_[i] = device.parameters[i].min;
    algorithm_ = indexOf("algorithm");
    // Two columns for each operator.
    const std::array<std::array<std::pair<const char *, const char *>, 2>, 3> rows{
        {{{{"attack", "Attack"}, {"decay1", "Decay 1"}}},
         {{{"decay1Level", "D1 level"}, {"decay2", "Decay 2"}}},
         {{{"release", "Release"}, {"ratio", "Coarse"}}}}};
    for (const auto &row : rows)
        for (int op = 1; op <= 4; ++op)
            for (const auto &[id, name] : row)
                knobs_.push_back({lcxl3::kKnobs + static_cast<int>(knobs_.size()),
                                  indexOf("op" + std::to_string(op) + "." + id), op, operatorName(op), name});
    const std::array<std::array<const char *, 3>, 4> voice{{{"feedback", "OP4", "Feedback"},
                                                            {"lfo.speed", "LFO", "Speed"},
                                                            {"lfo.pitchDepth", "LFO", "Pitch depth"},
                                                            {"lfo.ampDepth", "LFO", "Amp depth"}}};
    for (int op = 1; op <= 4; ++op)
    {
        const auto prefix = "op" + std::to_string(op) + ".";
        const auto &[id, title, name] = voice[static_cast<std::size_t>(op - 1)];
        faders_.push_back({lcxl3::kFaders + op * 2 - 2, indexOf(prefix + "level"), op, operatorName(op), "Level"});
        faders_.push_back({lcxl3::kFaders + op * 2 - 1, indexOf(id), 0, title, name});
        waveforms_[static_cast<std::size_t>(op - 1)] = indexOf(prefix + "waveform");
    }
}

std::size_t FmController::indexOf(const std::string &id) const
{
    const auto &all = device_.parameters;
    return static_cast<std::size_t>(&device_.parameter(id) - all.data());
}

std::vector<Bytes> FmController::startMessages()
{
    return {lcxl3::dawMode(true), lcxl3::selectControlMode()};
}

std::vector<Bytes> FmController::endMessages()
{
    return {lcxl3::relativeKnobs(0, false), lcxl3::relativeKnobs(1, false), lcxl3::relativeKnobs(2, false),
            lcxl3::dawMode(false)};
}

void FmController::handle(const Bytes &message)
{
    const auto event = lcxl3::parse(message);
    if (!event)
        return;
    using enum lcxl3::Event::Type;
    if (event->type == Mode)
    {
        // It forgets lights and texts when the mode changes, so everything is sent again.
        active_ = event->value != 0;
        sent_.clear();
        if (active_)
            showAll();
        emit activeChanged(active_);
        return;
    }
    if (!active_)
        return;
    const auto i = static_cast<std::size_t>(event->index);
    if (event->type == Knob)
        turn(knobs_[i], event->value);
    else if (event->type == Fader)
        slide(faders_[i], event->value);
    else if (event->value)
        press(event->index);
}

void FmController::stop()
{
    if (!active_)
        return;
    active_ = false;
    sent_.clear();
    emit activeChanged(false);
}

void FmController::turn(Control &knob, int steps)
{
    if (!state_.voice || state_.locked || steps == 0)
        return;
    const auto &p = device_.parameters[knob.index];
    // Fast turns come in bigger steps, which would skip half of a short range.
    if (p.max - p.min <= 31)
        steps = steps > 0 ? 1 : -1;
    const int shown = std::clamp(values_[knob.index], p.min, p.max); // the synth can have others
    edit(knob, std::clamp(shown + steps, p.min, p.max));
}

void FmController::slide(Control &fader, int position)
{
    const auto &p = device_.parameters[fader.index];
    const int raw = p.min + static_cast<int>(std::lround(position * (p.max - p.min) / 127.0));
    const int before = fader.position.value_or(raw);
    fader.position = raw;
    if (!state_.voice || state_.locked)
        return;
    const int value = std::clamp(values_[fader.index], p.min, p.max);
    if (!fader.caught)
        fader.caught = std::min(before, raw) <= value && value <= std::max(before, raw);
    if (fader.caught)
    {
        edit(fader, raw);
        fader.caught = values_[fader.index] == raw; // unless the edit was refused
    }
    showControl(fader);
}

// One movement is one step to undo, also of several controls at once.
void FmController::edit(const Control &control, int raw)
{
    const auto pause = sinceMove_.isValid() ? sinceMove_.elapsed() : 1000;
    if (pause > (moved_ == &control ? 500 : 150))
        gesture_ = ParameterWidget::newGesture();
    moved_ = &control;
    sinceMove_.start();
    if (control.op > 0 && control.op != operator_)
        emit operatorSelected(control.op);
    if (raw != values_[control.index])
        emit edited(static_cast<int>(control.index), raw, gesture_);
}

void FmController::press(int button)
{
    sinceMove_.invalidate();
    if (button < 8)
        return stepWaveform(button / 2 + 1, button % 2 ? 1 : -1);
    button -= 8;
    if (button < 4)
        emit operatorSelected(button + 1);
    else if (button == Compare && state_.canCompare)
        emit compareClicked();
    else if (button == Undo && state_.canUndo)
        emit undoClicked();
    else if (button == Redo && state_.canRedo)
        emit redoClicked();
    else if (button == Read && state_.canRead)
        emit readClicked();
}

void FmController::stepWaveform(int op, int step)
{
    if (!state_.voice || state_.locked)
        return;
    const auto index = waveforms_[static_cast<std::size_t>(op - 1)];
    const auto &p = device_.parameters[index];
    emit operatorSelected(op);
    const int raw = std::clamp(values_[index] + step, p.min, p.max);
    if (raw != values_[index])
        emit edited(static_cast<int>(index), raw, 0);
    showOverlay(operatorName(op), "Waveform", p.display(values_[index]));
}

void FmController::setState(const State &state)
{
    if (state == state_)
        return;
    const bool voiceChanged = state.voice != state_.voice;
    state_ = state;
    if (voiceChanged)
        for (const auto *controls : {&knobs_, &faders_})
            for (const auto &c : *controls)
                showControl(c);
    showName();
    showLights();
}

void FmController::showValue(std::size_t index, int raw)
{
    values_.at(index) = raw;
    for (auto &c : knobs_)
        if (c.index == index)
            showControl(c);
    for (auto &c : faders_)
        if (c.index == index)
        {
            if (raw != c.position)
                c.caught = false;
            showControl(c);
        }
    if (index == algorithm_)
        showLights();
}

void FmController::setOperator(int op)
{
    operator_ = op;
    showLights();
}

void FmController::update(int key, const Bytes &message)
{
    if (!active_)
        return;
    auto &last = sent_[key];
    if (last == message)
        return;
    last = message;
    emit send(key, message);
}

void FmController::showTexts(int target, const std::string &title, const std::string &name, const std::string &value)
{
    update(layoutKey(target), lcxl3::threeLines(target));
    update(textKey(target, 0), lcxl3::text(target, 0, title));
    update(textKey(target, 1), lcxl3::text(target, 1, name));
    update(textKey(target, 2), lcxl3::text(target, 2, value));
}

void FmController::showControl(const Control &c)
{
    const auto &p = device_.parameters[c.index];
    const int value = values_[c.index];
    if (!state_.voice)
        showTexts(c.target, c.title, c.name, "-");
    else if (c.position && !c.caught && *c.position != value)
        showTexts(c.target, (*c.position < value ? "Move up to " : "Move down to ") + p.display(value),
                  c.title + " " + c.name, p.display(*c.position));
    else
        showTexts(c.target, c.title, c.name, p.display(value));
}

void FmController::showOverlay(const std::string &title, const std::string &name, const std::string &value)
{
    showTexts(lcxl3::kOverlay, title, name, value);
    if (active_)
        emit send(layoutKey(lcxl3::kOverlay) + 0x100, lcxl3::show(lcxl3::kOverlay));
}

void FmController::showName()
{
    constexpr int target = lcxl3::kStationary;
    showTexts(target, device_.model,
              state_.comparing ? "Original"
              : state_.voice   ? "Voice"
                               : "No voice",
              state_.voice ? state_.name : "");
    if (!sent_.contains(layoutKey(target) + 0x100))
        update(layoutKey(target) + 0x100, lcxl3::show(target));
}

void FmController::showLights()
{
    const auto &algorithm = fm::algorithms()[static_cast<std::size_t>(std::clamp(values_[algorithm_], 0, 7))];
    const auto light = [this](int control, lcxl3::Color color) { update(control, lcxl3::light(control, color)); };
    // The selected operator is brighter.
    const auto colorOf = [&](int op) {
        if (!state_.voice)
            return kOff;
        const auto color = algorithm.isCarrier(op) ? kCarrier : kModulator;
        return op == operator_ ? color : dimmed(color);
    };
    for (const auto &knob : knobs_)
        light(knob.target, colorOf(knob.op));
    for (int i = 0; i < 8; ++i)
        light(lcxl3::kUpperButtons + i, colorOf(i / 2 + 1));
    for (int op = 1; op <= 4; ++op)
        light(lcxl3::kLowerButtons + op - 1, colorOf(op));
    const auto command = [&](int button, bool possible, bool on = false) {
        light(lcxl3::kLowerButtons + button, on ? kModulator : possible ? kOther : kOff);
    };
    command(Compare, state_.canCompare, state_.comparing);
    command(Undo, state_.canUndo);
    command(Redo, state_.canRedo);
    command(Read, state_.canRead);
}

void FmController::showAll()
{
    for (int row = 0; row < 3; ++row)
        emit send(-1, lcxl3::relativeKnobs(row, true));
    showName();
    showLights();
    for (const auto *controls : {&knobs_, &faders_})
        for (const auto &c : *controls)
            showControl(c);
}
