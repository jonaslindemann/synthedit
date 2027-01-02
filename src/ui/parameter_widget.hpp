// parameter_widget.hpp - control for one parameter, chosen from its description.
#pragma once

#include <QComboBox>
#include <QSlider>
#include <QSpinBox>

#include "core/synthcore.hpp"

// A list for named values, otherwise a number box, if wanted with a slider or a knob.
class NumberBox;

class ParameterWidget : public QWidget {
    Q_OBJECT
public:
    enum class Style {
        SliderAndNumber,
        Number,
        KnobAboveNumber,
        KnobAndNumber // side by side
    };
    explicit ParameterWidget(const synth::ParameterDef &def, Style style = Style::SliderAndNumber,
                             QWidget *parent = nullptr);

    // Identifies one drag with the mouse, here or elsewhere.
    static int newGesture();

    // Shows a raw value without reporting an edit.
    void setValue(int raw);
    // For a parameter whose scale depends on another one. The description must outlive this.
    void setScale(const synth::Scale *scale);

signals:
    void edited(int raw, int gesture); // gesture: see PatchEditor::setValue

protected:
    // Keeps the mouse wheel for scrolling unless the control has focus.
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    synth::ParameterDef def_;
    int displayOffset_;
    int gesture_ = 0;
    QComboBox *combo_ = nullptr;
    QAbstractSlider *slider_ = nullptr; // or a knob
    NumberBox *spin_ = nullptr;
};
