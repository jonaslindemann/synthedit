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
    void selectVoice(const Connection &connection, std::size_t bank, int number);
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

    bool connectPorts(const Connection &connection); // false: they were open already
    // Reports a failure; returns false then.
    bool check(const synth::FetchResult &result);
    void pump();
    void disconnectPorts();
};
