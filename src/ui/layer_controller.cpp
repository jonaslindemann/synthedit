#include "layer_controller.hpp"

#include <algorithm>

using namespace synth;

namespace {

struct LayerKnob {
    const char *id, *title, *name;
    lcxl3::Color color;
};
// From the 13th knob on.
constexpr std::array<LayerKnob, 12> kLayerKnobs{{
    {"filter.frequency", "Filter", "Frequency", surface::kOrange},
    {"filter.resonance", "Filter", "Resonance", surface::kOrange},
    {"lfo1.rate", "LFO 1", "Rate", surface::kGrey},
    {"lfo2.rate", "LFO 2", "Rate", surface::kGrey},
    {"volumeEnv.attack1Rate", "Volume env", "Attack 1", surface::kBlue},
    {"volumeEnv.decay1Rate", "Volume env", "Decay 1", surface::kBlue},
    {"volumeEnv.decay2Rate", "Volume env", "Decay 2", surface::kBlue},
    {"volumeEnv.release1Rate", "Volume env", "Release 1", surface::kBlue},
    {"filterEnv.attack1Rate", "Filter env", "Attack 1", surface::kOrange},
    {"filterEnv.decay1Rate", "Filter env", "Decay 1", surface::kOrange},
    {"filterEnv.decay2Rate", "Filter env", "Decay 2", surface::kOrange},
    {"filterEnv.release1Rate", "Filter env", "Release 1", surface::kOrange},
}};
constexpr std::size_t kNone = static_cast<std::size_t>(-1); // no parameter

std::string layerId(int layer, const std::string &id)
{
    return "layer" + std::to_string(layer) + "." + id;
}

} // namespace

LayerController::LayerController(const DeviceDescription &device, QObject *parent) : SurfaceController(device, parent)
{
    for (int i = 0; i < kControllers; ++i)
        knobs_.push_back({lcxl3::kKnobs + i, kNone, 0, std::string(1, static_cast<char>('A' + i)), "Not used"});
    for (const auto &k : kLayerKnobs)
        knobs_.push_back({lcxl3::kKnobs + static_cast<int>(knobs_.size()), 0, 0, "", k.name});
    for (const auto &[id, name] : {std::pair{"volume", "Volume"}, std::pair{"pan", "Pan"}})
        for (int layer = 1; layer <= kLayers; ++layer)
            faders_.push_back({lcxl3::kFaders + static_cast<int>(faders_.size()), indexOf(layerId(layer, id)), 0,
                               "Layer " + std::to_string(layer), name});
    setPart(1);
}

std::size_t LayerController::layerIndex(const std::string &id) const
{
    return indexOf(layerId(part_, id));
}

int LayerController::numberOf(const Control &knob) const
{
    return knob.index == kNone ? knob.target - lcxl3::kKnobs : -1;
}

bool LayerController::factoryEnvelope(const Control &control) const
{
    const auto mode = layerIndex("volumeEnv.mode");
    return control.target >= lcxl3::kKnobs + 16 && control.target < lcxl3::kKnobs + 20 &&
           device_.parameters[mode].display(values_[mode]) == "Factory";
}

void LayerController::setPart(int layer)
{
    SurfaceController::setPart(layer);
    for (std::size_t i = 0; i < kLayerKnobs.size(); ++i)
    {
        auto &knob = knobs_[kControllers + i];
        knob.index = layerIndex(kLayerKnobs[i].id);
        knob.title = "L" + std::to_string(layer) + " " + kLayerKnobs[i].title;
        showControl(knob);
    }
}

void LayerController::showPosition(int controller, int value)
{
    const auto i = static_cast<std::size_t>(controller);
    realtime_.at(i).value = value;
    showControl(knobs_[i]);
}

void LayerController::showUse(int controller, const std::string &use)
{
    const auto i = static_cast<std::size_t>(controller);
    realtime_.at(i).use = use;
    knobs_[i].name = use.empty() ? "Not used" : use;
    showControl(knobs_[i]);
    showLights();
}

void LayerController::showValue(std::size_t index, int raw)
{
    SurfaceController::showValue(index, raw);
    const auto &id = device_.parameters[index].id;
    if (index == layerIndex("volumeEnv.mode"))
        for (const auto &knob : knobs_)
            showControl(knob);
    if (index == layerIndex("volumeEnv.mode") || id.ends_with(".instrument"))
        showLights();
}

void LayerController::turn(Control &knob, int steps)
{
    const int number = numberOf(knob);
    if (number < 0)
    {
        if (!factoryEnvelope(knob))
            SurfaceController::turn(knob, steps);
        return;
    }
    if (!editable() || !state_.live)
        return;
    const int value = realtime_[static_cast<std::size_t>(number)].value;
    if (const int next = std::clamp(value + steps, 0, 127); next != value)
        emit controllerTurned(number, next);
}

void LayerController::showControl(const Control &control)
{
    if (const int number = numberOf(control); number >= 0)
        showTexts(control.target, control.title, control.name,
                  state_.voice ? std::to_string(realtime_[static_cast<std::size_t>(number)].value) : "-");
    else if (state_.voice && factoryEnvelope(control))
        showTexts(control.target, control.title, control.name, "Factory");
    else
        SurfaceController::showControl(control);
}

void LayerController::pressUpper(int button)
{
    if (!editable() || button > 3)
        return;
    const int by = button % 2 ? 1 : -1;
    const auto title = "Layer " + std::to_string(part_);
    if (button >= 2)
        return step(layerIndex("filter.type"), by, title, "Filter type");
    emit instrumentStepped(by);
    showOverlay(title, "Instrument", instrumentName ? instrumentName() : "");
}

void LayerController::showPartLights()
{
    const auto lit = [&](int control, lcxl3::Color color, bool bright = true) {
        light(control, !state_.voice ? surface::kOff : bright ? color : surface::dimmed(color));
    };
    for (std::size_t i = 0; i < knobs_.size(); ++i)
        if (i < kControllers)
            lit(knobs_[i].target, surface::kGreen, !realtime_[i].use.empty());
        else
            lit(knobs_[i].target, kLayerKnobs[i - kControllers].color, !factoryEnvelope(knobs_[i]));
    for (int i = 0; i < 8; ++i)
        lit(lcxl3::kUpperButtons + i, i < 2 ? surface::kBlue : i < 4 ? surface::kOrange : surface::kOff);
    // Layers without an instrument are grey.
    for (int layer = 1; layer <= kLayers; ++layer)
        lit(lcxl3::kLowerButtons + layer - 1,
            values_[indexOf(layerId(layer, "instrument"))] > 0 ? surface::kGreen : surface::kGrey, layer == part_);
}
