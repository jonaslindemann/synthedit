// fake_tx81z.hpp - simulated TX81Z for tests.
#pragma once

#include "midi_session.hpp"
#include "yamaha4op_driver.hpp"

namespace synth {

// Answers dump requests in small pieces with active sensing in between, and
// applies parameter changes.
struct FakeTx81z : MidiTransport {
    Yamaha4OpDriver driver;
    Patch patch;
    SysexInbox &inbox;
    std::function<void(Bytes)> onShortMessage; // notes and the like
    bool silent = false, corrupt = false, acedOnly = false;

    FakeTx81z(std::shared_ptr<const DeviceDescription> d, int channel, SysexInbox &i)
        : driver(d, channel), patch(d), inbox(i)
    {}

    void send(std::span<const std::uint8_t> m) override
    {
        if (m[0] != 0xF0 && onShortMessage)
            onShortMessage(Bytes(m.begin(), m.end()));
        if (silent)
            return;
        const auto request = driver.requestEditBuffer().front();
        if (std::equal(m.begin(), m.end(), request.begin(), request.end()))
        {
            auto dump = driver.encodeEditBuffer(patch);
            if (corrupt)
                dump[1][20] ^= 1;
            if (acedOnly)
                dump.pop_back();
            for (const auto &message : dump)
                for (std::size_t i = 0; i < message.size(); i += 16)
                {
                    inbox.push(std::span(message).subspan(i, std::min<std::size_t>(16, message.size() - i)));
                    inbox.push(Bytes{0xFE});
                }
        }
        else if (m.size() == 41) // ACED dump
            patch.setBlock("aced", m.subspan(16, 23));
        else if (m.size() == 101) // VCED dump
            patch.setBlock("vced", m.subspan(6, 93));
        else if (m.size() == 7 && (m[3] == 0x12 || m[3] == 0x13))
        {
            const std::string block = m[3] == 0x12 ? "vced" : "aced";
            auto data = patch.block(block);
            data.at(m[4]) = m[5];
            patch.setBlock(block, data);
        }
    }
};

} // namespace synth
