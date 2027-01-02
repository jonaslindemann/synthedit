// Drives the real window against a simulated TX81Z; needs no hardware.
#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QScreen>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <fstream>
#include <mutex>

#include "fake_lcxl3.hpp"
#include "fake_tx81z.hpp"
#include "ui/knob.hpp"
#include "ui/main_window.hpp"

using namespace synth;

class TestUi : public QObject {
    Q_OBJECT

    std::shared_ptr<const DeviceDescription> device_;
    std::unique_ptr<MainWindow> window_;
    int asked_ = 0;
    MainWindow::Answer answer_{};
    std::atomic<bool> firstVoiceDamaged_{false};
    // Done on the synth before the next note, as if on its front panel.
    enum class Panel {
        Nothing,
        StoreVoice,
        ProtectMemory,
        UnprotectMemory
    };
    std::atomic<Panel> panel_{Panel::Nothing};
    std::atomic<int> levelAtNote_{-1};   // op1.level of the synth when it last got a note
    std::unique_ptr<FakeLcxl3> surface_; // a controller
    bool surfaceThere_ = true;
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
    void send()
    {
        auto *button = find<QPushButton>("send");
        button->click();
        QVERIFY(!button->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(button->isEnabled(), 5000);
    }
    void rename(const QString &name)
    {
        auto *edit = find<QLineEdit>("voiceName");
        edit->setFocus();
        edit->selectAll();
        QTest::keyClicks(edit, name);
        QTest::keyClick(edit, Qt::Key_Return);
    }
    QString message()
    {
        return find<QLabel>("message")->text();
    }
    QString voice()
    {
        return find<QLineEdit>("voiceName")->text();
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
    QAction *action(const char *name)
    {
        auto *a = window_->findChild<QAction *>(name);
        if (!a)
            qFatal("no action %s", name);
        return a;
    }
    QAction *undo()
    {
        return action("undo");
    }
    void idle()
    {
        QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 9000);
    }
    QString tab()
    {
        auto *tabs = find<QTabWidget>("voicesTabs");
        return tabs->tabText(tabs->currentIndex());
    }
    void showTab(int index)
    {
        find<QTabWidget>("voicesTabs")->setCurrentIndex(index);
    }
    // Chooses from the menu of a right click on a row. Returns the item's text, or nothing if
    // it cannot be chosen.
    QString rightClick(QListWidget *list, int row, const char *name)
    {
        list->scrollToItem(list->item(row));
        emit list->customContextMenuRequested(list->visualItemRect(list->item(row)).center());
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu)
            qFatal("no menu");
        auto *a = menu->findChild<QAction *>(name);
        if (!a)
            qFatal("no menu item %s", name);
        const auto text = a->isEnabled() ? a->text() : QString();
        menu->close();
        a->trigger(); // does nothing if disabled
        idle();
        return text;
    }
    // Clicks a preset; bank 0 is A.
    void loadPreset(int bank, int number)
    {
        showTab(1);
        find<QComboBox>("presetBank")->setCurrentIndex(bank);
        auto *list = find<QListWidget>("presets");
        auto *item = list->item(number - 1);
        list->scrollToItem(item);
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(item).center());
        idle();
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
        backend.list = [this] {
            PortNames names{{"LCXL3 1", "Other in", "Synth", "Silent"}, {"LCXL3 1", "GS", "Synth", "Silent", "Broken"}};
            if (surfaceThere_)
            {
                names.inputs.push_back("MIDIIN2 (LCXL3 1)");
                names.outputs.push_back("MIDIOUT2 (LCXL3 1)");
            }
            return names;
        };
        window_.reset(); // before what it is connected to
        surface_ = std::make_unique<FakeLcxl3>();
        backend.openRaw = [this](const std::string &in, const std::string &out, FakeLcxl3::Receive receive) {
            if (in != "MIDIIN2 (LCXL3 1)" || out != "MIDIOUT2 (LCXL3 1)")
                throw std::runtime_error("wrong ports");
            return surface_->connect(std::move(receive));
        };
        backend.open = [this, d = device_](const std::string &, const std::string &out,
                                           SysexInbox &inbox) -> std::unique_ptr<MidiTransport> {
            if (out == "Broken")
                throw std::runtime_error("cannot open port");
            auto synth = std::make_unique<FakeTx81z>(d, 2, inbox);
            synth->silent = out == "Silent";
            synth->onShortMessage = [this, s = synth.get()](Bytes m) {
                levelAtNote_ = s->patch.get("op1.level");
                const auto action = panel_.exchange(Panel::Nothing);
                if (action == Panel::StoreVoice)
                {
                    auto bank = decodeVoices(s->driver, s->bankDump);
                    bank[2].setName("FROM PANEL");
                    s->bankDump = FakeTx81z::packBank(bank, 2);
                }
                else if (action != Panel::Nothing)
                    s->memoryProtect = action == Panel::ProtectMemory;
                const std::lock_guard lock(mutex_);
                played_.push_back(std::move(m));
            };
            synth->patch.setName("LatelyTest");
            synth->patch.set("op1.level", 90);
            synth->patch.set("op1.waveform", 4);
            synth->patch.set("algorithm", 4);
            if (QString(QTest::currentTestFunction()) == "initializesBank" ||
                QString(QTest::currentTestFunction()) == "collectsChangesInBank" ||
                QString(QTest::currentTestFunction()) == "writesBankFile")
            {
                Patch first(d), second(d);
                first.setName("INIT VOICE");
                second.setName("SECOND");
                if (!firstVoiceDamaged_)
                    for (const auto *id : {"op1.release", "op2.release", "op3.release", "op4.release"})
                        first.set(id, 15);
                std::vector<Patch> bank(32, second);
                bank[0] = first;
                synth->bankDump = FakeTx81z::packBank(bank, 2);
            }
            return synth;
        };
        window_ = std::make_unique<MainWindow>(
            device_, [d = device_](int ch, int) { return std::make_unique<Yamaha4OpDriver>(d, ch); }, backend,
            Millis(400));
        window_->askToSave = [this] {
            ++asked_;
            return answer_;
        };
        asked_ = 0;
        answer_ = MainWindow::Answer::Discard;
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

        // The button says which, and opens the settings; so does a try without ports.
        auto *button = find<QPushButton>("midi");
        QCOMPARE(button->text(), "Silent, channel 3");
        auto *dialog = find<QDialog>("midiDialog");
        QVERIFY(!dialog->isVisible());
        button->click();
        QVERIFY(dialog->isVisible());
        dialog->accept();
        find<QComboBox>("midiOut")->setCurrentIndex(-1);
        QCOMPARE(button->text(), "Set up MIDI...");
        find<QPushButton>("read")->click();
        QVERIFY(dialog->isVisible());
        QVERIFY(message().startsWith("Choose a MIDI input"));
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
            auto *tabs = find<QTabWidget>("pages");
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

