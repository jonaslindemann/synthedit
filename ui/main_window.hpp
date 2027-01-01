// main_window.hpp - editor window for one synth, built from its description.
#pragma once

#include <QComboBox>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QSpinBox>
#include <QThread>

#include "midi_worker.hpp"
#include "parameter_widget.hpp"
#include "patch_editor.hpp"

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(std::shared_ptr<const synth::DeviceDescription> device, DriverFactory makeDriver,
               synth::MidiBackend backend, synth::Millis timeout = synth::Millis(3000));
    ~MainWindow() override;

    Connection connection() const;
    void setConnection(const Connection &connection);

private:
    std::shared_ptr<const synth::DeviceDescription> device_;
    synth::MidiBackend backend_;
    PatchEditor editor_;
    std::vector<ParameterWidget *> widgets_; // same order as device_->parameters
    QComboBox *in_, *out_;
    QSpinBox *channel_;
    QPushButton *read_;
    QLabel *name_, *message_;
    QWidget *pages_;
    QThread thread_;
    MidiWorker *worker_;

    QWidget *buildConnectionBar();
    QWidget *buildPages();
    void refreshPorts();
    void readVoice();
    void setReading(bool reading);
    void showFailure(const QString &message);
};
