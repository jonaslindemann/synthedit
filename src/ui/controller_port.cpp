#include "controller_port.hpp"

#include <algorithm>

using namespace synth;

ControllerPort::ControllerPort(MidiBackend backend) : backend_(std::move(backend)), worker_(new Worker)
{
    worker_->moveToThread(&thread_);
    connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
    thread_.start();
}

ControllerPort::~ControllerPort()
{
    close();
    thread_.quit();
    thread_.wait();
}

void ControllerPort::open(const std::string &in, const std::string &out, std::vector<Bytes> first,
                          std::vector<Bytes> last)
{
    QMetaObject::invokeMethod(worker_, [this, in, out, first = std::move(first), last = std::move(last)] {
        try
        {
            worker_->transport.reset();
            worker_->queue.clear();
            // Input arrives on a thread of the MIDI library.
            worker_->transport = backend_.openRaw(in, out, [this](std::span<const std::uint8_t> bytes) {
                emit received(Bytes(bytes.begin(), bytes.end()));
            });
            worker_->last = last;
            for (const auto &m : first)
                worker_->transport->send(m);
        } catch (const std::exception &e)
        {
            worker_->transport.reset();
            emit failed(QString::fromStdString(e.what()));
        }
    });
}

void ControllerPort::send(int key, const Bytes &message)
{
    QMetaObject::invokeMethod(worker_, [this, key, message] {
        if (!worker_->transport)
            return;
        auto &queue = worker_->queue;
        const auto waiting = std::find_if(queue.begin(), queue.end(), [&](const auto &m) { return m.first == key; });
        if (key != kKeep && waiting != queue.end())
            waiting->second = message;
        else
            queue.emplace_back(key, message);
        if (!worker_->scheduled)
        {
            worker_->scheduled = true;
            QMetaObject::invokeMethod(worker_, [this] { pump(); }, Qt::QueuedConnection);
        }
    });
}

// Sends one message, then lets new ones replace those that wait.
void ControllerPort::pump()
{
    worker_->scheduled = false;
    if (!worker_->transport || worker_->queue.empty())
        return;
    const auto message = std::move(worker_->queue.front().second);
    worker_->queue.pop_front();
    try
    {
        worker_->transport->send(message);
    } catch (const std::exception &e)
    {
        worker_->transport.reset();
        worker_->queue.clear();
        emit failed(QString::fromStdString(e.what()));
        return;
    }
    if (!worker_->queue.empty())
    {
        worker_->scheduled = true;
        QMetaObject::invokeMethod(worker_, [this] { pump(); }, Qt::QueuedConnection);
    }
}

void ControllerPort::close()
{
    QMetaObject::invokeMethod(
        worker_,
        [this] {
            worker_->queue.clear();
            try
            {
                if (worker_->transport)
                    for (const auto &m : worker_->last)
                        worker_->transport->send(m);
            } catch (const std::exception &)
            {
                // It was unplugged; there is nothing left to tell it.
            }
            worker_->transport.reset();
        },
        Qt::BlockingQueuedConnection);
}
