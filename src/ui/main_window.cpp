#include "main_window.hpp"

#include "layer_page.hpp"

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHeaderView>
#include <QSet>
#include <QShortcut>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSaveFile>
#include <QScrollArea>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QVBoxLayout>

#include <set>

using namespace synth;

namespace {

void fill(QComboBox &box, const std::vector<std::string> &names)
{
    const auto current = box.currentText();
    box.clear();
    for (const auto &n : names)
        box.addItem(QString::fromStdString(n));
    box.setCurrentIndex(box.findText(current));
}

QString displayName(const Patch &patch)
{
    return QString::fromStdString(printable(patch.name()));
}

// Leaves an existing file alone unless all goes well. Returns the error, if any.
QString writeFile(const QString &path, const QByteArray &data)
{
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit())
        return {};
    return file.errorString();
}

QString suggestedFile(const QString &directory, QString name, const QString &fallback)
{
    name = name.trimmed();
    name.replace(QRegularExpression(R"([<>:"/\\|?*.])"), "_");
    return QDir(directory).filePath((name.isEmpty() ? fallback : name) + ".syx");
}

} // namespace

MainWindow::MainWindow(std::shared_ptr<const DeviceDescription> device, DriverFactory makeDriver, MidiBackend backend,
                       Millis timeout)
    : device_(std::move(device)), makeDriver_(makeDriver), backend_(backend),
      directory_(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)),
      worker_(new MidiWorker(std::move(makeDriver), std::move(backend), timeout))
{
    buildMenus();
    setTheme(Theme::Dark);
    auto *central = new QWidget;
    central->setFocusPolicy(Qt::ClickFocus); // a click beside the name ends typing
    auto *layout = new QVBoxLayout(central);
    buildMidiDialog();

    name_ = new QLineEdit;
    name_->setObjectName("voiceName");
    name_->setAccessibleName(tr("Voice name"));
    name_->setPlaceholderText(tr("No voice"));
    name_->setMaxLength(static_cast<int>(device_->patchName.length));
    name_->setValidator(new QRegularExpressionValidator(QRegularExpression("[ -~]*"), name_)); // ASCII
    auto font = name_->font();
    font.setPointSizeF(font.pointSizeF() * 1.4);
    font.setWeight(QFont::DemiBold);
    name_->setFont(font);
    name_->setMaximumWidth(QFontMetrics(font).horizontalAdvance('W') * (name_->maxLength() + 2));
    connect(name_, &QLineEdit::editingFinished, this, [this] { editor_.setName(name_->text().toStdString()); });
    connect(name_, &QLineEdit::returnPressed, name_, &QWidget::clearFocus);
    layout->addWidget(buildTopBar());

    message_ = new StatusLabel;
    message_->setObjectName("message");
    statusBar()->addWidget(message_, 1);
    pages_ = buildPages();
    layout->addWidget(pages_, 1);
    layout->addWidget(buildKeyboard());
    setCentralWidget(central);
    buildVoicesPanel();

    buildController();

    connect(&editor_, &PatchEditor::loaded, this, [this] {
        loaded_ = editor_.patch();
        showPatch(*loaded_);
    });
    connect(&editor_, &PatchEditor::replaced, this, [this] {
        showPatch(*editor_.patch());
        keepEditInBank();
        updateCompare();
        updateTitle();
        if (live_)
            QMetaObject::invokeMethod(worker_, [w = worker_, patch = *editor_.patch()] { w->queueVoice(patch); });
        if (controllersPage_)
            controllersPage_->sendStartValues();
    });
    connect(&editor_, &PatchEditor::valueChanged, this, [this](int index, int raw) {
        showValue(static_cast<std::size_t>(index), raw);
        keepEditInBank();
        updateCompare();
        if (live_)
            QMetaObject::invokeMethod(
                worker_, [w = worker_, patch = *editor_.patch(), index] { w->sendParameter(patch, index); });
        if (controllersPage_)
            controllersPage_->valueEdited(static_cast<std::size_t>(index));
    });
    editor_.edited = [driver = std::shared_ptr<SynthDriver>(makeDriver_(0, 0))](
                         const Patch &patch, const ParameterDef &p, int raw) { return driver->edited(patch, p, raw); };
    connect(&editor_, &PatchEditor::valueRefused, this,
            [this](int index, int raw) { showValue(static_cast<std::size_t>(index), raw); });
    connect(&editor_, &PatchEditor::nameChanged, this, [this] {
        name_->setText(QString::fromStdString(editor_.patch()->name()));
        keepEditInBank();
        updateCompare();
        updateTitle();
        if (live_)
            QMetaObject::invokeMethod(worker_, [w = worker_, patch = *editor_.patch()] { w->queueVoice(patch); });
    });
    connect(&editor_.undoStack(), &QUndoStack::cleanChanged, this, &MainWindow::updateTitle);
    connect(&editor_.undoStack(), &QUndoStack::canUndoChanged, this, &MainWindow::updateController);
    connect(&editor_.undoStack(), &QUndoStack::canRedoChanged, this, &MainWindow::updateController);

    askToSave = [this] {
        const auto answer =
            QMessageBox::warning(this, tr("Unsaved changes"),
                                 tr("Save the changes to \"%1\"?").arg(QString::fromStdString(editor_.patch()->name())),
                                 QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        return answer == QMessageBox::Save      ? Answer::Save
               : answer == QMessageBox::Discard ? Answer::Discard
                                                : Answer::Cancel;
    };

    askToReplaceBank = [this](const QString &question, const QString &action) {
        QMessageBox box(QMessageBox::Warning, tr("Replace stored voices"), question, QMessageBox::Cancel, this);
        auto *save = box.addButton(tr("Save old bank first..."), QMessageBox::AcceptRole);
        auto *replace = box.addButton(action, QMessageBox::DestructiveRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        return box.clickedButton() == save      ? Answer::Save
               : box.clickedButton() == replace ? Answer::Discard
                                                : Answer::Cancel;
    };

    askToKeepBank = [this](bool canWrite) {
        QMessageBox box(QMessageBox::Warning, tr("Changed voices"),
                        canWrite ? tr("The changes to %1 are not stored in the synth yet.").arg(bankName_)
                                 : tr("The changes to %1 are not saved yet.").arg(bankName_),
                        QMessageBox::Discard | QMessageBox::Cancel, this);
        auto *write = canWrite ? box.addButton(tr("Write to synth"), QMessageBox::AcceptRole) : nullptr;
        auto *save = box.addButton(tr("Save bank to file..."), QMessageBox::AcceptRole);
        box.setDefaultButton(write ? write : save);
        box.exec();
        const auto *clicked = box.clickedButton();
        return write && clicked == write                     ? Answer::Write
               : clicked == save                             ? Answer::Save
               : clicked == box.button(QMessageBox::Discard) ? Answer::Discard
                                                             : Answer::Cancel;
    };
    askForBankFile = [this](const QString &suggestion) {
        return QFileDialog::getSaveFileName(this, tr("Save bank"), suggestion,
                                            tr("SysEx files (*.syx);;All files (*)"));
    };
    askForPlace = [this] {
        QStringList places;
        for (int i = 0; i < bankList_->count(); ++i)
            places << bankList_->item(i)->text();
        bool ok = false;
        const auto place =
            QInputDialog::getItem(this, tr("Store voice"),
                                  tr("Replace this voice in the list with \"%1\":").arg(displayName(*editor_.patch())),
                                  places, lastPlace_, false, &ok);
        return ok ? static_cast<int>(places.indexOf(place)) : -1;
    };

    askToDelete = [this](const QString &question) {
        QMessageBox box(QMessageBox::Warning, tr("Delete from library"), question, QMessageBox::Cancel, this);
        const auto *remove = box.addButton(tr("Delete"), QMessageBox::DestructiveRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        return box.clickedButton() == remove;
    };

    worker_->moveToThread(&thread_);
    connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
    connect(worker_, &MidiWorker::voiceRead, this,
            [this](const std::shared_ptr<Patch> &patch) { onVoiceRead(*patch); });
    connect(worker_, &MidiWorker::voiceSelected, this, [this](const std::shared_ptr<Patch> &patch) {
        const auto from = presetPlace(presetBanks_[presetBank()], presetList_->currentRow());
        if (!std::exchange(loadingInto_, false))
        {
            showVoice(*patch, tr("Loaded voice %1.").arg(from));
            return;
        }
        editor_.replace(*patch, tr("Load %1").arg(from));
        message_->show(
            tr("Loaded voice %1 into %2. Undo brings back the old voice.").arg(from, place(bankPrefix_, home_)));
        setState(false, true);
    });
    connect(worker_, &MidiWorker::voiceSent, this, [this] {
        message_->show(sentMessage_.isEmpty()
                           ? tr("The synth has the voice. Changes are sent to its edit buffer as you make them.")
                           : std::exchange(sentMessage_, {}));
        setState(false, true);
        if (controllersPage_)
            controllersPage_->sendStartValues();
        continueAfterWrite();
    });
    connect(worker_, &MidiWorker::bankRead, this,
            [this](const std::shared_ptr<std::vector<Patch>> &voices, const QByteArray &dump, bool newConnection) {
                if (replacing_)
                {
                    replaceBank(*voices, dump, live_ && !newConnection);
                    return;
                }
                const auto index = *readableBank();
                const auto &bank = device_->banks[index];
                const int home = sameBankOnSynth(index, reading_) ? home_ : -1;
                if (home_ >= 0 && home < 0)
                    editor_.undoStack().setClean(); // its changes were dealt with before reading
                showBank(std::move(*voices), dump, tr("Bank %1").arg(QString::fromStdString(bank.name)),
                         QString::fromStdString(bank.id));
                bankFromSynth_ = true;
                bankIndex_ = index;
                bankConnection_ = reading_;
                const auto message = tr("Read the bank. Click a voice to edit it. Changed voices are marked with * "
                                        "until you write the bank to the synth.");
                message_->show(message);
                // A synth that was just connected need not have the window's voice.
                const bool live = live_ && !newConnection;
                if (setHome(home) && live)
                    sendVoice(message);
                else
                    setState(false, live);
            });
    connect(worker_, &MidiWorker::bankWritten, this,
            [this](const std::shared_ptr<std::vector<Patch>> &voices, const QByteArray &dump) {
                const int home = home_;
                const auto &bank = device_->banks[writeIndex_];
                showBank(std::move(*voices), dump, tr("Bank %1").arg(QString::fromStdString(bank.name)),
                         QString::fromStdString(bank.id));
                bankFromSynth_ = true;
                bankIndex_ = writeIndex_;
                bankConnection_ = writeConnection_;
                setHome(home);
                // The synth may have reloaded its edit buffer, so send the voice again.
                if (live_)
                {
                    sendVoice(writtenMessage_);
                    return;
                }
                message_->show(writtenMessage_);
                setState(false, false);
                continueAfterWrite();
            });
    connect(worker_, &MidiWorker::bankInterrupted, this, [this] { bankInterrupted_ = true; });
    connect(worker_, &MidiWorker::failed, this, &MainWindow::showFailure);
    connect(worker_, &MidiWorker::connected, this, [this] {
        // This synth need not have the window's voice.
        if (live_)
            setState(busy_, false);
    });
    connect(worker_, &MidiWorker::banksRead, this, [this](const std::shared_ptr<std::vector<BankDef>> &banks) {
        std::vector<BankDef> presets, instruments;
        for (auto &bank : *banks)
        {
            for (const auto &old : bank.instruments ? instrumentBanks_ : presetBanks_)
                if (old.id == bank.id && old.size == bank.size)
                    bank.voices = old.voices;
            (bank.instruments ? instruments : presets).push_back(std::move(bank));
        }
        instrumentBanks_ = std::move(instruments);
        showPresetBanks(std::move(presets));
        showInstruments();
        if (presetsWanted_ && !presetBanks_.empty())
            readMissingNames();
        else
            readNextInstruments();
    });
    connect(worker_, &MidiWorker::nameRead, this, [this](const QString &id, int number, const QString &name) {
        const auto set = [&](BankDef &bank) {
            if (bank.id != id.toStdString() || number >= bank.size)
                return false;
            bank.voices.resize(static_cast<std::size_t>(bank.size));
            // Not empty, which would mean that it has not been read.
            bank.voices[static_cast<std::size_t>(number)] = (name.isEmpty() ? tr("(no name)") : name).toStdString();
            return true;
        };
        for (auto &bank : presetBanks_)
            if (set(bank) && &bank == &presetBanks_[presetBank()])
                presetList_->item(number)->setText(presetText(bank, number));
        for (auto &bank : instrumentBanks_)
            if (set(bank) && number % 25 == 0)
            {
                showInstruments();
                if (!busy_)
                    message_->show(tr("Reading the instrument names: %1 of %2").arg(number).arg(bank.size));
            }
    });
    connect(worker_, &MidiWorker::namesRead, this, [this](const QString &id) {
        if (std::any_of(instrumentBanks_.begin(), instrumentBanks_.end(),
                        [&](const auto &bank) { return bank.id == id.toStdString(); }))
        {
            if (!presetsWanted_) // otherwise continues after those
                readNextInstruments();
            return;
        }
        presetsWanted_ = false;
        updatePresetTab();
        if (!busy_)
            message_->show(tr("Read the preset names. They are kept for the next time."));
        savePresetNames();
        readNextInstruments();
    });
    connect(worker_, &MidiWorker::namesFailed, this, [this](const QString &message) {
        presetsWanted_ = false;
        if (std::exchange(instrumentsWanted_, false))
        {
            showInstruments();
            saveInstrumentNames(); // those that arrived
        }
        updatePresetTab();
        if (!message.isEmpty())
            message_->showProblem(message);
    });
    thread_.start();

    refreshPorts();
    message_->show(tr("Read the synth's voice, or choose one on the left."));
    setState(false, false);
    updateTitle();
}

MainWindow::~MainWindow()
{
    // The undo stack reports changes even while it is destroyed, after members
    // that updateTitle needs.
    editor_.undoStack().disconnect(this);
    controllerPort_.reset(); // gives the controller back to the user
    keyboard_->releaseAll();
    if (instrumentsWanted_)
        saveInstrumentNames(); // those that arrived; the others can be read later
    // Let the last edits reach the synth before the port closes.
    QMetaObject::invokeMethod(worker_, [w = worker_] { w->flush(); }, Qt::BlockingQueuedConnection);
    thread_.quit();
    thread_.wait();
}

void MainWindow::buildMidiDialog()
{
    midiDialog_ = new QDialog(this);
    midiDialog_->setWindowTitle(tr("MIDI settings"));
    midiDialog_->setObjectName("midiDialog");
    auto *form = new QFormLayout(midiDialog_);
    in_ = new QComboBox;
    in_->setObjectName("midiIn");
    out_ = new QComboBox;
    out_->setObjectName("midiOut");
    channel_ = new QSpinBox;
    channel_->setObjectName("channel");
    channel_->setRange(1, 16);
    for (auto *box : {in_, out_})
    {
        box->setMinimumContentsLength(28);
        box->setPlaceholderText(tr("Choose a port"));
        connect(box, &QComboBox::currentIndexChanged, this, &MainWindow::updateMidiButton);
    }
    connect(channel_, &QSpinBox::valueChanged, this, &MainWindow::updateMidiButton);
    form->addRow(tr("&Input, from the synth:"), in_);
    form->addRow(tr("&Output, to the synth:"), out_);
    form->addRow(tr("&Channel:"), channel_);
    if (device_->deviceIds > 0)
    {
        deviceId_ = new QSpinBox;
        deviceId_->setObjectName("deviceId");
        deviceId_->setRange(0, device_->deviceIds - 1);
        deviceId_->setToolTip(tr("As set in the synth's MIDI menu. It is not the channel."));
        form->addRow(tr("&Device ID:"), deviceId_);
    }
    if (backend_.openRaw) // all synths here have a layout for it
    {
        controllerOn_ = new QCheckBox(tr("&Use Launch Control XL 3"));
        controllerOn_->setObjectName("controllerOn");
        controllerOn_->setToolTip(tr("Its knobs, faders and buttons then edit the voice. Other programs cannot use\n"
                                     "its DAW mode at the same time. Your own custom modes are not changed."));
        controllerStatus_ = new QLabel;
        controllerStatus_->setObjectName("controllerStatus");
        form->addRow(controllerOn_, controllerStatus_);
    }
    auto *refresh = new QPushButton(tr("Look for ports again"));
    refresh->setObjectName("refresh");
    refresh->setAutoDefault(false);
    connect(refresh, &QPushButton::clicked, this, &MainWindow::refreshPorts);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    buttons->addButton(refresh, QDialogButtonBox::ResetRole);
    connect(buttons, &QDialogButtonBox::rejected, midiDialog_, &QDialog::accept);
    form->addRow(buttons);
}

void MainWindow::buildController()
{
    if (!controllerOn_)
        return;
    LayerController *layers = nullptr;
    if (fmPage_)
        controller_ = new FmController(*device_, this);
    else
        controller_ = layers = new LayerController(*device_, this);
    connect(controllerOn_, &QCheckBox::toggled, this, &MainWindow::connectController);
    connect(controller_, &SurfaceController::activeChanged, this, [this](bool active) {
        if (controllerPort_)
            controllerStatus_->setText(active ? tr("Connected") : tr("Connected, in a custom mode"));
    });
    connect(controller_, &SurfaceController::send, this, [this](int key, const Bytes &message) {
        if (controllerPort_)
            controllerPort_->send(key, message);
    });
    // Not behind a question or a file dialog.
    const auto free = [] { return !QApplication::activeModalWidget() && !QApplication::activePopupWidget(); };
    connect(controller_, &SurfaceController::edited, this, [this, free](int index, int raw, int gesture) {
        if (free())
            editor_.setValue(index, raw, gesture);
    });
    if (fmPage_)
    {
        connect(controller_, &SurfaceController::partSelected, fmPage_, &FmPage::select);
        connect(fmPage_, &FmPage::selected, controller_, &SurfaceController::setPart);
    }
    else
    {
        connect(controller_, &SurfaceController::partSelected, layerPage_, &LayerPage::select);
        connect(layerPage_, &LayerPage::selected, controller_, &SurfaceController::setPart);
        connect(controllersPage_, &ControllersPage::positionChanged, layers, &LayerController::showPosition);
        connect(controllersPage_, &ControllersPage::useChanged, layers, &LayerController::showUse);
        connect(layers, &LayerController::controllerTurned, this, [this, free](int controller, int value) {
            if (free())
                controllersPage_->setPosition(controller, value);
        });
        connect(layers, &LayerController::instrumentStepped, this, [this, free](int step) {
            if (free())
                layerPage_->stepInstrument(step);
        });
        layers->instrumentName = [this] { return layerPage_->instrumentText().toStdString(); };
    }
    const auto command = [this, free](auto signal, auto slot) {
        connect(controller_, signal, this, [free, slot] {
            if (free())
                slot();
        });
    };
    command(&SurfaceController::compareClicked, [this] { setComparing(!comparing_); });
    command(&SurfaceController::undoClicked, [this] { editor_.undoStack().undo(); });
    command(&SurfaceController::redoClicked, [this] { editor_.undoStack().redo(); });
    command(&SurfaceController::readClicked, [this] { readVoice(); });
}

void MainWindow::connectController(bool on)
{
    controllerPort_.reset();
    controller_->stop();
    controllerStatus_->clear();
    if (!on)
        return;
    const auto [in, out] = lcxl3::findPorts(backend_.list());
    if (in.empty() || out.empty())
    {
        controllerStatus_->setText(tr("Not found"));
        message_->showProblem(tr("The Launch Control XL 3 was not found. Connect it by USB, then use Look for ports "
                                 "again in the MIDI settings."));
        return;
    }
    controllerStatus_->setText(tr("Connecting..."));
    controllerPort_ = std::make_unique<ControllerPort>(backend_);
    auto *port = controllerPort_.get();
    connect(port, &ControllerPort::received, controller_, &SurfaceController::handle);
    connect(
        port, &ControllerPort::failed, this,
        [this, port](const QString &message) {
            if (controllerPort_.get() != port)
                return; // an earlier connection
            controllerPort_.reset();
            controller_->stop();
            controllerStatus_->setText(tr("Not connected"));
            message_->showProblem(tr("The Launch Control XL 3 cannot be used. %1").arg(message));
        },
        Qt::QueuedConnection);
    port->open(in, out, SurfaceController::startMessages(), SurfaceController::endMessages());
    QTimer::singleShot(3000, port, [this] {
        if (!controller_->active() && controllerStatus_->text() == tr("Connecting..."))
            controllerStatus_->setText(tr("No answer"));
    });
}

void MainWindow::updateController()
{
    if (!controller_)
        return;
    SurfaceController::State s;
    s.voice = editor_.patch().has_value();
    s.locked = busy_ || comparing_;
    s.live = live_;
    s.comparing = comparing_;
    s.canCompare = compare_->isEnabled();
    s.canUndo = s.voice && !s.locked && editor_.undoStack().canUndo();
    s.canRedo = s.voice && !s.locked && editor_.undoStack().canRedo();
    s.canRead = !s.locked;
    if (s.voice)
        s.name = printable((comparing_ ? original() : *editor_.patch()).name());
    controller_->setState(s);
}

// The voice on the left, the synth on the right.
QWidget *MainWindow::buildTopBar()
{
    auto *bar = new QWidget;
    auto *layout = new QHBoxLayout(bar);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(name_);
    saveButton_ = new QPushButton(tr("Save"));
    saveButton_->setObjectName("save");
    auto *menu = new QMenu(saveButton_);
    menu->addActions({storeVoice_, addToLibrary_, saveAs_});
    saveButton_->setMenu(menu);
    layout->addWidget(saveButton_);
    compareButton_ = new QPushButton(tr("Compare"));
    compareButton_->setObjectName("compareButton");
    compareButton_->setCheckable(true);
    compareButton_->setToolTip(compare_->toolTip());
    connect(compareButton_, &QPushButton::clicked, this, &MainWindow::setComparing);
    layout->addWidget(compareButton_);
    layout->addStretch(1);
    read_ = new QPushButton(tr("&Read voice"));
    read_->setObjectName("read");
    read_->setToolTip(tr("Gets the voice that the synth is playing"));
    connect(read_, &QPushButton::clicked, this, &MainWindow::readVoice);
    layout->addWidget(read_);
    send_ = new QPushButton(tr("&Send voice"));
    send_->setObjectName("send");
    send_->setToolTip(tr("Makes the synth play the voice in this window"));
    connect(send_, &QPushButton::clicked, this, [this] { sendVoice(); });
    layout->addWidget(send_);
    layout->addSpacing(8);
    midiButton_ = new QPushButton;
    midiButton_->setObjectName("midi");
    connect(midiButton_, &QPushButton::clicked, midiDialog_, &QDialog::open);
    layout->addWidget(midiButton_);
    // As high as the name.
    for (auto *button : {saveButton_, compareButton_, read_, send_, midiButton_})
        button->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    bar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    return bar;
}

void MainWindow::updateMidiButton()
{
    if (!midiButton_)
        return; // still being built
    QPixmap dot(20, 20);
    dot.setDevicePixelRatio(2);
    dot.fill(Qt::transparent);
    {
        QPainter painter(&dot);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(live_ ? QColor(0x2e, 0xa0, 0x43) : QColor(0x9a, 0x9a, 0x9a));
        painter.drawEllipse(QRectF(1, 1, 8, 8));
    }
    QIcon icon(dot);
    icon.addPixmap(dot, QIcon::Disabled); // still connected while comparing
    midiButton_->setIcon(icon);
    const auto c = connection();
    midiButton_->setText(c.in.empty() || c.out.empty()
                             ? tr("Set up MIDI...")
                             : tr("%1, channel %2").arg(out_->currentText()).arg(channel_->value()));
    midiButton_->setToolTip((live_ ? tr("The synth has the voice in this window and follows your changes.")
                                   : tr("The synth does not follow this window. Read or send a voice to connect.")) +
                            '\n' + tr("Click to change the MIDI settings."));
}

// What is used less, in a menu.
QToolButton *MainWindow::moreButton(const QList<QAction *> &actions)
{
    auto *button = new QToolButton;
    button->setText(tr("More"));
    button->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(button);
    menu->addActions(actions);
    button->setMenu(menu);
    return button;
}

void MainWindow::buildVoicesPanel()
{
    voicesTabs_ = new QTabWidget;
    voicesTabs_->setObjectName("voicesTabs");
    voicesTabs_->setDocumentMode(true);
    bankTab_ = buildBankTab();
    presetTab_ = buildPresetTab();
    libraryTab_ = buildLibraryTab();
    voicesTabs_->addTab(bankTab_, tr("Bank"));
    voicesTabs_->addTab(presetTab_, tr("Presets"));
    voicesTabs_->addTab(libraryTab_, tr("Library"));
    voicesTabs_->setTabVisible(voicesTabs_->indexOf(presetTab_), presetBank_->count() > 0 || asksForNames_);
    voicesTabs_->setTabEnabled(voicesTabs_->indexOf(libraryTab_), false); // until there is one
    if (presetBank_->count() > 0 || asksForNames_)
        voicesTabs_->setCurrentWidget(presetTab_); // these can be played without reading anything first

    voicesPanel_ = new QDockWidget(tr("Voices"));
    voicesPanel_->setObjectName("voicesPanel");
    voicesPanel_->setFeatures(QDockWidget::DockWidgetClosable);
    voicesPanel_->setAllowedAreas(Qt::LeftDockWidgetArea);
    voicesPanel_->setTitleBarWidget(new QWidget); // no caption: the tabs say what it is
    voicesPanel_->setWidget(voicesTabs_);
    addDockWidget(Qt::LeftDockWidgetArea, voicesPanel_);
    auto *show = voicesPanel_->toggleViewAction();
    show->setText(tr("&Voices"));
    viewMenu_->insertAction(keyboardOn_, show);
}

void MainWindow::showTab(QWidget *tab)
{
    voicesTabs_->setCurrentWidget(tab);
    voicesPanel_->show();
}

QWidget *MainWindow::buildBankTab()
{
    bankPages_ = new QStackedWidget;
    auto *empty = new QWidget;
    auto *layout = new QVBoxLayout(empty);
    const bool readable = readableBank().has_value();
    auto *text = new QLabel(readable ? tr("The voices stored in the synth appear here.")
                                     : tr("The voices of a file with several voices appear here."));
    text->setWordWrap(true);
    layout->addWidget(text);
    auto *read = new QPushButton(tr("Read bank from synth"));
    connect(read, &QPushButton::clicked, readBank_, &QAction::trigger);
    read->setVisible(readable);
    for (auto *action : {readBank_, writeBank_, initBank_})
        action->setVisible(readable);
    layout->addWidget(read);
    auto *open = new QPushButton(tr("Open bank file..."));
    connect(open, &QPushButton::clicked, open_, &QAction::trigger);
    layout->addWidget(open);
    layout->addStretch(1);
    bankPages_->addWidget(empty);

    auto *content = new QWidget;
    layout = new QVBoxLayout(content);
    auto *head = new QHBoxLayout;
    bankTitle_ = new QLabel;
    bankTitle_->setObjectName("bankTitle");
    bankTitle_->setWordWrap(true);
    bankTitle_->setTextFormat(Qt::PlainText);
    head->addWidget(bankTitle_, 1);
    head->addWidget(moreButton({readBank_, saveBank_, initBank_}));
    layout->addLayout(head);
    bankList_ = new QListWidget;
    bankList_->setObjectName("bankVoices");
    bankList_->setAccessibleName(tr("Voices in the bank"));
    layout->addWidget(bankList_);
    writeButton_ = new QPushButton(tr("&Write bank to synth"));
    writeButton_->setObjectName("writeButton");
    connect(writeButton_, &QPushButton::clicked, writeBank_, &QAction::trigger);
    layout->addWidget(writeButton_);
    const auto load = [this](QListWidgetItem *item) { loadBankVoice(bankList_->row(item)); };
    connect(bankList_, &QListWidget::itemClicked, this, load);
    connect(bankList_, &QListWidget::itemActivated, this, load); // Enter
    bankList_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(bankList_, &QWidget::customContextMenuRequested, this, &MainWindow::showBankMenu);
    bankPages_->addWidget(content);
    return bankPages_;
}

void MainWindow::showBankMenu(const QPoint &position)
{
    const auto *item = bankList_->itemAt(position);
    if (!item)
        return;
    const int row = bankList_->row(item);
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    auto *store = menu->addAction(editor_.patch() ? tr("Replace with \"%1\"").arg(displayName(*editor_.patch()))
                                                  : tr("Replace with the voice in the window"),
                                  this, [this, row] { storeVoiceAt(row); });
    store->setObjectName("storeHere");
    store->setEnabled(editor_.patch() && row != home_);
    auto *revert = menu->addAction(tr("Revert changes"), this, [this, row] { revertVoice(row); });
    revert->setObjectName("revertHere");
    revert->setEnabled(bankChanged_[static_cast<std::size_t>(row)]);
    // The right click selected the row, but the window still has the other voice.
    bankList_->setCurrentRow(home_);
    menu->popup(bankList_->viewport()->mapToGlobal(position));
}

// Banks that the synth cannot send: their voices are loaded one by one.
QWidget *MainWindow::buildPresetTab()
{
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    presetBank_ = new QComboBox;
    presetBank_->setObjectName("presetBank");
    presetBank_->setAccessibleName(tr("Preset bank"));
    layout->addWidget(presetBank_);
    presetList_ = new QListWidget;
    presetList_->setObjectName("presets");
    presetList_->setAccessibleName(tr("Presets"));
    layout->addWidget(presetList_);
    readNames_ = new QPushButton(tr("Read preset names"));
    readNames_->setObjectName("readNames");
    layout->addWidget(readNames_);
    connect(readNames_, &QPushButton::clicked, this, [this] { readPresetNames(false); });
    const auto driver = makeDriver_(0, 0);
    asksForNames_ = !driver->requestBanks().empty();
    readNamesAgain_->setVisible(asksForNames_);
    readInstruments_->setVisible(asksForNames_);
    connect(presetBank_, &QComboBox::currentIndexChanged, this, &MainWindow::showPresets);
    // By the user, not at the start of the program.
    connect(presetBank_, &QComboBox::activated, this, [this] {
        const auto c = connection();
        if (asksForNames_ && namesMissing() && !c.in.empty() && !c.out.empty())
            readMissingNames();
    });
    std::vector<BankDef> banks;
    if (!asksForNames_)
        for (std::size_t i = 0; i < device_->banks.size(); ++i)
            if (driver->requestBank(i).empty())
                banks.push_back(device_->banks[i]);
    showPresetBanks(std::move(banks));
    connect(presetList_, &QListWidget::itemClicked, this, &MainWindow::loadPreset);
    connect(presetList_, &QListWidget::itemActivated, this, &MainWindow::loadPreset); // Enter
    presetList_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(presetList_, &QWidget::customContextMenuRequested, this, &MainWindow::showPresetMenu);
    return content;
}

void MainWindow::showPresetMenu(const QPoint &position)
{
    auto *item = presetList_->itemAt(position);
    if (!item)
        return;
    presetList_->setCurrentItem(item);
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->addAction(tr("Load"), this, &MainWindow::loadPreset);
    auto *into = menu->addAction(home_ >= 0 ? tr("Load into %1").arg(place(bankPrefix_, home_))
                                            : tr("Load into bank (click a voice there first)"),
                                 this, &MainWindow::loadPresetInto);
    into->setObjectName("loadInto");
    into->setEnabled(home_ >= 0);
    menu->popup(presetList_->viewport()->mapToGlobal(position));
}

std::size_t MainWindow::presetBank() const
{
    return static_cast<std::size_t>(presetBank_->currentIndex());
}

void MainWindow::showPresetBanks(std::vector<BankDef> banks)
{
    const auto current = presetBank_->currentText();
    presetBanks_ = std::move(banks);
    {
        const QSignalBlocker block(presetBank_);
        presetBank_->clear();
        for (const auto &bank : presetBanks_)
        {
            const auto name = QString::fromStdString(bank.name);
            presetBank_->addItem(asksForNames_ ? name : tr("Bank %1").arg(name));
        }
        presetBank_->setCurrentIndex(presetBanks_.empty() ? -1 : std::max(0, presetBank_->findText(current)));
    }
    showPresets();
}

void MainWindow::showPresets()
{
    presetList_->clear();
    if (presetBank_->currentIndex() >= 0)
        for (int i = 0; i < presetBanks_[presetBank()].size; ++i)
            presetList_->addItem(presetText(presetBanks_[presetBank()], i));
    updatePresetTab();
}

QString MainWindow::presetText(const BankDef &bank, int row) const
{
    const auto i = static_cast<std::size_t>(row);
    return (bank.fromZero ? QString("%1").arg(row, 3, 10, QChar('0')) : place(QString::fromStdString(bank.id), row)) +
           (i < bank.voices.size() ? "  " + QString::fromStdString(bank.voices[i]) : QString());
}

QString MainWindow::presetPlace(const BankDef &bank, int row) const
{
    return bank.fromZero ? QString("%1, %2").arg(QString::fromStdString(bank.name)).arg(row, 3, 10, QChar('0'))
                         : place(QString::fromStdString(bank.id), row);
}

// In the bank that is shown; or the banks are not known either.
bool MainWindow::namesMissing() const
{
    if (!asksForNames_)
        return false;
    if (presetBank_->currentIndex() < 0)
        return true;
    return !presetBanks_[presetBank()].complete();
}

void MainWindow::updatePresetTab()
{
    presetBank_->setVisible(!presetBanks_.empty());
    readNames_->setVisible(namesMissing() && !presetsWanted_);
    readNamesAgain_->setEnabled(!busy_ && !presetsWanted_);
    readInstruments_->setEnabled(!busy_ && !instrumentsWanted_);
}

// again: because they may have changed in the synth.
void MainWindow::readPresetNames(bool again)
{
    if (!checkPorts())
        return;
    showTab(presetTab_);
    if (!again && !presetBanks_.empty())
        return readMissingNames();
    if (presetBank_->currentIndex() >= 0)
        presetBanks_[presetBank()].voices.clear();
    presetsWanted_ = true;
    showPresets();
    message_->show(tr("Reading the preset names..."));
    QMetaObject::invokeMethod(worker_, [w = worker_, c = connection()] { w->readBanks(c); });
}

void MainWindow::readMissingNames()
{
    presetsWanted_ = true;
    updatePresetTab();
    message_->show(tr("Reading the preset names..."));
    QMetaObject::invokeMethod(
        worker_, [w = worker_, c = connection(), bank = presetBanks_[presetBank()]] { w->readNames(c, bank); });
}

// Those that are missing. Asks for the banks each time, as another ROM may have been installed.
void MainWindow::readInstrumentNames()
{
    if (!checkPorts())
        return;
    instrumentsWanted_ = true;
    updatePresetTab();
    showInstruments();
    message_->show(tr("Reading the instrument names..."));
    QMetaObject::invokeMethod(worker_, [w = worker_, c = connection()] { w->readBanks(c); });
}

// Starts or continues, after the names of presets were read in between.
void MainWindow::readNextInstruments()
{
    if (!instrumentsWanted_)
        return;
    for (const auto &bank : instrumentBanks_)
        if (!bank.complete())
        {
            QMetaObject::invokeMethod(worker_, [w = worker_, c = connection(), bank] { w->readNames(c, bank); });
            return;
        }
    instrumentsWanted_ = false;
    updatePresetTab();
    showInstruments();
    if (!busy_)
        message_->show(tr("Read the instrument names. They are kept for the next time."));
    saveInstrumentNames();
}

void MainWindow::showInstruments()
{
    if (layerPage_)
        layerPage_->showInstruments(instrumentBanks_, instrumentsWanted_);
}

namespace {

// Nothing if there is no such file yet, or if it is damaged: the names can be read again.
std::vector<BankDef> loadBanks(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    try
    {
        std::vector<BankDef> banks;
        for (const auto &bank : nlohmann::json::parse(file.readAll().toStdString()))
            banks.push_back(BankDef::fromJson(bank));
        return banks;
    } catch (const std::exception &)
    {
        return {};
    }
}

} // namespace

void MainWindow::openPresetNames(const QString &path)
{
    if (!asksForNames_)
        return;
    namesPath_ = path;
    if (auto banks = loadBanks(path); !banks.empty())
        showPresetBanks(std::move(banks));
}

void MainWindow::openInstrumentNames(const QString &path)
{
    if (!asksForNames_)
        return;
    instrumentsPath_ = path;
    instrumentBanks_ = loadBanks(path);
    showInstruments();
}

void MainWindow::savePresetNames()
{
    saveBanks(namesPath_, presetBanks_);
}

void MainWindow::saveInstrumentNames()
{
    saveBanks(instrumentsPath_, instrumentBanks_);
}

void MainWindow::saveBanks(const QString &path, const std::vector<BankDef> &banks)
{
    if (path.isEmpty())
        return;
    auto json = nlohmann::json::array();
    for (const auto &bank : banks)
        json.push_back(bank.toJson());
    if (const auto error = writeFile(path, QByteArray::fromStdString(json.dump(1))); !error.isEmpty())
        message_->showProblem(tr("Cannot save the names in %1: %2").arg(QDir::toNativeSeparators(path), error));
}

// The bank that the synth can send and receive, if any.
std::optional<std::size_t> MainWindow::readableBank() const
{
    const auto driver = makeDriver_(0, 0);
    for (std::size_t i = 0; i < device_->banks.size(); ++i)
        if (!driver->requestBank(i).empty())
            return i;
    return std::nullopt;
}

namespace {

// Columns of the library list; the favourites are shown first.
enum LibraryColumn {
    VoiceColumn,
    SourceColumn,
    FavouriteColumn
};

qint64 libraryId(const QTreeWidgetItem *item)
{
    return item->data(VoiceColumn, Qt::UserRole).toLongLong();
}

bool isFavourite(const QTreeWidgetItem *item)
{
    return item->data(FavouriteColumn, Qt::UserRole).toBool();
}

void markFavourite(QTreeWidgetItem *item, bool favourite)
{
    item->setData(FavouriteColumn, Qt::UserRole, favourite);
    item->setText(FavouriteColumn, favourite ? QString(QChar(0x2605)) : QString(QChar(0x2606))); // stars
    item->setData(FavouriteColumn, Qt::AccessibleTextRole,
                  favourite ? MainWindow::tr("Favourite") : MainWindow::tr("Not a favourite"));
}

// Edits a name in the list, with the synth's limits.
class NameDelegate : public QStyledItemDelegate {
public:
    NameDelegate(QObject *parent, int length, std::function<void(const QModelIndex &, const QString &)> rename)
        : QStyledItemDelegate(parent), length_(length), rename_(std::move(rename))
    {}

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        auto *edit = new QLineEdit(parent);
        edit->setObjectName("renameEdit");
        edit->setAccessibleName(MainWindow::tr("Voice name"));
        edit->setMaxLength(length_);
        edit->setValidator(new QRegularExpressionValidator(QRegularExpression("[ -~]*"), edit)); // ASCII
        return edit;
    }
    void setModelData(QWidget *editor, QAbstractItemModel *, const QModelIndex &index) const override
    {
        // Also arrives here if nothing was typed.
        if (const auto *edit = qobject_cast<QLineEdit *>(editor); edit && edit->isModified())
            rename_(index, edit->text());
    }

protected:
    // Tab finishes, like Enter. Otherwise the next column would be edited.
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::KeyPress)
            if (const int key = static_cast<QKeyEvent *>(event)->key(); key == Qt::Key_Tab || key == Qt::Key_Backtab)
            {
                QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QStyledItemDelegate::eventFilter(object, &enter);
                return true;
            }
        return QStyledItemDelegate::eventFilter(object, event);
    }

private:
    int length_;
    std::function<void(const QModelIndex &, const QString &)> rename_;
};

} // namespace

