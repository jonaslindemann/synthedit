// midi_worker.hpp - all MIDI traffic for the UI, on a thread of its own.
#pragma once

#include <QObject>
#include <QTimer>

#include "midi_ports.hpp"

using DriverFactory = std::function<std::unique_ptr<synth::SynthDriver>(int channel)>;

struct Connection {
    std::string in, out;
    int channel = 0; // 0-15
    bool operator==(const Connection &) const = default;
};

// Lives in a worker thread; call its functions through QMetaObject::invokeMethod.
class MidiWorker : public QObject {
    Q_OBJECT
public:
    MidiWorker(DriverFactory makeDriver, synth::MidiBackend backend, synth::Millis timeout);

    // Opens the ports if the connection changed, then reads the edit buffer.
    void readVoice(const Connection &connection);
    void sendParameter(const synth::Patch &patch, int index);
    // Plays at once, ahead of queued edits. Ignored when not connected.
    void sendNote(int note, bool on);
    // Sends what is still queued.
    void flush();

signals:
    void voiceRead(std::shared_ptr<synth::Patch> patch);
    void failed(const QString &message);

private:
    DriverFactory makeDriver_;
    synth::MidiBackend backend_;
    synth::Millis timeout_;
    QTimer timer_;

    // Order matters: the transport writes to the inbox until it is destroyed.
    synth::SysexInbox inbox_;
    Connection connection_;
    std::unique_ptr<synth::SynthDriver> driver_;
    std::unique_ptr<synth::MidiTransport> transport_;
    std::unique_ptr<synth::PacedSender> sender_;

    void pump();
    void disconnectPorts();
};
