// Drives the real window against a simulated Proteus 2000; needs no hardware.
#include <QAction>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>

#include <fstream>

#include "devices/yamaha4op_driver.hpp"
#include "fake_proteus2000.hpp"
#include "ui/application.hpp"
#include "ui/layer_page.hpp"

using namespace synth;

class TestUiProteus : public QObject {
    Q_OBJECT

    std::shared_ptr<const DeviceDescription> device_, tx81z_;
    MidiBackend backend_;
    DriverFactory makeDriver_;
    std::unique_ptr<MainWindow> window_;
    FakeProteus2000 *synth_ = nullptr; // belongs to the window's MIDI thread: look only when it is idle

    static std::shared_ptr<const DeviceDescription> load(const char *path)
    {
        std::ifstream in(path);
        return std::make_shared<const DeviceDescription>(DeviceDescription::fromJson(nlohmann::json::parse(in)));
    }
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
    int shown(const char *parameter)
    {
        return control<QSpinBox>(parameter)->value();
    }
    void click(const char *name)
    {
        auto *button = find<QPushButton>(name);
        button->click();
        QVERIFY(!button->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(button->isEnabled(), 20000);
    }
    QString message()
    {
        return find<QLabel>("message")->text();
    }
    // Reads again: does the synth have the window's voice?
    bool agrees()
    {
        click("read");
        return message().startsWith("Changes are sent");
    }

private slots:
    void initTestCase()
    {
        device_ = load(PROTEUS2000_JSON);
        tx81z_ = load(TX81Z_JSON);
        backend_.list = [] { return PortNames{{"Synth"}, {"Synth"}}; };
        backend_.open = [this](const std::string &, const std::string &,
                               SysexInbox &inbox) -> std::unique_ptr<MidiTransport> {
            auto synth = std::make_unique<FakeProteus2000>(device_, 18, 2, inbox);
            synth->loadsLate = true;
            synth_ = synth.get();
            return synth;
        };
        makeDriver_ = [this](int channel, int id) { return std::make_unique<Proteus2000Driver>(device_, id, channel); };
    }

    void init()
    {
        window_ = std::make_unique<MainWindow>(device_, makeDriver_, backend_, Millis(400));
        window_->askToSave = [] { return MainWindow::Answer::Discard; };
        window_->resize(1280, 800);
        window_->show();
        find<QSpinBox>("channel")->setValue(3);
        find<QSpinBox>("deviceId")->setValue(18);
    }

    void cleanup()
    {
        window_.reset();
    }

    void showsPreset()
    {
        click("read");
        QCOMPARE(find<QLineEdit>("voiceName")->text(), "usr:0");
        auto *tabs = find<QTabWidget>("pages");
        QCOMPARE(tabs->count(), 6);
        QCOMPARE(tabs->tabText(0), "Layers");
        // Every parameter has its control.
        for (const auto &p : device_->parameters)
            QVERIFY2(window_->findChild<ParameterWidget *>(QString::fromStdString(p.id)), p.id.c_str());
        // Nothing that this synth cannot do.
        for (const char *name : {"readBank", "writeBank", "initBank"})
            QVERIFY(!find<QAction>(name)->isVisible());
        // Names in number boxes can be typed.
        auto *chorus = control<QSpinBox>("layer1.chorus");
        QCOMPARE(chorus->text(), "Off");
        chorus->setValue(7);
        QCOMPARE(chorus->text(), "7");
        chorus->findChild<QLineEdit *>()->setText("off");
        QTest::keyClick(chorus, Qt::Key_Return);
        QCOMPARE(chorus->value(), 0);
        if (const auto path = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !path.isEmpty())
        {
            for (int i = 0; i < tabs->count(); ++i)
            {
                tabs->setCurrentIndex(i);
                QTest::qWait(50);
                QVERIFY(window_->grab().save(path + QString::number(i) + ".png"));
            }
            tabs->setCurrentIndex(0);
            if (const auto file = qEnvironmentVariable("SYNTHEDIT_PRESET"); !file.isEmpty())
                QVERIFY(window_->openFile(file));
            QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 20000);
            for (int i = 0; i < 3; ++i)
            {
                find<QTabBar>("layerSections")->setCurrentIndex(i);
                QTest::qWait(50);
                QVERIFY(window_->grab().save(path + "layers" + QString::number(i) + ".png"));
            }
            find<QTabBar>("layerSections")->setCurrentIndex(0);
            find<QTabBar>("envelopes1")->setCurrentIndex(1);
            QTest::qWait(50);
            QVERIFY(window_->grab().save(path + "layers3.png"));
        }
    }

