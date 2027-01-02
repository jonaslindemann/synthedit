// main_window.hpp - editor window for one synth, built from its description.
#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDockWidget>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>

#include "controller_port.hpp"
#include "controllers_page.hpp"
#include "fm_controller.hpp"
#include "fm_page.hpp"
#include "layer_controller.hpp"
#include "layer_page.hpp"
#include "midi_worker.hpp"
#include "note_keyboard.hpp"
#include "parameter_widget.hpp"
#include "patch_editor.hpp"
#include "status_label.hpp"
#include "theme.hpp"
#include "voice_library.hpp"

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(std::shared_ptr<const synth::DeviceDescription> device, synth::DriverFactory makeDriver,
               synth::MidiBackend backend, synth::Millis timeout = synth::Millis(3000));
    ~MainWindow() override;

    void loadSettings(const QSettings &settings);
    void saveSettings(QSettings &settings) const;
    void setTheme(Theme theme);

    // Offers other synths in the menu. Choosing one closes this window; nextSynth is then its id.
    void offerSynths(const std::vector<std::shared_ptr<const synth::DeviceDescription>> &synths);
    const QString &nextSynth() const
    {
        return nextSynth_;
    }

    // Return false if the file cannot be read or written; the reason is shown.
    // A file with several voices opens in the bank panel.
    bool openFile(const QString &path);
    bool saveFile(const QString &path);
    bool saveBankFile(const QString &path);

    // Without this, or if it fails, there is no library.
    void openLibrary(const QString &path);
    // Files and folders.
    void importVoices(const QStringList &paths);
    // The window's voice.
    void addToLibrary();
    // Keeps the names of the presets in the synth in this file, if they have to be read from there.
    void openPresetNames(const QString &path);
    // The same for the sounds that voices consist of.
    void openInstrumentNames(const QString &path);

    enum class Answer {
        Write, // to the synth; only from askToKeepBank
        Save,
        Discard,
        Cancel
    };
    // Asked when unsaved changes would be lost. Replaceable for tests.
    std::function<Answer()> askToSave;
    // Asked before all voices of the bank are replaced. Save: save the old bank first.
    // action: what the button for going ahead says.
    std::function<Answer(const QString &question, const QString &action)> askToReplaceBank;
    // Returns where to save a bank, or nothing.
    std::function<QString(const QString &suggestion)> askForBankFile;
    // Asked when changes to the bank would be lost.
    std::function<Answer(bool canWrite)> askToKeepBank;
    // Returns the row in the bank where the voice should go, or -1.
    std::function<int()> askForPlace;
    // Asked before voices are deleted from the library.
    std::function<bool(const QString &question)> askToDelete;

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
    QSpinBox *deviceId_ = nullptr; // only for synths that have one
    QMenu *synthMenu_;
    QString nextSynth_;
    QDialog *midiDialog_;
    QPushButton *midiButton_ = nullptr; // shows the connection and opens the dialog
    QPushButton *read_, *send_, *saveButton_, *compareButton_;
    QAction *compare_;
    std::optional<synth::Patch> loaded_; // the window's voice before any changes
    bool comparing_ = false;             // showing and playing the original; nothing can be edited
    QLineEdit *name_;
    StatusLabel *message_;
    // The side panel: voices from the synth's bank or a bank file, presets and the library.
    QDockWidget *voicesPanel_;
    QTabWidget *voicesTabs_;
    QWidget *bankTab_, *presetTab_, *libraryTab_;
    std::vector<synth::BankDef> presetBanks_; // same order as in presetBank_
    QComboBox *presetBank_;
    QListWidget *presetList_;
    // Only for synths that have to be asked for the names.
    bool asksForNames_ = false;
    // Being read, or waiting for the other ones: presets come first.
    bool presetsWanted_ = false, instrumentsWanted_ = false;
    QString namesPath_, instrumentsPath_;
    std::vector<synth::BankDef> instrumentBanks_;
    QPushButton *readNames_;
    QAction *readNamesAgain_, *readInstruments_;
    bool loadingInto_ = false;  // the preset being loaded goes into the selected place in the bank
    QStackedWidget *bankPages_; // without and with a bank
    QLabel *bankTitle_;
    QListWidget *bankList_;
    // Edits to a voice from the bank go into bankVoices_ at once. They reach the synth's
    // memory, or a file, only when the whole bank is written.
    std::vector<synth::Patch> bankVoices_; // same order as the list
    std::vector<synth::Patch> bankStored_; // as on the synth or in the file
    std::vector<bool> bankChanged_;        // where these two differ
    int home_ = -1;                        // the row that the window's voice belongs to
    bool bankSafe_ = true;                 // the changes are in a file
    bool bankInterrupted_ = false;         // a failed write left the synth's bank unknown
    std::function<void()> afterWrite_;     // what the user was doing when asked to write
    QString writtenMessage_, sentMessage_; // to show after success
    QByteArray bankDump_;                  // bankStored_ as SysEx
    QString bankName_, bankPrefix_;
    bool bankFromSynth_ = false;
    std::size_t bankIndex_ = 0; // these two: where it came from, if from the synth
    Connection bankConnection_;
    Connection reading_; // becomes bankConnection_ if the bank arrives
    // The synth's bank being replaced with a bank file, while it is read first.
    std::optional<std::size_t> replacing_;
    std::size_t writeIndex_ = 0; // these two: where a bank is being written
    Connection writeConnection_;
    QAction *readBank_, *initBank_, *writeBank_, *saveBank_, *storeVoice_, *revertVoice_;
    QPushButton *writeButton_;
    int lastPlace_ = 0; // where a voice was last taken from or stored in the bank
    std::unique_ptr<VoiceLibrary> library_;
    QLineEdit *librarySearch_;
    QTreeWidget *libraryList_;
    QLabel *libraryCount_;
    QCheckBox *onlyFavourites_;
    QAction *addToLibrary_;
    QAction *favourite_, *renameVoice_, *deleteVoices_, *importFiles_, *importFolder_;
    QMenu *viewMenu_;
    QAction *open_, *save_, *saveAs_;
    QString file_;      // empty: the voice has no file yet
    QString directory_; // where file dialogs start
    bool busy_ = false; // waiting for the synth
    bool live_ = false; // the synth holds the same voice as the window
    QWidget *pages_;
    std::vector<EditorPage *> editorPages_; // made for this kind of synth, if there are any
    FmPage *fmPage_ = nullptr;              // one of them; only for 4-operator synths
    LayerPage *layerPage_ = nullptr;        // likewise; only for the Proteus family
    ControllersPage *controllersPage_ = nullptr;
    // A Launch Control XL 3; only for these too, and if the backend can open it.
    SurfaceController *controller_ = nullptr;
    std::unique_ptr<ControllerPort> controllerPort_; // while it is used
    QCheckBox *controllerOn_ = nullptr;
    QLabel *controllerStatus_ = nullptr;
    QAction *keyboardOn_;
    QAction *dark_, *light_;
    QSpinBox *octave_;
    NoteKeyboard *keyboard_;
    QThread thread_;
    MidiWorker *worker_;

    void buildMidiDialog();
    void buildController();
    void connectController(bool on);
    void updateController();
    QWidget *buildTopBar();
    void buildVoicesPanel();
    QWidget *buildBankTab();
    QWidget *buildPresetTab();
    QWidget *buildLibraryTab();
    QToolButton *moreButton(const QList<QAction *> &actions);
    void showTab(QWidget *tab);
    void showBankMenu(const QPoint &position);
    void showPresetMenu(const QPoint &position);
    void updateMidiButton();
    void showLibrary();
    void loadLibraryVoice(qint64 id);
    void toggleFavourites(const QList<QTreeWidgetItem *> &items);
    void deleteLibraryVoices();
    void renameLibraryVoice(QTreeWidgetItem *item, const QString &name);
    void updateLibraryButtons();
    QWidget *buildPages();
    QWidget *buildKeyboard();
    Connection connection() const;
    void refreshPorts();
    void buildMenus();
    bool checkPorts();
    void readVoice();
    void sendVoice(const QString &doneMessage = {});
    void loadPreset();
    void loadPresetInto();
    void requestPreset();
    std::size_t presetBank() const;
    void showPresetBanks(std::vector<synth::BankDef> banks);
    void showPresets();
    QString presetText(const synth::BankDef &bank, int row) const;
    QString presetPlace(const synth::BankDef &bank, int row) const;
    bool namesMissing() const;
    void readPresetNames(bool again);
    void readMissingNames();
    void savePresetNames();
    void readInstrumentNames();
    void readNextInstruments();
    void saveInstrumentNames();
    void showInstruments();
    void saveBanks(const QString &path, const std::vector<synth::BankDef> &banks);
    void updatePresetTab();
    std::optional<std::size_t> readableBank() const;
    void showPatch(const synth::Patch &patch);
    const synth::Patch &original() const;
    void setComparing(bool on);
    void endComparing();
    void updateCompare();
    void showValue(std::size_t index, int raw);
    QString place(const QString &bank, int row) const;
    void readBank();
    void showBank(std::vector<synth::Patch> voices, const QByteArray &dump, const QString &name, const QString &prefix);
    void loadBankVoice(int row);
    bool sameBankOnSynth(std::size_t bank, const Connection &connection) const;
    bool setHome(int row);
    void updateBankVoice(int row);
    void updateBankPanel();
    void keepEditInBank();
    void storeVoice();
    void storeVoiceAt(int row);
    void revertVoice(int row);
    bool bankAtRisk() const;
    bool mayDiscardBank(std::function<void()> afterWrite);
    std::optional<std::size_t> placeForBankFile() const;
    void writeBankToSynth();
    void readBankToReplace(std::size_t bank);
    void replaceBank(const std::vector<synth::Patch> &old, const QByteArray &oldDump, bool live);
    bool writeChecked(const std::vector<synth::Patch> &voices, const QString &message, const QString &doneMessage);
    void startWriting(std::size_t bank, const Connection &connection, const std::vector<synth::Patch> &expected,
                      const std::vector<synth::Patch> &voices, const QString &message, const QString &doneMessage);
    bool writeChanges();
    void continueAfterWrite();
    QString chooseBankFile(QString name);
    bool saveBankAs();
    bool writeBankFile(const QString &path, const QByteArray &content);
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
