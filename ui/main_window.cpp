#include "main_window.hpp"

#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QMenuBar>
#include <QScrollArea>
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

} // namespace

MainWindow::MainWindow(std::shared_ptr<const DeviceDescription> device, DriverFactory makeDriver, MidiBackend backend,
                       Millis timeout)
    : device_(std::move(device)), backend_(backend),
      worker_(new MidiWorker(std::move(makeDriver), std::move(backend), timeout))
{
    setWindowTitle(QString::fromStdString(device_->manufacturer + " " + device_->model) + " - synthedit");

    auto *edit = menuBar()->addMenu(tr("&Edit"));
    auto *undo = editor_.undoStack().createUndoAction(this);
    undo->setShortcut(QKeySequence::Undo);
    auto *redo = editor_.undoStack().createRedoAction(this);
    redo->setShortcut(QKeySequence::Redo);
    edit->addActions({undo, redo});

    name_ = new QLabel(tr("No voice loaded"));
    name_->setObjectName("voiceName");
    name_->setTextFormat(Qt::PlainText);
    auto font = name_->font();
    font.setPointSizeF(font.pointSizeF() * 1.6);
    font.setBold(true);
    name_->setFont(font);
    message_ = new QLabel;
    message_->setObjectName("message");
    message_->setTextFormat(Qt::PlainText);
    message_->setWordWrap(true);

    auto *central = new QWidget;
    auto *layout = new QVBoxLayout(central);
    layout->addWidget(buildConnectionBar());
    layout->addWidget(name_);
    layout->addWidget(message_);
    pages_ = buildPages();
    layout->addWidget(pages_, 1);
    setCentralWidget(central);
    pages_->setEnabled(false);
    layout->addWidget(buildKeyboard());

    connect(&editor_, &PatchEditor::loaded, this, [this] {
        const auto &patch = *editor_.patch();
        name_->setText(QString::fromStdString(patch.name()));
        for (std::size_t i = 0; i < widgets_.size(); ++i)
            widgets_[i]->setValue(patch.get(device_->parameters[i]));
    });
    connect(&editor_, &PatchEditor::valueChanged, this, [this](int index, int raw) {
        widgets_[static_cast<std::size_t>(index)]->setValue(raw);
        QMetaObject::invokeMethod(worker_,
                                  [w = worker_, patch = *editor_.patch(), index] { w->sendParameter(patch, index); });
    });

    worker_->moveToThread(&thread_);
    connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
    connect(worker_, &MidiWorker::voiceRead, this, [this](const std::shared_ptr<Patch> &patch) {
        editor_.load(*patch);
        message_->setText(tr("Changes are sent to the synth's edit buffer as you make them."));
        setReading(false);
    });
    connect(worker_, &MidiWorker::failed, this, &MainWindow::showFailure);
    thread_.start();

    refreshPorts();
    message_->setText(tr("Choose the synth's MIDI ports and channel, then read its current voice."));
}

MainWindow::~MainWindow()
{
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
    connect(refresh, &QPushButton::clicked, this, &MainWindow::refreshPorts);
    connect(read_, &QPushButton::clicked, this, &MainWindow::readVoice);
    return bar;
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
    keyboard_->setEnabled(false); // until a voice has been read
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
    octave_->setValue(settings.value("keyboard/octave", octave_->value()).toInt());
    keyboardOn_->setChecked(settings.value("keyboard/on", true).toBool());
    restoreGeometry(settings.value("window/geometry").toByteArray());
}

void MainWindow::saveSettings(QSettings &settings) const
{
    settings.setValue("midi/in", in_->currentText());
    settings.setValue("midi/out", out_->currentText());
    settings.setValue("midi/channel", channel_->value() - 1);
    settings.setValue("keyboard/octave", octave_->value());
    settings.setValue("keyboard/on", keyboardOn_->isChecked());
    settings.setValue("window/geometry", saveGeometry());
}

void MainWindow::readVoice()
{
    const auto c = connection();
    if (c.in.empty() || c.out.empty())
    {
        message_->setText(tr("Choose a MIDI input and output first."));
        return;
    }
    setReading(true);
    message_->setText(tr("Reading the voice..."));
    QMetaObject::invokeMethod(worker_, [w = worker_, c] { w->readVoice(c); });
}

// Editing is off while reading, and whenever the synth may not match the window.
void MainWindow::setReading(bool reading)
{
    read_->setEnabled(!reading);
    pages_->setEnabled(!reading);
    keyboard_->setEnabled(!reading); // also stops held notes
    menuBar()->setEnabled(!reading);
}

void MainWindow::showFailure(const QString &message)
{
    editor_.undoStack().clear();
    setReading(false);
    pages_->setEnabled(false);
    keyboard_->setEnabled(false);
    name_->setText(tr("No voice loaded"));
    message_->setText(message);
}
