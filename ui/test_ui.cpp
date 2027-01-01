// Drives the real window against a simulated TX81Z; needs no hardware.
#include <QAction>
#include <QMenuBar>
#include <QTabWidget>
#include <QTest>

#include <fstream>

#include "fake_tx81z.hpp"
#include "main_window.hpp"

using namespace synth;

class TestUi : public QObject {
    Q_OBJECT

    std::shared_ptr<const DeviceDescription> device_;
    std::unique_ptr<MainWindow> window_;

    template <typename T> T *find(const char *name)
    {
        auto *w = window_->findChild<T *>(name);
        if (!w)
            qFatal("no widget %s", name);
        return w;
    }
    template <typename T> T *control(const char *parameter)
    {
        return find<QWidget>(parameter)->findChild<T *>();
    }
    void choose(const char *port)
    {
        find<QComboBox>("midiIn")->setCurrentText(port);
        find<QComboBox>("midiOut")->setCurrentText(port);
    }
    // Returns once the window has the synth's answer, or the failure.
    void read()
    {
        auto *button = find<QPushButton>("read");
        button->click();
        QVERIFY(!button->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(button->isEnabled(), 5000);
    }
    QString voice()
    {
        return find<QLabel>("voiceName")->text();
    }
    QAction *undo()
    {
        return window_->menuBar()->actions().front()->menu()->actions().front();
    }

private slots:
    void initTestCase()
    {
        std::ifstream in(TX81Z_JSON);
        device_ = std::make_shared<const DeviceDescription>(DeviceDescription::fromJson(nlohmann::json::parse(in)));
    }

    void init()
    {
        MidiBackend backend;
        backend.list = [] { return PortNames{{"Other in", "Synth", "Silent"}, {"GS", "Synth", "Silent", "Broken"}}; };
        backend.open = [d = device_](const std::string &, const std::string &out,
                                     SysexInbox &inbox) -> std::unique_ptr<MidiTransport> {
            if (out == "Broken")
                throw std::runtime_error("cannot open port");
            auto synth = std::make_unique<FakeTx81z>(d, 2, inbox);
            synth->silent = out == "Silent";
            synth->patch.setName("LatelyTest");
            synth->patch.set("op1.level", 90);
            synth->patch.set("op1.waveform", 4);
            synth->patch.set("algorithm", 4);
            return synth;
        };
        window_ = std::make_unique<MainWindow>(
            device_, [d = device_](int ch) { return std::make_unique<Yamaha4OpDriver>(d, ch); }, backend, Millis(400));
        window_->resize(1280, 800);
        window_->show();
        find<QSpinBox>("channel")->setValue(3);
    }

    void cleanup()
    {
        window_.reset();
    }

    void choosesMatchingPorts()
    {
        QCOMPARE(find<QComboBox>("midiIn")->currentText(), "Synth");
        QCOMPARE(find<QComboBox>("midiOut")->currentText(), "Synth");
        choose("Silent");
        find<QPushButton>("refresh")->click();
        QCOMPARE(find<QComboBox>("midiIn")->currentText(), "Silent");
    }

    void showsVoice()
    {
        QVERIFY(!control<QSlider>("op1.level")->isEnabled());
        read();
        QCOMPARE(voice(), "LatelyTest");
        QVERIFY(control<QSlider>("op1.level")->isEnabled());
        QCOMPARE(control<QSlider>("op1.level")->value(), 90);
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 90);
        QCOMPARE(control<QSpinBox>("algorithm")->value(), 5); // shown as 1-8
        QCOMPARE(control<QComboBox>("op1.waveform")->currentText(), "W5");
        QVERIFY(!undo()->isEnabled()); // showing a voice is not an edit
        if (const auto path = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !path.isEmpty())
        {
            auto *tabs = window_->findChild<QTabWidget *>();
            for (int i = 0; i < tabs->count(); ++i)
            {
                tabs->setCurrentIndex(i);
                QTest::qWait(50);
                QVERIFY(window_->grab().save(path + QString::number(i) + ".png"));
            }
        }
    }

    // Reading again shows what the synth really holds.
    void sendsEditsAndUndo()
    {
        read();
        control<QSpinBox>("op1.level")->setValue(40);
        control<QComboBox>("op1.waveform")->setCurrentIndex(1);
        QCOMPARE(control<QSlider>("op1.level")->value(), 40);
        read();
        QCOMPARE(control<QSlider>("op1.level")->value(), 40);
        QCOMPARE(control<QComboBox>("op1.waveform")->currentText(), "W2");

        control<QSpinBox>("algorithm")->setValue(8);
        undo()->trigger();
        QCOMPARE(control<QSpinBox>("algorithm")->value(), 5);
        read();
        QCOMPARE(control<QSpinBox>("algorithm")->value(), 5);
    }

    void dragIsOneUndoStep()
    {
        read();
        auto *slider = control<QSlider>("op1.level");
        slider->setSliderDown(true);
        for (int v = 89; v >= 20; --v)
            slider->setValue(v);
        slider->setSliderDown(false);
        slider->setValue(19);
        undo()->trigger();
        QCOMPARE(slider->value(), 20);
        undo()->trigger();
        QCOMPARE(slider->value(), 90);
        QVERIFY(!undo()->isEnabled());
        read();
        QCOMPARE(slider->value(), 90);
    }

    void reportsFailures()
    {
        read();
        choose("Silent");
        read();
        QVERIFY(find<QLabel>("message")->text().contains("channel is 3"));
        QVERIFY(!control<QSlider>("op1.level")->isEnabled());
        find<QComboBox>("midiOut")->setCurrentText("Broken");
        read();
        QCOMPARE(find<QLabel>("message")->text(), "cannot open port");
        choose("Synth");
        read();
        QCOMPARE(voice(), "LatelyTest");
        QVERIFY(control<QSlider>("op1.level")->isEnabled());
    }

    void closesWithEditsQueued()
    {
        read();
        for (const char *id : {"op1.level", "op2.level", "op3.level", "op4.level"})
            control<QSpinBox>(id)->setValue(50);
        window_.reset(); // must neither hang nor crash
    }
};

QTEST_MAIN(TestUi)
#include "test_ui.moc"
