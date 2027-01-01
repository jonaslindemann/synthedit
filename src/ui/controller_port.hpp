// controller_port.hpp - connection to a MIDI controller, on a thread of its own.
#pragma once

#include <QObject>
#include <QThread>

#include <deque>

#include "core/midi_ports.hpp"

// Messages with the same key that are still waiting are replaced, so that a display keeps up
// with a fast knob.
class ControllerPort : public QObject {
    Q_OBJECT
public:
    static constexpr int kKeep = -1; // key of messages that are never replaced

    explicit ControllerPort(synth::MidiBackend backend);
    ~ControllerPort() override; // closes the ports

    // first: sent at once; last: sent before closing. Reports failed if it does not work.
    void open(const std::string &in, const std::string &out, std::vector<synth::Bytes> first,
              std::vector<synth::Bytes> last);
    void send(int key, const synth::Bytes &message);
    void close(); // returns when it is done

signals:
    void received(const synth::Bytes &message);
    void failed(const QString &message);

private:
    // Lives in the thread.
    struct Worker : QObject {
        std::unique_ptr<synth::MidiTransport> transport;
        std::deque<std::pair<int, synth::Bytes>> queue;
        std::vector<synth::Bytes> last;
        bool scheduled = false;
    };
    synth::MidiBackend backend_;
    QThread thread_;
    Worker *worker_;

    void pump();
};
