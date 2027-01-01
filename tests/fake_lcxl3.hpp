// fake_lcxl3.hpp - a simulated Launch Control XL 3 in its DAW mode.
#pragma once

#include <map>
#include <mutex>

#include "controllers/launch_control_xl3.hpp"

// Outlives its connections; used from several threads.
class FakeLcxl3 {
public:
    using Receive = std::function<void(std::span<const std::uint8_t>)>;

    std::unique_ptr<synth::MidiTransport> connect(Receive receive)
    {
        const std::lock_guard lock(mutex_);
        receive_ = std::move(receive);
        return std::make_unique<Transport>(*this);
    }
    void unplug()
    {
        const std::lock_guard lock(mutex_);
        unplugged_ = true;
    }
    bool dawMode()
    {
        const std::lock_guard lock(mutex_);
        return daw_;
    }
    int relativeRows()
    {
        const std::lock_guard lock(mutex_);
        return static_cast<int>(std::count(relative_.begin(), relative_.end(), true));
    }
    synth::lcxl3::Color light(int control)
    {
        const std::lock_guard lock(mutex_);
        return lights_[control];
    }
    // The lines of a display, with | between them.
    std::string display(int target)
    {
        const std::lock_guard lock(mutex_);
        const auto &t = texts_[target];
        return t[0] + "|" + t[1] + "|" + t[2];
    }

    // What the user does.
    void turn(int knob, int steps)
    {
        emitMessage({0xBF, static_cast<std::uint8_t>(77 + knob), static_cast<std::uint8_t>(64 + steps)});
    }
    void slide(int fader, int position)
    {
        emitMessage({0xBF, static_cast<std::uint8_t>(5 + fader), static_cast<std::uint8_t>(position)});
    }
    void press(int button)
    {
        emitMessage({0xB0, static_cast<std::uint8_t>(37 + button), 127});
        emitMessage({0xB0, static_cast<std::uint8_t>(37 + button), 0});
    }
    void chooseMode(int mode)
    {
        {
            const std::lock_guard lock(mutex_);
            forget();
        }
        emitMessage({0xB6, 0x1E, static_cast<std::uint8_t>(mode)});
    }

private:
    struct Transport : synth::MidiTransport {
        FakeLcxl3 &device;
        explicit Transport(FakeLcxl3 &d) : device(d)
        {}
        ~Transport() override
        {
            const std::lock_guard lock(device.mutex_);
            device.receive_ = {};
        }
        void send(std::span<const std::uint8_t> m) override
        {
            device.take({m.begin(), m.end()});
        }
    };
    std::mutex mutex_;
    Receive receive_;
    bool daw_ = false, unplugged_ = false;
    std::array<bool, 3> relative_{};
    std::map<int, synth::lcxl3::Color> lights_;
    std::map<int, std::array<std::string, 3>> texts_;

    void forget()
    {
        relative_ = {};
        lights_.clear();
        texts_.clear();
    }
    void emitMessage(const synth::Bytes &m)
    {
        Receive receive;
        {
            const std::lock_guard lock(mutex_);
            receive = receive_;
        }
        if (receive)
            receive(m);
    }
    void take(const synth::Bytes &m)
    {
        bool report = false;
        {
            const std::lock_guard lock(mutex_);
            if (unplugged_)
                throw std::runtime_error("sending MIDI failed");
            const std::size_t n = m.size();
            if (m == synth::Bytes{0x9F, 0x0C, 0x7F} || m == synth::Bytes{0x9F, 0x0C, 0x00})
            {
                daw_ = m[2] != 0;
                if (!daw_)
                    forget();
            }
            else if (!daw_)
                return;
            else if (n == 3 && m[0] == 0xB6 && m[1] == 0x1E)
                report = true;
            else if (n == 3 && m[0] == 0xB6)
                relative_.at(m[1] == 0x45 ? 0 : m[1] - 0x47u) = m[2] != 0;
            else if (n == 13 && m[6] == 0x01)
                lights_[m[8]] = {m[9], m[10], m[11]};
            else if (n > 9 && m[6] == 0x06)
                texts_[m[7]].at(m[8]) = std::string(m.begin() + 9, m.end() - 1);
            else if (n == 10 && m[6] == 0x06)
                texts_[m[7]].at(m[8]).clear();
        }
        if (report)
            chooseMode(m[2]);
    }
};
