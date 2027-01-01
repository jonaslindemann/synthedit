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

void MidiWorker::readVoice(const Connection &connection)
{
    try
    {
        if (!transport_ || connection != connection_)
        {
            flush();
            disconnectPorts();
            driver_ = makeDriver_(connection.channel);
            transport_ = backend_.open(connection.in, connection.out, inbox_);
            sender_ = std::make_unique<PacedSender>(*transport_, driver_->description().messageGap);
            connection_ = connection;
        }
        auto result = fetchEditBuffer(*driver_, *sender_, inbox_, timeout_);
        if (result.patch)
            emit voiceRead(std::make_shared<Patch>(std::move(*result.patch)));
        else if (result.error != "timed out")
            emit failed(tr("The voice was not received correctly: %1.").arg(QString::fromStdString(result.error)));
        else if (!result.dump.empty())
            emit failed(tr("Only part of the voice arrived. Try again."));
        else
            emit failed(tr("No answer from the synth. Check the ports, that its receive channel is %1, and that MIDI "
                           "In and Out are both connected.")
                            .arg(connection.channel + 1));
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
    }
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
