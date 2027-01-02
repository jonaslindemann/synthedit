#include "application.hpp"

#include <QApplication>
#include <QDir>
#include <QFileInfo>

int runWindows(const std::vector<SynthChoice> &synths, const synth::MidiBackend &backend, QSettings &settings,
               const QString &libraryPath, const std::function<void(MainWindow &)> &created)
{
    std::vector<std::shared_ptr<const synth::DeviceDescription>> devices;
    for (const auto &s : synths)
        devices.push_back(s.device);
    for (;;)
    {
        const auto id = settings.value("synth").toString().toStdString();
        auto chosen = std::find_if(synths.begin(), synths.end(), [&](const auto &s) { return s.device->id == id; });
        if (chosen == synths.end())
            chosen = synths.begin();
        MainWindow window(chosen->device, chosen->makeDriver, backend);
        window.offerSynths(devices);
        const auto names = QFileInfo(libraryPath).dir().filePath(QString::fromStdString(chosen->device->id));
        window.openPresetNames(names + ".presets.json");
        window.openInstrumentNames(names + ".instruments.json");
        window.loadSettings(settings);
        window.openLibrary(libraryPath);
        if (created)
            created(window);
        window.show();
        const int result = QApplication::exec();
        window.saveSettings(settings);
        if (window.nextSynth().isEmpty())
            return result;
        settings.setValue("synth", window.nextSynth());
    }
}
