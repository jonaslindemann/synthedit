// fm_controller.hpp - what the knobs, faders and buttons of a Launch Control XL 3 do for
// Yamaha's 4-operator synths, and what its lights and display show.
#pragma once

#include <QElapsedTimer>
#include <QObject>

#include <map>

#include "controllers/launch_control_xl3.hpp"

class FmController : public QObject {
    Q_OBJECT
public:
    explicit FmController(const synth::DeviceDescription &device, QObject *parent = nullptr);

    static std::vector<synth::Bytes> startMessages();
    static std::vector<synth::Bytes> endMessages();

    // A message from the controller.
    void handle(const synth::Bytes &message);
    // The controller was disconnected.
    void stop();
    // False until it has answered, and while one of the user's own modes is chosen on it.
    bool active() const
    {
        return active_;
    }

    struct State {
        bool voice = false;  // there is one
        bool locked = false; // it cannot be edited now
        bool comparing = false, canCompare = false, canUndo = false, canRedo = false, canRead = false;
        std::string name; // of the voice shown
        bool operator==(const State &) const = default;
    };
    void setState(const State &state);
    void showValue(std::size_t index, int raw);
    void setOperator(int op);

signals:
    void send(int key, const synth::Bytes &message); // see ControllerPort
    void activeChanged(bool active);
    void edited(int index, int raw, int gesture); // see PatchEditor::setValue
    void operatorSelected(int op);
    void compareClicked();
    void undoClicked();
    void redoClicked();
    void readClicked();

private:
    struct Control {
        int target = 0; // number on the controller
        std::size_t index = 0;
        int op = 0; // 0: of the whole voice
        std::string title, name;
        // Faders only: where it was last, and whether it has reached the value.
        std::optional<int> position;
        bool caught = false;
    };
    const synth::DeviceDescription &device_;
    std::vector<int> values_; // raw, by index
    std::vector<Control> knobs_, faders_;
    std::array<std::size_t, 4> waveforms_{}; // indices, by operator
    std::size_t algorithm_ = 0;
    State state_;
    int operator_ = 1;
    bool active_ = false;
    int gesture_ = 0;
    const Control *moved_ = nullptr; // by the last edit
    QElapsedTimer sinceMove_;
    std::map<int, synth::Bytes> sent_; // by key, to send only what changes

    std::size_t indexOf(const std::string &id) const;
    void turn(Control &knob, int steps);
    void slide(Control &fader, int position);
    void press(int button);
    void edit(const Control &control, int raw);
    void stepWaveform(int op, int step);

    void update(int key, const synth::Bytes &message);
    void showTexts(int target, const std::string &title, const std::string &name, const std::string &value);
    void showControl(const Control &control);
    void showOverlay(const std::string &title, const std::string &name, const std::string &value);
    void showAll();
    void showLights();
    void showName();
};
