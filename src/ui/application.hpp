// application.hpp - shows the window for one synth after the other.
#pragma once

#include "main_window.hpp"

struct SynthChoice {
    std::shared_ptr<const synth::DeviceDescription> device;
    synth::DriverFactory makeDriver;
};

// Starts with the synth used last and returns when the user closes the window. created: called
// with each window before it is shown.
int runWindows(const std::vector<SynthChoice> &synths, const synth::MidiBackend &backend, QSettings &settings,
               const QString &libraryPath, const std::function<void(MainWindow &)> &created = {});