QWidget *MainWindow::buildLibraryTab()
{
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    librarySearch_ = new QLineEdit;
    librarySearch_->setObjectName("librarySearch");
    librarySearch_->setPlaceholderText(tr("Search by voice or file name"));
    librarySearch_->setClearButtonEnabled(true);
    layout->addWidget(librarySearch_);
    onlyFavourites_ = new QCheckBox(tr("Favourites onl&y"));
    onlyFavourites_->setObjectName("onlyFavourites");
    auto *head = new QHBoxLayout;
    head->addWidget(onlyFavourites_, 1);
    head->addWidget(moreButton({importFiles_, importFolder_, favourite_, renameVoice_, deleteVoices_}));
    layout->addLayout(head);
    connect(onlyFavourites_, &QCheckBox::toggled, this, &MainWindow::showLibrary);
    libraryList_ = new QTreeWidget;
    libraryList_->setObjectName("libraryVoices");
    libraryList_->setAccessibleName(tr("Voices in the library"));
    libraryList_->setHeaderLabels({tr("Voice"), tr("From"), QString(QChar(0x2605))});
    libraryList_->headerItem()->setToolTip(FavouriteColumn, tr("Favourites"));
    auto *header = libraryList_->header();
    header->setStretchLastSection(false);
    header->moveSection(FavouriteColumn, 0);
    header->setSectionResizeMode(FavouriteColumn, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(SourceColumn, QHeaderView::Stretch);
    libraryList_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    libraryList_->setRootIsDecorated(false);
    libraryList_->setUniformRowHeights(true);
    layout->addWidget(libraryList_);
    libraryCount_ = new QLabel;
    libraryCount_->setObjectName("libraryCount");
    layout->addWidget(libraryCount_);
    libraryList_->addActions({favourite_, renameVoice_, deleteVoices_});
    libraryList_->setEditTriggers(QAbstractItemView::NoEditTriggers); // clicks load voices
    libraryList_->setItemDelegateForColumn(
        VoiceColumn, new NameDelegate(libraryList_, static_cast<int>(device_->patchName.length),
                                      [this](const QModelIndex &index, const QString &name) {
                                          renameLibraryVoice(libraryList_->topLevelItem(index.row()), name);
                                      }));
    connect(renameVoice_, &QAction::triggered, this, [this] {
        showTab(libraryTab_);
        auto *item = libraryList_->selectedItems().value(0);
        libraryList_->scrollToItem(item);
        libraryList_->editItem(item, VoiceColumn);
    });
    libraryList_->setContextMenuPolicy(Qt::ActionsContextMenu);
    connect(favourite_, &QAction::triggered, this, [this] { toggleFavourites(libraryList_->selectedItems()); });
    connect(deleteVoices_, &QAction::triggered, this, &MainWindow::deleteLibraryVoices);
    connect(new QShortcut(QKeySequence::Delete, libraryList_, nullptr, nullptr, Qt::WidgetShortcut),
            &QShortcut::activated, this, &MainWindow::deleteLibraryVoices);
    connect(libraryList_, &QTreeWidget::itemSelectionChanged, this, &MainWindow::updateLibraryButtons);
    connect(importFiles_, &QAction::triggered, this, [this] {
        importVoices(QFileDialog::getOpenFileNames(this, tr("Import voices"), directory_,
                                                   tr("SysEx files (*.syx);;All files (*)")));
    });
    connect(importFolder_, &QAction::triggered, this, [this] {
        if (const auto path = QFileDialog::getExistingDirectory(this, tr("Import voices"), directory_); !path.isEmpty())
            importVoices({path});
    });
    connect(librarySearch_, &QLineEdit::textChanged, this, &MainWindow::showLibrary);
    connect(librarySearch_, &QLineEdit::returnPressed, librarySearch_, &QWidget::clearFocus);
    connect(libraryList_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item, int column) {
        if (QGuiApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier))
            return; // selecting several
        if (column != FavouriteColumn)
            return loadLibraryVoice(libraryId(item));
        toggleFavourites({item});
        libraryList_->setCurrentItem(item, VoiceColumn); // so that Enter loads it
    });
    connect(libraryList_, &QTreeWidget::itemActivated, this, [this](const QTreeWidgetItem *item, int column) {
        if (column != FavouriteColumn) // Enter, or a double click
            loadLibraryVoice(libraryId(item));
    });

    return content;
}

