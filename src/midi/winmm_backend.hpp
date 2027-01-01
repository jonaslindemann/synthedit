// winmm_backend.hpp - Windows MIDI ports through libremidi's WinMM backend.
#pragma once

#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// after windows.h
#include <mmsystem.h>

#include <libremidi/configurations.hpp>
#include <libremidi/libremidi.hpp>

#include "core/midi_ports.hpp"

namespace synth {

// Output without libremidi, which cannot send a SysEx message in pieces.
//
// Long messages must be sent in pieces, slower than MIDI speed: behind a WIDI adapter, a burst
// of about 500 bytes or more is lost and the synth then does not answer for 10 s.
class WinMidiOutput {
public:
    WinMidiOutput() = default;
    WinMidiOutput(const WinMidiOutput &) = delete;
    WinMidiOutput &operator=(const WinMidiOutput &) = delete;
    ~WinMidiOutput()
    {
        if (handle_)
            midiOutClose(handle_);
    }

    bool open(UINT device)
    {
        return midiOutOpen(&handle_, device, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR;
    }

    // Blocks until the message has been handed over.
    bool send(std::span<const std::uint8_t> message)
    {
        if (message.empty())
            return false;
        if (message[0] != 0xF0)
        {
            DWORD packet = 0;
            if (message.size() > 3)
                return false;
            std::copy(message.begin(), message.end(), reinterpret_cast<std::uint8_t *>(&packet));
            return midiOutShortMsg(handle_, packet) == MMSYSERR_NOERROR;
        }
        if (message.size() <= kBurst)
            return sendPiece(message);
        const auto start = Clock::now();
        for (std::size_t sent = 0; sent < message.size();)
        {
            const auto n = std::min(kPiece, message.size() - sent);
            if (!sendPiece(message.subspan(sent, n)))
                return false;
            sent += n;
            std::this_thread::sleep_until(start + kPerByte * sent);
        }
        return true;
    }

private:
    static constexpr std::size_t kBurst = 128; // voices (101 bytes) are fine in one go
    static constexpr std::size_t kPiece = 48;  // a multiple of 3, as USB MIDI packs SysEx in threes
    // A MIDI cable takes 320, but at 400 a bank broke off after 3518 bytes.
    static constexpr std::chrono::microseconds kPerByte{1000};

    HMIDIOUT handle_ = nullptr;

    bool sendPiece(std::span<const std::uint8_t> piece)
    {
        Bytes data(piece.begin(), piece.end());
        MIDIHDR header{};
        header.lpData = reinterpret_cast<LPSTR>(data.data());
        header.dwBufferLength = header.dwBytesRecorded = static_cast<DWORD>(data.size());
        if (midiOutPrepareHeader(handle_, &header, sizeof header) != MMSYSERR_NOERROR)
            return false;
        const bool ok = midiOutLongMsg(handle_, &header, sizeof header) == MMSYSERR_NOERROR;
        while (midiOutUnprepareHeader(handle_, &header, sizeof header) == MIDIERR_STILLPLAYING)
            Sleep(1);
        return ok;
    }
};

// Input arrives on WinMM's thread.
class WinMidiTransport final : public MidiTransport {
public:
    using Receive = std::function<void(std::span<const std::uint8_t>)>;

    WinMidiTransport(const std::string &in, const std::string &out, SysexInbox &inbox)
        : WinMidiTransport(in, out, [&inbox](std::span<const std::uint8_t> bytes) { inbox.push(bytes); })
    {}

    WinMidiTransport(const std::string &in, const std::string &out, Receive receive)
        : in_(inputConfig(std::move(receive)), libremidi::winmm_input_configuration{})
    {
        const auto observer = makeObserver();
        open(observer.get_input_ports(), in, "input",
             [this](const auto &port) { return in_.open_port(port) == stdx::error{}; });
        open(observer.get_output_ports(), out, "output",
             [this](const auto &port) { return out_.open(static_cast<UINT>(port.port)); });
    }

    void send(std::span<const std::uint8_t> message) override
    {
        if (!out_.send(message))
            throw std::runtime_error("sending MIDI failed");
    }

    static PortNames list()
    {
        const auto observer = makeObserver();
        PortNames names;
        for (const auto &p : observer.get_input_ports())
            names.inputs.push_back(p.display_name);
        for (const auto &p : observer.get_output_ports())
            names.outputs.push_back(p.display_name);
        return names;
    }

private:
    libremidi::midi_in in_;
    WinMidiOutput out_;

    static libremidi::observer makeObserver()
    {
        return libremidi::observer(libremidi::observer_configuration{}, libremidi::winmm_observer_configuration{});
    }

    static void open(const auto &available, const std::string &name, const std::string &kind, auto openPort)
    {
        for (const auto &p : available)
            if (p.display_name == name)
            {
                if (!openPort(p))
                    throw std::runtime_error("cannot open " + kind + " port " + name + " (in use by another program?)");
                return;
            }
        throw std::runtime_error("MIDI " + kind + " port not found: " + name);
    }

    // Raw data, because libremidi's own reassembly keeps real-time bytes that
    // arrive between two parts of a split SysEx message.
    static libremidi::input_configuration inputConfig(Receive receive)
    {
        libremidi::input_configuration c;
        c.on_raw_data = [receive = std::move(receive)](std::span<const std::uint8_t> bytes, libremidi::timestamp) {
            receive(bytes);
        };
        c.ignore_sysex = false;
        return c;
    }
};

inline MidiBackend winmmBackend()
{
    return {&WinMidiTransport::list,
            [](const std::string &in, const std::string &out, SysexInbox &inbox) {
                return std::make_unique<WinMidiTransport>(in, out, inbox);
            },
            [](const std::string &in, const std::string &out, WinMidiTransport::Receive receive) {
                return std::make_unique<WinMidiTransport>(in, out, std::move(receive));
            }};
}

} // namespace synth
