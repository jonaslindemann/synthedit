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

    std::unique_ptr<VoiceSelector> selectVoice(const Patch &, const BankDef &bank, int number) const override
    {
        if (number < 0 || number >= bank.size)
            throw std::out_of_range("voice number");
        return std::make_unique<Selector>(deviceId_, channel_, bank.rom, bank.first + number);
    }

    Bytes requestControllers() const override
    {
        return p2k::parameterRequests(deviceId_, p2k::kControllerNumbers);
    }
    std::optional<ControllerNumber> parseController(std::span<const std::uint8_t> m) const override
    {
        const auto p = p2k::parseParameter(m);
        const auto &all = p2k::kControllerNumbers;
        const auto it = p ? std::find(all.begin(), all.end(), p->id) : all.end();
        if (it == all.end())
            return std::nullopt;
        return ControllerNumber{static_cast<std::size_t>(it - all.begin()), p->value};
    }

    // The banks depend on the sound ROMs in the synth.
    Bytes requestBanks() const override
    {
        return p2k::configurationRequest(deviceId_);
    }
    std::optional<std::vector<BankDef>> parseBanks(std::span<const std::uint8_t> m) const override
    {
        const auto c = p2k::parseConfiguration(m);
        return c ? std::optional(banksOf(*c)) : std::nullopt;
    }
    Bytes requestVoiceName(const BankDef &bank, int number) const override
    {
        return p2k::nameRequest(deviceId_, typeOf(bank), bank.first + number, bank.rom);
    }
    std::optional<std::string> parseVoiceName(std::span<const std::uint8_t> m, const BankDef &bank,
                                              int number) const override
    {
        if (noSuchName(m))
            return "";
        return objectName(m, typeOf(bank), bank.rom, bank.first + number);
    }

    static std::vector<BankDef> banksOf(const p2k::Configuration &c)
    {
        std::vector<BankDef> banks;
        const auto add = [&](const std::string &id, const std::string &name, int rom, int count) {
            for (int first = 0; first < count; first += 128)
            {
                const auto n = std::to_string(first / 128);
                banks.push_back({id + n, name + " " + n, std::min(128, count - first), {}, rom, first, true});
            }
        };
        add("U", "User", p2k::kUserRom, c.userPresets);
        for (const auto &rom : c.roms)
            add("ROM" + std::to_string(rom.id) + "-", romName(rom.id), rom.id, rom.presets);
        for (const auto &rom : c.roms)
            banks.push_back({"ROM" + std::to_string(rom.id) + "-instruments",
                             romName(rom.id),
                             rom.instruments,
                             {},
                             rom.id,
                             0,
                             true,
                             true});
        return banks;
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

    // From Edisyn. Only those whose id means one ROM.
    static std::string romName(int id)
    {
        static const std::map<int, std::string> names{{4, "Composer"},      {5, "Protozoa"}, {6, "B3"},
                                                      {7, "XLead"},         {9, "World"},    {10, "Orchestral 1"},
                                                      {11, "Orchestral 2"}, {13, "Phatt"}};
        const auto it = names.find(id);
        return it == names.end() ? "ROM " + std::to_string(id) + "," : it->second;
    }

    static bool noSuchName(std::span<const std::uint8_t> m)
    {
        return p2k::isCommand(m, 0x70, 11) && p2k::word(m, 6) == 0x0C;
    }

    static p2k::ObjectType typeOf(const BankDef &bank)
    {
        return bank.instruments ? p2k::ObjectType::Instrument : p2k::ObjectType::Preset;
    }

    static std::optional<std::string> objectName(std::span<const std::uint8_t> m, p2k::ObjectType type, int rom,
                                                 int number)
    {
        const auto name = p2k::parseName(m);
        if (!name || name->type != static_cast<int>(type) || name->number != number || name->romId != rom)
            return std::nullopt;
        auto s = name->name;
        s.erase(s.find_last_not_of(std::string(" \0", 2)) + 1);
        if (s.starts_with("   :")) // no category: instrument 0, "None"
            s.erase(0, 4);
        return s;
    }

    // Sets the preset of the channel with parameter edits. Bank select and program change need not
    // work: the real synth ignored them although it was set to receive them. First asks for the
    // preset's name, to know afterwards whether it worked.
    class Selector final : public VoiceSelector {
    public:
        Selector(int deviceId, int channel, int rom, int number)
            : deviceId_(deviceId), channel_(channel), rom_(rom), number_(number)
        {}

        std::vector<Message> start() override
        {
            return {{p2k::nameRequest(deviceId_, p2k::ObjectType::Preset, number_, rom_)}, {filler()}};
        }

        Step feed(std::span<const std::uint8_t> m) override
        {
            Step s;
            if (const auto p = p2k::parseParameter(m); p && p->id == p2k::kChannelPreset && name_)
            {
                s.consumed = s.done = true;
                if (p->value != number_)
                    s.error = "the synth did not select the preset";
                return s;
            }
            if (noSuchName(m))
            {
                s.consumed = true;
                s.error = "the synth has no such preset";
                return s;
            }
            if (const auto name = objectName(m, p2k::ObjectType::Preset, rom_, number_); name && !name_)
            {
                name_ = name;
                s.consumed = true;
                s.send = {{p2k::presetSelection(deviceId_, channel_, rom_, number_), Millis(50)},
                          {p2k::parameterRequest(deviceId_, p2k::kChannelPreset)},
                          {filler()}};
            }
            return s;
        }

        std::vector<Message> cancel() override
        {
            return {};
        }

        std::string cancelHint() const override
        {
            return "Check that channel " + std::to_string(channel_ + 1) + " is the one selected on the synth's display";
        }

        bool succeeded(const Patch &p) const override
        {
            return p.name() == name_;
        }

    private:
        int deviceId_, channel_, rom_, number_;
        std::optional<std::string> name_; // once known
    };
};

} // namespace synth
