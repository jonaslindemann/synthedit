// proteus2000_driver.hpp - E-mu Proteus 2000: the edit buffer, and selecting stored presets.
// Never writes to stored presets.
#pragma once

#include "proteus2000_protocol.hpp"

namespace synth {

class Proteus2000Driver final : public SynthDriver {
public:
    // channel: 0-15, the MIDI channel whose preset is edited; only for selecting presets
    Proteus2000Driver(std::shared_ptr<const DeviceDescription> d, int deviceId, int channel = 0)
        : device_(std::move(d)), deviceId_(deviceId & 0x7F), channel_(channel & 0x0F)
    {}

    const DeviceDescription &description() const override
    {
        return *device_;
    }

    std::vector<Bytes> requestEditBuffer() const override
    {
        return {p2k::presetRequest(deviceId_, p2k::kEditBuffer, p2k::kUserRom)};
    }

    std::vector<Bytes> encodeEditBuffer(const Patch &p) const override
    {
        p2k::PresetDump dump;
        dump.counts = kCounts;
        dump.data = p.block(kBlock);
        return p2k::encodeForEditBuffer(deviceId_, dump);
    }

    Bytes encodeParameterChange(const Patch &p, const ParameterDef &d) const override
    {
        const int layer = d.offset < kLayers ? -1 : static_cast<int>((d.offset - kLayers) / kLayerSize);
        // With a new algorithm, the synth loads other values for some settings of the effect. Send
        // those of the patch along, so that both stay the same.
        const auto value = [&](int number) { return p2k::signedWord(p.block(kBlock), offsetOf(number, d)); };
        if (d.number == kEffectA)
            return p2k::editBufferEdit(deviceId_, layer,
                                       {kEffectA, value(kEffectA), 1154, value(1154), 1155, value(1155)});
        if (d.number == kEffectB)
            return p2k::editBufferEdit(
                deviceId_, layer, {kEffectB, value(kEffectB), 1161, value(1161), 1162, value(1162), 1163, value(1163)});
        // Limits and fades influence each other in the synth (see edited), so always send them
        // together. Then the order of the edits does not matter.
        if (const auto *limits = limitsWith(d.number))
        {
            std::vector<int> edits;
            for (const int number : {limits->low, limits->high, limits->lowFade, limits->highFade})
                if (number)
                    edits.insert(edits.end(), {number, value(number)});
            return p2k::editBufferEdit(deviceId_, layer, edits);
        }
        return p2k::editBufferEdit(deviceId_, layer, {d.number, p.get(d)});
    }

    // The synth loads the settings of a new algorithm a little later, often after it has taken
    // those of the patch. At 60 ms they always stayed.
    FollowUp followUp(const Patch &p, const ParameterDef &d) const override
    {
        std::vector<int> edits;
        const int settings = d.number == kEffectA ? 2 : d.number == kEffectB ? 3 : 0;
        for (int number = d.number + 1; number <= d.number + settings; ++number)
            edits.insert(edits.end(), {number, p2k::signedWord(p.block(kBlock), offsetOf(number, d))});
        if (edits.empty())
            return {};
        return {p2k::editBufferEdit(deviceId_, -1, edits), Millis(120)};
    }

    std::string editKey(const ParameterDef &d) const override
    {
        // Settings of the effect that are changed later must be sent after the algorithm.
        if (d.number == kEffectA || d.number == kEffectB)
            return "";
        if (const auto *limits = limitsWith(d.number))
            return "limits at " + std::to_string(offsetOf(limits->low, d));
        return d.id;
    }

