// editor_page.hpp - what editor pages made for a kind of synth have in common.
#pragma once

#include <map>

#include "core/synthcore.hpp"
#include "parameter_widget.hpp"

class EditorPage : public QWidget {
    Q_OBJECT
public:
    explicit EditorPage(const synth::DeviceDescription &device, QWidget *parent = nullptr);

    // Controls on this page, by the parameter's index in the description. Others are not here.
    const std::map<std::size_t, ParameterWidget *> &widgets() const
    {
        return widgets_;
    }
    // Updates the drawings; the controls are updated by their owner.
    void showValue(std::size_t index, int raw);

signals:
    void edited(int index, int raw, int gesture); // in a drawing; see PatchEditor::setValue

protected:
    const synth::DeviceDescription &device_;

    bool has(const std::string &id) const
    {
        return indices_.contains(id);
    }
    int index(const std::string &id) const
    {
        return static_cast<int>(indices_.at(id));
    }
    int value(const std::string &id) const;
    const synth::ParameterDef &parameter(const std::string &id) const
    {
        return device_.parameters[indices_.at(id)];
    }
    // Makes the control for a parameter.
    ParameterWidget *control(const std::string &id, ParameterWidget::Style style = ParameterWidget::Style::Number);
    ParameterWidget *widget(const std::string &id) const
    {
        return widgets_.at(indices_.at(id));
    }
    virtual void valueShown(const std::string &id) = 0;

private:
    std::map<std::string, std::size_t> indices_; // by parameter id
    std::vector<int> values_;                    // raw, by index
    std::map<std::size_t, ParameterWidget *> widgets_;
};
