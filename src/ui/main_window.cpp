#include "main_window.hpp"

#include <QCloseEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QMenuBar>
#include <QMessageBox>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSaveFile>
#include <QScrollArea>
#include <QStandardPaths>
#include <QTabWidget>
#include <QVBoxLayout>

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
    auto *central = new QWidget;
    central->setFocusPolicy(Qt::ClickFocus); // a click beside the name ends typing
    auto *layout = new QVBoxLayout(central);
    layout->addWidget(buildConnectionBar());

    name_ = new QLineEdit;
    name_->setObjectName("voiceName");
    name_->setAccessibleName(tr("Voice name"));
    name_->setPlaceholderText(tr("No voice"));
    name_->setMaxLength(static_cast<int>(device_->patchName.length));
    name_->setValidator(new QRegularExpressionValidator(QRegularExpression("[ -~]*"), name_)); // ASCII
    auto font = name_->font();
    font.setPointSizeF(font.pointSizeF() * 1.6);
    font.setBold(true);
    name_->setFont(font);
    name_->setMaximumWidth(QFontMetrics(font).horizontalAdvance('W') * (name_->maxLength() + 2));
    connect(name_, &QLineEdit::editingFinished, this, [this] { editor_.setName(name_->text().toStdString()); });
    connect(name_, &QLineEdit::returnPressed, name_, &QWidget::clearFocus);
    auto *nameRow = new QHBoxLayout;
    nameRow->addWidget(name_);
    nameRow->addStretch(1);
    nameRow->addWidget(buildSelectBar());
    layout->addLayout(nameRow);

    message_ = new QLabel;
    message_->setObjectName("message");
    message_->setTextFormat(Qt::PlainText);
    message_->setWordWrap(true);
    layout->addWidget(message_);
    pages_ = buildPages();
    layout->addWidget(pages_, 1);
    layout->addWidget(buildKeyboard());
    setCentralWidget(central);
    buildBankPanel();

    connect(&editor_, &PatchEditor::loaded, this, [this] {
        const auto &patch = *editor_.patch();
        name_->setText(QString::fromStdString(patch.name()));
        for (std::size_t i = 0; i < widgets_.size(); ++i)
            widgets_[i]->setValue(patch.get(device_->parameters[i]));
    });
    connect(&editor_, &PatchEditor::valueChanged, this, [this](int index, int raw) {
        widgets_[static_cast<std::size_t>(index)]->setValue(raw);
        if (live_)
            QMetaObject::invokeMethod(
                worker_, [w = worker_, patch = *editor_.patch(), index] { w->sendParameter(patch, index); });
    });
    connect(&editor_, &PatchEditor::nameChanged, this, [this] {
        name_->setText(QString::fromStdString(editor_.patch()->name()));
        updateTitle();
        if (live_)
            QMetaObject::invokeMethod(worker_, [w = worker_, patch = *editor_.patch()] { w->queueVoice(patch); });
    });
    connect(&editor_.undoStack(), &QUndoStack::cleanChanged, this, &MainWindow::updateTitle);

    askToSave = [this] {
        const auto answer =
            QMessageBox::warning(this, tr("Unsaved changes"),
                                 tr("Save the changes to \"%1\"?").arg(QString::fromStdString(editor_.patch()->name())),
                                 QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        return answer == QMessageBox::Save      ? Answer::Save
               : answer == QMessageBox::Discard ? Answer::Discard
                                                : Answer::Cancel;
    };

    askToInitialize = [this](const QString &question) {
        QMessageBox box(QMessageBox::Warning, tr("Initialize bank"), question, QMessageBox::Cancel, this);
        auto *save = box.addButton(tr("Save old bank first..."), QMessageBox::AcceptRole);
        auto *replace = box.addButton(tr("Initialize"), QMessageBox::DestructiveRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        return box.clickedButton() == save      ? Answer::Save
               : box.clickedButton() == replace ? Answer::Discard
                                                : Answer::Cancel;
    };

    worker_->moveToThread(&thread_);
    connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
    connect(worker_, &MidiWorker::voiceRead, this,
            [this](const std::shared_ptr<Patch> &patch) { onVoiceRead(*patch); });
    connect(worker_, &MidiWorker::voiceSelected, this, [this](const std::shared_ptr<Patch> &patch) {
        showVoice(*patch, tr("Loaded voice %1%2.")
                              .arg(QString::fromStdString(device_->banks[bank_->currentIndex()].id))
                              .arg(number_->value(), 2, 10, QChar('0')));
    });
    connect(worker_, &MidiWorker::voiceSent, this, [this] {
        message_->setText(tr("The synth has the voice. Changes are sent to its edit buffer as you make them."));
        setState(false, true);
    });
    connect(worker_, &MidiWorker::bankRead, this,
            [this](const std::shared_ptr<std::vector<Patch>> &voices, const QByteArray &dump, bool newConnection) {
                const auto &bank = device_->banks[static_cast<std::size_t>(bank_->currentIndex())];
                showBank(std::move(*voices), dump, tr("Bank %1").arg(QString::fromStdString(bank.name)),
                         QString::fromStdString(bank.id));
                bankFromSynth_ = true;
                bankIndex_ = static_cast<std::size_t>(bank_->currentIndex());
                bankConnection_ = reading_;
                message_->setText(tr("Read the bank. Click a voice to load it; this replaces the voice in the synth's "
                                     "edit buffer, not a stored one."));
                // A synth that was just connected need not have the window's voice.
                setState(false, live_ && !newConnection);
            });
    connect(worker_, &MidiWorker::bankWritten, this,
            [this](const std::shared_ptr<std::vector<Patch>> &voices, const QByteArray &dump) {
                showBank(std::move(*voices), dump, bankName_, QString::fromStdString(device_->banks[bankIndex_].id));
                bankFromSynth_ = true;
                message_->setText(
                    tr("Initialized the bank: all its voices are now \"%1\". Use Read voice or Send voice "
                       "to continue editing.")
                        .arg(displayName(bankVoices_.front())));
                // The synth may have reloaded its edit buffer.
                setState(false, false);
            });
    connect(worker_, &MidiWorker::failed, this, &MainWindow::showFailure);
    thread_.start();

    refreshPorts();
    message_->setText(tr("Choose the synth's MIDI ports and channel and read its voice, or open a voice file."));
    setState(false, false);
    updateTitle();
}

MainWindow::~MainWindow()
{
    // The undo stack reports changes even while it is destroyed, after members
    // that updateTitle needs.
    editor_.undoStack().disconnect(this);
    keyboard_->releaseAll();
    // Let the last edits reach the synth before the port closes.
    QMetaObject::invokeMethod(worker_, [w = worker_] { w->flush(); }, Qt::BlockingQueuedConnection);
    thread_.quit();
    thread_.wait();
}

QWidget *MainWindow::buildConnectionBar()
{
    auto *bar = new QWidget;
    auto *layout = new QHBoxLayout(bar);
    layout->setContentsMargins(0, 0, 0, 0);
    const auto add = [&](const QString &text, QWidget *w, const char *name) {
        auto *label = new QLabel(text);
        label->setBuddy(w);
        w->setObjectName(name);
        layout->addWidget(label);
        layout->addWidget(w);
    };
    in_ = new QComboBox;
    out_ = new QComboBox;
    channel_ = new QSpinBox;
    channel_->setRange(1, 16);
    for (auto *box : {in_, out_})
    {
        box->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        box->setPlaceholderText(tr("Choose a port"));
    }
    add(tr("MIDI &in:"), in_, "midiIn");
    add(tr("MIDI &out:"), out_, "midiOut");
    add(tr("&Channel:"), channel_, "channel");
    auto *refresh = new QPushButton(tr("Re&fresh ports"));
    refresh->setObjectName("refresh");
    read_ = new QPushButton(tr("&Read voice"));
    read_->setObjectName("read");
    layout->addWidget(refresh);
    layout->addStretch(1);
    layout->addWidget(read_);
    send_ = new QPushButton(tr("&Send voice"));
    send_->setObjectName("send");
    layout->addWidget(send_);
    connect(send_, &QPushButton::clicked, this, &MainWindow::sendVoice);
    connect(refresh, &QPushButton::clicked, this, &MainWindow::refreshPorts);
    connect(read_, &QPushButton::clicked, this, &MainWindow::readVoice);
    return bar;
}

QWidget *MainWindow::buildSelectBar()
{
    selectBar_ = new QWidget;
    auto *layout = new QHBoxLayout(selectBar_);
    layout->setContentsMargins(0, 0, 0, 0);
    bank_ = new QComboBox;
    bank_->setObjectName("bank");
    number_ = new QSpinBox;
    number_->setObjectName("number");
    readBank_ = new QPushButton(tr("Read ban&k"));
    readBank_->setObjectName("readBank");
    const auto fitRange = [this](int bank) {
        if (bank < 0)
            return;
        number_->setRange(1, device_->banks[static_cast<std::size_t>(bank)].size);
        const bool readable = !makeDriver_(0)->requestBank(static_cast<std::size_t>(bank)).empty();
        readBank_->setEnabled(readable);
        readBank_->setToolTip(readable ? tr("Reads all voices of this bank, to browse them or save them to a file")
                                       : tr("The synth cannot send this bank in one go"));
    };
    connect(bank_, &QComboBox::currentIndexChanged, this, fitRange);
    for (const auto &b : device_->banks)
        bank_->addItem(QString::fromStdString(b.name));
    auto *bankLabel = new QLabel(tr("&Bank:"));
    bankLabel->setBuddy(bank_);
    auto *numberLabel = new QLabel(tr("&Voice:"));
    numberLabel->setBuddy(number_);
    auto *load = new QPushButton(tr("&Load from synth"));
    load->setObjectName("load");
    load->setToolTip(tr("Selects this voice on the synth and reads it"));
    connect(load, &QPushButton::clicked, this, &MainWindow::selectVoice);
    connect(readBank_, &QPushButton::clicked, this, &MainWindow::readBank);
    for (QWidget *w :
         {static_cast<QWidget *>(bankLabel), static_cast<QWidget *>(bank_), static_cast<QWidget *>(numberLabel),
          static_cast<QWidget *>(number_), static_cast<QWidget *>(load), static_cast<QWidget *>(readBank_)})
        layout->addWidget(w);
    selectBar_->setVisible(!device_->banks.empty());
    return selectBar_;
}

// Hidden until a bank is opened or read.
void MainWindow::buildBankPanel()
{
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    bankList_ = new QListWidget;
    bankList_->setObjectName("bankVoices");
    bankList_->setAccessibleName(tr("Voices in the bank"));
    layout->addWidget(bankList_);
    auto *save = new QPushButton(tr("Save &bank as..."));
    layout->addWidget(save);
    connect(save, &QPushButton::clicked, this, &MainWindow::saveBankAs);
    initBank_ = new QPushButton(tr("&Initialize bank..."));
    initBank_->setObjectName("initBank");
    initBank_->setToolTip(tr("Replaces all voices of the bank on the synth with the first one"));
    layout->addWidget(initBank_);
    connect(initBank_, &QPushButton::clicked, this, &MainWindow::initializeBank);
    const auto load = [this](QListWidgetItem *item) { loadBankVoice(bankList_->row(item)); };
    connect(bankList_, &QListWidget::itemClicked, this, load);
    connect(bankList_, &QListWidget::itemActivated, this, load); // Enter

    bankPanel_ = new QDockWidget;
    bankPanel_->setObjectName("bankPanel");
    bankPanel_->setFeatures(QDockWidget::DockWidgetClosable);
    bankPanel_->setAllowedAreas(Qt::LeftDockWidgetArea);
    bankPanel_->setWidget(content);
    addDockWidget(Qt::LeftDockWidgetArea, bankPanel_);
    bankPanel_->hide();
}

// One tab per page and one box per group, in the order of the description.
QWidget *MainWindow::buildPages()
{
    auto *tabs = new QTabWidget;
    tabs->setObjectName("pages");
    std::map<std::string, QHBoxLayout *> pages;
    std::map<std::pair<std::string, std::string>, QFormLayout *> groups;
    for (std::size_t i = 0; i < device_->parameters.size(); ++i)
    {
        const auto &p = device_->parameters[i];
        auto &page = pages[p.page];
        if (!page)
        {
            auto *content = new QWidget;
            page = new QHBoxLayout(content);
            auto *scroll = new QScrollArea;
            scroll->setWidgetResizable(true);
            scroll->setFrameShape(QFrame::NoFrame);
            scroll->setWidget(content);
            tabs->addTab(scroll, QString::fromStdString(p.page));
        }
        auto &group = groups[{p.page, p.group}];
        if (!group)
        {
            auto *box = new QGroupBox(QString::fromStdString(p.group));
            group = new QFormLayout(box);
            page->addWidget(box, 1);
        }
        auto *widget = new ParameterWidget(p);
        group->addRow(QString::fromStdString(p.name), widget);
        widgets_.push_back(widget);
        connect(widget, &ParameterWidget::edited, this,
                [this, i](int raw, int gesture) { editor_.setValue(static_cast<int>(i), raw, gesture); });
    }
    return tabs;
}

QWidget *MainWindow::buildKeyboard()
{
    auto *panel = new QWidget;
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *bar = new QHBoxLayout;
    layout->addLayout(bar);

    keyboardOn_ = new QCheckBox(tr("Play notes with the &keyboard"));
    keyboardOn_->setObjectName("keyboardOn");
    keyboardOn_->setChecked(true);
    bar->addWidget(keyboardOn_);
    bar->addSpacing(16);
    auto *label = new QLabel(tr("Oc&tave:"));
    bar->addWidget(label);
    octave_ = new QSpinBox;
    octave_->setObjectName("octave");
    octave_->setRange(0, NoteKeyboard::kMaxOctave);
    octave_->setToolTip(tr("Also / and * on the number pad"));
    label->setBuddy(octave_);
    bar->addWidget(octave_);
    bar->addStretch(1);

    keyboard_ = new NoteKeyboard;
    keyboard_->setObjectName("keyboard");
    layout->addWidget(keyboard_);

    octave_->setValue(keyboard_->octave());
    connect(octave_, &QSpinBox::valueChanged, keyboard_, &NoteKeyboard::setOctave);
    connect(keyboard_, &NoteKeyboard::octaveChanged, octave_, &QSpinBox::setValue);
    connect(keyboardOn_, &QCheckBox::toggled, this, [this, label](bool on) {
        keyboard_->setPlaying(on);
        for (QWidget *w :
             {static_cast<QWidget *>(keyboard_), static_cast<QWidget *>(octave_), static_cast<QWidget *>(label)})
            w->setVisible(on);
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
            if (std::find(names.outputs.begin(), names.outputs.end(), n) != names.outputs.end())
            {
                in_->setCurrentText(QString::fromStdString(n));
                out_->setCurrentText(QString::fromStdString(n));
                break;
            }
}

Connection MainWindow::connection() const
{
    return {in_->currentText().toStdString(), out_->currentText().toStdString(), channel_->value() - 1};
}

void MainWindow::loadSettings(const QSettings &settings)
{
    for (const auto &[box, key] : {std::pair{in_, "midi/in"}, std::pair{out_, "midi/out"}})
        if (const int i = box->findText(settings.value(key).toString()); i >= 0)
            box->setCurrentIndex(i);
    channel_->setValue(settings.value("midi/channel", 0).toInt() + 1);
    if (const int bank = settings.value("voice/bank", 0).toInt(); bank >= 0 && bank < bank_->count())
        bank_->setCurrentIndex(bank);
    number_->setValue(settings.value("voice/number", 1).toInt());
    directory_ = settings.value("files/directory", directory_).toString();
    octave_->setValue(settings.value("keyboard/octave", octave_->value()).toInt());
    keyboardOn_->setChecked(settings.value("keyboard/on", true).toBool());
    restoreGeometry(settings.value("window/geometry").toByteArray());
}

void MainWindow::saveSettings(QSettings &settings) const
{
    settings.setValue("midi/in", in_->currentText());
    settings.setValue("midi/out", out_->currentText());
    settings.setValue("midi/channel", channel_->value() - 1);
    settings.setValue("voice/bank", bank_->currentIndex());
    settings.setValue("voice/number", number_->value());
    settings.setValue("files/directory", directory_);
    settings.setValue("keyboard/octave", octave_->value());
    settings.setValue("keyboard/on", keyboardOn_->isChecked());
    settings.setValue("window/geometry", saveGeometry());
}

void MainWindow::buildMenus()
{
    auto *file = menuBar()->addMenu(tr("&File"));
    open_ = file->addAction(tr("&Open..."), QKeySequence::Open, this, &MainWindow::chooseFileToOpen);
    save_ = file->addAction(tr("&Save"), QKeySequence::Save, this, &MainWindow::save);
    saveAs_ = file->addAction(tr("Save &As..."), QKeySequence("Ctrl+Shift+S"), this, &MainWindow::saveAs);
    file->addSeparator();
    file->addAction(tr("E&xit"), this, &QWidget::close);

    auto *edit = menuBar()->addMenu(tr("&Edit"));
    auto *undo = editor_.undoStack().createUndoAction(this);
    undo->setObjectName("undo");
    undo->setShortcut(QKeySequence::Undo);
    auto *redo = editor_.undoStack().createRedoAction(this);
    redo->setShortcut(QKeySequence::Redo);
    edit->addActions({undo, redo});
}

bool MainWindow::checkPorts()
{
    const auto c = connection();
    if (!c.in.empty() && !c.out.empty())
        return true;
    message_->setText(tr("Choose a MIDI input and output first."));
    return false;
}

void MainWindow::readVoice()
{
    if (!checkPorts())
        return;
    setState(true, live_);
    message_->setText(tr("Reading the voice..."));
    QMetaObject::invokeMethod(worker_, [w = worker_, c = connection()] { w->readVoice(c); });
}

void MainWindow::sendVoice()
{
    if (!editor_.patch() || !checkPorts())
        return;
    setState(true, live_);
    message_->setText(tr("Sending the voice..."));
    QMetaObject::invokeMethod(worker_,
                              [w = worker_, c = connection(), patch = *editor_.patch()] { w->sendVoice(c, patch); });
}

void MainWindow::selectVoice()
{
    // Ask first: this replaces the synth's copy of the voice as well.
    if (!checkPorts() || !mayDiscardChanges())
        return;
    setState(true, live_);
    message_->setText(tr("Loading the voice..."));
    QMetaObject::invokeMethod(worker_,
                              [w = worker_, c = connection(), bank = static_cast<std::size_t>(bank_->currentIndex()),
                               number = number_->value() - 1] { w->selectVoice(c, bank, number); });
}

void MainWindow::readBank()
{
    if (!checkPorts())
        return;
    setState(true, live_);
    message_->setText(tr("Reading the bank..."));
    reading_ = connection();
    QMetaObject::invokeMethod(worker_,
                              [w = worker_, c = connection(), bank = static_cast<std::size_t>(bank_->currentIndex())] {
                                  w->readBank(c, bank);
                              });
}

// prefix: put before the voice numbers.
void MainWindow::showBank(std::vector<Patch> voices, const QByteArray &dump, const QString &name, const QString &prefix)
{
    bankVoices_ = std::move(voices);
    bankDump_ = dump;
    bankName_ = name;
    bankFromSynth_ = false;
    initBank_->setEnabled(false);
    bankList_->clear();
    for (std::size_t i = 0; i < bankVoices_.size(); ++i)
        bankList_->addItem(prefix + QString("%1  ").arg(i + 1, 2, 10, QChar('0')) + displayName(bankVoices_[i]));
    bankPanel_->setWindowTitle(name);
    bankPanel_->show();
}

void MainWindow::loadBankVoice(int row)
{
    // A double click also arrives here a second time, while the voice is being sent.
    if (busy_ || row < 0 || !mayDiscardChanges())
        return;
    const auto &patch = bankVoices_[static_cast<std::size_t>(row)];
    file_.clear();
    editor_.load(patch);
    if (live_ || bankFromSynth_)
        sendVoice();
    else
    {
        message_->setText(tr("Opened %1. Use Send voice to hear it on the synth.").arg(displayName(patch)));
        setState(false, false);
    }
}

// Takes over a voice that the synth has in its edit buffer.
void MainWindow::showVoice(const Patch &patch, const QString &message)
{
    file_.clear();
    editor_.load(patch);
    message_->setText(message + ' ' + tr("Changes are sent to the synth's edit buffer as you make them."));
    setState(false, true);
}

void MainWindow::onVoiceRead(const Patch &patch)
{
    // Keep the file and undo history if the synth still has the same voice.
    if (!editor_.patch() || !differences(*editor_.patch(), patch).empty())
    {
        if (!mayDiscardChanges())
        {
            message_->setText(tr("The synth has a different voice. Changes here are not sent to it; use Send voice to "
                                 "replace its voice with this one."));
            setState(false, false);
            return;
        }
        showVoice(patch, tr("Read the synth's voice."));
        return;
    }
    message_->setText(tr("Changes are sent to the synth's edit buffer as you make them."));
    setState(false, true);
}

// The voice stays in the window, so that it can be saved or sent again.
void MainWindow::showFailure(const QString &message)
{
    message_->setText(editor_.patch() ? message + ' ' + tr("Changes are not sent to the synth.") : message);
    setState(false, false);
}

void MainWindow::setState(bool busy, bool live)
{
    busy_ = busy;
    live_ = live;
    const bool voice = editor_.patch().has_value();
    // Otherwise disabling the focused button moves the focus to some control.
    if (busy)
        centralWidget()->setFocus();
    pages_->setEnabled(voice && !busy);
    name_->setEnabled(voice && !busy);
    keyboard_->setEnabled(live && !busy); // also stops held notes
    send_->setEnabled(voice && !busy);
    read_->setEnabled(!busy);
    selectBar_->setEnabled(!busy);
    bankPanel_->widget()->setEnabled(!busy);
    initBank_->setEnabled(bankFromSynth_);
    save_->setEnabled(voice);
    saveAs_->setEnabled(voice);
    menuBar()->setEnabled(!busy);
    updateTitle();
}

void MainWindow::updateTitle()
{
    QString title = QString::fromStdString(device_->manufacturer + " " + device_->model) + " - synthedit";
    if (editor_.patch())
        title = (file_.isEmpty() ? name_->text() : QFileInfo(file_).fileName()) + "[*] - " + title;
    setWindowTitle(title);
    setWindowModified(!editor_.undoStack().isClean());
}

bool MainWindow::mayDiscardChanges()
{
    if (!editor_.patch() || editor_.undoStack().isClean())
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
        message_->setText(tr("%1 does not contain any complete %2 voice.")
                              .arg(QFileInfo(path).fileName(), QString::fromStdString(device_->model)));
        return false;
    } catch (const std::exception &e)
    {
        message_->setText(tr("Cannot open %1: %2").arg(QFileInfo(path).fileName(), QString::fromStdString(e.what())));
        return false;
    }
    if (voices.size() > 1)
    {
        const auto name = QFileInfo(path).fileName();
        directory_ = QFileInfo(path).absolutePath();
        message_->setText(tr("Opened %1 with %2 voices. Click one to load it.").arg(name).arg(voices.size()));
        showBank(std::move(voices), content, name, {});
        return true;
    }
    if (!mayDiscardChanges())
        return false;
    file_ = path;
    directory_ = QFileInfo(path).absolutePath();
    editor_.load(voices.front());
    if (live_)
        sendVoice();
    else
    {
        message_->setText(tr("Opened %1. Use Send voice to hear it on the synth.").arg(QFileInfo(path).fileName()));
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
    for (const auto &m : makeDriver_(channel_->value() - 1)->encodeEditBuffer(*editor_.patch()))
        dump.append(reinterpret_cast<const char *>(m.data()), static_cast<qsizetype>(m.size()));
    if (const auto error = writeFile(path, dump); !error.isEmpty())
    {
        message_->setText(tr("Cannot save %1: %2").arg(QFileInfo(path).fileName(), error));
        return false;
    }
    file_ = path;
    directory_ = QFileInfo(path).absolutePath();
    editor_.undoStack().setClean();
    message_->setText(tr("Saved %1.").arg(QFileInfo(path).fileName()));
    updateTitle();
    return true;
}

void MainWindow::initializeBank()
{
    // Never overwrite a bank that has not been shown.
    if (!(connection() == bankConnection_))
    {
        message_->setText(tr("The MIDI ports or channel have changed. Read the bank again first."));
        return;
    }
    std::vector<Patch> voices;
    try
    {
        voices = filledWithFirst(bankVoices_);
    } catch (const std::exception &e)
    {
        message_->setText(tr("Cannot initialize the bank: %1.").arg(QString::fromStdString(e.what())));
        return;
    }
    const auto answer = askToInitialize(
        tr("Replace all %1 voices stored in the synth's bank %2 with its first voice, \"%3\"? This cannot be undone.")
            .arg(voices.size())
            .arg(QString::fromStdString(device_->banks[bankIndex_].name), displayName(voices.front())));
    if (answer == Answer::Cancel || (answer == Answer::Save && !saveBankAs()))
        return;
    setState(true, live_);
    message_->setText(tr("Initializing the bank..."));
    QMetaObject::invokeMethod(
        worker_, [w = worker_, c = connection(), bank = bankIndex_, voices] { w->writeBank(c, bank, voices); });
}

bool MainWindow::saveBankAs()
{
    auto name = bankName_;
    if (name.endsWith(".syx", Qt::CaseInsensitive))
        name.chop(4);
    const auto path = QFileDialog::getSaveFileName(this, tr("Save bank"), suggestedFile(directory_, name, tr("bank")),
                                                   tr("SysEx files (*.syx);;All files (*)"));
    return !path.isEmpty() && saveBankFile(path);
}

// Writes the bank exactly as it was read, including data this program does not know.
bool MainWindow::saveBankFile(const QString &path)
{
    if (const auto error = writeFile(path, bankDump_); !error.isEmpty())
    {
        message_->setText(tr("Cannot save %1: %2").arg(QFileInfo(path).fileName(), error));
        return false;
    }
    directory_ = QFileInfo(path).absolutePath();
    message_->setText(tr("Saved the bank as %1.").arg(QFileInfo(path).fileName()));
    return true;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (auto *focus = focusWidget())
        focus->clearFocus(); // takes over a name or number still being typed
    event->setAccepted(mayDiscardChanges());
}
