// Drives the real window against a simulated TX81Z; needs no hardware.
#include <QAction>
#include <QMenuBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>

#include <fstream>
#include <mutex>

#include "fake_tx81z.hpp"
#include "main_window.hpp"

using namespace synth;

class TestUi : public QObject {
    Q_OBJECT

    std::shared_ptr<const DeviceDescription> device_;
    std::unique_ptr<MainWindow> window_;
    std::mutex mutex_;
    std::vector<Bytes> played_; // short messages the synth received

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
    std::vector<Bytes> played()
    {
        const std::lock_guard lock(mutex_);
        return std::exchange(played_, {});
    }
    // Waits for the synth to receive exactly these messages.
    bool plays(const std::vector<Bytes> &expected)
    {
        std::vector<Bytes> got;
        const bool enough = QTest::qWaitFor(
            [&] {
                for (auto &m : played())
                    got.push_back(std::move(m));
                return got.size() >= expected.size();
            },
            2000);
        QTest::qWait(20);
        return enough && got == expected && played().empty();
    }
    // A key by its position, as Windows reports it. Goes to the focused widget.
    void key(QEvent::Type type, quint32 scanCode, int key = 0, const QString &text = {},
             Qt::KeyboardModifiers modifiers = {}, bool repeat = false)
    {
        QKeyEvent event(type, key, modifiers, scanCode, 0, 0, text, repeat);
        auto *focus = QApplication::focusWidget();
        QCoreApplication::sendEvent(focus ? focus : window_.get(), &event);
    }
    void startPlaying()
    {
        window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        read();
        if (auto *focus = QApplication::focusWidget())
            focus->clearFocus();
        played();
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
        backend.open = [this, d = device_](const std::string &, const std::string &out,
                                           SysexInbox &inbox) -> std::unique_ptr<MidiTransport> {
            if (out == "Broken")
                throw std::runtime_error("cannot open port");
            auto synth = std::make_unique<FakeTx81z>(d, 2, inbox);
            synth->silent = out == "Silent";
            synth->onShortMessage = [this](Bytes m) {
                const std::lock_guard lock(mutex_);
                played_.push_back(std::move(m));
            };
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

    void playsComputerKeyboard()
    {
        constexpr auto Down = QEvent::KeyPress, Up = QEvent::KeyRelease;
        key(Down, 0x2C); // nothing may be sent before a voice is read
        startPlaying();

        // Z is the C of octave 3, S the C# above, P an E two octaves up.
        key(Down, 0x2C);
        key(Down, 0x2C, 0, {}, {}, true);
        key(Down, 0x1F);
        key(Up, 0x2C);
        key(Up, 0x1F);
        key(Down, 0x19);
        key(Up, 0x19);
        QVERIFY(
            plays({{0x92, 60, 100}, {0x92, 61, 100}, {0x82, 60, 64}, {0x82, 61, 64}, {0x92, 88, 100}, {0x82, 88, 64}}));

        // Comma and Q are the same note: one start, one stop.
        key(Down, 0x33);
        key(Down, 0x10);
        key(Up, 0x33);
        key(Up, 0x10);
        QVERIFY(plays({{0x92, 72, 100}, {0x82, 72, 64}}));

        // A note held across an octave change stops at its own pitch.
        key(Down, 0x2C);
        find<QSpinBox>("octave")->setValue(4);
        key(Up, 0x2C);
        key(Down, 0x35, Qt::Key_Slash, "/", Qt::KeypadModifier);
        QCOMPARE(find<QSpinBox>("octave")->value(), 3);
        QVERIFY(plays({{0x92, 60, 100}, {0x82, 60, 64}}));

        // Notes above the MIDI range are not sent.
        find<QSpinBox>("octave")->setValue(7);
        key(Down, 0x1B);
        key(Up, 0x1B);
        QVERIFY(plays({}));
    }

    void keyboardLeavesShortcutsAndNumbersAlone()
    {
        constexpr auto Down = QEvent::KeyPress, Up = QEvent::KeyRelease;
        startPlaying();
        key(Down, 0x2C, Qt::Key_Z, {}, Qt::ControlModifier);
        key(Up, 0x2C, Qt::Key_Z, {}, Qt::ControlModifier);

        auto *level = control<QSpinBox>("op1.level");
        find<QTabWidget>("pages")->setCurrentIndex(1);
        level->setFocus();
        level->selectAll();
        QVERIFY(level->hasFocus());
        key(Down, 0x04, Qt::Key_3, "3");
        key(Up, 0x04, Qt::Key_3, "3");
        key(Down, 0x04, Qt::Key_3, "3");
        key(Up, 0x04, Qt::Key_3, "3");
        QVERIFY(plays({}));
        key(Down, 0x2D, Qt::Key_X, "x"); // letters always play
        key(Up, 0x2D, Qt::Key_X, "x");
        QVERIFY(plays({{0x92, 62, 100}, {0x82, 62, 64}}));
        key(Down, 0x1C, Qt::Key_Return, "\r");
        key(Up, 0x1C, Qt::Key_Return, "\r");
        QCOMPARE(level->value(), 33);
        QVERIFY(!level->hasFocus());
        key(Down, 0x04, Qt::Key_3, "3"); // and now digits do too
        key(Up, 0x04, Qt::Key_3, "3");
        QVERIFY(plays({{0x92, 75, 100}, {0x82, 75, 64}}));
        QCOMPARE(level->value(), 33);
    }

    void playsWithTheMouse()
    {
        startPlaying();
        auto *piano = find<NoteKeyboard>("keyboard");
        const int w = piano->width() / 19, y = piano->height() - 5;
        QTest::mousePress(piano, Qt::LeftButton, {}, QPoint(w / 2, y));
        QMouseEvent move(QEvent::MouseMove, QPointF(w * 1.5, y), piano->mapToGlobal(QPointF(w * 1.5, y)), Qt::NoButton,
                         Qt::LeftButton, {});
        QCoreApplication::sendEvent(piano, &move);
        QTest::mouseRelease(piano, Qt::LeftButton, {}, QPoint(w * 3 / 2, y));
        QTest::mouseClick(piano, Qt::LeftButton, {}, QPoint(w, 5));
        QVERIFY(
            plays({{0x92, 60, 100}, {0x82, 60, 64}, {0x92, 62, 100}, {0x82, 62, 64}, {0x92, 61, 100}, {0x82, 61, 64}}));
    }

    void neverLeavesNotesHanging()
    {
        const std::vector<Bytes> onOff{{0x92, 60, 100}, {0x82, 60, 64}};
        startPlaying();
        key(QEvent::KeyPress, 0x2C);
        find<QCheckBox>("keyboardOn")->setChecked(false); // turned off
        QVERIFY(plays(onOff));
        QVERIFY(!find<NoteKeyboard>("keyboard")->isVisible());
        key(QEvent::KeyPress, 0x2C);
        QVERIFY(plays({}));

        find<QCheckBox>("keyboardOn")->setChecked(true);
        key(QEvent::KeyPress, 0x2C);
        read(); // reading again
        QVERIFY(plays(onOff));

        key(QEvent::KeyPress, 0x2C);
        QEvent deactivate(QEvent::WindowDeactivate); // another window in front
        QCoreApplication::sendEvent(window_.get(), &deactivate);
        QVERIFY(plays(onOff));

        key(QEvent::KeyPress, 0x2C);
        window_.reset(); // closing
        QVERIFY(plays(onOff));
    }

    void remembersSettings()
    {
        QTemporaryDir dir;
        QSettings settings(dir.filePath("s.ini"), QSettings::IniFormat);
        find<QSpinBox>("octave")->setValue(5);
        find<QCheckBox>("keyboardOn")->setChecked(false);
        choose("Silent");
        window_->saveSettings(settings);
        init();
        window_->loadSettings(settings);
        QCOMPARE(find<QSpinBox>("octave")->value(), 5);
        QCOMPARE(find<NoteKeyboard>("keyboard")->octave(), 5);
        QVERIFY(!find<QCheckBox>("keyboardOn")->isChecked());
        QCOMPARE(find<QComboBox>("midiIn")->currentText(), "Silent");
        QCOMPARE(find<QSpinBox>("channel")->value(), 3);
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
