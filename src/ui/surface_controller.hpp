// surface_controller.hpp - what the knobs, faders and buttons of a Launch Control XL 3 do for any
// synth, and what its lights and display show. What belongs to which control is up to the classes
// derived from this one.
#pragma once

#include <QElapsedTimer>
#include <QObject>

#include <map>

#include "controllers/launch_control_xl3.hpp"

namespace surface {

inline constexpr synth::lcxl3::Color kGreen{0, 127, 60}, kOrange{127, 60, 0}, kBlue{0, 70, 127}, kGrey{60, 60, 90},
    kOff{};
synth::lcxl3::Color dimmed(synth::lcxl3::Color c);

} // namespace surface

class SurfaceController : public QObject {
    Q_OBJECT
public:
    explicit SurfaceController(const synth::DeviceDescription &device, QObject *parent = nullptr);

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
        bool live = false;   // the synth has it
        bool comparing = false, canCompare = false, canUndo = false, canRedo = false, canRead = false;
        std::string name; // of the voice shown
        bool operator==(const State &) const = default;
    };
    void setState(const State &state);
    virtual void showValue(std::size_t index, int raw);
    // An operator or layer, from 1. Controls that belong to another one select theirs when moved.
    virtual void setPart(int part);

signals:
    void send(int key, const synth::Bytes &message); // see ControllerPort
    void activeChanged(bool active);
    void edited(int index, int raw, int gesture); // see PatchEditor::setValue
    void partSelected(int part);
    void compareClicked();
    void undoClicked();
    void redoClicked();
    void readClicked();

protected:
    struct Control {
        int target = 0; // number on the controller
        std::size_t index = 0;
        int part = 0; // 0: selects none
        std::string title, name;
        // Faders only: where it was last, and whether it has reached the value.
        std::optional<int> position;
        bool caught = false;
    };
    const synth::DeviceDescription &device_;
    std::vector<int> values_;             // raw, by index
    std::vector<Control> knobs_, faders_; // 24 and 8
    State state_;
    int part_ = 1;

    virtual void turn(Control &knob, int steps);
    virtual void pressUpper(int button) = 0; // 0-7
    virtual void showControl(const Control &control);
    virtual void showPartLights() = 0; // all but those of the commands

    std::size_t indexOf(const std::string &id) const;
    std::string text(std::size_t index, int raw) const; // as shown to the user
    void edit(const Control &control, int raw);
    bool editable() const
    {
        return state_.voice && !state_.locked;
    }
    // By a button: to the next or previous value, which then appears.
    void step(std::size_t index, int step, const std::string &title, const std::string &name);

    void light(int control, synth::lcxl3::Color color);
    void showTexts(int target, const std::string &title, const std::string &name, const std::string &value);
    void showOverlay(const std::string &title, const std::string &name, const std::string &value);
    void showLights();

private:
    bool active_ = false;
    int gesture_ = 0;
    const Control *moved_ = nullptr; // by the last edit
    QElapsedTimer sinceMove_;
    std::map<int, synth::Bytes> sent_; // by key, to send only what changes

    void slide(Control &fader, int position);
    void press(int button);
    void update(int key, const synth::Bytes &message);
    void showAll();
    void showName();
};
