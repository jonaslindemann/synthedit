#include "midi_worker.hpp"

#include <QThread>

using namespace synth;

MidiWorker::MidiWorker(DriverFactory makeDriver, MidiBackend backend, Millis timeout)
    : makeDriver_(std::move(makeDriver)), backend_(std::move(backend)), timeout_(timeout), timer_(this)
{
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setInterval(5);
    connect(&timer_, &QTimer::timeout, this, &MidiWorker::pump);
}

void MidiWorker::connectPorts(const Connection &connection)
{
    if (transport_ && connection == connection_)
        return;
    flush();
    disconnectPorts();
    driver_ = makeDriver_(connection.channel);
    transport_ = backend_.open(connection.in, connection.out, inbox_);
    sender_ = std::make_unique<PacedSender>(*transport_, driver_->description().messageGap);
    connection_ = connection;
}

std::optional<Patch> MidiWorker::take(FetchResult result)
{
    if (result.patch)
        return std::move(result.patch);
    if (result.error != "timed out")
        emit failed(tr("The voice was not received correctly: %1.").arg(QString::fromStdString(result.error)));
    else if (!result.dump.empty())
        emit failed(tr("Only part of the voice arrived. Try again."));
    else
        emit failed(tr("No answer from the synth. Check the ports, that its receive channel is %1, and that MIDI In "
                       "and Out are both connected.")
                        .arg(connection_.channel + 1));
    return std::nullopt;
}

void MidiWorker::readVoice(const Connection &connection)
{
    try
    {
        connectPorts(connection);
        if (auto patch = take(fetchEditBuffer(*driver_, *sender_, inbox_, timeout_)))
            emit voiceRead(std::make_shared<Patch>(std::move(*patch)));
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
    }
}

void MidiWorker::selectVoice(const Connection &connection, std::size_t bank, int number)
{
    try
    {
        connectPorts(connection);
        if (auto patch = take(synth::selectVoice(*driver_, *sender_, inbox_, bank, number, timeout_)))
            emit voiceSelected(std::make_shared<Patch>(std::move(*patch)));
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
    }
}

void MidiWorker::sendVoice(const Connection &connection, const Patch &patch)
{
    try
    {
        connectPorts(connection);
        queueVoice(patch);
        const auto received = take(fetchEditBuffer(*driver_, *sender_, inbox_, timeout_));
        if (!received)
            return;
        if (differences(patch, *received).empty())
            emit voiceSent();
        else
            emit failed(tr("The synth did not take over the voice correctly. Try sending it again."));
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
    }
}

void MidiWorker::queueVoice(const Patch &patch)
{
    if (!sender_)
        return;
    for (auto &m : driver_->encodeEditBuffer(patch))
        sender_->enqueue(std::move(m));
    if (!timer_.isActive())
        timer_.start();
}

void MidiWorker::sendParameter(const Patch &patch, int index)
{
    if (!sender_)
        return;
    const auto &p = patch.device().parameters.at(static_cast<std::size_t>(index));
    sender_->enqueue(driver_->encodeParameterChange(patch, p), p.id);
    if (!timer_.isActive())
        timer_.start();
}

// Notes skip the sender's queue: waiting for the gap after each edit would make
// them late while a slider moves. At three bytes they do not strain the synth.
void MidiWorker::sendNote(int note, bool on)
{
    if (!transport_)
        return;
    const auto status = static_cast<std::uint8_t>((on ? 0x90 : 0x80) | connection_.channel);
    const std::uint8_t velocity = on ? 100 : 64;
    try
    {
        transport_->send(Bytes{status, static_cast<std::uint8_t>(note), velocity});
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
    }
}

void MidiWorker::pump()
{
    try
    {
        if (sender_)
            sender_->pump(Clock::now());
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
    }
    if (!sender_ || sender_->pending() == 0)
        timer_.stop();
}

void MidiWorker::flush()
{
    while (sender_ && sender_->pending() > 0)
    {
        pump();
        QThread::msleep(1);
    }
}

void MidiWorker::disconnectPorts()
{
    sender_.reset();
    transport_.reset();
    driver_.reset();
}
