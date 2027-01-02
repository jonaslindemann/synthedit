// fake_proteus2000.hpp - simulated Proteus 2000 for tests.
#pragma once

#include "core/midi_session.hpp"
#include "devices/proteus2000_driver.hpp"

namespace synth {

// Behaves as seen on a real one (see CLAUDE.md): after a whole preset has arrived, edits are
// stored but not heard until the edit buffer is selected again.
struct FakeProteus2000 : MidiTransport {
    static constexpr int kRom = 4;

    Patch patch; // the edit buffer
    Patch heard;
    SysexInbox &inbox;
    std::map<std::pair<int, int>, Patch> stored; // by ROM and number
    int presetSelect = 0, layerSelect = 0;       // where edits go; as unhelpful as possible at first
    int editsOfStoredPresets = 0;
    int instruments = 1174;
    std::map<int, int> turned; // control changes
    bool loadsLate = false;    // settings of a new effect algorithm arrive after the edits with it
    bool silent = false, corrupt = false, losesPacket = false, ignoresSelection = false;

    FakeProteus2000(std::shared_ptr<const DeviceDescription> d, int deviceId, int channel, SysexInbox &i)
        : patch(d), heard(d), inbox(i), device_(d), driver_(d, 0), id_(deviceId), channel_(channel)
    {
        for (const auto &[rom, number] : {std::pair{0, 0}, {0, 200}, {kRom, 0}, {kRom, 1023}})
        {
            Patch p(d);
            p.setName((rom ? "rom:" : "usr:") + std::to_string(number));
            for (const auto &def : d->parameters)
                if (!def.accepts(p.get(def)))
                    p.set(def, def.valueOfLabel(0));
            p.set("layer1.instrumentRom", kRom);
            stored.emplace(std::pair{rom, number}, p);
        }
        patch = heard = stored.at({0, 0});
    }

    void send(std::span<const std::uint8_t> m) override
    {
        if (silent)
            return;
        if (late_ && Clock::now() >= lateAt_)
            loadSettings(std::exchange(late_, 0));
        if (m.size() == 3 && m[0] == (0xB0 | channel_))
            turned[m[1]] = m[2];
        if (m[0] != 0xF0 || m[1] != 0x18 || m[3] != id_)
            return;
        switch (m[5])
        {
        case 0x01:
            require(m.size() == 8u + 2 * m[6] && m[6] % 2 == 0);
            for (std::size_t at = 7; at + 4 < m.size(); at += 4)
                edit(p2k::word(m, at), p2k::signedWord(m, at + 2));
            rom_ = 0; // only for the preset in the same message
            break;
        case 0x02:
            if (p2k::word(m, 7) == p2k::kChannelPreset)
                answer(p2k::message(id_, {0x01, 0x02}, {p2k::kChannelPreset, presets_[channelSelect_]}));
            // The real one has 21-28, 78, 79, 91 and 93 here.
            for (int i = 0; i < m[6]; ++i)
                if (const int id = p2k::word(m, 7 + 2 * static_cast<std::size_t>(i)); id >= 391 && id <= 409)
                    answer(p2k::message(id_, {0x01, 0x02}, {id, id - 360}));
            break;
        case 0x0A:
            answer(p2k::message(id_, {0x09, 0x02, 0, 4, 1, 6}, {kRom, 1024, instruments})); // 512 user presets
            break;
        case 0x0C:
            if (const int n = p2k::word(m, 7); m[6] == 2 && p2k::word(m, 9) == kRom && n < instruments)
            {
                auto name = n ? "ins:" + std::to_string(n) : std::string("   :None");
                name.resize(16, ' ');
                Bytes reply{0xF0, 0x18, 0x0F, static_cast<std::uint8_t>(id_), 0x55, 0x0B};
                reply.insert(reply.end(), m.begin() + 6, m.begin() + 11);
                reply.insert(reply.end(), name.begin(), name.end());
                reply.push_back(0xF7);
                answer(reply);
            }
            else if (const auto it = stored.find({p2k::word(m, 9), p2k::word(m, 7)}); it != stored.end() && m[6] == 1)
            {
                Bytes reply{0xF0, 0x18, 0x0F, static_cast<std::uint8_t>(id_), 0x55, 0x0B};
                reply.insert(reply.end(), m.begin() + 6, m.begin() + 11);
                const auto &data = it->second.block("preset");
                reply.insert(reply.end(), data.begin(), data.begin() + 16);
                reply.push_back(0xF7);
                answer(reply);
            }
            else
                answer(p2k::message(id_, {0x70}, {0x0C, m[6]}));
            break;
        case 0x10:
            if (auto r = receiver_->feed(m); r.patch)
            {
                require(number_ == p2k::kEditBuffer);
                patch = heard = *r.patch;
                editsHeard_ = false;
            }
            else if (m[6] == 0x03)
                number_ = p2k::word(m, 7);
            break;
        case 0x11:
            dump(p2k::word(m, 7), p2k::word(m, 9));
            break;
        default:
            break;
        }
    }

private:
    std::shared_ptr<const DeviceDescription> device_;
    Proteus2000Driver driver_;
    std::unique_ptr<DumpReceiver> receiver_ = driver_.makeReceiver();
    int id_, channel_;
    int rom_ = 0, number_ = 0, channelSelect_ = 0;
    std::array<int, 16> presets_{};
    bool editsHeard_ = true;
    int late_ = 0;
    Clock::time_point lateAt_{};

