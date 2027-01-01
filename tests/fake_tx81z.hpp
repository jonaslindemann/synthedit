// fake_tx81z.hpp - simulated TX81Z for tests.
#pragma once

#include "core/midi_session.hpp"
#include "devices/yamaha4op_driver.hpp"

namespace synth {

// Behaves as documented in the manual and in tx81z-programmer's comments: modes,
// stored voices, program change setting and table.
//
// Answers dump requests in small pieces with active sensing in between, and
// applies parameter changes.
struct FakeTx81z : MidiTransport {
    Yamaha4OpDriver driver;
    Patch patch;
    SysexInbox &inbox;
    std::function<void(Bytes)> onShortMessage; // notes and the like
    enum class Mode {
        Play,
        Performance,
        Edit,
        Utility
    } mode = Mode::Play;
    std::array<int, 128> table{};          // what each program change selects
    std::array<std::uint8_t, 27> system{}; // [3]: program changes off, common, individual
    bool tableLocked = false, ignoresProgramChanges = false;
    int answersLeft = 1000; // then it goes silent
    bool silent = false, corrupt = false, acedOnly = false;

    FakeTx81z(std::shared_ptr<const DeviceDescription> d, int channel, SysexInbox &i)
        : driver(d, channel), patch(d), inbox(i), device_(d), channel_(channel)
    {
        for (int n = 0; n < 128; ++n)
            table[static_cast<std::size_t>(n)] = n; // factory setting: I01-C32
        system[3] = 1;
    }

    void send(std::span<const std::uint8_t> m) override
    {
        if (m[0] != 0xF0 && onShortMessage)
            onShortMessage(Bytes(m.begin(), m.end()));
        if (silent)
            return;
        if (m[0] == (0xC0 | channel_))
        {
            if (!ignoresProgramChanges && system[3] != 0 && (mode == Mode::Play || mode == Mode::Performance))
            {
                patch = stored(table[m[1]]);
                mode = Mode::Play;
            }
            return;
        }
        const auto request = driver.requestEditBuffer().front();
        const bool edit = std::equal(m.begin(), m.end(), request.begin(), request.end());
        const auto tag = m.size() == 15 ? std::string(m.begin() + 4, m.begin() + 14) : "";
        if (edit || tag == "LM  8976S0" || tag == "LM  8976S1")
        {
            if (answersLeft-- <= 0)
                return;
            std::vector<Bytes> dump;
            if (edit)
                dump = driver.encodeEditBuffer(patch);
            else if (tag.back() == '0')
                dump = {settings(tag, {system.begin(), system.end()})};
            else
            {
                Bytes data;
                for (const int memory : table)
                {
                    data.push_back(static_cast<std::uint8_t>(memory >> 7));
                    data.push_back(static_cast<std::uint8_t>(memory & 0x7F));
                }
                dump = {settings(tag, data)};
            }
            if (corrupt)
                dump.back()[20] ^= 1;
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
            patch.setBlock("aced", m.subspan(16, 23)), mode = Mode::Play;
        else if (m.size() == 101) // VCED dump
            patch.setBlock("vced", m.subspan(6, 93)), mode = Mode::Play;
        else if (m.size() == 7 && (m[3] == 0x12 || (m[3] == 0x13 && m[4] < 64)))
        {
            const std::string block = m[3] == 0x12 ? "vced" : "aced";
            auto data = patch.block(block);
            data.at(m[4]) = m[5];
            patch.setBlock(block, data);
            mode = Mode::Edit;
        }
        else if (m.size() == 7 && m[3] == 0x13 && m[4] == 68 && m[5] == 0x7F) // PLAY button
            mode = mode == Mode::Play ? Mode::Performance : Mode::Play;
        else if (m.size() == 8 && m[3] == 0x10 && m[4] == 0x7B) // system setting
        {
            system.at(m[5]) = m[6];
            mode = Mode::Utility;
        }
        else if (m.size() == 9 && m[3] == 0x10 && m[4] == 0x7F) // program change table
        {
            if (!tableLocked)
                table.at(m[5]) = (m[6] << 7) | m[7];
            mode = Mode::Utility;
        }
    }

    // The voice at a memory number: I01 is 0, D32 is 159.
    Patch stored(int memory) const
    {
        Patch p(device_);
        p.setName(std::string(1, "IABCD"[memory / 32]) + std::to_string(memory % 32 + 1));
        p.set("op1.level", memory % 100);
        return p;
    }

private:
    std::shared_ptr<const DeviceDescription> device_;
    int channel_;

    Bytes settings(const std::string &tag, const Bytes &data) const
    {
        const auto size = tag.size() + data.size();
        Bytes m{0xF0,
                0x43,
                static_cast<std::uint8_t>(channel_),
                0x7E,
                static_cast<std::uint8_t>(size >> 7),
                static_cast<std::uint8_t>(size & 0x7F)};
        m.insert(m.end(), tag.begin(), tag.end());
        m.insert(m.end(), data.begin(), data.end());
        unsigned sum = 0;
        for (std::size_t i = 6; i < m.size(); ++i)
            sum += m[i];
        m.push_back(static_cast<std::uint8_t>((0u - sum) & 0x7F));
        m.push_back(0xF7);
        return m;
    }
};

} // namespace synth
