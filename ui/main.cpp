#include <QApplication>
#include <QFile>
#include <QMessageBox>
#include <QSettings>

#include "main_window.hpp"
#include "winmm_backend.hpp"
#include "yamaha4op_driver.hpp"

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
        window.setConnection({settings.value("midi/in").toString().toStdString(),
                              settings.value("midi/out").toString().toStdString(),
                              settings.value("midi/channel", 0).toInt()});
        window.restoreGeometry(settings.value("window/geometry").toByteArray());
        window.show();
        const int result = QApplication::exec();

        const auto c = window.connection();
        settings.setValue("midi/in", QString::fromStdString(c.in));
        settings.setValue("midi/out", QString::fromStdString(c.out));
        settings.setValue("midi/channel", c.channel);
        settings.setValue("window/geometry", window.saveGeometry());
        return result;
    } catch (const std::exception &e)
    {
        QMessageBox::critical(nullptr, "synthedit", QString::fromStdString(e.what()));
        return 1;
    }
}
