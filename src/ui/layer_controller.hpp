// layer_controller.hpp - Launch Control XL 3 for E-mu's Proteus family.
#pragma once

#include <functional>

#include "surface_controller.hpp"

// Knobs, by row: the realtime controllers A-H; I-L, then filter and LFOs of the selected layer; its
// volume and filter envelopes. Faders: volume and pan of all layers. Upper buttons: instrument and
// filter type of the selected layer; lower: layers and commands.
class LayerController : public SurfaceController {
    Q_OBJECT
public:
    explicit LayerController(const synth::DeviceDescription &device, QObject *parent = nullptr);

    // A realtime controller, 0-11: where it is and what it does, empty if nothing.
    void showPosition(int controller, int value);
    void showUse(int controller, const std::string &use);
    void setPart(int layer) override;
    void showValue(std::size_t index, int raw) override;

    std::function<std::string()> instrumentName; // of the selected layer

signals:
    void controllerTurned(int controller, int value);
    void instrumentStepped(int step); // of the selected layer

protected:
    void turn(Control &knob, int steps) override;
    void pressUpper(int button) override;
    void showControl(const Control &control) override;
    void showPartLights() override;

private:
    static constexpr int kControllers = 12, kLayers = 4;
    struct Realtime {
        int value = 0;
        std::string use;
    };
    std::array<Realtime, kControllers> realtime_;

    int numberOf(const Control &knob) const; // of a realtime controller, or -1
    // The volume envelope is the instrument's own, so its rates have no effect.
    bool factoryEnvelope(const Control &control) const;
    std::size_t layerIndex(const std::string &id) const; // in the selected layer
};
