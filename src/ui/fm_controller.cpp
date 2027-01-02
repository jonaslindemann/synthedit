#include "fm_controller.hpp"

#include <algorithm>

#include "devices/yamaha4op_fm.hpp"

using namespace synth;

FmController::FmController(const DeviceDescription &device, QObject *parent) : SurfaceController(device, parent)
{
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
                                  indexOf("op" + std::to_string(op) + "." + id), op, partName(op), name});
    const std::array<std::array<const char *, 3>, 4> voice{{{"feedback", "OP4", "Feedback"},
                                                            {"lfo.speed", "LFO", "Speed"},
                                                            {"lfo.pitchDepth", "LFO", "Pitch depth"},
                                                            {"lfo.ampDepth", "LFO", "Amp depth"}}};
    for (int op = 1; op <= 4; ++op)
    {
        const auto prefix = "op" + std::to_string(op) + ".";
        const auto &[id, title, name] = voice[static_cast<std::size_t>(op - 1)];
        faders_.push_back({lcxl3::kFaders + op * 2 - 2, indexOf(prefix + "level"), op, partName(op), "Level"});
        faders_.push_back({lcxl3::kFaders + op * 2 - 1, indexOf(id), 0, title, name});
        waveforms_[static_cast<std::size_t>(op - 1)] = indexOf(prefix + "waveform");
    }
}

std::string FmController::partName(int op)
{
    return "OP" + std::to_string(op);
}

void FmController::pressUpper(int button)
{
    if (!editable())
        return;
    const int op = button / 2 + 1;
    emit partSelected(op);
    step(waveforms_[static_cast<std::size_t>(op - 1)], button % 2 ? 1 : -1, partName(op), "Waveform");
}

void FmController::showValue(std::size_t index, int raw)
{
    SurfaceController::showValue(index, raw);
    if (index == algorithm_)
        showLights();
}

// Carriers and modulators; the selected operator is brighter.
void FmController::showPartLights()
{
    const auto &algorithm = fm::algorithms()[static_cast<std::size_t>(std::clamp(values_[algorithm_], 0, 7))];
    const auto colorOf = [&](int op) {
        if (!state_.voice)
            return surface::kOff;
        const auto color = algorithm.isCarrier(op) ? surface::kGreen : surface::kOrange;
        return op == part_ ? color : surface::dimmed(color);
    };
    for (const auto &knob : knobs_)
        light(knob.target, colorOf(knob.part));
    for (int i = 0; i < 8; ++i)
        light(lcxl3::kUpperButtons + i, colorOf(i / 2 + 1));
    for (int op = 1; op <= 4; ++op)
        light(lcxl3::kLowerButtons + op - 1, colorOf(op));
}