void MainWindow::openLibrary(const QString &path)
{
    try
    {
        library_.reset();
        library_ = std::make_unique<VoiceLibrary>(path, device_);
        showLibrary();
    } catch (const std::exception &e)
    {
        library_.reset();
        message_->showProblem(
            tr("Cannot open %1. %2").arg(QDir::toNativeSeparators(path), QString::fromStdString(e.what())));
    }
    voicesTabs_->setTabEnabled(voicesTabs_->indexOf(libraryTab_), library_ != nullptr);
    updateLibraryButtons();
}

// Lists what matches the search. Voices that stay in the list stay selected.
void MainWindow::showLibrary()
{
    if (!library_)
        return;
    try
    {
        const auto found = library_->find(librarySearch_->text(), onlyFavourites_->isChecked());
        QSet<qint64> selected;
        for (const auto *item : libraryList_->selectedItems())
            selected << libraryId(item);
        QList<QTreeWidgetItem *> items;
        for (const auto &e : found)
        {
            auto from = e.path.isEmpty() ? tr("(added)") : QFileInfo(e.path).completeBaseName();
            if (e.position > 0)
                from += QString(" %1").arg(e.position, 2, 10, QChar('0'));
            auto *item = new QTreeWidgetItem({e.name.isEmpty() ? tr("(no name)") : e.name, from});
            item->setData(VoiceColumn, Qt::UserRole, e.id);
            item->setToolTip(SourceColumn, QDir::toNativeSeparators(e.path));
            item->setFlags(item->flags() | Qt::ItemIsEditable);
            markFavourite(item, e.favourite);
            items << item;
        }
        libraryList_->clear();
        libraryList_->addTopLevelItems(items);
        for (auto *item : items)
            if (selected.contains(libraryId(item)))
                item->setSelected(true);
        const int all = library_->count();
        libraryCount_->setText(all == 0
                                   ? tr("The library is empty. Import files, or add the voice in the window with Save.")
                                   : tr("%1 of %2 voices").arg(items.size()).arg(all));
    } catch (const std::exception &e)
    {
        message_->showProblem(QString::fromStdString(e.what()));
    }
}

