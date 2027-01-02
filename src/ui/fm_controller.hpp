// fm_controller.hpp - Launch Control XL 3 for Yamaha's 4-operator synths.
#pragma once

#include "surface_controller.hpp"

// Knobs: two columns for each operator. Faders: levels, and some of the whole voice. Upper
// buttons: waveforms; lower: operators and commands.
class FmController : public SurfaceController {
    Q_OBJECT
public:
    explicit FmController(const synth::DeviceDescription &device, QObject *parent = nullptr);
    void showValue(std::size_t index, int raw) override;

protected:
    void pressUpper(int button) override;
    void showPartLights() override;

private:
    static std::string partName(int op);
    std::array<std::size_t, 4> waveforms_{}; // indices, by operator
    std::size_t algorithm_ = 0;
};
