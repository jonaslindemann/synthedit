#include <QApplication>
#include <QFile>
#include <QMessageBox>
#include <QStandardPaths>

#include "main_window.hpp"
#include "midi/winmm_backend.hpp"
#include "devices/yamaha4op_driver.hpp"

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName("synthedit");
    QApplication::setApplicationName("synthedit");
    try
    {
        QFile file(":/tx81z.json");
        if (!file.open(QIODevice::ReadOnly))
            throw std::runtime_error("missing device description");
        const auto device = std::make_shared<const synth::DeviceDescription>(
            synth::DeviceDescription::fromJson(nlohmann::json::parse(file.readAll().toStdString())));
        synth::DriverRegistry registry;
        registry.add("yamaha4op", [](auto d, int channel) {
            return std::make_unique<synth::Yamaha4OpDriver>(std::move(d), channel);
        });

        MainWindow window(device, [&](int channel) { return registry.create(device, channel); }, synth::winmmBackend());
        QSettings settings;
        window.loadSettings(settings);
        window.openLibrary(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/library.sqlite");
        window.show();
        const int result = QApplication::exec();

        window.saveSettings(settings);
        return result;
    } catch (const std::exception &e)
    {
        QMessageBox::critical(nullptr, "synthedit", QString::fromStdString(e.what()));
        return 1;
    }
}