void MainWindow::importVoices(const QStringList &paths)
{
    if (!library_ || paths.isEmpty())
        return;
    directory_ = QFileInfo(paths.front()).isDir() ? paths.front() : QFileInfo(paths.front()).absolutePath();
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    try
    {
        const auto r = library_->import(paths, makeDriver_);
        auto text = tr("Imported %1 new voices from %2 files.").arg(r.added).arg(r.files);
        if (r.known > 0)
            text += ' ' + tr("%1 were in the library already.").arg(r.known);
        if (r.damaged > 0)
            text += ' ' + tr("%1 were left out because they contain invalid values.").arg(r.damaged);
        if (!r.skipped.isEmpty())
            text += ' ' + tr("%1 files have no readable voice, for example %2.")
                              .arg(r.skipped.size())
                              .arg(QFileInfo(r.skipped.front()).fileName());
        message_->show(text);
        showTab(libraryTab_);
    } catch (const std::exception &e)
    {
        message_->showProblem(tr("Nothing was imported. %1").arg(QString::fromStdString(e.what())));
    }
    QGuiApplication::restoreOverrideCursor();
    showLibrary();
}

void MainWindow::addToLibrary()
{
    if (!library_ || !editor_.patch() || busy_)
        return;
    if (name_->isModified()) // a menu does not end editing the name
        editor_.setName(name_->text().toStdString());
    const auto voice = *editor_.patch();
    if (const auto damaged = countOutOfRange(voice); damaged > 0)
    {
        message_->showProblem(
            tr("%1 was not added to the library because it contains invalid values.").arg(displayName(voice)));
        return;
    }
    try
    {
        const auto added = library_->add(voice);
        const bool sameName = added.name == QString::fromStdString(printable(voice.name())).trimmed();
        if (added.isNew)
            message_->show(tr("Added %1 to the library.").arg(displayName(voice)));
        else if (sameName)
            message_->show(tr("%1 is in the library already.").arg(displayName(voice)));
        else
            message_->show(tr("This sound is in the library already, as \"%1\". Press F2 in the list to rename it.")
                               .arg(added.name));
        // The library keeps the changes. A file or the bank would still be without them.
        if (sameName && home_ < 0 && file_.isEmpty())
            editor_.undoStack().setClean();
        showLibrary();
        libraryList_->clearSelection();
        for (int i = 0; i < libraryList_->topLevelItemCount(); ++i)
            if (auto *item = libraryList_->topLevelItem(i); libraryId(item) == added.id)
            {
                libraryList_->setCurrentItem(item);
                libraryList_->scrollToItem(item);
            }
    } catch (const std::exception &e)
    {
        message_->showProblem(tr("Nothing was added. %1").arg(QString::fromStdString(e.what())));
    }
}

