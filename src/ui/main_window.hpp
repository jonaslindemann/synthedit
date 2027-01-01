// main_window.hpp - editor window for one synth, built from its description.
#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QThread>

#include "midi_worker.hpp"
#include "note_keyboard.hpp"
#include "parameter_widget.hpp"
#include "patch_editor.hpp"

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(std::shared_ptr<const synth::DeviceDescription> device, synth::DriverFactory makeDriver,
               synth::MidiBackend backend, synth::Millis timeout = synth::Millis(3000));
    ~MainWindow() override;

    void loadSettings(const QSettings &settings);
    void saveSettings(QSettings &settings) const;

    // Return false if the file cannot be read or written; the reason is shown.
    // A file with several voices opens in the bank panel.
    bool openFile(const QString &path);
    bool saveFile(const QString &path);
    bool saveBankFile(const QString &path);

    enum class Answer {
        Save,
        Discard,
        Cancel
    };
    // Asked when unsaved changes would be lost. Replaceable for tests.
    std::function<Answer()> askToSave;
    // Asked before all voices of the bank are replaced. Save: save the old bank first.
    std::function<Answer(const QString &question)> askToInitialize;

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    std::shared_ptr<const synth::DeviceDescription> device_;
    synth::DriverFactory makeDriver_;
    synth::MidiBackend backend_;
    PatchEditor editor_;
    std::vector<ParameterWidget *> widgets_; // same order as device_->parameters
    QComboBox *in_, *out_;
    QSpinBox *channel_;
    QPushButton *read_, *send_;
    QLineEdit *name_;
    QLabel *message_;
    QWidget *selectBar_;
    QComboBox *bank_;
    QSpinBox *number_;
    QPushButton *readBank_;
    QDockWidget *bankPanel_;
    QListWidget *bankList_;
    std::vector<synth::Patch> bankVoices_; // same order as the list
    QByteArray bankDump_;                  // the whole bank as SysEx
    QString bankName_;
    bool bankFromSynth_ = false;
    std::size_t bankIndex_ = 0; // these two: where it came from, if from the synth
    Connection bankConnection_;
    Connection reading_; // becomes bankConnection_ if the bank arrives
    QPushButton *initBank_;
    QAction *open_, *save_, *saveAs_;
    QString file_;      // empty: the voice has no file yet
    QString directory_; // where file dialogs start
    bool busy_ = false; // waiting for the synth
    bool live_ = false; // the synth holds the same voice as the window
    QWidget *pages_;
    QCheckBox *keyboardOn_;
    QSpinBox *octave_;
    NoteKeyboard *keyboard_;
    QThread thread_;
    MidiWorker *worker_;

    QWidget *buildConnectionBar();
    QWidget *buildSelectBar();
    void buildBankPanel();
    QWidget *buildPages();
    QWidget *buildKeyboard();
    Connection connection() const;
    void refreshPorts();
    void buildMenus();
    bool checkPorts();
    void readVoice();
    void sendVoice();
    void selectVoice();
    void readBank();
    void showBank(std::vector<synth::Patch> voices, const QByteArray &dump, const QString &name, const QString &prefix);
    void loadBankVoice(int row);
    bool saveBankAs();
    void initializeBank();
    void showVoice(const synth::Patch &patch, const QString &message);
    void onVoiceRead(const synth::Patch &patch);
    void showFailure(const QString &message);
    void chooseFileToOpen();
    bool save();
    bool saveAs();
    bool mayDiscardChanges();
    void setState(bool busy, bool live);
    void updateTitle();
};