    Patch edited(Patch p, const ParameterDef &d, int value) const override
    {
        p.restore(d, value);
        auto data = p.block(kBlock);
        const auto get = [&](int number) { return p2k::signedWord(data, offsetOf(number, d)); };
        const auto set = [&](int number, int v) {
            data[offsetOf(number, d)] = static_cast<std::uint8_t>(v & 0x7F);
            data[offsetOf(number, d) + 1] = static_cast<std::uint8_t>(v >> 7 & 0x7F);
        };
        if (const auto *limits = limitsWith(d.number))
        {
            // One limit pushes the other along; the fades must fit in between.
            if (d.number == limits->low)
                set(limits->high, std::max(get(limits->high), get(limits->low)));
            else
                set(limits->low, std::min(get(limits->high), get(limits->low)));
            for (const int fade : {limits->lowFade, limits->highFade})
                if (fade)
                    set(fade, std::min(get(fade), get(limits->high) - get(limits->low)));
        }
        if (d.number >= kEffectB && d.number <= kDelayB)
        {
            // Only some algorithms have a delay time; with the others it is always 0. When the
            // effect gets one, start with the synth's default: 0 would be no delay.
            const int i = get(kEffectB) - kFirstDelay;
            if (i < 0 || i >= static_cast<int>(kDelays.size()))
                set(kDelayB, 0);
            else if (d.number == kEffectB && get(kDelayB) == 0)
                set(kDelayB, kDelays[static_cast<std::size_t>(i)]);
        }
        p.setBlock(kBlock, data);
        return p;
    }

    std::unique_ptr<DumpReceiver> makeReceiver() const override
    {
        return std::make_unique<Receiver>(device_);
    }

    // Presets can only be read one by one.
    std::vector<Bytes> requestBank(std::size_t) const override
    {
        return {};
    }

    std::unique_ptr<DumpReceiver> makeBankReceiver() const override
    {
        struct None final : DumpReceiver {
            Result feed(std::span<const std::uint8_t>) override
            {
                return {};
            }
        };
        return std::make_unique<None>();
    }

    std::vector<Bytes> encodeBank(std::size_t, const std::vector<Patch> &) const override
    {
        throw std::invalid_argument("banks of this synth cannot be written");
    }

    std::string bankWriteHint() const override
    {
        return "";
    }

    std::unique_ptr<VoiceSelector> selectVoice(const Patch &, std::size_t bank, int number) const override
    {
        const auto &b = device_->banks.at(bank);
        if (number < 0 || number >= b.size)
            throw std::out_of_range("voice number");
        return std::make_unique<Selector>(deviceId_, channel_, b.rom, b.first + number);
    }

    // The description with the banks that a synth has: its user presets and sound ROMs.
    static DeviceDescription withBanks(DeviceDescription d, const p2k::Configuration &c)
    {
        d.banks.clear();
        const auto add = [&](const std::string &id, const std::string &name, int rom, int count) {
            for (int first = 0; first < count; first += 128)
            {
                const auto n = std::to_string(first / 128);
                d.banks.push_back({id + n, name + " " + n, std::min(128, count - first), {}, rom, first});
            }
        };
        add("U", "User", p2k::kUserRom, c.userPresets);
        for (const auto &rom : c.roms)
        {
            const auto id = "ROM " + std::to_string(rom.id);
            add(id + ":", id + ", bank", rom.id, rom.presets);
        }
        return d;
    }

private:
    static constexpr int kEffectA = 1153, kEffectB = 1160;                     // their algorithms
    static constexpr int kDelayB = 1163, kFirstDelay = 18;                     // the first algorithm with a delay time
    static constexpr std::array kDelays{50, 60, 80, 80, 40, 24, 50, 100, 100}; // defaults, from there on

    // Parameter numbers; 0: does not exist.
    struct Limits {
        int low, high, lowFade = 0, highFade = 0;
    };
    static constexpr std::array<Limits, 8> kLimits{{{1413, 1415, 1414, 1416}, // layer: keys
                                                    {1417, 1419, 1418, 1420}, // velocity
                                                    {1421, 1423, 1422, 1424}, // realtime crossfade
                                                    {1039, 1040},             // arpeggiator: keys
                                                    {1286, 1287},             // link 1: keys
                                                    {1288, 1289},             // velocity
                                                    {1295, 1296},             // link 2
                                                    {1297, 1298}}};

    static const Limits *limitsWith(int number)
    {
        for (const auto &l : kLimits)
            if (number && (number == l.low || number == l.high || number == l.lowFade || number == l.highFade))
                return &l;
        return nullptr;
    }