// Marks them all, or unmarks them if all are marked. An unmarked voice stays in the list
// of favourites until that is shown anew, so that a mistake is easy to correct.
void MainWindow::toggleFavourites(const QList<QTreeWidgetItem *> &items)
{
    if (!library_ || items.isEmpty())
        return;
    const bool favourite = !std::all_of(items.begin(), items.end(), isFavourite);
    QList<qint64> ids;
    for (const auto *item : items)
        ids << libraryId(item);
    try
    {
        library_->setFavourite(ids, favourite);
        for (auto *item : items)
            markFavourite(item, favourite);
    } catch (const std::exception &e)
    {
        message_->showProblem(QString::fromStdString(e.what()));
    }
}

// The voice stays where it is until the list is shown anew, so that it does not disappear from
// view. The voice in the window is a copy and keeps its name.
void MainWindow::renameLibraryVoice(QTreeWidgetItem *item, const QString &name)
{
    if (!library_ || !item)
        return;
    if (name.trimmed().isEmpty())
        return message_->showProblem(tr("The voice was not renamed, because it needs a name."));
    try
    {
        const auto old = item->text(VoiceColumn);
        item->setText(VoiceColumn, library_->rename(libraryId(item), name));
        message_->show(tr("Renamed %1 to %2 in the library.").arg(old, item->text(VoiceColumn)));
    } catch (const std::exception &e)
    {
        message_->showProblem(tr("The voice was not renamed. %1").arg(QString::fromStdString(e.what())));
    }
}

void MainWindow::deleteLibraryVoices()
{
    const auto items = libraryList_->selectedItems();
    if (!library_ || busy_ || items.isEmpty())
        return;
    const auto what =
        items.size() == 1 ? QString("\"%1\"").arg(items.front()->text(VoiceColumn)) : tr("%1 voices").arg(items.size());
    QList<qint64> ids;
    for (const auto *item : items)
        ids << libraryId(item);
    if (!askToDelete(
            tr("Delete %1 from the library? This cannot be undone. Files and the synth are not changed.").arg(what)))
        return;
    try
    {
        library_->remove(ids);
        message_->show(tr("Deleted %1 from the library.").arg(what));
    } catch (const std::exception &e)
    {
        message_->showProblem(tr("Nothing was deleted. %1").arg(QString::fromStdString(e.what())));
    }
    showLibrary();
}

void MainWindow::updateLibraryButtons()
{
    addToLibrary_->setEnabled(library_ && editor_.patch() && !busy_);
    importFiles_->setEnabled(library_ && !busy_);
    importFolder_->setEnabled(library_ && !busy_);
    const bool selected = library_ && !libraryList_->selectedItems().isEmpty();
    favourite_->setEnabled(selected);
    renameVoice_->setEnabled(library_ && libraryList_->selectedItems().size() == 1);
    deleteVoices_->setEnabled(selected);
}

void MainWindow::loadLibraryVoice(qint64 id)
{
    // A double click also arrives here a second time, while the voice is being sent.
    if (busy_ || !mayDiscardChanges())
        return;
    std::optional<Patch> voice;
    try
    {
        voice = library_->voice(id);
    } catch (const std::exception &e)
    {
        message_->showProblem(QString::fromStdString(e.what()));
        return;
    }
    file_.clear();
    setHome(-1);
    editor_.load(*voice);
    if (live_ || bankFromSynth_)
        sendVoice();
    else
    {
        message_->show(tr("Opened %1. Use Send voice to hear it on the synth.").arg(displayName(*voice)));
        setState(false, false);
    }
}

// One tab per page and one box per group, in the order of the description. Parameters
// on a page made for the synth are left out of these. Many boxes are put below each other, in
// columns of about the same height.
QWidget *MainWindow::buildPages()
{
    auto *tabs = new QTabWidget;
    tabs->setObjectName("pages");
    const auto addTab = [tabs](QWidget *content, const QString &name) {
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidget(content);
        tabs->addTab(scroll, name);
    };
    if (device_->driver == "yamaha4op")
    {
        editorPages_.push_back(fmPage_ = new FmPage(*device_));
        addTab(fmPage_, tr("Editor"));
    }
    else if (device_->driver == "proteus2000")
    {
        editorPages_.push_back(layerPage_ = new LayerPage(*device_));
        connect(layerPage_, &LayerPage::instrumentNamesWanted, this, &MainWindow::readInstrumentNames);
        addTab(layerPage_, tr("Layers"));
        editorPages_.push_back(controllersPage_ = new ControllersPage(*device_));
        connect(controllersPage_, &ControllersPage::turned, this, [this](int controller, int value) {
            if (live_)
                QMetaObject::invokeMethod(worker_, [w = worker_, controller, value] {
                    w->sendController(controller, ControllersPage::kControllers, value);
                });
        });
        addTab(controllersPage_, tr("Controllers"));
    }
    for (auto *page : editorPages_)
        connect(page, &EditorPage::edited, &editor_, &PatchEditor::setValue);
    std::map<std::string, std::set<std::string>> groupsOf;
    std::map<std::string, std::size_t> rowsOf; // a box counts as two more
    for (const auto &p : device_->parameters)
        rowsOf[p.page] += groupsOf[p.page].insert(p.group).second ? 3 : 1;
    constexpr std::size_t kColumns = 3, kManyBoxes = 6;
    struct Page {
        QHBoxLayout *layout = nullptr;
        QVBoxLayout *column = nullptr; // only with many boxes
        std::size_t rows = 0;          // so far
    };
    std::map<std::string, Page> pages;
    std::map<std::pair<std::string, std::string>, QFormLayout *> groups;
    for (std::size_t i = 0; i < device_->parameters.size(); ++i)
    {
        const auto &p = device_->parameters[i];
        const auto report = [this, i](int raw, int gesture) { editor_.setValue(static_cast<int>(i), raw, gesture); };
        const auto made = std::find_if(editorPages_.begin(), editorPages_.end(),
                                       [&](const auto *page) { return page->widgets().contains(i); });
        if (made != editorPages_.end())
        {
            auto *widget = (*made)->widgets().at(i);
            widgets_.push_back(widget);
            connect(widget, &ParameterWidget::edited, this, report);
            continue;
        }
        auto &page = pages[p.page];
        if (!page.layout)
        {
            auto *content = new QWidget;
            page.layout = new QHBoxLayout(content);
            addTab(content, QString::fromStdString(p.page));
        }
        auto &group = groups[{p.page, p.group}];
        if (!group)
        {
            auto *box = new QGroupBox(QString::fromStdString(p.group));
            group = new QFormLayout(box);
            if (groupsOf[p.page].size() < kManyBoxes)
                page.layout->addWidget(box, 1);
            else
            {
                if (page.rows * kColumns >= static_cast<std::size_t>(page.layout->count()) * rowsOf[p.page])
                {
                    page.column = new QVBoxLayout;
                    page.layout->addLayout(page.column, 1);
                }
                page.column->addWidget(box);
                page.column->setAlignment(Qt::AlignTop);
            }
            page.rows += 2;
        }
        ++page.rows;
        auto *widget = new ParameterWidget(p);
        group->addRow(QString::fromStdString(p.name), widget);
        widgets_.push_back(widget);
        connect(widget, &ParameterWidget::edited, this, report);
    }
    return tabs;
}

QWidget *MainWindow::buildKeyboard()
{
    auto *panel = new QWidget;
    auto *layout = new QHBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *side = new QVBoxLayout;
    layout->addLayout(side);
    auto *label = new QLabel(tr("Oc&tave"));
    side->addStretch(1);
    side->addWidget(label);
    octave_ = new QSpinBox;
    octave_->setObjectName("octave");
    octave_->setRange(0, NoteKeyboard::kMaxOctave);
    octave_->setToolTip(tr("Also / and * on the number pad"));
    label->setBuddy(octave_);
    side->addWidget(octave_);
    side->addStretch(1);

    keyboard_ = new NoteKeyboard;
    keyboard_->setObjectName("keyboard");
    layout->addWidget(keyboard_, 1);

    octave_->setValue(keyboard_->octave());
    connect(octave_, &QSpinBox::valueChanged, keyboard_, &NoteKeyboard::setOctave);
    connect(keyboard_, &NoteKeyboard::octaveChanged, octave_, &QSpinBox::setValue);
    connect(keyboardOn_, &QAction::toggled, this, [this, panel](bool on) {
        keyboard_->setPlaying(on);
        panel->setVisible(on);
    });
    const auto play = [this](int note, bool on) {
        QMetaObject::invokeMethod(worker_, [w = worker_, note, on] { w->sendNote(note, on); });
    };
    connect(keyboard_, &NoteKeyboard::noteOn, this, [play](int note) { play(note, true); });
    connect(keyboard_, &NoteKeyboard::noteOff, this, [play](int note) { play(note, false); });
    return panel;
}

