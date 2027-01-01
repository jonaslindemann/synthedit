// midi_ports.hpp - how programs list and open MIDI ports, without naming a
// MIDI library. winmm_backend.hpp implements it; tests use a simulated synth.
#pragma once

#include "midi_session.hpp"

namespace synth {

struct PortNames {
    std::vector<std::string> inputs, outputs; // names are unique within a list
};

struct MidiBackend {
    std::function<PortNames()> list;
    // Opens both ports of one synth; input goes to the inbox. Throws on failure.
    std::function<std::unique_ptr<MidiTransport>(const std::string &in, const std::string &out, SysexInbox &)> open;
    // The same with every message as it arrives, on a thread of the MIDI library. For
    // controllers; may be missing.
    std::function<std::unique_ptr<MidiTransport>(const std::string &in, const std::string &out,
                                                 std::function<void(std::span<const std::uint8_t>)> receive)>
        openRaw;
};

} // namespace synth