    // Where a parameter is that belongs to the same limits or effect as d: they are in the order
    // of their numbers.
    static std::size_t offsetOf(int number, const ParameterDef &d)
    {
        return d.offset + 2 * static_cast<std::size_t>(number - d.number);
    }

    static constexpr const char *kBlock = "preset";
    static constexpr std::array<int, p2k::PresetDump::kSections> kCounts{52, 19, 16, 20, 4, 31, 3, 10, 42, 72};
    static constexpr std::size_t kLayers = 230, kLayerSize = 316; // where the layers start, bytes of each

    std::shared_ptr<const DeviceDescription> device_;
    int deviceId_, channel_;

    // Takes dumps from any device id: only the one that was asked answers, and files may come
    // from another synth.
    class Receiver final : public DumpReceiver {
    public:
        explicit Receiver(std::shared_ptr<const DeviceDescription> d) : device_(std::move(d))
        {}

        Result feed(std::span<const std::uint8_t> m) override
        {
            Result r;
            if (p2k::isCommand(m, 0x70, 11) && p2k::word(m, 6) == 0x11)
            {
                r.consumed = true;
                r.error = "the synth has no such preset";
                return r;
            }
            try
            {
                const auto step = preset_.feed(m);
                r.consumed = step != p2k::PresetReceiver::Step::Ignored;
                if (step != p2k::PresetReceiver::Step::Done)
                    return r;
            } catch (const std::runtime_error &e)
            {
                r.consumed = true;
                r.error = e.what();
                return r;
            }
            const auto &dump = preset_.dump();
            if (dump.counts != kCounts || dump.data.size() != dump.expectedSize())
            {
                r.error = "the preset comes from another model of the Proteus family";
                return r;
            }
            r.patch.emplace(device_);
            r.patch->setBlock(kBlock, dump.data);
            return r;
        }

    private:
        std::shared_ptr<const DeviceDescription> device_;
        p2k::PresetReceiver preset_;
    };

    // Selects with bank select and program change, like a keyboard would. First asks for the
    // preset's name, to know afterwards whether it worked.
    class Selector final : public VoiceSelector {
    public:
        Selector(int deviceId, int channel, int rom, int number)
            : deviceId_(deviceId), channel_(channel), rom_(rom), number_(number)
        {}

        std::vector<Message> start() override
        {
            return {{p2k::nameRequest(deviceId_, p2k::ObjectType::Preset, number_, rom_)},
                    {Bytes{0xF0, 0x7D, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xF7}}}; // see fetchDump
        }

        Step feed(std::span<const std::uint8_t> m) override
        {
            Step s;
            if (p2k::isCommand(m, 0x70, 11) && p2k::word(m, 6) == 0x0C)
            {
                s.consumed = true;
                s.error = "the synth has no such preset";
                return s;
            }
            const auto name = p2k::parseName(m);
            if (!name || name->type != static_cast<int>(p2k::ObjectType::Preset) || name->number != number_ ||
                name->romId != rom_)
                return s;
            name_ = trimmed(name->name);
            const auto status = [&](int kind) { return static_cast<std::uint8_t>(kind | channel_); };
            const auto data = [](int value) { return static_cast<std::uint8_t>(value & 0x7F); };
            s.consumed = s.done = true;
            s.send = {{Bytes{status(0xB0), 0, data(rom_)}},
                      {Bytes{status(0xB0), 32, data(number_ / 128)}},
                      {Bytes{status(0xC0), data(number_ % 128)}, Millis(200)}}; // a guess
            return s;
        }

        std::vector<Message> cancel() override
        {
            return {};
        }

        std::string cancelHint() const override
        {
            return "Check that the synth receives program changes on channel " + std::to_string(channel_ + 1) +
                   ", and that this is the channel selected on its display";
        }

        bool succeeded(const Patch &p) const override
        {
            return p.name() == name_;
        }

    private:
        int deviceId_, channel_, rom_, number_;
        std::string name_;

        static std::string trimmed(std::string s)
        {
            s.erase(s.find_last_not_of(std::string(" \0", 2)) + 1);
            return s;
        }
    };
};

} // namespace synth