void MainWindow::refreshPorts()
{
    const auto names = backend_.list();
    fill(*in_, names.inputs);
    fill(*out_, names.outputs);
    // First run: a name found in both lists is most likely a real interface.
    if (in_->currentIndex() < 0 && out_->currentIndex() < 0)
        for (const auto &n : names.inputs)
            if (!lcxl3::isPort(n) && std::find(names.outputs.begin(), names.outputs.end(), n) != names.outputs.end())
            {
                in_->setCurrentText(QString::fromStdString(n));
                out_->setCurrentText(QString::fromStdString(n));
                break;
            }
    if (controllerOn_ && controllerOn_->isChecked() && !controllerPort_)
        connectController(true);
}

Connection MainWindow::connection() const
{
    return {in_->currentText().toStdString(), out_->currentText().toStdString(), channel_->value() - 1,
            deviceId_ ? deviceId_->value() : 0};
}

void MainWindow::loadSettings(const QSettings &settings)
{
    // Each synth has its own connection; at first, the one used last for any.
    const auto midi = [&](const QString &key) {
        return settings.value(QString::fromStdString(device_->id) + '/' + key, settings.value("midi/" + key));
    };
    for (const auto &[box, key] : {std::pair{in_, "in"}, std::pair{out_, "out"}})
        if (const int i = box->findText(midi(key).toString()); i >= 0)
            box->setCurrentIndex(i);
    channel_->setValue(midi("channel").toInt() + 1);
    if (deviceId_)
        deviceId_->setValue(midi("deviceId").toInt());
    if (controllerOn_)
        controllerOn_->setChecked(settings.value("midi/launchControlXl3", false).toBool());
    if (const int i = presetBank_->findText(midi("presetBank").toString()); i >= 0)
        presetBank_->setCurrentIndex(i);
    directory_ = settings.value("files/directory", directory_).toString();
    voicesPanel_->setVisible(settings.value("voices/visible", true).toBool());
    octave_->setValue(settings.value("keyboard/octave", octave_->value()).toInt());
    keyboardOn_->setChecked(settings.value("keyboard/on", true).toBool());
    if (settings.value("window/theme").toString() == "light")
        setTheme(Theme::Light);
    restoreGeometry(settings.value("window/geometry").toByteArray());
}

void MainWindow::saveSettings(QSettings &settings) const
{
    for (const auto &prefix : {QString("midi"), QString::fromStdString(device_->id)})
    {
        settings.setValue(prefix + "/in", in_->currentText());
        settings.setValue(prefix + "/out", out_->currentText());
        settings.setValue(prefix + "/channel", channel_->value() - 1);
    }
    if (deviceId_)
        settings.setValue(QString::fromStdString(device_->id) + "/deviceId", deviceId_->value());
    if (controllerOn_)
        settings.setValue("midi/launchControlXl3", controllerOn_->isChecked());
    if (presetBank_->count() > 0)
        settings.setValue(QString::fromStdString(device_->id) + "/presetBank", presetBank_->currentText());
    settings.setValue("files/directory", directory_);
    settings.setValue("voices/visible", !voicesPanel_->isHidden());
    settings.setValue("keyboard/octave", octave_->value());
    settings.setValue("keyboard/on", keyboardOn_->isChecked());
    settings.setValue("window/theme", light_->isChecked() ? "light" : "dark");
    settings.setValue("window/geometry", saveGeometry());
}

// Every command is in the menus; the window itself shows only the most used ones.
void MainWindow::buildMenus()
{
    const auto add = [this](QMenu *menu, const QString &text, const char *name, auto slot, const QString &tip = {}) {
        auto *action = menu->addAction(text, this, slot);
        action->setObjectName(name);
        action->setToolTip(tip);
        menu->setToolTipsVisible(true);
        return action;
    };
    auto *file = menuBar()->addMenu(tr("&File"));
    open_ = file->addAction(tr("&Open..."), QKeySequence::Open, this, &MainWindow::chooseFileToOpen);
    file->addSeparator();
    save_ = file->addAction(tr("&Save voice"), QKeySequence::Save, this, &MainWindow::save);
    saveAs_ = file->addAction(tr("Save voice as &file..."), QKeySequence("Ctrl+Shift+S"), this, &MainWindow::saveAs);
    saveBank_ = add(
        file, tr("Save &bank as..."), "saveBank", [this] { saveBankAs(); },
        tr("Saves all voices of the bank list to a file"));
    file->addSeparator();
    importFiles_ = file->addAction(tr("&Import files to library..."));
    importFolder_ = file->addAction(tr("Import f&older to library..."));
    importFolder_->setToolTip(tr("Imports all .syx files in a folder and its subfolders"));
    file->addSeparator();
    file->addAction(tr("E&xit"), this, &QWidget::close);

    auto *edit = menuBar()->addMenu(tr("&Edit"));
    auto *undo = editor_.undoStack().createUndoAction(this);
    undo->setObjectName("undo");
    undo->setShortcut(QKeySequence::Undo);
    auto *redo = editor_.undoStack().createRedoAction(this);
    redo->setShortcut(QKeySequence::Redo);
    edit->addActions({undo, redo});
    edit->addSeparator();
    compare_ = add(
        edit, tr("&Compare with original"), "compare", [this](bool on) { setComparing(on); },
        tr("Switches between your version and the voice before your changes (F4)"));
    compare_->setCheckable(true);
    compare_->setShortcut(Qt::Key_F4);
    addAction(compare_); // so that the key works while the menus are disabled
    storeVoice_ = add(
        edit, tr("Put voice in &bank..."), "storeVoice", [this] { storeVoice(); },
        tr("Puts the voice in the window in a place in the bank list"));
    addToLibrary_ = add(edit, tr("Add voice to &library"), "addToLibrary", [this] { addToLibrary(); });
    revertVoice_ = add(
        edit, tr("Re&vert voice"), "revertVoice", [this] { revertVoice(home_); },
        tr("Drops all changes to the voice selected in the bank"));
    edit->addSeparator();
    favourite_ = edit->addAction(tr("Mark as &favourite, or unmark"));
    favourite_->setObjectName("favourite");
    renameVoice_ = edit->addAction(tr("Re&name in library"));
    renameVoice_->setObjectName("renameVoice");
    renameVoice_->setShortcut(Qt::Key_F2);
    renameVoice_->setShortcutContext(Qt::WidgetShortcut); // only in the list
    deleteVoices_ = edit->addAction(tr("&Delete from library..."));
    deleteVoices_->setObjectName("deleteVoices");

    auto *synth = synthMenu_ = menuBar()->addMenu(tr("&Synth"));
    readBank_ = add(
        synth, tr("&Read bank from synth"), "readBank", [this] { readBank(); },
        tr("Reads all voices stored in the synth"));
    writeBank_ = add(synth, tr("&Write bank to synth"), "writeBank", [this] { writeBankToSynth(); });
    readNamesAgain_ = add(
        synth, tr("Read preset &names again"), "readNamesAgain", [this] { readPresetNames(true); },
        tr("For the bank that is shown, in case they have changed in the synth"));
    readInstruments_ = add(
        synth, tr("Read instr&ument names"), "readInstruments", [this] { readInstrumentNames(); },
        tr("Takes about two minutes for each ROM. You can play and edit meanwhile"));
    initBank_ = add(
        synth, tr("&Initialize bank..."), "initBank", [this] { initializeBank(); },
        tr("Replaces all voices of the bank on the synth with the first one"));
    synth->addSeparator();
    synth->addAction(tr("&MIDI settings..."), this, [this] { midiDialog_->open(); });

    viewMenu_ = menuBar()->addMenu(tr("&View"));
    keyboardOn_ = viewMenu_->addAction(tr("&Keyboard"));
    keyboardOn_->setObjectName("keyboardOn");
    keyboardOn_->setToolTip(tr("Play notes with the computer's keyboard and the mouse"));
    keyboardOn_->setCheckable(true);
    keyboardOn_->setChecked(true);
    viewMenu_->addSeparator();
    auto *themes = new QActionGroup(this);
    dark_ = themes->addAction(tr("&Dark"));
    dark_->setObjectName("dark");
    light_ = themes->addAction(tr("&Light"));
    light_->setObjectName("light");
    for (auto *a : {dark_, light_})
    {
        a->setCheckable(true);
        viewMenu_->addAction(a);
    }
    connect(dark_, &QAction::triggered, this, [this] { setTheme(Theme::Dark); });
    connect(light_, &QAction::triggered, this, [this] { setTheme(Theme::Light); });
}

void MainWindow::offerSynths(const std::vector<std::shared_ptr<const DeviceDescription>> &synths)
{
    auto *before = synthMenu_->actions().value(0);
    auto *group = new QActionGroup(this);
    QAction *current = nullptr;
    for (const auto &d : synths)
    {
        auto *action = group->addAction(QString::fromStdString(d->manufacturer + " " + d->model));
        action->setObjectName(QString::fromStdString(d->id));
        action->setCheckable(true);
        synthMenu_->insertAction(before, action);
        if (d->id == device_->id)
        {
            action->setChecked(true);
            current = action;
        }
    }
    synthMenu_->insertSeparator(before);
    connect(group, &QActionGroup::triggered, this, [this, current](const QAction *action) {
        if (action == current)
            return;
        nextSynth_ = action->objectName();
        if (close())
            return;
        if (current)
            current->setChecked(true);
        if (!afterWrite_) // otherwise it closes once the bank is written
            nextSynth_.clear();
    });
}

void MainWindow::setTheme(Theme theme)
{
    (theme == Theme::Dark ? dark_ : light_)->setChecked(true);
    applyTheme(theme);
}

bool MainWindow::checkPorts()
{
    const auto c = connection();
    if (!c.in.empty() && !c.out.empty())
        return true;
    message_->showProblem(tr("Choose a MIDI input and output first."));
    midiDialog_->open();
    return false;
}

void MainWindow::readVoice()
{
    if (!checkPorts())
        return;
    setState(true, live_);
    message_->show(tr("Reading the voice..."));
    QMetaObject::invokeMethod(worker_, [w = worker_, c = connection()] { w->readVoice(c); });
}

void MainWindow::sendVoice(const QString &doneMessage)
{
    if (!editor_.patch() || !checkPorts())
        return;
    sentMessage_ = doneMessage;
    setState(true, live_);
    message_->show(tr("Sending the voice..."));
    QMetaObject::invokeMethod(worker_,
                              [w = worker_, c = connection(), patch = *editor_.patch()] { w->sendVoice(c, patch); });
}

void MainWindow::loadPreset()
{
    // A double click also arrives here a second time, while the voice is being loaded.
    // Ask first: this replaces the synth's copy of the voice as well.
    if (!busy_ && presetList_->currentRow() >= 0 && checkPorts() && mayDiscardChanges())
        requestPreset();
}

// Replaces the voice selected in the bank list.
void MainWindow::loadPresetInto()
{
    if (busy_ || home_ < 0 || !checkPorts())
        return;
    loadingInto_ = true;
    requestPreset();
}

void MainWindow::requestPreset()
{
    setState(true, live_);
    message_->show(tr("Loading the voice..."));
    QMetaObject::invokeMethod(worker_, [w = worker_, c = connection(), bank = presetBanks_[presetBank()],
                                        number = presetList_->currentRow()] { w->selectVoice(c, bank, number); });
}