    void saysWhatToCheck()
    {
        find<QSpinBox>("deviceId")->setValue(5);
        click("read");
        QVERIFY2(message().contains("device ID is 5"), qPrintable(message()));
    }

    void sendsEdits()
    {
        click("read");
        control<QSpinBox>("layer3.volume")->setValue(-20);
        control<QComboBox>("layer2.filter.type")->setCurrentIndex(3);
        control<QSpinBox>("layer4.cord24.amount")->setValue(-50);
        QVERIFY(agrees());
        QCOMPARE(synth_->heard.get("layer3.volume"), -20);
        QCOMPARE(synth_->heard.get("layer1.volume"), 0);
        QCOMPARE(synth_->heard.get("layer4.cord24.amount"), -50);
        QCOMPARE(synth_->editsOfStoredPresets, 0);
        // Edits are still heard after a whole preset was sent.
        click("send");
        QVERIFY2(!message().contains("correctly"), qPrintable(message()));
        control<QSpinBox>("layer3.volume")->setValue(-10);
        QVERIFY(agrees());
        QCOMPARE(synth_->heard.get("layer3.volume"), -10);
    }

    // The synth changes some values by itself; the window must know.
    void followsLimits()
    {
        click("read");
        control<QSpinBox>("layer2.velocityHigh")->setValue(100);
        control<QSpinBox>("layer2.velocityLowFade")->setValue(60);
        QVERIFY(agrees());
        control<QSpinBox>("layer2.velocityLow")->setValue(70);
        QCOMPARE(shown("layer2.velocityLowFade"), 30);
        QVERIFY(agrees());
        control<QSpinBox>("layer2.velocityLow")->setValue(110);
        QCOMPARE(shown("layer2.velocityHigh"), 110);
        QCOMPARE(shown("layer2.velocityLowFade"), 0);
        control<QSpinBox>("layer2.velocityLowFade")->setValue(5); // no room
        QCOMPARE(shown("layer2.velocityLowFade"), 0);
        QVERIFY(agrees());
        // One edit is one undo step, whatever it changed.
        find<QAction>("undo")->trigger();
        QCOMPARE(shown("layer2.velocityHigh"), 100);
        QCOMPARE(shown("layer2.velocityLowFade"), 30);
        find<QAction>("undo")->trigger();
        QCOMPARE(shown("layer2.velocityLowFade"), 60);
        QVERIFY(agrees());

        auto *slider = control<QSlider>("arp.keyLow");
        control<QSpinBox>("arp.keyHigh")->setValue(60);
        slider->setSliderDown(true);
        for (const int key : {20, 50, 70, 90, 40})
            slider->setValue(key);
        slider->setSliderDown(false);
        QCOMPARE(shown("arp.keyHigh"), 90);
        QVERIFY(agrees());
        find<QAction>("undo")->trigger();
        QCOMPARE(shown("arp.keyLow"), 0);
        QCOMPARE(shown("arp.keyHigh"), 60);
        QVERIFY(agrees());
    }

    void editsLayers()
    {
        click("read");
        auto *card = find<LayerCard>("layerCard2");
        QCOMPARE(card->accessibleDescription(), "Not used");
        card->click();
        auto *volume = find<QWidget>("layer2.volume");
        QVERIFY(volume->isVisible() && !find<QWidget>("layer1.volume")->isVisible());
        control<QSpinBox>("layer2.instrument")->setValue(172);
        QVERIFY(card->accessibleDescription().startsWith("No. 172, 0 dB"));

        // The volume envelope is the instrument's own until another mode is chosen.
        auto *view = find<StageEnvelopeView>("layer2.volumeEnv.view");
        QVERIFY(!control<QSpinBox>("layer2.volumeEnv.decay1Rate")->isEnabled());
        control<QComboBox>("layer2.volumeEnv.mode")->setCurrentText("Time-based");
        QVERIFY(control<QSpinBox>("layer2.volumeEnv.decay1Rate")->isEnabled());

        const auto drag = [](StageEnvelopeView *v, StageEnvelope::Stage stage, const QPoint &by) {
            const auto from = v->point(stage).toPoint();
            QTest::mousePress(v, Qt::LeftButton, {}, from);
            QTest::mouseMove(v, from + by / 2);
            QTest::mouseMove(v, from + by);
            QTest::mouseRelease(v, Qt::LeftButton, {}, from + by);
        };
        drag(view, StageEnvelope::Attack1, {20, -60});
        const int rate = shown("layer2.volumeEnv.attack1Rate"), level = shown("layer2.volumeEnv.attack1Level");
        QVERIFY(rate > 20 && rate < 127 && level > 20 && level < 100);
        QCOMPARE(shown("layer2.volumeEnv.attack2Rate"), 0);
        QVERIFY(agrees());
        QCOMPARE(synth_->heard.get("layer2.volumeEnv.attack1Rate"), rate);
        find<QAction>("undo")->trigger(); // one drag, one step
        QCOMPARE(shown("layer2.volumeEnv.attack1Rate"), 0);
        QCOMPARE(shown("layer2.volumeEnv.attack1Level"), 0);

        // The others go below 0. The choice stays when another layer is selected.
        find<QTabBar>("envelopes2")->setCurrentIndex(1);
        drag(find<StageEnvelopeView>("layer2.filterEnv.view"), StageEnvelope::Release2, {10, 30});
        QVERIFY(shown("layer2.filterEnv.release2Level") < -10);
        find<LayerCard>("layerCard3")->click();
        QVERIFY(find<StageEnvelopeView>("layer3.filterEnv.view")->isVisible());
        find<QTabBar>("layerSections")->setCurrentIndex(2);
        QVERIFY(find<QWidget>("layer3.cord24.amount")->isVisible());
        QVERIFY(agrees());
    }

