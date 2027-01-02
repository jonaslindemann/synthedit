// controllers_page.hpp - the realtime controllers A-L of E-mu's Proteus family: what each does in
// the preset, a knob to play it with and the value it starts at.
#pragma once

#include <QLabel>

#include "editor_page.hpp"
#include "knob.hpp"

class ControllersPage : public EditorPage {
    Q_OBJECT
public:
    static constexpr int kControllers = 12;
    explicit ControllersPage(const synth::DeviceDescription &device, QWidget *parent = nullptr);

    void setPosition(int controller, int value); // as if turned here
    void setLive(bool live);                     // does the synth have the voice shown?
    // After an edit: a new starting value is used at once.
    void valueEdited(std::size_t index);
    // After a whole voice was sent.
    void sendStartValues();

signals:
    void turned(int controller, int value); // for the synth, not a change of the voice
    void positionChanged(int controller, int value);
    void useChanged(int controller, const std::string &use); // in short; empty: none

protected:
    void valueShown(const std::string &id) override;

private:
    struct Controller {
        Knob *knob = nullptr;
        QSpinBox *number = nullptr;
        QLabel *uses = nullptr;
        QWidget *box = nullptr;
    };
    std::array<Controller, kControllers> all_{};
    bool outdated_ = false; // what the controllers do

    void show(int controller, int value); // without sending it
    void updateUses();
    std::string cordTarget(const std::string &layer, int cord, int depth) const;
    std::string label(const std::string &id) const;
};
