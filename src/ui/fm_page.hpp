// fm_page.hpp - editor page for Yamaha's 4-operator synths: shows one operator at a time.
#pragma once

#include <QButtonGroup>
#include <QGroupBox>
#include <QLabel>
#include <QStackedWidget>

#include <map>

#include "core/synthcore.hpp"
#include "fm_views.hpp"
#include "parameter_widget.hpp"

class FmPage : public QWidget {
    Q_OBJECT
public:
    explicit FmPage(const synth::DeviceDescription &device, QWidget *parent = nullptr);

    // Controls on this page, by the parameter's index in the description. Others are not here.
    const std::map<std::size_t, ParameterWidget *> &widgets() const
    {
        return widgets_;
    }
    // Updates the drawings; the controls are updated by their owner.
    void showValue(std::size_t index, int raw);
    void select(int op); // 1-4

protected:
    void changeEvent(QEvent *event) override;

signals:
    void edited(int index, int raw, int gesture); // in a drawing; see PatchEditor::setValue
    void selected(int op);

private:
    const synth::DeviceDescription &device_;
    std::map<std::string, std::size_t> indices_; // by parameter id
    std::vector<int> values_;                    // raw, by index
    std::map<std::size_t, ParameterWidget *> widgets_;
    AlgorithmView *algorithm_;
    std::vector<QComboBox *> waveforms_;
    QStackedWidget *details_;
    QButtonGroup *cards_;
    struct Operator {
        EnvelopeView *envelope;
        QGroupBox *frequency;
        OperatorCard *card;
    };
    std::array<Operator, 4> operators_{};

    ParameterWidget *control(const std::string &id, ParameterWidget::Style style = ParameterWidget::Style::Number);
    int value(const std::string &id) const;
    QWidget *buildVoice();
    QWidget *buildOperator(int op);
    void drawWaveforms();
    void updateAlgorithm();
    void updateOperator(int op);
};
