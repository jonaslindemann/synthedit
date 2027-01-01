// winmm_backend.hpp - Windows MIDI ports through libremidi's WinMM backend.
#pragma once

#include <libremidi/configurations.hpp>
#include <libremidi/libremidi.hpp>

#include "core/midi_ports.hpp"

namespace synth {

// Input bytes go to the inbox on WinMM's thread.
class WinMidiTransport final : public MidiTransport {
public:
    WinMidiTransport(const std::string &in, const std::string &out, SysexInbox &inbox)
        : in_(inputConfig(inbox), libremidi::winmm_input_configuration{}),
          out_(libremidi::output_configuration{}, libremidi::winmm_output_configuration{})
    {
        const auto observer = makeObserver();
        open(in_, observer.get_input_ports(), in, "input");
        open(out_, observer.get_output_ports(), out, "output");
    }

    void send(std::span<const std::uint8_t> message) override
    {
        if (out_.send_message(message) != stdx::error{})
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
    libremidi::midi_out out_;

    static libremidi::observer makeObserver()
    {
        return libremidi::observer(libremidi::observer_configuration{}, libremidi::winmm_observer_configuration{});
    }

    static void open(auto &port, const auto &available, const std::string &name, const std::string &kind)
    {
        for (const auto &p : available)
            if (p.display_name == name)
            {
                if (port.open_port(p) != stdx::error{})
                    throw std::runtime_error("cannot open " + kind + " port " + name + " (in use by another program?)");
                return;
            }
        throw std::runtime_error("MIDI " + kind + " port not found: " + name);
    }

    // Raw data, because libremidi's own reassembly keeps real-time bytes that
    // arrive between two parts of a split SysEx message.
    static libremidi::input_configuration inputConfig(SysexInbox &inbox)
    {
        libremidi::input_configuration c;
        c.on_raw_data = [&inbox](std::span<const std::uint8_t> bytes, libremidi::timestamp) { inbox.push(bytes); };
        c.ignore_sysex = false;
        return c;
    }
};

inline MidiBackend winmmBackend()
{
    return {&WinMidiTransport::list, [](const std::string &in, const std::string &out, SysexInbox &inbox) {
                return std::make_unique<WinMidiTransport>(in, out, inbox);
            }};
}

} // namespace synth
