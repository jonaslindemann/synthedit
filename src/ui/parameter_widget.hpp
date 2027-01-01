// parameter_widget.hpp - control for one parameter, chosen from its description.
#pragma once

#include <QComboBox>
#include <QSlider>
#include <QSpinBox>

#include "core/synthcore.hpp"

// A list for named values, otherwise a slider with a number box.
class ParameterWidget : public QWidget {
    Q_OBJECT
public:
    explicit ParameterWidget(const synth::ParameterDef &def, QWidget *parent = nullptr);

    // Shows a raw value without reporting an edit.
    void setValue(int raw);

signals:
    void edited(int raw, int gesture); // gesture: see PatchEditor::setValue

protected:
    // Keeps the mouse wheel for scrolling unless the control has focus.
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    int min_, displayOffset_;
    int gesture_ = 0;
    QComboBox *combo_ = nullptr;
    QSlider *slider_ = nullptr;
    QSpinBox *spin_ = nullptr;
};