    static void require(bool ok)
    {
        if (!ok)
            throw std::logic_error("the simulated synth got a message it does not understand");
    }

    // In small pieces with active sensing in between.
    void answer(const Bytes &m)
    {
        for (std::size_t i = 0; i < m.size(); i += 20)
        {
            inbox.push(std::span(m).subspan(i, std::min<std::size_t>(20, m.size() - i)));
            inbox.push(Bytes{0xFE});
        }
    }

    void edit(int number, int value)
    {
        if (number == p2k::kChannelSelect)
        {
            channelSelect_ = value;
            return;
        }
        if (number == p2k::kChannelRom)
        {
            rom_ = value;
            return;
        }
        if (number == p2k::kChannelPreset)
        {
            if (ignoresSelection)
                return;
            presets_[channelSelect_] = value;
            if (const auto it = stored.find({rom_, value}); it != stored.end() && channelSelect_ == channel_)
                patch = heard = it->second;
            return;
        }
        if (number == p2k::kPresetSelect)
        {
            presetSelect = value;
            editsHeard_ = editsHeard_ || value == -1;
            return;
        }
        if (number == p2k::kLayerSelect)
        {
            layerSelect = value;
            return;
        }
        if (presetSelect != -1)
        {
            ++editsOfStoredPresets;
            return;
        }
        // A new algorithm comes with its own settings.
        if (number == 1153 || number == 1160)
        {
            loadSettings(number);
            if (loadsLate)
            {
                late_ = number;
                lateAt_ = Clock::now() + Millis(50);
            }
        }
        if (const auto *p = find(number))
        {
            patch.set(*p, value);
            adjust(number);
            if (editsHeard_)
                heard = patch;
        }
    }

    void loadSettings(int algorithm)
    {
        for (const int setting : {1, 2})
            for (auto *p : {&patch, &heard})
                p->set(*find(algorithm + setting), algorithm == 1153 ? 64 : 9);
    }

    const ParameterDef *find(int number) const
    {
        for (const auto &p : device_->parameters)
            if (p.number == number &&
                (number < 1409 || p.id.starts_with("layer" + std::to_string(layerSelect + 1) + ".")))
                return &p;
        return nullptr;
    }

    // What the real one does by itself.
    void adjust(int number)
    {
        const auto get = [&](int n) { return patch.get(*find(n)); };
        const auto limit = [&](int low, int high, int lowFade = 0, int highFade = 0) {
            if (number != low && number != high && number != lowFade && number != highFade)
                return;
            if (get(low) > get(high))
                patch.set(*find(number == low ? high : low), get(number == low ? low : high));
            for (const int fade : {lowFade, highFade})
                if (fade && get(fade) > get(high) - get(low))
                    patch.set(*find(fade), get(high) - get(low));
        };
        for (const int first : {1413, 1417, 1421})
            limit(first, first + 2, first + 1, first + 3);
        for (const int first : {1039, 1286, 1288, 1295, 1297})
            limit(first, first + 1);
        if (const int b = get(1160); (number == 1160 || number == 1163) && (b < 18 || b > 26))
            patch.set(*find(1163), 0);
    }

    void dump(int number, int rom)
    {
        const Patch *p = number == p2k::kEditBuffer ? &patch : nullptr;
        if (const auto it = stored.find({rom, number}); it != stored.end())
            p = &it->second;
        if (!p)
        {
            answer(p2k::message(id_, {0x70}, {0x11, 0x04}));
            return;
        }
        auto messages = driver_.encodeEditBuffer(*p);
        if (corrupt)
            messages[1][10] ^= 1; // in the name; the checksum of an empty part is 7F, "ignore"
        if (losesPacket)
            messages.erase(messages.begin() + 4);
        for (const auto &m : messages)
            answer(m);
    }
};

} // namespace synth
