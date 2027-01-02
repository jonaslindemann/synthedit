#include "surface_controller.hpp"

#include <algorithm>
#include <cmath>

#include "parameter_widget.hpp"

using namespace synth;

namespace {

// Keys for messages of which only the newest matters.
int textKey(int target, int line)
{
    return 0x100 + target * 4 + line;
}

int layoutKey(int target)
{
    return 0x1000 + target;
}

enum LowerButton {
    Compare = 4, // after the four operators or layers
    Undo,
    Redo,
    Read
};

} // namespace

lcxl3::Color surface::dimmed(lcxl3::Color c)
{
    const auto part = [](std::uint8_t v) { return static_cast<std::uint8_t>(v / 5); };
    return {part(c.red), part(c.green), part(c.blue)};
}

SurfaceController::SurfaceController(const DeviceDescription &device, QObject *parent)
    : QObject(parent), device_(device), values_(device.parameters.size())
{
    for (std::size_t i = 0; i < values_.size(); ++i)
        values_[i] = device.parameters[i].min;
}

std::size_t SurfaceController::indexOf(const std::string &id) const
{
    const auto &all = device_.parameters;
    return static_cast<std::size_t>(&device_.parameter(id) - all.data());
}

std::string SurfaceController::text(std::size_t index, int raw) const
{
    const auto &p = device_.parameters[index];
    return p.scaleBy.empty() ? p.display(raw) : p.display(raw, p.scaleFor(values_[indexOf(p.scaleBy)]));
}

std::vector<Bytes> SurfaceController::startMessages()
{
    return {lcxl3::dawMode(true), lcxl3::selectControlMode()};
}

std::vector<Bytes> SurfaceController::endMessages()
{
    return {lcxl3::relativeKnobs(0, false), lcxl3::relativeKnobs(1, false), lcxl3::relativeKnobs(2, false),
            lcxl3::dawMode(false)};
}

void SurfaceController::handle(const Bytes &message)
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

void SurfaceController::stop()
{
    if (!active_)
        return;
    active_ = false;
    sent_.clear();
    emit activeChanged(false);
}

void SurfaceController::turn(Control &knob, int steps)
{
    if (!editable() || steps == 0)
        return;
    const auto &p = device_.parameters[knob.index];
    // Fast turns come in bigger steps, which would skip half of a short range.
    if (p.max - p.min <= 31)
        steps = steps > 0 ? 1 : -1;
    const int shown = std::clamp(values_[knob.index], p.min, p.max); // the synth can have others
    edit(knob, std::clamp(shown + steps, p.min, p.max));
}

void SurfaceController::slide(Control &fader, int position)
{
    const auto &p = device_.parameters[fader.index];
    const int raw = p.min + static_cast<int>(std::lround(position * (p.max - p.min) / 127.0));
    const int before = fader.position.value_or(raw);
    fader.position = raw;
    if (!editable())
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
void SurfaceController::edit(const Control &control, int raw)
{
    const auto pause = sinceMove_.isValid() ? sinceMove_.elapsed() : 1000;
    if (pause > (moved_ == &control ? 500 : 150))
        gesture_ = ParameterWidget::newGesture();
    moved_ = &control;
    sinceMove_.start();
    if (control.part > 0 && control.part != part_)
        emit partSelected(control.part);
    if (raw != values_[control.index])
        emit edited(static_cast<int>(control.index), raw, gesture_);
}

void SurfaceController::press(int button)
{
    sinceMove_.invalidate();
    if (button < 8)
        return pressUpper(button);
    button -= 8;
    if (button < 4)
        emit partSelected(button + 1);
    else if (button == Compare && state_.canCompare)
        emit compareClicked();
    else if (button == Undo && state_.canUndo)
        emit undoClicked();
    else if (button == Redo && state_.canRedo)
        emit redoClicked();
    else if (button == Read && state_.canRead)
        emit readClicked();
}

void SurfaceController::setState(const State &state)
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

void SurfaceController::showValue(std::size_t index, int raw)
{
    values_.at(index) = raw;
    const auto &all = device_.parameters;
    for (auto &c : knobs_)
        if (c.index == index || (c.index < all.size() && all[c.index].scaleBy == all[index].id))
            showControl(c);
    for (auto &c : faders_)
        if (c.index == index)
        {
            if (raw != c.position)
                c.caught = false;
            showControl(c);
        }
}

void SurfaceController::setPart(int part)
{
    part_ = part;
    showLights();
}

void SurfaceController::step(std::size_t index, int step, const std::string &title, const std::string &name)
{
    if (!editable())
        return;
    const auto &p = device_.parameters[index];
    int raw = std::clamp(values_[index] + step, p.min, p.max);
    if (!p.labels.empty())
    {
        const int now = static_cast<int>(p.labelOf(values_[index]).value_or(0));
        raw =
            p.valueOfLabel(static_cast<std::size_t>(std::clamp(now + step, 0, static_cast<int>(p.labels.size()) - 1)));
    }
    if (raw != values_[index])
        emit edited(static_cast<int>(index), raw, 0);
    showOverlay(title, name, text(index, values_[index]));
}

void SurfaceController::light(int control, lcxl3::Color color)
{
    update(control, lcxl3::light(control, color));
}

void SurfaceController::update(int key, const Bytes &message)
{
    if (!active_)
        return;
    auto &last = sent_[key];
    if (last == message)
        return;
    last = message;
    emit send(key, message);
}

void SurfaceController::showTexts(int target, const std::string &title, const std::string &name,
                                  const std::string &value)
{
    update(layoutKey(target), lcxl3::threeLines(target));
    update(textKey(target, 0), lcxl3::text(target, 0, title));
    update(textKey(target, 1), lcxl3::text(target, 1, name));
    update(textKey(target, 2), lcxl3::text(target, 2, value));
}

void SurfaceController::showControl(const Control &c)
{
    const int value = values_[c.index];
    if (!state_.voice)
        showTexts(c.target, c.title, c.name, "-");
    else if (c.position && !c.caught && *c.position != value)
        showTexts(c.target, (*c.position < value ? "Move up to " : "Move down to ") + text(c.index, value),
                  c.title + " " + c.name, text(c.index, *c.position));
    else
        showTexts(c.target, c.title, c.name, text(c.index, value));
}

void SurfaceController::showOverlay(const std::string &title, const std::string &name, const std::string &value)
{
    showTexts(lcxl3::kOverlay, title, name, value);
    if (active_)
        emit send(layoutKey(lcxl3::kOverlay) + 0x100, lcxl3::show(lcxl3::kOverlay));
}

void SurfaceController::showName()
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

void SurfaceController::showLights()
{
    showPartLights();
    const auto command = [&](int button, bool possible, bool on = false) {
        light(lcxl3::kLowerButtons + button, on ? surface::kOrange : possible ? surface::kGrey : surface::kOff);
    };
    command(Compare, state_.canCompare, state_.comparing);
    command(Undo, state_.canUndo);
    command(Redo, state_.canRedo);
    command(Read, state_.canRead);
}

void SurfaceController::showAll()
{
    for (int row = 0; row < 3; ++row)
        emit send(-1, lcxl3::relativeKnobs(row, true));
    showName();
    showLights();
    for (const auto *controls : {&knobs_, &faders_})
        for (const auto &c : *controls)
            showControl(c);
}