void MainWindow::readBank()
{
    const auto bank = readableBank();
    if (!bank || !checkPorts() || !mayDiscardBank([this] { readBank(); }))
        return;
    setState(true, live_);
    message_->show(tr("Reading the bank..."));
    reading_ = connection();
    QMetaObject::invokeMethod(worker_, [w = worker_, c = connection(), bank = *bank] { w->readBank(c, bank); });
}

// prefix: put before the voice numbers.
void MainWindow::showBank(std::vector<Patch> voices, const QByteArray &dump, const QString &name, const QString &prefix)
{
    bankVoices_ = bankStored_ = std::move(voices);
    bankChanged_.assign(bankVoices_.size(), false);
    bankDump_ = dump;
    bankName_ = name;
    bankPrefix_ = prefix;
    bankFromSynth_ = false;
    bankSafe_ = true;
    bankInterrupted_ = false;
    home_ = -1;
    lastPlace_ = 0;
    bankList_->clear();
    for (int i = 0; i < static_cast<int>(bankVoices_.size()); ++i)
    {
        bankList_->addItem(QString());
        updateBankVoice(i);
    }
    bankPages_->setCurrentIndex(1);
    showTab(bankTab_);
}

void MainWindow::loadBankVoice(int row)
{
    // A double click also arrives here a second time, while the voice is being sent.
    if (busy_ || row < 0)
        return;
    if (!mayDiscardChanges())
    {
        bankList_->setCurrentRow(home_);
        return;
    }
    const auto &patch = bankVoices_[static_cast<std::size_t>(row)];
    file_.clear();
    home_ = row;
    bankList_->setCurrentRow(row);
    editor_.load(patch);
    if (live_ || bankFromSynth_)
        sendVoice();
    else
    {
        message_->show(tr("Opened %1. Use Send voice to hear it on the synth.").arg(displayName(patch)));
        setState(false, false);
    }
}

void MainWindow::showPatch(const Patch &patch)
{
    name_->setText(QString::fromStdString(patch.name()));
    for (std::size_t i = 0; i < widgets_.size(); ++i)
        showValue(i, patch.get(device_->parameters[i]));
}

// What the edited voice is compared with. For one in the bank: as it is stored, because
// its changes stay there when other voices are opened in between.
const Patch &MainWindow::original() const
{
    return home_ >= 0 ? bankStored_[static_cast<std::size_t>(home_)] : *loaded_;
}

void MainWindow::setComparing(bool on)
{
    if (on == comparing_)
        return;
    if (on && name_->isModified())
        editor_.setName(name_->text().toStdString());
    comparing_ = on;
    const auto &patch = on ? original() : *editor_.patch();
    showPatch(patch);
    QMetaObject::invokeMethod(worker_, [w = worker_, patch] { w->queueVoice(patch); });
    if (controllersPage_)
        controllersPage_->sendStartValues(); // of the version shown
    message_->show(
        on ? tr("This is the original, \"%1\". Click Compare again to go back to your version.").arg(displayName(patch))
           : tr("This is your version, \"%1\".").arg(displayName(patch)));
    setState(false, live_);
}

// For when the synth cannot be told.
void MainWindow::endComparing()
{
    if (!std::exchange(comparing_, false))
        return;
    showPatch(*editor_.patch());
}

void MainWindow::updateCompare()
{
    const bool possible =
        comparing_ || (live_ && !busy_ && editor_.patch() && !differences(*editor_.patch(), original()).empty());
    compare_->setEnabled(possible);
    compare_->setChecked(comparing_);
    compareButton_->setEnabled(possible);
    compareButton_->setChecked(comparing_);
    updateController();
}

void MainWindow::showValue(std::size_t index, int raw)
{
    widgets_[index]->setValue(raw);
    const auto &all = device_->parameters;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (!all[i].scaleBy.empty() && all[i].scaleBy == all[index].id)
            widgets_[i]->setScale(all[i].scaleFor(raw));
    for (auto *page : editorPages_)
        page->showValue(index, raw);
    if (controller_)
        controller_->showValue(index, raw);
}

// As on the synth's display, e.g. I07.
QString MainWindow::place(const QString &bank, int row) const
{
    return bank + QString("%1").arg(row + 1, 2, 10, QChar('0'));
}

// Takes over a voice that the synth has in its edit buffer.
void MainWindow::showVoice(const Patch &patch, const QString &message)
{
    file_.clear();
    setHome(-1);
    editor_.load(patch);
    message_->show(message + ' ' + tr("Changes are sent to the synth's edit buffer as you make them."));
    setState(false, true);
}

void MainWindow::onVoiceRead(const Patch &patch)
{
    // Keep the file and undo history if the synth still has the same voice.
    if (!editor_.patch() || !differences(*editor_.patch(), patch).empty())
    {
        if (!mayDiscardChanges())
        {
            message_->showProblem(
                tr("The synth has a different voice. Changes here are not sent to it; use Send voice to "
                   "replace its voice with this one."));
            setState(false, false);
            return;
        }
        showVoice(patch, tr("Read the synth's voice."));
        return;
    }
    message_->show(tr("Changes are sent to the synth's edit buffer as you make them."));
    setState(false, true);
}

// The voice stays in the window, so that it can be saved or sent again.
void MainWindow::showFailure(const QString &message)
{
    endComparing();
    afterWrite_ = {};
    nextSynth_.clear();
    replacing_.reset();
    loadingInto_ = false;
    auto text = std::exchange(sentMessage_, {}); // what went well before this
    text += (text.isEmpty() ? "" : " ") + message;
    message_->showProblem(editor_.patch() ? text + ' ' + tr("Changes are not sent to the synth.") : text);
    setState(false, false);
}

void MainWindow::setState(bool busy, bool live)
{
    busy_ = busy;
    live_ = live;
    const bool voice = editor_.patch().has_value();
    // While comparing, only playing and going back are possible.
    const bool locked = busy || comparing_;
    // Otherwise disabling the focused button moves the focus to some control.
    if (locked)
        centralWidget()->setFocus();
    pages_->setEnabled(voice && !locked);
    name_->setEnabled(voice && !locked);
    keyboard_->setEnabled(live && !busy); // also stops held notes
    if (controllersPage_)
        controllersPage_->setLive(live);
    send_->setEnabled(voice && !locked);
    read_->setEnabled(!locked);
    saveButton_->setEnabled(voice && !locked);
    midiButton_->setEnabled(!locked);
    voicesTabs_->setEnabled(!locked);
    updateCompare();
    readBank_->setEnabled(!busy && readableBank());
    updateMidiButton();
    updateLibraryButtons();
    updateBankPanel();
    updatePresetTab();
    save_->setEnabled(voice);
    saveAs_->setEnabled(voice);
    menuBar()->setEnabled(!locked);
    updateTitle();
}

void MainWindow::updateTitle()
{
    QString title = QString::fromStdString(device_->manufacturer + " " + device_->model) + " - synthedit";
    if (editor_.patch())
        title = (file_.isEmpty() ? name_->text() : QFileInfo(file_).fileName()) + "[*] - " + title;
    setWindowTitle(title);
    setWindowModified(bankAtRisk() || (home_ < 0 && !editor_.undoStack().isClean()));
}

bool MainWindow::mayDiscardChanges()
{
    // A voice from the bank keeps its changes there.
    if (!editor_.patch() || home_ >= 0 || editor_.undoStack().isClean())
        return true;
    switch (askToSave())
    {
    case Answer::Save:
        return save();
    case Answer::Discard:
        return true;
    default:
        return false;
    }
}

void MainWindow::chooseFileToOpen()
{
    const auto path = QFileDialog::getOpenFileName(this, tr("Open voice or bank"), directory_,
                                                   tr("SysEx files (*.syx);;All files (*)"));
    if (!path.isEmpty())
        openFile(path);
}

bool MainWindow::openFile(const QString &path)
{
    std::vector<Patch> voices;
    QByteArray content;
    try
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            throw std::runtime_error(file.errorString().toStdString());
        content = file.read(1 << 20); // far more than any bank
        voices = decodeVoicesFromAnyDevice(makeDriver_, {reinterpret_cast<const std::uint8_t *>(content.constData()),
                                                         static_cast<std::size_t>(content.size())});
    } catch (const NoDumpError &)
    {
        message_->showProblem(tr("%1 does not contain any complete %2 voice.")
                                  .arg(QFileInfo(path).fileName(), QString::fromStdString(device_->model)));
        return false;
    } catch (const std::exception &e)
    {
        message_->showProblem(
            tr("Cannot open %1: %2").arg(QFileInfo(path).fileName(), QString::fromStdString(e.what())));
        return false;
    }
    if (voices.size() > 1)
    {
        if (!mayDiscardBank([this, path] { openFile(path); }))
            return false;
        const auto name = QFileInfo(path).fileName();
        if (home_ >= 0)
            editor_.undoStack().setClean(); // its changes were dealt with just now
        directory_ = QFileInfo(path).absolutePath();
        message_->show(tr("Opened %1 with %2 voices. Click one to load it.").arg(name).arg(voices.size()));
        showBank(std::move(voices), content, name, {});
        setState(false, live_);
        return true;
    }
    if (!mayDiscardChanges())
        return false;
    file_ = path;
    directory_ = QFileInfo(path).absolutePath();
    setHome(-1);
    editor_.load(voices.front());
    if (live_)
        sendVoice();
    else
    {
        message_->show(tr("Opened %1. Use Send voice to hear it on the synth.").arg(QFileInfo(path).fileName()));
        setState(false, false);
    }
    return true;
}

bool MainWindow::save()
{
    return file_.isEmpty() ? saveAs() : saveFile(file_);
}

bool MainWindow::saveAs()
{
    auto suggestion = file_;
    if (suggestion.isEmpty())
        suggestion = suggestedFile(directory_, displayName(*editor_.patch()), tr("voice"));
    const auto path =
        QFileDialog::getSaveFileName(this, tr("Save voice"), suggestion, tr("SysEx files (*.syx);;All files (*)"));
    return !path.isEmpty() && saveFile(path);
}

bool MainWindow::saveFile(const QString &path)
{
    QByteArray dump;
    for (const auto &m :
         makeDriver_(channel_->value() - 1, deviceId_ ? deviceId_->value() : 0)->encodeEditBuffer(*editor_.patch()))
        dump.append(reinterpret_cast<const char *>(m.data()), static_cast<qsizetype>(m.size()));
    if (const auto error = writeFile(path, dump); !error.isEmpty())
    {
        message_->showProblem(tr("Cannot save %1: %2").arg(QFileInfo(path).fileName(), error));
        return false;
    }
    file_ = path;
    directory_ = QFileInfo(path).absolutePath();
    editor_.undoStack().setClean();
    message_->show(tr("Saved %1.").arg(QFileInfo(path).fileName()));
    updateTitle();
    return true;
}

void MainWindow::initializeBank()
{
    if (!mayDiscardBank([this] { initializeBank(); }))
        return;
    if (!(connection() == bankConnection_))
    {
        message_->showProblem(tr("The MIDI ports or channel have changed. Read the bank again first."));
        return;
    }
    std::vector<Patch> voices;
    try
    {
        voices = filledWithFirst(bankStored_);
    } catch (const std::exception &e)
    {
        message_->showProblem(tr("Cannot initialize the bank: %1.").arg(QString::fromStdString(e.what())));
        return;
    }
    const auto answer = askToReplaceBank(
        tr("Replace all %1 voices stored in the synth's bank %2 with its first voice, \"%3\"? This cannot be undone.")
            .arg(voices.size())
            .arg(QString::fromStdString(device_->banks[bankIndex_].name), displayName(voices.front())),
        tr("Initialize"));
    if (answer == Answer::Cancel)
        return;
    if (answer == Answer::Save)
        if (const auto path = chooseBankFile(bankName_); path.isEmpty() || !writeBankFile(path, bankDump_))
            return;
    writeChecked(voices, tr("Initializing the bank..."),
                 tr("Initialized the bank: all its voices are now \"%1\".").arg(displayName(voices.front())));
}

