#include "midi_worker.hpp"

#include <QThread>

using namespace synth;

namespace {

QByteArray joined(const std::vector<Bytes> &messages)
{
    QByteArray all;
    for (const auto &m : messages)
        all.append(reinterpret_cast<const char *>(m.data()), static_cast<qsizetype>(m.size()));
    return all;
}

} // namespace

MidiWorker::MidiWorker(DriverFactory makeDriver, MidiBackend backend, Millis timeout)
    : makeDriver_(std::move(makeDriver)), backend_(std::move(backend)), timeout_(timeout), timer_(this)
{
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setInterval(5);
    connect(&timer_, &QTimer::timeout, this, &MidiWorker::pump);
}

bool MidiWorker::connectPorts(const Connection &connection)
{
    if (transport_ && connection == connection_)
        return false;
    flush();
    disconnectPorts();
    driver_ = makeDriver_(connection.channel, connection.deviceId);
    transport_ = backend_.open(connection.in, connection.out, inbox_);
    sender_ = std::make_unique<PacedSender>(*transport_, driver_->description().messageGap);
    connection_ = connection;
    return true;
}

bool MidiWorker::check(const FetchResult &result)
{
    if (result.error.empty())
        return true;
    if (result.error != "timed out")
        emit failed(tr("The data was not received correctly: %1.").arg(QString::fromStdString(result.error)));
    else if (result.incomplete)
        emit failed(tr("Only part of the data arrived. Try again."));
    else
        emit failed(noAnswer());
    return false;
}

QString MidiWorker::noAnswer() const
{
    if (driver_->description().deviceIds > 0)
        return tr("No answer from the synth. Check the ports, that its device ID is %1, and that MIDI In and Out "
                  "are both connected.")
            .arg(connection_.deviceId);
    return tr("No answer from the synth. Check the ports, that its receive channel is %1, and that MIDI In "
              "and Out are both connected.")
        .arg(connection_.channel + 1);
}

void MidiWorker::readVoice(const Connection &connection)
{
    try
    {
        connectPorts(connection);
        if (auto r = fetchEditBuffer(*driver_, *sender_, inbox_, timeout_); check(r))
            emit voiceRead(std::make_shared<Patch>(std::move(*r.patch)));
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
    }
}

void MidiWorker::selectVoice(const Connection &connection, const BankDef &bank, int number)
{
    try
    {
        connectPorts(connection);
        if (auto r = synth::selectVoice(*driver_, *sender_, inbox_, bank, number, timeout_); check(r))
            emit voiceSelected(std::make_shared<Patch>(std::move(*r.patch)));
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
    }
}

void MidiWorker::readBanks(const Connection &connection)
{
    try
    {
        if (connectPorts(connection))
            emit connected();
        const auto banks =
            ask(driver_->requestBanks(), [&](auto m) { return driver_->parseBanks(m); }, *sender_, inbox_, timeout_);
        if (banks)
            emit banksRead(std::make_shared<std::vector<BankDef>>(*banks));
        else
            emit namesFailed(noAnswer());
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
    }
}

void MidiWorker::readNames(const Connection &connection, const BankDef &bank)
{
    try
    {
        if (connectPorts(connection))
            emit connected();
        readName(++namesJob_, bank, 0);
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
    }
}

// Reads the next name that is missing, then calls itself through the event loop.
void MidiWorker::readName(int job, const BankDef &bank, int number)
{
    if (job != namesJob_)
        return;
    if (!sender_)
    {
        emit namesFailed({}); // disconnected meanwhile, which has been reported
        return;
    }
    const auto id = QString::fromStdString(bank.id);
    const auto known = [&](int n) {
        return static_cast<std::size_t>(n) < bank.voices.size() && !bank.voices[static_cast<std::size_t>(n)].empty();
    };
    while (number < bank.size && known(number))
        ++number;
    if (number >= bank.size)
    {
        emit namesRead(id);
        return;
    }
    try
    {
        std::optional<std::string> name;
        for (int attempt = 0; attempt < 2 && !name; ++attempt)
            name = ask(
                driver_->requestVoiceName(bank, number),
                [&](auto m) { return driver_->parseVoiceName(m, bank, number); }, *sender_, inbox_, timeout_);
        if (!name)
        {
            emit namesFailed(noAnswer());
            return;
        }
        emit nameRead(id, number, QString::fromStdString(printable(*name)));
        QMetaObject::invokeMethod(
            this, [this, job, bank, number] { readName(job, bank, number + 1); }, Qt::QueuedConnection);
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
        emit namesFailed({});
    }
}

