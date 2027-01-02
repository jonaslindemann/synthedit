// midi_worker.hpp - all MIDI traffic for the UI, on a thread of its own.
#pragma once

#include <QObject>
#include <QTimer>

#include "core/midi_ports.hpp"

struct Connection {
    std::string in, out;
    int channel = 0;  // 0-15
    int deviceId = 0; // only for synths that have one
    bool operator==(const Connection &) const = default;
};

// Lives in a worker thread; call its functions through QMetaObject::invokeMethod.
class MidiWorker : public QObject {
    Q_OBJECT
public:
    MidiWorker(synth::DriverFactory makeDriver, synth::MidiBackend backend, synth::Millis timeout);

    // Opens the ports if the connection changed, then reads the edit buffer.
    void readVoice(const Connection &connection);
    // Same, but first loads a stored voice into the edit buffer.
    void selectVoice(const Connection &connection, const synth::BankDef &bank, int number);
    // For synths that have to be asked for their banks and the names of the voices in them. Names
    // arrive one at a time, and other requests are served in between. Asking for another bank ends
    // the first one.
    void readBanks(const Connection &connection);
    void readNames(const Connection &connection, const synth::BankDef &bank);
    // Reads all voices of a bank; the edit buffer is not touched.
    void readBank(const Connection &connection, std::size_t bank);
    // Overwrites all stored voices of a bank and checks the result. Unless expected is
    // empty, first makes sure that the synth still has those voices.
    void writeBank(const Connection &connection, std::size_t bank, const std::vector<synth::Patch> &expected,
                   const std::vector<synth::Patch> &voices);
    // Like readVoice, but sends this voice first and checks that it arrived.
    void sendVoice(const Connection &connection, const synth::Patch &patch);
    // Edits; ignored when not connected.
    void queueVoice(const synth::Patch &patch);
    void sendParameter(const synth::Patch &patch, int index);
    // Plays at once, ahead of queued edits. Ignored when not connected.
    void sendNote(int note, bool on);
    // Turns one of the synth's realtime controllers, likewise at once.
    void sendController(int controller, int count, int value);
    // Sends what is still queued.
    void flush();

signals:
    void voiceRead(std::shared_ptr<synth::Patch> patch);
    void voiceSelected(std::shared_ptr<synth::Patch> patch);
    void voiceSent();
    // dump: as received. newConnection: the ports were opened for this.
    void bankRead(std::shared_ptr<std::vector<synth::Patch>> voices, const QByteArray &dump, bool newConnection);
    void bankWritten(std::shared_ptr<std::vector<synth::Patch>> voices, const QByteArray &dump);
    void bankInterrupted(); // writing failed half-way; followed by failed
    void failed(const QString &message);
    void banksRead(std::shared_ptr<std::vector<synth::BankDef>> banks);
    void nameRead(const QString &bank, int number, const QString &name); // bank: its id
    void namesRead(const QString &bank);                                 // all of them
    // Reading banks or names failed; the rest goes on.
    void namesFailed(const QString &message);
    void connected(); // to the ports, for banks or names

private:
    synth::DriverFactory makeDriver_;
    synth::MidiBackend backend_;
    synth::Millis timeout_;
    QTimer timer_;

    // Order matters: the transport writes to the inbox until it is destroyed.
    synth::SysexInbox inbox_;
    Connection connection_;
    std::unique_ptr<synth::SynthDriver> driver_;
    std::unique_ptr<synth::MidiTransport> transport_;
    std::unique_ptr<synth::PacedSender> sender_;
    std::vector<int> controllers_; // their control changes, once asked for

    int namesJob_ = 0;

    void readName(int job, const synth::BankDef &bank, int number);
    QString noAnswer() const;
    bool connectPorts(const Connection &connection); // false: they were open already
    // Reports a failure; returns false then.
    bool check(const synth::FetchResult &result);
    void pump();
    void disconnectPorts();
};
