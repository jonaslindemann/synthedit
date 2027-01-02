#include <QApplication>
#include <QFile>
#include <QMessageBox>
#include <QStandardPaths>

#include "application.hpp"
#include "devices/proteus2000_driver.hpp"
#include "devices/yamaha4op_driver.hpp"
#include "midi/winmm_backend.hpp"

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName("synthedit");
    QApplication::setApplicationName("synthedit");
    try
    {
        synth::DriverRegistry registry;
        registry.add("yamaha4op", [](auto d, int channel, int) {
            return std::make_unique<synth::Yamaha4OpDriver>(std::move(d), channel);
        });
        registry.add("proteus2000", [](auto d, int channel, int deviceId) {
            return std::make_unique<synth::Proteus2000Driver>(std::move(d), deviceId, channel);
        });

        std::vector<SynthChoice> synths;
        for (const auto *name : {":/tx81z.json", ":/proteus2000.json"})
        {
            QFile file(name);
            if (!file.open(QIODevice::ReadOnly))
                throw std::runtime_error("missing device description");
            const auto device = std::make_shared<const synth::DeviceDescription>(
                synth::DeviceDescription::fromJson(nlohmann::json::parse(file.readAll().toStdString())));
            synths.push_back({device, [device, registry](int channel, int deviceId) {
                                  return registry.create(device, channel, deviceId);
                              }});
        }
        QSettings settings;
        return runWindows(synths, synth::winmmBackend(), settings,
                          QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/library.sqlite");
    } catch (const std::exception &e)
    {
        QMessageBox::critical(nullptr, "synthedit", QString::fromStdString(e.what()));
        return 1;
    }
}
