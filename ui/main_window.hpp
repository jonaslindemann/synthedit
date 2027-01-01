// main_window.hpp - editor window for one synth, built from its description.
#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QThread>

#include "midi_worker.hpp"
#include "note_keyboard.hpp"
#include "parameter_widget.hpp"
#include "patch_editor.hpp"

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(std::shared_ptr<const synth::DeviceDescription> device, DriverFactory makeDriver,
               synth::MidiBackend backend, synth::Millis timeout = synth::Millis(3000));
    ~MainWindow() override;

    void loadSettings(const QSettings &settings);
    void saveSettings(QSettings &settings) const;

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
    QCheckBox *keyboardOn_;
    QSpinBox *octave_;
    NoteKeyboard *keyboard_;
    QThread thread_;
    MidiWorker *worker_;

    QWidget *buildConnectionBar();
    QWidget *buildPages();
    QWidget *buildKeyboard();
    Connection connection() const;
    void refreshPorts();
    void readVoice();
    void setReading(bool reading);
    void showFailure(const QString &message);
};