    void drawsOperators()
    {
        read();
        window_->activateWindow();
        auto *stack = find<QStackedWidget>("operators");
        auto *algorithm = find<AlgorithmView>("algorithmView");
        auto *envelope = find<EnvelopeView>("envelope1");
        QVERIFY(find<OperatorCard>("card1")->accessibleDescription().startsWith("Carrier")); // algorithm 5
        QVERIFY(envelope->isVisible());
        QVERIFY(!control<QSpinBox>("op2.level")->isVisible());

        // Selecting in the drawing and with the cards.
        QTest::mouseClick(algorithm, Qt::LeftButton, {}, algorithm->operatorRect(4).center().toPoint());
        QCOMPARE(stack->currentIndex(), 3);
        QVERIFY(control<QSpinBox>("op4.level")->isVisible());
        QVERIFY(find<OperatorCard>("card4")->isChecked());
        QVERIFY(find<OperatorCard>("card4")->accessibleDescription().startsWith("Modulator"));
        control<QSpinBox>("algorithm")->setValue(8);
        QVERIFY(find<OperatorCard>("card4")->accessibleDescription().startsWith("Carrier"));
        QPixmap sheet(algorithm->width() * 4, algorithm->height() * 2);
        for (int i = 1; i <= 8; ++i) // everything is inside the drawing and apart
        {
            control<QSpinBox>("algorithm")->setValue(i);
            for (int a = 1; a <= 4; ++a)
            {
                QVERIFY(QRectF(algorithm->rect()).contains(algorithm->operatorRect(a)));
                for (int b = 1; b < a; ++b)
                    QVERIFY(!algorithm->operatorRect(a).intersects(algorithm->operatorRect(b)));
            }
            QPainter(&sheet).drawPixmap((i - 1) % 4 * algorithm->width(), (i - 1) / 4 * algorithm->height(),
                                        algorithm->grab());
        }
        QTest::mouseClick(find<OperatorCard>("card1"), Qt::LeftButton);
        QCOMPARE(stack->currentIndex(), 0);

        // The frequency in numbers.
        control<QSpinBox>("op1.ratio")->setValue(8);
        QCOMPARE(find<QGroupBox>("frequency1")->title(), "Frequency: note x 2.00");
        QVERIFY(!control<QSpinBox>("op1.fixedRange")->isEnabled());
        control<QComboBox>("op1.fixed")->setCurrentIndex(1);
        QCOMPARE(find<QGroupBox>("frequency1")->title(), "Frequency: 32 Hz");
        QVERIFY(control<QSpinBox>("op1.fixedRange")->isEnabled());

        // Dragging.
        control<QSpinBox>("op1.attack")->setValue(20);
        control<QSpinBox>("op1.decay1")->setValue(20);
        control<QSpinBox>("op1.decay1Level")->setValue(10);
        control<QSpinBox>("op1.decay2")->setValue(5);
        control<QSpinBox>("op1.release")->setValue(8);
        const auto drag = [&](std::size_t point, QPoint by) {
            const auto from = envelope->points()[point].toPoint();
            QTest::mousePress(envelope, Qt::LeftButton, {}, from);
            for (int i = 1; i <= 5; ++i)
                QTest::mouseMove(envelope, from + by * i / 5);
            QTest::mouseRelease(envelope, Qt::LeftButton, {}, from + by);
        };
        const auto values = [&] {
            QList<int> all;
            for (const auto *id : {"op1.attack", "op1.decay1", "op1.decay1Level", "op1.decay2", "op1.release"})
                all << control<QSpinBox>(id)->value();
            return all;
        };
        const QList<int> start{20, 20, 10, 5, 8};
        for (std::size_t i = 1; i < 5; ++i) // a click changes nothing
        {
            drag(i, {});
            QCOMPARE(values(), start);
        }
        drag(1, {2000, 0});
        QCOMPARE(values(), (QList<int>{0, 20, 10, 5, 8}));
        undo()->trigger();
        drag(1, {-2000, 50});
        QCOMPARE(values(), (QList<int>{31, 20, 10, 5, 8}));
        undo()->trigger();
        drag(2, {2000, -2000}); // rate and level, as one step
        QCOMPARE(values(), (QList<int>{20, 0, 15, 5, 8}));
        undo()->trigger();
        QCOMPARE(values(), start);
        drag(3, {0, 2000});
        QCOMPARE(values(), (QList<int>{20, 20, 10, 31, 8}));
        undo()->trigger();
        drag(4, {2000, 0});
        QCOMPARE(values(), (QList<int>{20, 20, 10, 5, 1}));
        drag(4, {-2000, 0});
        QCOMPARE(values(), (QList<int>{20, 20, 10, 5, 15}));
        drag(0, {50, -50}); // not a handle
        QCOMPARE(values(), (QList<int>{20, 20, 10, 5, 15}));
        read(); // the synth got it
        QCOMPARE(values(), (QList<int>{20, 20, 10, 5, 15}));

        for (const char *button : {"save", "compareButton", "read", "send", "midi"})
            QCOMPARE(find<QPushButton>(button)->height(), find<QLineEdit>("voiceName")->height());
        // All of it fits beside the bank.
        action("readBank")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 5000);
        QTest::qWait(50);
        if (const auto shot = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !shot.isEmpty())
        {
            QVERIFY(sheet.save(shot + "algorithms.png"));
            QVERIFY(window_->grab().save(shot + "editor.png"));
        }
        const auto *page = window_->findChild<FmPage *>();
        if (QGuiApplication::platformName() == "windows") // the offscreen one has wider fonts
        {
            QCOMPARE_LE(page->width(), page->parentWidget()->width());
            QCOMPARE_LE(page->height(), page->parentWidget()->height());
        }
    }

    void turnsKnobs()
    {
        read();
        window_->activateWindow();
        auto *knob = control<Knob>("op1.attack");
        auto *number = control<QSpinBox>("op1.attack");
        number->setValue(10);
        QCOMPARE(knob->value(), 10);
        const auto middle = knob->rect().center();
        const auto drag = [&](QPoint by, Qt::KeyboardModifiers modifiers = {}) {
            QTest::mousePress(knob, Qt::LeftButton, {}, middle);
            for (int i = 1; i <= 10; ++i)
            {
                const QPointF at = middle + by * i / 10;
                QMouseEvent move(QEvent::MouseMove, at, knob->mapToGlobal(at), Qt::NoButton, Qt::LeftButton, modifiers);
                QCoreApplication::sendEvent(knob, &move);
            }
            QTest::mouseRelease(knob, Qt::LeftButton, {}, middle + by);
        };
        drag({});
        QCOMPARE(knob->value(), 10); // a click changes nothing
        drag({0, -50});
        QCOMPARE(number->value(), 20); // a third of the range
        drag({-50, 0}, Qt::ShiftModifier);
        QCOMPARE(number->value(), 18);
        drag({0, -2000});
        QCOMPARE(number->value(), 31);
        drag({0, 2000});
        QCOMPARE(number->value(), 0);
        for (const int before : {31, 18, 20, 10}) // each drag is one step
        {
            undo()->trigger();
            QCOMPARE(number->value(), before);
            QCOMPARE(knob->value(), before);
        }

        // The wheel, only with the focus; one turn is one step.
        const auto wheel = [&](int delta) {
            const QPointF at = middle;
            QWheelEvent event(at, knob->mapToGlobal(at), {}, {0, delta}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(knob, &event);
        };
        number->setFocus();
        wheel(120);
        QCOMPARE(number->value(), 10);
        knob->setFocus();
        for (int i = 0; i < 3; ++i)
            wheel(120);
        wheel(60); // half a step
        QCOMPARE(number->value(), 13);
        wheel(60);
        QCOMPARE(number->value(), 14);
        QTRY_VERIFY(!knob->isSliderDown());
        wheel(-120);
        QCOMPARE(number->value(), 13);
        undo()->trigger();
        QCOMPARE(number->value(), 14);
        undo()->trigger();
        QCOMPARE(number->value(), 10);

        QTest::keyClick(knob, Qt::Key_Up);
        QCOMPARE(number->value(), 11);
        control<Knob>("feedback")->setValue(5);
        read(); // the synth got them
        QCOMPARE(number->value(), 11);
        QCOMPARE(control<QSpinBox>("feedback")->value(), 5);
        QVERIFY(!control<Knob>("op1.level")); // a fader
    }

    void usesController()
    {
        using namespace synth::lcxl3;
        auto *on = find<QCheckBox>("controllerOn");
        auto *status = find<QLabel>("controllerStatus");
        const auto shows = [&](int target) { return QString::fromStdString(surface_->display(target)); };
        const auto lit = [&](int control) { return surface_->light(control) != Color{}; };
        QVERIFY(!on->isChecked() && !surface_->dawMode());
        on->setChecked(true);
        QTRY_COMPARE(status->text(), "Connected");
        QVERIFY(surface_->dawMode());
        QTRY_COMPARE(shows(kFaders + 7), "LFO|Amp depth|-"); // the last of all texts
        QCOMPARE(surface_->relativeRows(), 3);
        QCOMPARE(shows(kStationary), "TX81Z|No voice|");
        QCOMPARE(shows(kKnobs), "OP1|Attack|-");
        QVERIFY(!lit(kKnobs) && !lit(kLowerButtons) && lit(kLowerButtons + 7)); // only Read
        surface_->turn(0, 1);
        surface_->press(8 + 4);

        // Reading the voice from the controller. Algorithm 5: 1 and 3 are carriers.
        surface_->press(8 + 7);
        QTRY_COMPARE(voice(), "LatelyTest");
        QTRY_VERIFY(find<QPushButton>("read")->isEnabled());
        QTRY_COMPARE(shows(kStationary), "TX81Z|Voice|LatelyTest");
        QTRY_VERIFY(lit(kLowerButtons + 7));
        const auto carrier = surface_->light(kKnobs), modulator = surface_->light(kKnobs + 2);
        QVERIFY(carrier.green > carrier.red && modulator.red > modulator.green);
        QVERIFY(carrier.green > surface_->light(kKnobs + 4).green); // operator 1 is selected
        QVERIFY(surface_->light(kKnobs + 4).green > 0);

        // Each knob changes its own parameter and shows its operator.
        auto *stack = find<QStackedWidget>("operators");
        const std::array<std::array<const char *, 2>, 3> rows{
            {{"attack", "decay1"}, {"decay1Level", "decay2"}, {"release", "ratio"}}};
        for (int knob = 23; knob >= 0; --knob)
        {
            const int op = knob % 8 / 2 + 1;
            const auto id = "op" + std::to_string(op) + "." +
                            rows[static_cast<std::size_t>(knob / 8)][static_cast<std::size_t>(knob % 2)];
            auto *number = control<QSpinBox>(id.c_str());
            const int before = number->value();
            surface_->turn(knob, 1);
            QTRY_COMPARE(number->value(), before + 1);
            QCOMPARE(stack->currentIndex(), op - 1);
            QTRY_VERIFY(shows(kKnobs + knob).endsWith("|" + QString::number(before + 1)));
            QVERIFY(shows(kKnobs + knob).startsWith(QString("OP%1|").arg(op)));
        }

        // One movement is one step to undo, and ends at the limit.
        auto *attack = control<QSpinBox>("op1.attack");
        auto *coarse = control<QSpinBox>("op1.ratio");
        QTest::qWait(600);
        for (int i = 0; i < 10; ++i)
            surface_->turn(0, 4);
        QTRY_COMPARE(attack->value(), 11); // single steps in a short range
        surface_->press(8 + 5);
        QTRY_COMPARE(attack->value(), 1);
        surface_->press(8 + 6);
        QTRY_COMPARE(attack->value(), 11);
        for (int i = 0; i < 20; ++i)
            surface_->turn(17, 4);
        QTRY_COMPARE(coarse->value(), 63); // but not in a long one
        for (int i = 0; i < 20; ++i)
            surface_->turn(17, -4);
        QTRY_COMPARE(coarse->value(), 0);

        // Faders wait for the value.
        auto *level = control<QSpinBox>("op1.level");
        QCOMPARE(level->value(), 90);
        surface_->slide(0, 20);
        QTRY_COMPARE(shows(kFaders), "Move up to 90|OP1 Level|16");
        surface_->slide(0, 100);
        QTRY_COMPARE(shows(kFaders), "Move up to 90|OP1 Level|78");
        QCOMPARE(level->value(), 90);
        surface_->slide(0, 127); // past it
        QTRY_COMPARE(level->value(), 99);
        surface_->slide(0, 0);
        QTRY_COMPARE(level->value(), 0);
        QTRY_COMPARE(shows(kFaders), "OP1|Level|0");
        level->setValue(50); // elsewhere
        QTRY_COMPARE(shows(kFaders), "Move up to 50|OP1 Level|0");
        surface_->slide(0, 30);
        QTRY_COMPARE(shows(kFaders), "Move up to 50|OP1 Level|23");
        QCOMPARE(level->value(), 50);
        surface_->slide(1, 0); // at the value already
        surface_->slide(1, 127);
        QTRY_COMPARE(control<QSpinBox>("feedback")->value(), 7);

        // Buttons: waveform, operator, and compare, during which nothing else works.
        surface_->press(3);
        QTRY_COMPARE(control<QComboBox>("op2.waveform")->currentText(), "W2");
        QTRY_COMPARE(shows(kOverlay), "OP2|Waveform|W2");
        QCOMPARE(stack->currentIndex(), 1);
        surface_->press(0);
        QTRY_COMPARE(control<QComboBox>("op1.waveform")->currentText(), "W4");
        surface_->press(8 + 3);
        QTRY_COMPARE(stack->currentIndex(), 3);
        QTRY_VERIFY(surface_->light(kLowerButtons + 3).red > surface_->light(kLowerButtons + 1).red);
        surface_->press(8 + 4);
        QTRY_COMPARE(level->value(), 90);
        QTRY_COMPARE(shows(kStationary), "TX81Z|Original|LatelyTest");
        surface_->turn(0, 1);
        surface_->slide(0, 127);
        surface_->press(8 + 5);
        QTest::qWait(50);
        surface_->press(8 + 4);
        QTRY_COMPARE(level->value(), 50);
        QCOMPARE(attack->value(), 11);

        control<QSpinBox>("algorithm")->setValue(8); // all carriers
        QTRY_VERIFY(surface_->light(kKnobs + 2).green > surface_->light(kKnobs + 2).red);
        read(); // the synth got it all
        QCOMPARE(attack->value(), 11);
        QCOMPARE(control<QSpinBox>("feedback")->value(), 7);

        // Not behind a dialog.
        find<QDialog>("midiDialog")->open();
        surface_->turn(0, 1);
        QTest::qWait(50);
        QCOMPARE(attack->value(), 11);
        if (const auto shot = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !shot.isEmpty())
            QVERIFY(find<QDialog>("midiDialog")->grab().save(shot + "midi.png"));
        find<QDialog>("midiDialog")->accept();

        // A custom mode and back.
        surface_->chooseMode(6);
        QTRY_COMPARE(status->text(), "Connected, in a custom mode");
        surface_->chooseMode(2);
        QTRY_COMPARE(shows(kFaders + 7), "LFO|Amp depth|0");
        QCOMPARE(surface_->relativeRows(), 3);

        on->setChecked(false);
        QVERIFY(!surface_->dawMode());
        QCOMPARE(status->text(), "");

        // Remembered. Without the controller, the window says so until it is there.
        on->setChecked(true);
        QTemporaryDir dir;
        QSettings settings(dir.filePath("s.ini"), QSettings::IniFormat);
        window_->saveSettings(settings);
        window_.reset();
        QVERIFY(!surface_->dawMode()); // closing the window gives it back
        surfaceThere_ = false;
        init();
        window_->loadSettings(settings);
        status = find<QLabel>("controllerStatus");
        QCOMPARE(status->text(), "Not found");
        QVERIFY(message().contains("not found"));
        surfaceThere_ = true;
        find<QPushButton>("refresh")->click();
        QTRY_COMPARE(status->text(), "Connected");
        read();
        surface_->unplug();
        control<QSpinBox>("op1.level")->setValue(4);
        QTRY_COMPARE(status->text(), "Not connected");
        QVERIFY(message().contains("cannot be used"));
        control<QSpinBox>("op1.level")->setValue(3); // the rest goes on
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

    void comparesWithOriginal()
    {
        auto *button = find<QPushButton>("compareButton");
        auto *level = control<QSpinBox>("op1.level");
        auto *list = find<QListWidget>("bankVoices");
        // What the synth plays once everything has arrived.
        const auto plays = [&](int expected) {
            return QTest::qWaitFor(
                [&] {
                    QTest::mouseClick(find<NoteKeyboard>("keyboard"), Qt::LeftButton);
                    QTest::qWait(30);
                    return levelAtNote_ == expected;
                },
                3000);
        };
        QVERIFY(!button->isEnabled());
        read();
        QVERIFY(!button->isEnabled()); // no changes yet
        level->setValue(40);
        rename("Mine");
        level->setValue(41);
        QVERIFY(button->isEnabled());

        button->click();
        QVERIFY(button->isChecked());
        QCOMPARE(level->value(), 90);
        QCOMPARE(voice(), "LatelyTest");
        QVERIFY(message().contains("original") && message().contains("LatelyTest"));
        QVERIFY(plays(90));
        QVERIFY(!level->isEnabled() && !find<QPushButton>("read")->isEnabled() && !list->isEnabled());
        QTest::keyClick(window_.get(), Qt::Key_Z, Qt::ControlModifier); // no undo now
        QCOMPARE(level->value(), 90);
        if (const auto shot = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !shot.isEmpty())
            QVERIFY(window_->grab().save(shot + "compare.png"));

        button->click();
        QVERIFY(!button->isChecked());
        QCOMPARE(level->value(), 41);
        QCOMPARE(voice(), "Mine");
        QVERIFY(plays(41));
        QVERIFY(level->isEnabled());

        // By key, there and back; then everything works as before.
        window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        QTest::keyClick(window_.get(), Qt::Key_F4);
        QCOMPARE(level->value(), 90);
        QTest::keyClick(window_.get(), Qt::Key_F4);
        QCOMPARE(level->value(), 41);
        undo()->trigger();
        undo()->trigger();
        undo()->trigger();
        QCOMPARE(level->value(), 90);
        QVERIFY(!button->isEnabled()); // nothing left to compare
        undo()->trigger();
        read();
        QCOMPARE(level->value(), 90);

        // In the bank: with what is stored, also after opening another voice.
        action("readBank")->trigger();
        idle();
        const auto click = [&](int row) {
            QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(row)).center());
            idle();
        };
        click(6);
        level->setValue(70);
        click(7);
        QVERIFY(!button->isEnabled());
        click(6);
        QCOMPARE(level->value(), 70);
        button->click();
        QCOMPARE(level->value(), 6);
        QCOMPARE(list->item(6)->text(), "I07  I7 *"); // the change is still there
        button->click();
        QCOMPARE(level->value(), 70);
        QVERIFY(plays(70));

        // Closing goes back first.
        button->click();
        window_->askToKeepBank = [&](bool) { return MainWindow::Answer::Cancel; };
        QVERIFY(!window_->close());
        QVERIFY(!button->isChecked());
        QCOMPARE(level->value(), 70);

        // Not without the synth.
        choose("Silent");
        read();
        QVERIFY(!button->isEnabled());
    }

    void showsMessagesInStatusBar()
    {
        auto *label = find<StatusLabel>("message");
        QVERIFY(window_->statusBar()->isAncestorOf(label));
        read();
        QVERIFY(!label->isProblem());
        choose("Silent");
        read();
        QVERIFY(label->isProblem());
        QCOMPARE(label->toolTip(), message()); // all of it, even if it does not fit
        if (const auto shot = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !shot.isEmpty())
            QVERIFY(window_->grab().save(shot + "problem.png"));
        choose("Synth");
        read();
        QVERIFY(!label->isProblem());
    }

    void reportsFailures()
    {
        read();
        choose("Silent");
        read();
        QVERIFY(find<QLabel>("message")->text().contains("channel is 3"));
        QVERIFY(find<QLabel>("message")->text().contains("not sent"));
        QVERIFY(!find<NoteKeyboard>("keyboard")->isEnabled());
        // The voice survives and can still be edited, then sent once possible.
        QCOMPARE(voice(), "LatelyTest");
        control<QSpinBox>("op1.level")->setValue(33);
        find<QComboBox>("midiOut")->setCurrentText("Broken");
        read();
        QVERIFY(find<QLabel>("message")->text().startsWith("cannot open port"));
        choose("Synth");
        send();
        QVERIFY(find<NoteKeyboard>("keyboard")->isEnabled());
        read();
        QCOMPARE(asked_, 0); // same voice, so nothing to lose
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 33);
        QVERIFY(control<QSlider>("op1.level")->isEnabled());
    }

    void renames()
    {
        startPlaying();
        QVERIFY(!window_->isWindowModified());
        rename(QString::fromUtf8("My \xc3\xa5Voice 12345")); // not ASCII, and too long
        QCOMPARE(voice(), "My Voice 1");
        QVERIFY(!find<QLineEdit>("voiceName")->hasFocus());
        QVERIFY(window_->isWindowModified());
        QVERIFY(window_->windowTitle().startsWith("My Voice 1"));
        control<QSpinBox>("op1.level")->setValue(44);
        QVERIFY(plays({})); // typing a name plays nothing

        // The synth has the new name and the edit made after it.
        read();
        QCOMPARE(asked_, 0);
        QCOMPARE(voice(), "My Voice 1");
        undo()->trigger();
        undo()->trigger();
        QCOMPARE(voice(), "LatelyTest");
        QVERIFY(!window_->isWindowModified());
        read();
        QCOMPARE(voice(), "LatelyTest");
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 90);
    }

    void savesAndOpensFiles()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("voice.syx");
        read();
        rename("Saved");
        control<QSpinBox>("op1.level")->setValue(11);
        QVERIFY(window_->saveFile(path));
        QVERIFY(!window_->isWindowModified());
        QVERIFY(window_->windowTitle().startsWith("voice.syx"));
        QCOMPARE(QFileInfo(path).size(), 142);

        // Opening sends the voice to the connected synth.
        rename("Other");
        control<QSpinBox>("op1.level")->setValue(99);
        QVERIFY(window_->openFile(path));
        QCOMPARE(asked_, 1);
        QTRY_VERIFY(find<QPushButton>("read")->isEnabled());
        QVERIFY(message().startsWith("The synth has the voice"));
        QCOMPARE(voice(), "Saved");
        read();
        QCOMPARE(asked_, 1);
        QCOMPARE(voice(), "Saved");
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 11);

        // Without a synth, and with another channel than the file's.
        init();
        find<QSpinBox>("channel")->setValue(9);
        QVERIFY(window_->openFile(path));
        QCOMPARE(voice(), "Saved");
        QVERIFY(control<QSlider>("op1.level")->isEnabled());
        QVERIFY(!find<NoteKeyboard>("keyboard")->isEnabled());
        control<QSpinBox>("op1.level")->setValue(12);
        find<QSpinBox>("channel")->setValue(3);
        send();
        QVERIFY(find<NoteKeyboard>("keyboard")->isEnabled());
        read();
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 12);
    }

    void refusesBadFiles()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("voice.syx");
        read();
        QVERIFY(window_->saveFile(path));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        auto data = file.readAll();
        data[60] = static_cast<char>(data[60] ^ 1);
        file.seek(0);
        file.write(data);
        file.close();
        control<QSpinBox>("op1.level")->setValue(5);
        QVERIFY(!window_->openFile(path));
        QVERIFY(message().contains("checksum error"));
        QVERIFY(file.resize(41));
        QVERIFY(!window_->openFile(path));
        QVERIFY(message().contains("does not contain any complete TX81Z voice"));
        QVERIFY(!window_->openFile(dir.filePath("missing.syx")));
        QVERIFY(!window_->saveFile(dir.filePath("no/such/folder.syx")));
        QVERIFY(window_->isWindowModified());
        QCOMPARE(asked_, 0);
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 5);
    }

    void asksBeforeLosingChanges()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("voice.syx");
        read();
        QVERIFY(window_->saveFile(path));
        control<QSpinBox>("op1.level")->setValue(5);

        answer_ = MainWindow::Answer::Cancel;
        QVERIFY(!window_->close());
        QVERIFY(!window_->openFile(path));
        QCOMPARE(asked_, 2);
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 5);

        // The synth got another voice meanwhile (here: a reconnected fake).
        choose("Silent");
        read();
        choose("Synth");
        read();
        QCOMPARE(asked_, 3);
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 5);
        QVERIFY(message().startsWith("The synth has a different voice"));
        QVERIFY(!find<NoteKeyboard>("keyboard")->isEnabled());

        answer_ = MainWindow::Answer::Save;
        QVERIFY(window_->close());
        QCOMPARE(asked_, 4);
        init();
        QVERIFY(window_->openFile(path));
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 5);
    }

    void loadsStoredVoices()
    {
        auto *presets = find<QListWidget>("presets");
        find<QComboBox>("presetBank")->setCurrentIndex(3);
        QCOMPARE(presets->count(), 32);
        QCOMPARE(presets->item(31)->text(), "D32  Efem Toms");
        loadPreset(0, 5); // also connects
        QCOMPARE(voice(), "A5");
        QVERIFY(message().startsWith("Loaded voice A05."));
        QVERIFY(find<NoteKeyboard>("keyboard")->isEnabled());
        QVERIFY(!window_->isWindowModified());

        // Cancel keeps the voice here and on the synth.
        control<QSpinBox>("op1.level")->setValue(77);
        answer_ = MainWindow::Answer::Cancel;
        loadPreset(3, 1);
        QCOMPARE(asked_, 1);
        read();
        QCOMPARE(asked_, 1);
        QCOMPARE(voice(), "A5");
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 77);

        answer_ = MainWindow::Answer::Discard;
        loadPreset(3, 32);
        QCOMPARE(asked_, 2);
        QCOMPARE(voice(), "D32");
        read();
        QCOMPARE(voice(), "D32");

        choose("Silent");
        loadPreset(0, 1);
        QCOMPARE(voice(), "D32"); // still here, but not connected
        QVERIFY(message().contains("No answer"));
        QVERIFY(!find<NoteKeyboard>("keyboard")->isEnabled());
    }

    void readsAndBrowsesBanks()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("bank.syx");
        auto *list = find<QListWidget>("bankVoices");
        auto *button = action("readBank");
        const auto click = [&](int row) {
            auto *item = list->item(row);
            list->scrollToItem(item);
            QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(item).center());
            QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 5000);
        };
        const auto readBank = [&] {
            button->trigger();
            QVERIFY(!button->isEnabled());
            QTRY_VERIFY_WITH_TIMEOUT(button->isEnabled(), 5000);
        };
        QVERIFY(!list->isVisible());
        showTab(1);

        // From the synth; the voice being edited stays, here and there.
        read();
        control<QSpinBox>("op1.level")->setValue(77);
        readBank();
        QVERIFY(list->isVisible());
        QCOMPARE(tab(), "Bank");
        QCOMPARE(list->count(), 32);
        QCOMPARE(list->item(6)->text(), "I07  I7");
        QCOMPARE(voice(), "LatelyTest");
        QVERIFY(find<NoteKeyboard>("keyboard")->isEnabled());
        read();
        QCOMPARE(asked_, 0);

        // A click loads a voice and sends it.
        answer_ = MainWindow::Answer::Cancel;
        click(6);
        QCOMPARE(asked_, 1);
        QCOMPARE(voice(), "LatelyTest");
        answer_ = MainWindow::Answer::Discard;
        click(6);
        QCOMPARE(voice(), "I7");
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 6);
        QVERIFY(message().startsWith("The synth has the voice"));
        control<QSpinBox>("op1.level")->setValue(7);
        undo()->trigger();
        read();
        QCOMPARE(voice(), "I7");
        QCOMPARE(asked_, 2);
        if (const auto shot = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !shot.isEmpty())
            QVERIFY(window_->grab().save(shot + "bank.png"));

        QVERIFY(window_->saveBankFile(path));
        QCOMPARE(QFileInfo(path).size(), 4104);
        QVERIFY(!window_->saveBankFile(dir.filePath("no/such/folder.syx")));

        // A failure keeps the list.
        choose("Silent");
        readBank();
        QVERIFY(message().contains("No answer"));
        QCOMPARE(list->count(), 32);

        // From a file, without a synth.
        init();
        list = find<QListWidget>("bankVoices");
        QVERIFY(window_->openFile(path));
        QCOMPARE(list->count(), 32);
        QCOMPARE(list->item(31)->text(), "32  I32");
        QVERIFY(voice().isEmpty());
        click(31);
        QCOMPARE(voice(), "I32");
        QVERIFY(message().contains("Use Send voice"));
        send();
        click(0);
        QVERIFY(message().startsWith("The synth has the voice"));
        QCOMPARE(voice(), "I1");

        // A synth connected only for its bank is not assumed to have the window's voice.
        init();
        QVERIFY(window_->openFile(path));
        list = find<QListWidget>("bankVoices");
        click(3);
        button = action("readBank");
        readBank();
        QCOMPARE(voice(), "I4");
        QVERIFY(!find<NoteKeyboard>("keyboard")->isEnabled());
    }

    void initializesBank()
    {
        auto *list = find<QListWidget>("bankVoices");
        auto *init = action("initBank");
        auto *readBank = action("readBank");
        QString question;
        answer_ = MainWindow::Answer::Cancel;
        window_->askToReplaceBank = [&](const QString &q, const QString &) {
            question = q;
            ++asked_;
            return answer_;
        };
        const auto click = [&](QAction *button) {
            button->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(readBank->isEnabled(), 8000);
        };
        QVERIFY(!init->isEnabled());
        firstVoiceDamaged_ = true;
        click(readBank);
        QVERIFY(init->isEnabled());
        click(init);
        QCOMPARE(asked_, 0);
        QVERIFY(message().contains("damaged"));

        firstVoiceDamaged_ = false;
        choose("Silent"); // drop the connection to get a new simulated synth
        click(init);
        QVERIFY(message().contains("Read the bank again"));
        click(readBank); // fails, so the list is still the other synth's
        click(init);
        QVERIFY(message().contains("Read the bank again"));
        QCOMPARE(asked_, 0);
        choose("Synth");
        click(readBank);
        QCOMPARE(list->item(5)->text(), "I06  SECOND");

        click(init); // cancelled
        QCOMPARE(asked_, 1);
        QVERIFY(question.contains("32") && question.contains("INIT VOICE"));
        click(readBank);
        QCOMPARE(list->item(5)->text(), "I06  SECOND");

        answer_ = MainWindow::Answer::Discard;
        click(init);
        QVERIFY(message().startsWith("Initialized the bank"));
        QCOMPARE(list->count(), 32);
        QCOMPARE(list->item(31)->text(), "I32  INIT VOICE");
        click(readBank);
        QCOMPARE(list->item(5)->text(), "I06  INIT VOICE");
        QVERIFY(init->isEnabled());

        // Files cannot be initialized.
        QTemporaryDir dir;
        const auto path = dir.filePath("bank.syx");
        QVERIFY(window_->saveBankFile(path));
        QVERIFY(window_->openFile(path));
        QVERIFY(!init->isEnabled());
    }

    void collectsChangesInBank()
    {
        QTemporaryDir dir;
        auto *list = find<QListWidget>("bankVoices");
        auto *write = action("writeBank");
        auto *revert = action("revertVoice");
        auto *store = action("storeVoice");
        auto *level = control<QSpinBox>("op1.level");
        int askedBank = 0;
        bool couldWrite = false;
        auto answer = MainWindow::Answer::Cancel;
        const auto hook = [&] {
            window_->askToKeepBank = [&](bool canWrite) {
                ++askedBank;
                couldWrite = canWrite;
                return answer;
            };
        };
        hook();
        const auto press = [&](const char *button) {
            QVERIFY(action(button)->isEnabled());
            action(button)->trigger();
            idle();
        };
        const auto click = [&](int row) {
            list->scrollToItem(list->item(row));
            QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(row)).center());
            idle();
        };
        const auto onPanel = [&](Panel action) {
            panel_ = action;
            QTest::mouseClick(find<NoteKeyboard>("keyboard"), Qt::LeftButton);
            QTRY_VERIFY(panel_ == Panel::Nothing);
        };
        press("readBank");
        QVERIFY(!write->isEnabled() && !revert->isEnabled() && !store->isEnabled());
        QVERIFY(!find<QPushButton>("writeButton")->isVisible()); // only when there is something to write

        // Edits stay in the list, without questions.
        click(6);
        level->setValue(70);
        rename("Seven");
        QCOMPARE(list->item(6)->text(), "I07  Seven *");
        QVERIFY(window_->isWindowModified());
        click(7);
        level->setValue(80);
        QCOMPARE(asked_, 0);
        QVERIFY(find<QLabel>("bankTitle")->text().endsWith("2 changed"));
        click(6);
        QCOMPARE(voice(), "Seven");
        QCOMPARE(level->value(), 70);
        read(); // the synth has the changed version too
        QCOMPARE(voice(), "Seven");
        QCOMPARE(list->currentRow(), 6);
        QVERIFY(find<QPushButton>("writeButton")->isVisible());
        // A right click leaves the voice in the window.
        QCOMPARE(rightClick(list, 7, "revertHere"), "Revert changes");
        QCOMPARE(list->item(7)->text(), "I08  SECOND");
        QCOMPARE(list->currentRow(), 6);
        QCOMPARE(rightClick(list, 7, "revertHere"), QString());
        QCOMPARE(rightClick(list, 6, "storeHere"), QString()); // is there already
        QCOMPARE(rightClick(list, 8, "storeHere"), "Replace with \"Seven\"");
        QCOMPARE(list->item(8)->text(), "I09  Seven *");
        QCOMPARE(list->currentRow(), 8);
        press("revertVoice");
        QCOMPARE(list->item(8)->text(), "I09  SECOND");
        click(7);
        level->setValue(80);
        QCOMPARE(level->value(), 80);

        // Reverting, or undoing everything, leaves no change.
        press("revertVoice");
        QCOMPARE(level->value(), 0);
        QCOMPARE(list->item(7)->text(), "I08  SECOND");
        level->setValue(81);
        QCOMPARE(list->item(7)->text(), "I08  SECOND *");
        undo()->trigger();
        QCOMPARE(list->item(7)->text(), "I08  SECOND");
        QVERIFY(!revert->isEnabled());

        // A voice from elsewhere can be put in the list.
        loadPreset(0, 5);
        QCOMPARE(voice(), "A5");
        QCOMPARE(list->currentRow(), -1);
        window_->askForPlace = [] { return -1; };
        store->trigger();
        QVERIFY(!list->item(11)->text().contains("A5"));
        window_->askForPlace = [] { return 11; };
        store->trigger();
        QCOMPARE(list->item(11)->text(), "I12  A5 *");
        QCOMPARE(tab(), "Bank");
        level->setValue(37);
        if (const auto shot = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !shot.isEmpty())
            QVERIFY(window_->grab().save(shot + "changes.png"));

        // Nothing that would lose the changes happens unasked.
        QVERIFY(!window_->close());
        action("readBank")->trigger();
        QVERIFY(find<QPushButton>("read")->isEnabled());
        action("initBank")->trigger();
        QVERIFY(find<QPushButton>("read")->isEnabled());
        QCOMPARE(askedBank, 3);
        QVERIFY(couldWrite);

        // A failed write keeps them, and can be repeated.
        onPanel(Panel::ProtectMemory);
        press("writeBank");
        QVERIFY(message().contains("Memory Protect"));
        QCOMPARE(list->item(6)->text(), "I07  Seven *");
        send(); // live again
        onPanel(Panel::UnprotectMemory);
        press("writeBank");
        QVERIFY(message().startsWith("The changed voices are now stored"));
        QVERIFY(find<NoteKeyboard>("keyboard")->isEnabled());
        QCOMPARE(list->item(6)->text(), "I07  Seven");
        QCOMPARE(voice(), "A5");
        QVERIFY(!write->isEnabled() && !window_->isWindowModified());
        press("readBank");
        QCOMPARE(askedBank, 3);
        QCOMPARE(list->item(6)->text(), "I07  Seven");
        QCOMPARE(list->item(11)->text(), "I12  A5");
        QCOMPARE(list->currentRow(), 11);
        QCOMPARE(level->value(), 37);

        // A bank that was changed on the synth meanwhile is not overwritten.
        level->setValue(38);
        onPanel(Panel::StoreVoice);
        press("writeBank");
        QVERIFY(message().contains("has changed since it was read"));
        QCOMPARE(list->item(11)->text(), "I12  A5 *");
        const auto path = dir.filePath("changed.syx");
        QVERIFY(window_->saveBankFile(path));
        QVERIFY(write->isEnabled() && !window_->isWindowModified()); // saved, but not on the synth
        send();
        press("readBank"); // the voice goes back to what the synth has
        QCOMPARE(askedBank, 3);
        QCOMPARE(list->item(2)->text(), "I03  FROM PANEL");
        QCOMPARE(level->value(), 37);
        read();
        QCOMPARE(level->value(), 37);

        // Write when asked, then go on with what was asked for.
        level->setValue(39);
        answer = MainWindow::Answer::Write;
        QVERIFY(!window_->close());
        QTRY_VERIFY_WITH_TIMEOUT(!window_->isVisible(), 9000);
        QCOMPARE(askedBank, 4);
        QVERIFY(!window_->isWindowModified());

        // The same with a file, which can only be saved.
        init();
        hook();
        list = find<QListWidget>("bankVoices");
        QVERIFY(window_->openFile(path));
        QCOMPARE(QFileInfo(path).size(), 4104);
        QCOMPARE(list->item(11)->text(), "12  A5");
        click(11);
        level = control<QSpinBox>("op1.level");
        QCOMPARE(level->value(), 38);
        level->setValue(40);
        answer = MainWindow::Answer::Cancel;
        QVERIFY(!window_->close());
        QVERIFY(!couldWrite);
        QVERIFY(window_->saveBankFile(path));
        QCOMPARE(list->item(11)->text(), "12  A5");
        QVERIFY(window_->close());
        QCOMPARE(askedBank, 5);
        QCOMPARE(asked_, 0);
    }

    void loadsPresetsIntoBank()
    {
        auto *list = find<QListWidget>("bankVoices");
        auto *presets = find<QListWidget>("presets");
        auto *level = control<QSpinBox>("op1.level");
        const auto press = [&](const char *button) {
            QVERIFY(action(button)->isEnabled());
            action(button)->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 9000);
        };
        // Into the voice that is open in the bank.
        const auto into = [&](int bank, int number) {
            showTab(1);
            find<QComboBox>("presetBank")->setCurrentIndex(bank);
            return rightClick(presets, number - 1, "loadInto");
        };
        window_->askForPlace = [] { return 1; };
        read();
        action("storeVoice")->trigger(); // no bank yet
        QVERIFY(message().startsWith("Read the bank first"));
        QCOMPARE(tab(), "Bank");
        press("readBank");
        QCOMPARE(into(1, 9), QString()); // nothing selected
        QCOMPARE(voice(), "LatelyTest");
        showTab(0);
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(6)).center());
        idle();
        rename("Mine");
        QCOMPARE(list->item(6)->text(), "I07  Mine *");
        undo()->trigger();

        level->setValue(50);
        QCOMPARE(into(1, 9), "Load into I07");
        QCOMPARE(voice(), "B9");
        QCOMPARE(list->item(6)->text(), "I07  B9 *");
        QCOMPARE(list->currentRow(), 6);
        QVERIFY(message().startsWith("Loaded voice B09 into I07"));
        QVERIFY(find<NoteKeyboard>("keyboard")->isEnabled());
        if (const auto shot = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !shot.isEmpty())
            QVERIFY(window_->grab().save(shot + "into.png"));
        undo()->trigger();
        QCOMPARE(list->item(6)->text(), "I07  I7 *");
        QCOMPARE(level->value(), 50);
        read(); // the synth followed
        QCOMPARE(list->currentRow(), 6);
        QCOMPARE(level->value(), 50);

        // Edited further and stored.
        into(1, 9);
        level->setValue(51);
        press("writeBank");
        QVERIFY(message().startsWith("The changed voices are now stored"));
        press("readBank");
        QCOMPARE(list->item(6)->text(), "I07  B9");
        QCOMPARE(level->value(), 51);

        // A failure leaves the voice alone, and the next load is an ordinary one.
        choose("Silent");
        into(0, 1);
        QVERIFY(message().contains("No answer"));
        QCOMPARE(list->item(6)->text(), "I07  B9");
        choose("Synth");
        loadPreset(0, 1);
        QCOMPARE(voice(), "A1");
        QCOMPARE(list->item(6)->text(), "I07  B9");
        QCOMPARE(into(0, 1), QString());
        QCOMPARE(asked_, 0);
    }

    void browsesLibrary()
    {
        QTemporaryDir dir;
        std::vector<Patch> voices;
        for (int i = 0; i < 32; ++i)
        {
            voices.emplace_back(device_);
            voices.back().setName("Lib " + std::to_string(i + 1));
            voices.back().set("op1.level", i);
            for (const auto *id : {"op1.release", "op2.release", "op3.release", "op4.release"})
                voices.back().set(id, 15);
        }
        const auto bank = FakeTx81z::packBank(voices, 0);
        QFile file(dir.filePath("Nice bank.syx"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(reinterpret_cast<const char *>(bank.data()), static_cast<qint64>(bank.size()));
        file.close();

        auto *list = find<QTreeWidget>("libraryVoices");
        auto *search = find<QLineEdit>("librarySearch");
        auto *tabs = find<QTabWidget>("voicesTabs");
        const auto click = [&](int row) {
            auto *item = list->topLevelItem(row);
            list->scrollToItem(item);
            QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(item).center());
            QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 5000);
        };
        window_->importVoices({dir.path()}); // does nothing yet
        QVERIFY(!tabs->isTabEnabled(2));
        window_->openLibrary(dir.filePath("library.sqlite"));
        showTab(2);
        QVERIFY(list->isVisible());
        QVERIFY(find<QLabel>("libraryCount")->text().contains("empty"));
        window_->importVoices({dir.path()});
        QVERIFY(message().startsWith("Imported 32 new voices from 1 files."));
        QCOMPARE(list->topLevelItemCount(), 32);

        // Searching, without playing notes.
        startPlaying();
        search->setFocus();
        QTest::keyClicks(search, "lib 12");
        QVERIFY(plays({}));
        QCOMPARE(list->topLevelItemCount(), 1);
        QCOMPARE(list->topLevelItem(0)->text(1), "Nice bank 12");
        QCOMPARE(find<QLabel>("libraryCount")->text(), "1 of 32 voices");

        // A click loads the voice and sends it.
        click(0);
        QCOMPARE(voice(), "Lib 12");
        QVERIFY(message().startsWith("The synth has the voice"));
        read();
        QCOMPARE(voice(), "Lib 12");

        // Changes are not lost unasked.
        control<QSpinBox>("op1.level")->setValue(90);
        answer_ = MainWindow::Answer::Cancel;
        click(0);
        QCOMPARE(asked_, 1);
        QCOMPARE(control<QSpinBox>("op1.level")->value(), 90);

        // Into the bank, without changing the library.
        action("readBank")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 5000);
        window_->askForPlace = [] { return 3; };
        action("storeVoice")->trigger();
        QCOMPARE(find<QListWidget>("bankVoices")->item(3)->text(), "I04  Lib 12 *");
        if (const auto shot = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !shot.isEmpty())
        {
            search->clear();
            showTab(2);
            QTest::qWait(50);
            QVERIFY(window_->grab().save(shot + "library.png"));
        }
        showTab(2);
        click(0);
        QCOMPARE(asked_, 1);
        QCOMPARE(control<QSpinBox>("op1.level")->value(), search->text().isEmpty() ? 0 : 11);

        // Not connected.
        init();
        window_->openLibrary(dir.filePath("library.sqlite"));
        showTab(2);
        list = find<QTreeWidget>("libraryVoices");
        QCOMPARE(list->topLevelItemCount(), 32);
        click(0);
        QCOMPARE(voice(), "Lib 1");
        QVERIFY(message().contains("Use Send voice"));
        window_->openLibrary(dir.path()); // a folder is no database
        QVERIFY(message().startsWith("Cannot open"));
        QVERIFY(!list->isVisible());
        window_.reset(); // lets go of the file before the folder is deleted
    }

    void organisesLibrary()
    {
        QTemporaryDir dir;
        auto *list = find<QTreeWidget>("libraryVoices");
        auto *add = action("addToLibrary");
        auto *favourite = action("favourite");
        auto *remove = action("deleteVoices");
        auto *only = find<QCheckBox>("onlyFavourites");
        QStringList questions;
        bool reply = false;
        window_->askToDelete = [&](const QString &question) {
            questions << question;
            return reply;
        };
        const auto names = [&] {
            QStringList all;
            for (int i = 0; i < list->topLevelItemCount(); ++i)
                all << list->topLevelItem(i)->text(0);
            return all;
        };
        const auto click = [&](int row, int column, Qt::KeyboardModifiers modifiers = {}) {
            const auto index = list->model()->index(row, column);
            QTest::mouseClick(list->viewport(), Qt::LeftButton, modifiers, list->visualRect(index).center());
            QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 5000);
        };
        startPlaying();
        QVERIFY(!add->isEnabled()); // no library yet
        window_->openLibrary(dir.filePath("library.sqlite"));
        showTab(2);
        QVERIFY(add->isEnabled());
        QVERIFY(!favourite->isEnabled() && !remove->isEnabled());

        // The simulated voice has impossible release rates at first.
        add->trigger();
        QVERIFY(message().contains("invalid values"));
        QCOMPARE(list->topLevelItemCount(), 0);
        for (const auto *id : {"op1.release", "op2.release", "op3.release", "op4.release"})
            control<QSpinBox>(id)->setValue(15);
        rename("Alpha");
        QVERIFY(window_->isWindowModified());
        add->trigger();
        QCOMPARE(message(), "Added Alpha to the library.");
        QVERIFY(!window_->isWindowModified()); // the library has the changes
        QCOMPARE(list->topLevelItem(0)->text(1), "(added)");
        QCOMPARE(list->selectedItems().size(), 1);
        add->trigger();
        QCOMPARE(message(), "Alpha is in the library already.");
        rename("Beta");
        add->trigger();
        QVERIFY(message().contains("as \"Alpha\""));
        QVERIFY(window_->isWindowModified()); // that name is nowhere else
        control<QSpinBox>("op1.level")->setValue(11);
        add->trigger();
        control<QSpinBox>("op1.level")->setValue(12);
        auto *name = find<QLineEdit>("voiceName");
        name->setFocus();
        name->selectAll();
        QTest::keyClicks(name, "Gamma");
        add->trigger(); // while the name is being edited
        QCOMPARE(names(), (QStringList{"Alpha", "Beta", "Gamma"}));

        // Favourites: by the star, which does not load the voice, and by the button.
        click(0, 2);
        QCOMPARE(voice(), "Gamma");
        QCOMPARE(list->topLevelItem(0)->text(2), QString(QChar(0x2605)));
        click(2, 0, Qt::ControlModifier);
        QCOMPARE(voice(), "Gamma");
        QCOMPARE(list->selectedItems().size(), 2);
        favourite->trigger();
        if (const auto shot = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !shot.isEmpty())
            QVERIFY(window_->grab().save(shot + "organise.png"));
        only->setChecked(true);
        QCOMPARE(names(), (QStringList{"Alpha", "Gamma"}));
        QCOMPARE(list->selectedItems().size(), 2);
        favourite->trigger(); // all are: none is
        QCOMPARE(names(), (QStringList{"Alpha", "Gamma"}));
        only->setChecked(false);
        only->setChecked(true);
        QCOMPARE(names(), QStringList{});
        QVERIFY(!remove->isEnabled());
        only->setChecked(false);

        // Renaming in the list, which neither loads the voice nor changes the one in the window.
        auto *renaming = action("renameVoice");
        list->clearSelection();
        QVERIFY(!renaming->isEnabled());
        click(1, 0);
        QCOMPARE(voice(), "Beta");
        click(2, 0, Qt::ControlModifier);
        QVERIFY(!renaming->isEnabled()); // one at a time
        click(0, 0);
        const auto type = [&](const QString &text, Qt::Key end) {
            list->setFocus();
            QTest::keyClick(list, Qt::Key_F2);
            auto *edit = list->findChild<QLineEdit *>("renameEdit");
            QVERIFY(edit);
            QCOMPARE(edit->selectedText(), edit->text());
            QTest::keyClicks(edit, text);
            if (const auto shot = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !shot.isEmpty())
                QVERIFY(window_->grab().save(shot + "rename.png"));
            QTest::keyClick(edit, end);
            QTRY_VERIFY(!list->findChild<QLineEdit *>("renameEdit"));
        };
        type("Zeta voice too long", Qt::Key_Return);
        QCOMPARE(names(), (QStringList{"Zeta voice", "Beta", "Gamma"}));
        QCOMPARE(message(), "Renamed Alpha to Zeta voice in the library.");
        QCOMPARE(voice(), "Alpha");
        QVERIFY(!window_->isWindowModified());
        type("Nothing", Qt::Key_Escape);
        QCOMPARE(names().front(), "Zeta voice");
        type(" ", Qt::Key_Return);
        QCOMPARE(names().front(), "Zeta voice");
        QVERIFY(message().contains("needs a name"));
        only->setChecked(true); // shown anew, in order
        only->setChecked(false);
        QCOMPARE(names(), (QStringList{"Beta", "Gamma", "Zeta voice"}));
        click(2, 0);
        QCOMPARE(voice(), "Zeta voice");
        type("Alpha", Qt::Key_Tab);
        only->setChecked(true);
        only->setChecked(false);
        QCOMPARE(names(), (QStringList{"Alpha", "Beta", "Gamma"}));

        // Deleting, only after a yes.
        click(0, 0);
        QCOMPARE(voice(), "Alpha");
        remove->trigger();
        QCOMPARE(names().size(), 3);
        QVERIFY(questions.back().startsWith("Delete \"Alpha\" from the library?"));
        reply = true;
        click(1, 0, Qt::ShiftModifier);
        list->setFocus();
        QTest::keyClick(list, Qt::Key_Delete);
        QVERIFY(questions.back().startsWith("Delete 2 voices"));
        QCOMPARE(questions.size(), 2);
        QCOMPARE(names(), QStringList{"Gamma"});
        QCOMPARE(voice(), "Alpha"); // the window keeps it
        QCOMPARE(message(), "Deleted 2 voices from the library.");
        QVERIFY(!remove->isEnabled());
        window_.reset();
    }

    void writesBankFile()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("new.syx"), backup = dir.filePath("old.syx");
        std::vector<Patch> voices;
        for (int i = 0; i < 32; ++i)
        {
            voices.emplace_back(device_);
            voices.back().setName("NEW " + std::to_string(i + 1));
            for (const auto *id : {"op1.release", "op2.release", "op3.release", "op4.release"})
                voices.back().set(id, 15);
        }
        voices[9] = Patch(device_); // invalid release rates
        const auto save = [&](const QString &name, const Bytes &m) {
            QFile file(name);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(reinterpret_cast<const char *>(m.data()), static_cast<qint64>(m.size()));
        };
        save(path, FakeTx81z::packBank(voices, 8)); // another channel

        QString question, saveAs;
        auto answer = MainWindow::Answer::Cancel;
        int askedReplace = 0;
        window_->askToReplaceBank = [&](const QString &q, const QString &) {
            ++askedReplace;
            question = q;
            return answer;
        };
        window_->askForBankFile = [&](const QString &) { return saveAs; };
        auto *list = find<QListWidget>("bankVoices");
        auto *write = action("writeBank");
        const auto press = [&](const char *button) {
            QVERIFY(action(button)->isEnabled());
            action(button)->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 9000);
        };
        const auto onSynth = [&] { // the name of its voice 7
            press("readBank");
            return list->item(6)->text();
        };

        // Only with the right number of voices.
        Bytes two;
        for (int i = 0; i < 2; ++i)
            for (const auto &m : Yamaha4OpDriver(device_, 2).encodeEditBuffer(voices[0]))
                two.insert(two.end(), m.begin(), m.end());
        save(dir.filePath("two.syx"), two);
        QVERIFY(window_->openFile(dir.filePath("two.syx")));
        QVERIFY(!write->isEnabled());

        // Cancelled, also when it comes to the backup.
        read();
        QVERIFY(window_->openFile(path));
        press("writeBank");
        QVERIFY(question.contains("new.syx") && question.contains("damaged: 1"));
        QVERIFY(message().startsWith("Nothing was written"));
        QVERIFY(find<NoteKeyboard>("keyboard")->isEnabled());
        answer = MainWindow::Answer::Save;
        press("writeBank");
        QVERIFY(message().startsWith("Nothing was written"));
        saveAs = dir.filePath("no/such/folder.syx");
        press("writeBank");
        QVERIFY(message().startsWith("Cannot save"));
        QCOMPARE(list->item(6)->text(), "07  NEW 7");
        QCOMPARE(onSynth(), "I07  SECOND");

        // With a backup, and a voice changed before writing.
        QVERIFY(window_->openFile(path));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(1)).center());
        QTRY_VERIFY_WITH_TIMEOUT(find<QPushButton>("read")->isEnabled(), 5000);
        rename("EDITED");
        saveAs = backup;
        press("writeBank");
        QCOMPARE(askedReplace, 4);
        QVERIFY(message().startsWith("The voices from new.syx are now stored"));
        QCOMPARE(list->item(1)->text(), "I02  EDITED"); // now it is the synth's bank
        QCOMPARE(list->currentRow(), 1);
        QVERIFY(!write->isEnabled() && !window_->isWindowModified());
        QCOMPARE(onSynth(), "I07  NEW 7");
        QCOMPARE(list->item(1)->text(), "I02  EDITED");

        // The backup can be written back.
        QVERIFY(window_->openFile(backup));
        QCOMPARE(list->item(6)->text(), "07  SECOND");
        answer = MainWindow::Answer::Discard;
        press("writeBank");
        QCOMPARE(onSynth(), "I07  SECOND");

        // Without an answer nothing is asked or written.
        QVERIFY(window_->openFile(path));
        choose("Silent");
        press("writeBank");
        QVERIFY(message().contains("No answer"));
        QCOMPARE(askedReplace, 5);
        QCOMPARE(list->item(6)->text(), "07  NEW 7");
        choose("Synth"); // reading must not be taken for replacing
        QCOMPARE(onSynth(), "I07  SECOND");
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
        find<QTabWidget>("pages")->setCurrentIndex(0);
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
        action("keyboardOn")->setChecked(false); // turned off
        QVERIFY(plays(onOff));
        QVERIFY(!find<NoteKeyboard>("keyboard")->isVisible());
        key(QEvent::KeyPress, 0x2C);
        QVERIFY(plays({}));

        action("keyboardOn")->setChecked(true);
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

    void changesTheme()
    {
        const auto lightness = [&] { return window_->palette().color(QPalette::Window).lightness(); };
        auto *waves = control<QComboBox>("op1.waveform");
        const auto picture = [&] { return waves->itemIcon(0).pixmap(24, 16).toImage(); };
        QVERIFY(action("dark")->isChecked());
        QVERIFY(lightness() < 60);
        const auto dark = picture();
        read();
        for (const char *name : {"light", "dark"})
        {
            action(name)->trigger();
            QTest::qWait(50);
            QCOMPARE(lightness() > 200, QString(name) == "light");
            QCOMPARE(picture() != dark, QString(name) == "light");
            if (const auto shot = qEnvironmentVariable("SYNTHEDIT_SCREENSHOT"); !shot.isEmpty())
            {
                QVERIFY(window_->grab().save(shot + name + ".png"));
                // From the screen, because Windows draws the corners and the shadow.
                for (auto *top : window_->menuBar()->actions())
                {
                    auto *menu = top->menu();
                    menu->popup(window_->mapToGlobal(QPoint(300, 200)));
                    QTest::qWait(400);
                    const auto area = menu->geometry().adjusted(-8, -8, 8, 8);
                    QVERIFY(menu->screen()
                                ->grabWindow(0, area.x(), area.y(), area.width(), area.height())
                                .save(shot + name + top->text().remove('&') + ".png"));
                    menu->close();
                }
            }
        }
        if (QGuiApplication::platformName() == "windows")
            for (QWidget *w : {static_cast<QWidget *>(window_->menuBar()->actions().first()->menu()),
                               static_cast<QWidget *>(find<QListWidget>("bankVoices"))})
                QCOMPARE(w->font().family(), window_->font().family());
        // Letters for Alt are underlined only after Alt.
        const auto underlined = [&] { return window_->style()->styleHint(QStyle::SH_UnderlineShortcut) != 0; };
        QVERIFY(!underlined());
        QTest::keyPress(window_.get(), Qt::Key_Alt);
        QVERIFY(underlined());
        QTest::keyRelease(window_.get(), Qt::Key_Alt);
        QVERIFY(underlined());
        QTest::mouseClick(window_->centralWidget(), Qt::LeftButton);
        QVERIFY(!underlined());
        // Remembered.
        QTemporaryDir dir;
        QSettings settings(dir.filePath("s.ini"), QSettings::IniFormat);
        action("light")->trigger();
        window_->saveSettings(settings);
        init();
        QVERIFY(action("dark")->isChecked());
        window_->loadSettings(settings);
        QVERIFY(action("light")->isChecked());
        QVERIFY(lightness() > 200);
    }

    void remembersSettings()
    {
        QTemporaryDir dir;
        QSettings settings(dir.filePath("s.ini"), QSettings::IniFormat);
        find<QSpinBox>("octave")->setValue(5);
        action("keyboardOn")->setChecked(false);
        choose("Silent");
        showTab(0);
        window_->saveSettings(settings);
        init();
        window_->loadSettings(settings);
        QCOMPARE(find<QTabWidget>("voicesTabs")->currentIndex(), 1); // always starts with the presets
        QCOMPARE(find<QSpinBox>("octave")->value(), 5);
        QCOMPARE(find<NoteKeyboard>("keyboard")->octave(), 5);
        QVERIFY(!action("keyboardOn")->isChecked());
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