    void followsEffects()
    {
        click("read");
        control<QSpinBox>("fxB.feedback")->setValue(33);
        control<QSpinBox>("fxB.delay")->setValue(20); // this algorithm has none
        QCOMPARE(shown("fxB.delay"), 0);
        auto *algorithm = control<QComboBox>("fxB.algorithm");
        algorithm->setCurrentText("Delay");
        QCOMPARE(shown("fxB.delay"), 50);
        control<QSpinBox>("fxB.delay")->setValue(20);
        algorithm->setCurrentText("Delay Stereo");
        control<QSpinBox>("fxB.feedback")->setValue(34);
        QVERIFY(agrees());
        QCOMPARE(shown("fxB.delay"), 20);
        algorithm->setCurrentText("Chorus 1");
        QCOMPARE(shown("fxB.delay"), 0);
        QVERIFY(agrees());
        find<QAction>("undo")->trigger();
        QCOMPARE(shown("fxB.delay"), 20);
        QVERIFY(agrees());
    }

    void listsPresets()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("names.json");
        window_->openPresetNames(path);
        auto *tabs = find<QTabWidget>("voicesTabs");
        QCOMPARE(tabs->tabText(tabs->currentIndex()), "Presets");
        auto *banks = find<QComboBox>("presetBank");
        auto *list = find<QListWidget>("presets");
        auto *button = find<QPushButton>("readNames");
        auto *again = find<QAction>("readNamesAgain");
        QCOMPARE(list->count(), 0);
        QVERIFY(button->isVisible());
        button->click();
        QVERIFY(!button->isVisible());
        QTRY_COMPARE_WITH_TIMEOUT(banks->count(), 12, 5000);
        QCOMPARE(list->count(), 128);
        // Presets can be loaded while the names arrive, and another bank can be chosen.
        emit list->itemClicked(list->item(0));
        list->setCurrentRow(0);
        banks->setCurrentIndex(11);
        emit banks->activated(11);
        QCOMPARE(list->item(127)->text(), "127");
        QTRY_VERIFY_WITH_TIMEOUT(again->isEnabled(), 30000);
        QCOMPARE(list->item(127)->text(), "127  rom:1023");
        QCOMPARE(list->item(126)->text(), "126  (no name)");
        list->setCurrentRow(127);
        emit list->itemClicked(list->item(127));
        QTRY_VERIFY_WITH_TIMEOUT(message().startsWith("Loaded voice Composer 7, 127."), 5000);
        QCOMPARE(find<QLineEdit>("voiceName")->text(), "rom:1023");
        control<QSpinBox>("layer1.volume")->setValue(-9);
        QVERIFY(agrees());
        // No such preset: the edited one stays.
        list->setCurrentRow(126);
        emit list->itemClicked(list->item(126));
        QTRY_VERIFY_WITH_TIMEOUT(message().contains("no such preset"), 5000);
        QCOMPARE(shown("layer1.volume"), -9);
        QVERIFY(agrees());
        if (const auto file = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !file.isEmpty())
            QVERIFY(window_->grab().save(file + "list.png"));

