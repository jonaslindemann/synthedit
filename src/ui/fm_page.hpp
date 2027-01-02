// fm_page.hpp - editor page for Yamaha's 4-operator synths: shows one operator at a time.
#pragma once

#include <QButtonGroup>
#include <QGroupBox>
#include <QLabel>
#include <QStackedWidget>

#include "editor_page.hpp"
#include "fm_views.hpp"

class FmPage : public EditorPage {
    Q_OBJECT
public:
    explicit FmPage(const synth::DeviceDescription &device, QWidget *parent = nullptr);

    void select(int op); // 1-4

protected:
    void changeEvent(QEvent *event) override;
    void valueShown(const std::string &id) override;

signals:
    void selected(int op);

private:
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

    QWidget *buildVoice();
    QWidget *buildOperator(int op);
    void drawWaveforms();
    void updateAlgorithm();
    void updateOperator(int op);
};