void MidiWorker::readBank(const Connection &connection, std::size_t bank)
{
    try
    {
        const bool newConnection = connectPorts(connection);
        auto r = fetchBank(*driver_, *sender_, inbox_, bank, timeout_);
        if (!check(r))
            return;
        emit bankRead(std::make_shared<std::vector<Patch>>(std::move(r.bank)), joined(r.dump), newConnection);
    } catch (const std::exception &e)
    {
        disconnectPorts();
        emit failed(QString::fromStdString(e.what()));
    }
}

void MidiWorker::writeBank(const Connection &connection, std::size_t bank, const std::vector<Patch> &expected,
                           const std::vector<Patch> &voices)
{
    bool writing = false;
    try
    {
        connectPorts(connection);
        if (!expected.empty())
        {
            const auto now = fetchBank(*driver_, *sender_, inbox_, bank, timeout_);
            if (!check(now))
                return;
            const auto same = [](const Patch &a, const Patch &b) { return differences(a, b).empty(); };
            if (!std::equal(now.bank.begin(), now.bank.end(), expected.begin(), expected.end(), same))
            {
                emit failed(tr("Nothing was written, because the bank on the synth has changed since it was read. Save "
                               "this bank to a file if you want to keep your changes, then read the bank again."));
                return;
            }
        }
        writing = true;
        auto r = synth::writeBank(*driver_, *sender_, inbox_, bank, voices, timeout_);
        if (r.error.empty())
        {
            emit bankWritten(std::make_shared<std::vector<Patch>>(std::move(r.bank)), joined(r.dump));
            return;
        }
        emit bankInterrupted();
        if (r.error == "timed out")
            emit failed(tr("The bank was sent, but the synth did not answer afterwards. It may be partly replaced; "
                           "write it again."));
        else
            emit failed(tr("Writing the bank failed: %1").arg(QString::fromStdString(r.error)));
    } catch (const std::exception &e)
    {
        disconnectPorts();
        if (writing)
            emit bankInterrupted();
        emit failed(QString::fromStdString(e.what()));
    }
}

void MidiWorker::sendVoice(const Connection &connection, const Patch &patch)
{
    try
    {
        connectPorts(connection);
        queueVoice(patch);
        const auto received = fetchEditBuffer(*driver_, *sender_, inbox_, timeout_);
        if (!check(received))
            return;
        if (differences(patch, *received.patch).empty())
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
    enqueueEdit(*driver_, *sender_, patch, patch.device().parameters.at(static_cast<std::size_t>(index)));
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

// The synth is asked first which control changes it listens to.
void MidiWorker::sendController(int controller, int count, int value)
{
    if (!transport_)
        return;
    try
    {
        if (controllers_.empty())
            controllers_ = fetchControllers(*driver_, *sender_, inbox_, static_cast<std::size_t>(count), timeout_);
        if (controllers_.empty())
        {
            emit failed(noAnswer());
            return;
        }
        if (const int number = controllers_.at(static_cast<std::size_t>(controller)); number >= 0 && number < 120)
            transport_->send(Bytes{static_cast<std::uint8_t>(0xB0 | connection_.channel),
                                   static_cast<std::uint8_t>(number), static_cast<std::uint8_t>(value)});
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
    controllers_.clear();
    sender_.reset();
    transport_.reset();
    driver_.reset();
}
