#include "editor_page.hpp"

EditorPage::EditorPage(const synth::DeviceDescription &device, QWidget *parent)
    : QWidget(parent), device_(device), values_(device.parameters.size())
{
    for (std::size_t i = 0; i < device.parameters.size(); ++i)
    {
        indices_[device.parameters[i].id] = i;
        values_[i] = device.parameters[i].min;
    }
}

int EditorPage::value(const std::string &id) const
{
    return values_[indices_.at(id)];
}

ParameterWidget *EditorPage::control(const std::string &id, ParameterWidget::Style style)
{
    const auto index = indices_.at(id);
    auto *widget = new ParameterWidget(device_.parameters[index], style);
    widgets_[index] = widget;
    return widget;
}

void EditorPage::showValue(std::size_t index, int raw)
{
    values_.at(index) = raw;
    valueShown(device_.parameters[index].id);
}