        // The names are kept; those still missing can be read.
        init();
        window_->openPresetNames(path);
        banks = find<QComboBox>("presetBank");
        list = find<QListWidget>("presets");
        QCOMPARE(banks->count(), 12);
        QVERIFY(find<QPushButton>("readNames")->isVisible());
        banks->setCurrentIndex(11);
        QCOMPARE(list->item(127)->text(), "127  rom:1023");
        QVERIFY(!find<QPushButton>("readNames")->isVisible());
        // Again: those shown disappear first.
        find<QAction>("readNamesAgain")->trigger();
        QCOMPARE(list->item(127)->text(), "127");
        QTRY_VERIFY_WITH_TIMEOUT(find<QAction>("readNamesAgain")->isEnabled(), 30000);
        QCOMPARE(list->item(127)->text(), "127  rom:1023");

        find<QSpinBox>("deviceId")->setValue(5);
        find<QAction>("readNamesAgain")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(message().contains("device ID is 5"), 5000);
        QVERIFY(find<QPushButton>("readNames")->isVisible());
    }

    void savesFiles()
    {
        QTemporaryDir dir;
        click("read");
        control<QSpinBox>("layer1.volume")->setValue(-5);
        QVERIFY(window_->saveFile(dir.filePath("one.syx")));
        control<QSpinBox>("layer1.volume")->setValue(-6);
        QVERIFY(window_->openFile(dir.filePath("one.syx")));
        QCOMPARE(shown("layer1.volume"), -5);
        QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 20000);
        // As many as a bank of the synth has, changed and saved.
        QByteArray bank;
        QFile one(dir.filePath("one.syx")), many(dir.filePath("many.syx"));
        QVERIFY(one.open(QIODevice::ReadOnly) && many.open(QIODevice::WriteOnly));
        many.write(one.readAll().repeated(128));
        many.close();
        QVERIFY(window_->openFile(many.fileName()));
        QCOMPARE(find<QListWidget>("bankVoices")->count(), 128);
        emit find<QListWidget>("bankVoices")->itemActivated(find<QListWidget>("bankVoices")->item(3));
        QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 20000);
        control<QSpinBox>("layer1.volume")->setValue(-7);
        QVERIFY(window_->saveBankFile(dir.filePath("changed.syx")));
        QVERIFY(window_->openFile(dir.filePath("changed.syx")));
        QCOMPARE(find<QListWidget>("bankVoices")->count(), 128);
        // The library takes them too.
        window_->openLibrary(dir.filePath("library.sqlite"));
        window_->importVoices({dir.filePath("changed.syx")});
        QVERIFY2(message().startsWith("Imported 2 new voices"), qPrintable(message()));
        window_.reset(); // closes the library before its folder goes
    }

    void switchesSynths()
    {
        window_.reset();
        QTemporaryDir dir;
        QSettings settings(dir.filePath("s.ini"), QSettings::IniFormat);
        settings.setValue("midi/channel", 4); // from before there were several synths
        const DriverFactory yamaha = [this](int channel, int) {
            return std::make_unique<Yamaha4OpDriver>(tx81z_, channel);
        };
        QStringList titles;
        QList<int> channels;
        const auto created = [&](MainWindow &w) {
            titles << w.windowTitle();
            channels << w.findChild<QSpinBox *>("channel")->value();
            auto *id = w.findChild<QSpinBox *>("deviceId");
            QTimer::singleShot(0, &w, [&, id, window = &w] {
                switch (titles.size())
                {
                case 1:
                    window->findChild<QSpinBox *>("channel")->setValue(6);
                    window->findChild<QAction *>("emu.proteus2000")->trigger();
                    break;
                case 2:
                    id->setValue(18); // only this synth has one
                    window->findChild<QSpinBox *>("channel")->setValue(2);
                    window->findChild<QAction *>("yamaha.tx81z")->trigger();
                    break;
                default:
                    window->close();
                }
            });
        };
        runWindows({{tx81z_, yamaha}, {device_, makeDriver_}}, backend_, settings, dir.filePath("library.sqlite"),
                   created);
        QCOMPARE(titles.size(), 3);
        QCOMPARE(channels, QList<int>({5, 6, 6})); // a new synth starts with the last connection
        QVERIFY(titles[0].contains("TX81Z") && titles[1].contains("Proteus 2000") && titles[2].contains("TX81Z"));
        QCOMPARE(settings.value("emu.proteus2000/deviceId").toInt(), 18);
    }
};

QTEST_MAIN(TestUiProteus)
#include "test_ui_proteus.moc"