// Writes to the bank that is shown.
bool MainWindow::writeChecked(const std::vector<Patch> &voices, const QString &message, const QString &doneMessage)
{
    // Never overwrite a bank that has not been shown.
    if (!(connection() == bankConnection_))
    {
        message_->showProblem(tr("The MIDI ports or channel have changed. Read the bank again first."));
        return false;
    }
    startWriting(bankIndex_, bankConnection_, bankInterrupted_ ? std::vector<Patch>{} : bankStored_, voices, message,
                 doneMessage);
    return true;
}

// expected: see MidiWorker::writeBank.
void MainWindow::startWriting(std::size_t bank, const Connection &connection, const std::vector<Patch> &expected,
                              const std::vector<Patch> &voices, const QString &message, const QString &doneMessage)
{
    writeIndex_ = bank;
    writeConnection_ = connection;
    writtenMessage_ = doneMessage;
    setState(true, live_);
    message_->show(message);
    QMetaObject::invokeMethod(worker_, [w = worker_, connection, bank, expected, voices] {
        w->writeBank(connection, bank, expected, voices);
    });
}

void MainWindow::writeBankToSynth()
{
    if (bankFromSynth_)
        writeChanges();
    else if (const auto bank = placeForBankFile())
        readBankToReplace(*bank);
}

// The synth's bank that can take the voices of a bank file, if any.
std::optional<std::size_t> MainWindow::placeForBankFile() const
{
    const auto driver = makeDriver_(0, 0);
    for (std::size_t i = 0; i < device_->banks.size(); ++i)
        if (device_->banks[i].size == static_cast<int>(bankVoices_.size()) && !driver->requestBank(i).empty())
            return i;
    return std::nullopt;
}

// Reads the synth's bank before replacing it, to offer a backup.
void MainWindow::readBankToReplace(std::size_t bank)
{
    if (!checkPorts())
        return;
    replacing_ = bank;
    reading_ = connection();
    setState(true, live_);
    message_->show(tr("Reading the synth's old bank..."));
    QMetaObject::invokeMethod(worker_, [w = worker_, c = reading_, bank] { w->readBank(c, bank); });
}

// live: the state to return to if the user decides against it.
void MainWindow::replaceBank(const std::vector<Patch> &old, const QByteArray &oldDump, bool live)
{
    const auto index = *std::exchange(replacing_, std::nullopt);
    const auto bank = QString::fromStdString(device_->banks[index].name);
    auto question = tr("Replace all %1 voices stored in the synth's bank %2 with those from %3? This cannot be undone.")
                        .arg(bankVoices_.size())
                        .arg(bank, bankName_);
    if (const auto damaged = std::count_if(bankVoices_.begin(), bankVoices_.end(),
                                           [](const Patch &p) { return countOutOfRange(p) > 0; }))
        question += "\n\n" + tr("Voices that contain invalid values and may be damaged: %1.").arg(damaged);
    const auto answer = askToReplaceBank(question, tr("Replace"));
    bool go = answer == Answer::Discard;
    if (answer == Answer::Save)
    {
        const auto path = chooseBankFile(tr("Bank %1").arg(bank));
        if (!path.isEmpty() && !writeBankFile(path, oldDump))
        {
            setState(false, live); // the reason is shown
            return;
        }
        go = !path.isEmpty();
    }
    live_ = live;
    if (go)
        startWriting(index, reading_, old, bankVoices_, tr("Writing the bank to the synth..."),
                     tr("The voices from %1 are now stored in the synth.").arg(bankName_));
    else
    {
        message_->show(tr("Nothing was written. The synth still has its old bank."));
        setState(false, live);
    }
}

bool MainWindow::writeChanges()
{
    return writeChecked(bankVoices_, tr("Writing the bank to the synth..."),
                        tr("The changed voices are now stored in the synth."));
}

void MainWindow::continueAfterWrite()
{
    if (const auto next = std::exchange(afterWrite_, {}))
        next();
}

// Would changes to the bank be lost if it went away?
bool MainWindow::bankAtRisk() const
{
    return !bankSafe_ && std::find(bankChanged_.begin(), bankChanged_.end(), true) != bankChanged_.end();
}

// Writing takes a while: then returns false, and calls afterWrite once it is done.
bool MainWindow::mayDiscardBank(std::function<void()> afterWrite)
{
    if (!bankAtRisk())
        return true;
    switch (askToKeepBank(bankFromSynth_ && !busy_))
    {
    case Answer::Write:
        if (writeChanges())
            afterWrite_ = std::move(afterWrite);
        return false;
    case Answer::Save:
        return saveBankAs();
    case Answer::Discard:
        return true;
    default:
        return false;
    }
}

bool MainWindow::sameBankOnSynth(std::size_t bank, const Connection &connection) const
{
    return bankFromSynth_ && bankIndex_ == bank && bankConnection_ == connection;
}

// Ties the window's voice to a row of the bank, or to none (-1). Returns true if the
// bank has another version of the voice, which then replaces the one in the window.
bool MainWindow::setHome(int row)
{
    home_ = row;
    bankList_->setCurrentRow(row);
    updateBankPanel();
    if (row < 0)
        return false;
    const auto &patch = bankVoices_[static_cast<std::size_t>(row)];
    if (differences(*editor_.patch(), patch).empty())
        return false;
    file_.clear();
    editor_.load(patch);
    return true;
}

void MainWindow::updateBankVoice(int row)
{
    const auto i = static_cast<std::size_t>(row);
    bankChanged_[i] = !differences(bankVoices_[i], bankStored_[i]).empty();
    auto *item = bankList_->item(row);
    item->setText(place(bankPrefix_, row) + "  " + displayName(bankVoices_[i]) + (bankChanged_[i] ? " *" : ""));
    auto font = bankList_->font();
    font.setWeight(bankChanged_[i] ? QFont::DemiBold : QFont::Normal);
    item->setFont(font);
}

void MainWindow::updateBankPanel()
{
    if (home_ >= 0)
        lastPlace_ = home_;
    const auto changes = std::count(bankChanged_.begin(), bankChanged_.end(), true);
    bankTitle_->setText(changes == 0 ? bankName_ : tr("%1 - %2 changed").arg(bankName_).arg(changes));
    storeVoice_->setEnabled(editor_.patch() && !busy_);
    saveBank_->setEnabled(!bankVoices_.empty() && !busy_);
    revertVoice_->setEnabled(!busy_ && home_ >= 0 && bankChanged_[static_cast<std::size_t>(home_)]);
    const bool writable = bankFromSynth_ ? changes > 0 : placeForBankFile().has_value();
    writeBank_->setEnabled(writable && !busy_);
    writeButton_->setVisible(writable);
    writeBank_->setToolTip(bankFromSynth_ ? tr("Stores the changed voices, marked with *, in the synth's memory")
                                          : tr("Replaces all voices in the synth's memory with these. Only possible "
                                               "with as many voices as the synth's bank has."));
    writeButton_->setToolTip(writeBank_->toolTip());
    initBank_->setEnabled(bankFromSynth_ && !busy_);
}

void MainWindow::keepEditInBank()
{
    if (home_ < 0)
        return;
    bankVoices_[static_cast<std::size_t>(home_)] = *editor_.patch();
    bankSafe_ = false;
    updateBankVoice(home_);
    updateBankPanel();
    updateTitle();
}

void MainWindow::storeVoice()
{
    if (bankVoices_.empty())
    {
        showTab(bankTab_);
        message_->showProblem(readableBank() ? tr("Read the bank first, then choose where in it to put the voice.")
                                             : tr("Open a file with several voices first."));
        return;
    }
    if (const int row = askForPlace(); row >= 0)
        storeVoiceAt(row);
}

void MainWindow::storeVoiceAt(int row)
{
    showTab(bankTab_);
    home_ = row;
    file_.clear();
    bankList_->setCurrentRow(row);
    keepEditInBank();
    const auto where = place(bankPrefix_, row);
    message_->show(bankFromSynth_
                       ? tr("The voice is in the bank list at %1. Use Write bank to synth to store it.").arg(where)
                       : tr("The voice is in the bank list at %1. Use Save bank as to save it.").arg(where));
}

void MainWindow::revertVoice(int row)
{
    const auto i = static_cast<std::size_t>(row);
    bankVoices_[i] = bankStored_[i];
    updateBankVoice(row);
    if (row != home_)
    {
        updateBankPanel();
        updateTitle();
        return;
    }
    setHome(home_);
    if (live_)
        sendVoice();
    else
        setState(false, false);
}

QString MainWindow::chooseBankFile(QString name)
{
    if (name.endsWith(".syx", Qt::CaseInsensitive))
        name.chop(4);
    return askForBankFile(suggestedFile(directory_, name, tr("bank")));
}

bool MainWindow::saveBankAs()
{
    const auto path = chooseBankFile(bankName_);
    return !path.isEmpty() && saveBankFile(path);
}

bool MainWindow::saveBankFile(const QString &path)
{
    // Unchanged, it is saved exactly as it was read, including data this program does
    // not know. A file with another number of voices becomes one with single voices.
    auto content = bankDump_;
    if (std::find(bankChanged_.begin(), bankChanged_.end(), true) != bankChanged_.end())
    {
        const auto driver = makeDriver_(channel_->value() - 1, deviceId_ ? deviceId_->value() : 0);
        std::vector<Bytes> messages;
        if (static_cast<int>(bankVoices_.size()) == device_->banks[bankIndex_].size &&
            !driver->requestBank(bankIndex_).empty())
            messages = driver->encodeBank(bankIndex_, bankVoices_);
        else
            for (const auto &p : bankVoices_)
                for (auto &m : driver->encodeEditBuffer(p))
                    messages.push_back(std::move(m));
        content.clear();
        for (const auto &m : messages)
            content.append(reinterpret_cast<const char *>(m.data()), static_cast<qsizetype>(m.size()));
    }
    if (!writeBankFile(path, content))
        return false;
    bankSafe_ = true;
    if (!bankFromSynth_) // for one from the synth, the marks show what is not stored there
    {
        bankDump_ = content;
        bankStored_ = bankVoices_;
        bankName_ = QFileInfo(path).fileName();
        for (int i = 0; i < bankList_->count(); ++i)
            updateBankVoice(i);
    }
    updateBankPanel();
    updateTitle();
    return true;
}

bool MainWindow::writeBankFile(const QString &path, const QByteArray &content)
{
    if (const auto error = writeFile(path, content); !error.isEmpty())
    {
        message_->showProblem(tr("Cannot save %1: %2").arg(QFileInfo(path).fileName(), error));
        return false;
    }
    directory_ = QFileInfo(path).absolutePath();
    message_->show(tr("Saved the bank as %1.").arg(QFileInfo(path).fileName()));
    return true;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (auto *focus = focusWidget())
        focus->clearFocus(); // takes over a name or number still being typed
    setComparing(false);     // leaves the synth with the edited voice
    event->setAccepted(mayDiscardChanges() && mayDiscardBank([this] { close(); }));
}
