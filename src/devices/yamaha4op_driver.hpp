// yamaha4op_driver.hpp - TX81Z protocol: edit buffer (VCED + ACED) and banks (VMEM).
#pragma once

#include <algorithm>
#include <array>
#include <string_view>

#include "core/synthcore.hpp"

namespace synth {

class Yamaha4OpDriver final : public SynthDriver {
public:
    // channel: 0-15, the synth's basic receive channel
    Yamaha4OpDriver(std::shared_ptr<const DeviceDescription> d, int channel)
        : device_(std::move(d)), channel_(static_cast<std::uint8_t>(channel & 0x0F))
    {}

    const DeviceDescription &description() const override
    {
        return *device_;
    }

    // Requesting ACED makes the TX81Z send ACED followed by VCED.
    std::vector<Bytes> requestEditBuffer() const override
    {
        Bytes m{0xF0, 0x43, sub(0x20), 0x7E};
        m.insert(m.end(), kAcedTag.begin(), kAcedTag.end());
        m.push_back(0xF7);
        return {m};
    }

    // ACED goes first: the VCED that follows completes the voice.
    std::vector<Bytes> encodeEditBuffer(const Patch &p) const override
    {
        Bytes aced(kAcedTag.begin(), kAcedTag.end());
        const auto &extra = p.block("aced");
        aced.insert(aced.end(), extra.begin(), extra.end());
        return {bulk(0x7E, aced), bulk(0x03, p.block("vced"))};
    }

    Bytes encodeParameterChange(const Patch &p, const ParameterDef &d) const override
    {
        const std::uint8_t group = d.block == "vced" ? 0x12 : 0x13;
        return {0xF0, 0x43, sub(0x10), group, static_cast<std::uint8_t>(d.offset), static_cast<std::uint8_t>(p.get(d)),
                0xF7};
    }

    std::unique_ptr<DumpReceiver> makeReceiver() const override
    {
        return std::make_unique<Receiver>(device_, channel_);
    }

    // Only the internal bank can be requested.
    std::vector<Bytes> requestBank(std::size_t bank) const override
    {
        if (bank != 0)
            return {};
        return {{0xF0, 0x43, sub(0x20), 0x04, 0xF7}};
    }

    std::unique_ptr<DumpReceiver> makeBankReceiver() const override
    {
        return std::make_unique<BankReceiver>(device_, channel_);
    }

    std::vector<Bytes> encodeBank(std::size_t bank, const std::vector<Patch> &voices) const override
    {
        if (bank != 0 || voices.size() != static_cast<std::size_t>(device_->banks.at(0).size))
            throw std::invalid_argument("only the whole internal bank can be written");
        Bytes data;
        for (const auto &p : voices)
        {
            const auto packed = BankReceiver::pack(p);
            data.insert(data.end(), packed.begin(), packed.end());
        }
        return {bulk(0x04, data)};
    }

    std::string bankWriteHint() const override
    {
        return "Check that Memory Protect is off on the synth (UTILITY); it turns itself on at power-up"
               " and, according to the manual, after every bank received.";
    }

    std::unique_ptr<VoiceSelector> selectVoice(const Patch &current, std::size_t bank, int number) const override
    {
        int memory = number;
        for (std::size_t i = 0; i < bank; ++i)
            memory += device_->banks.at(i).size;
        if (number < 0 || number >= device_->banks.at(bank).size)
            throw std::out_of_range("voice number");
        return std::make_unique<Selector>(current, channel_, memory);
    }

private:
    static constexpr std::string_view kAcedTag = "LM  8976AE";

    std::shared_ptr<const DeviceDescription> device_;
    std::uint8_t channel_;

    std::uint8_t sub(int status) const
    {
        return static_cast<std::uint8_t>(status | channel_);
    }

    static std::uint8_t checksum(std::span<const std::uint8_t> data)
    {
        unsigned sum = 0;
        for (auto b : data)
            sum += b;
        return static_cast<std::uint8_t>((0u - sum) & 0x7F);
    }

    Bytes bulk(std::uint8_t format, std::span<const std::uint8_t> data) const
    {
        Bytes m{0xF0,
                0x43,
                sub(0x00),
                format,
                static_cast<std::uint8_t>(data.size() >> 7),
                static_cast<std::uint8_t>(data.size() & 0x7F)};
        m.insert(m.end(), data.begin(), data.end());
        m.push_back(checksum(data));
        m.push_back(0xF7);
        return m;
    }

    class Receiver final : public DumpReceiver {
    public:
        Receiver(std::shared_ptr<const DeviceDescription> d, std::uint8_t ch) : patch_(std::move(d)), channel_(ch)
        {}

        Result feed(std::span<const std::uint8_t> m) override
        {
            Result r;
            if (m.size() < 8 || m.front() != 0xF0 || m.back() != 0xF7 || m[1] != 0x43 || m[2] != channel_)
                return r;
            const bool isVced = m[3] == 0x03;
            if (!isVced && m[3] != 0x7E)
                return r;

            const std::size_t count = (std::size_t{m[4]} << 7) | m[5];
            if (m.size() != count + 8)
            {
                r.consumed = true;
                r.error = "truncated dump";
                return r;
            }
            auto data = m.subspan(6, count);
            // Format 7E is shared by several dump types; the tag identifies ACED.
            if (!isVced && (count < kAcedTag.size() || !std::equal(kAcedTag.begin(), kAcedTag.end(), data.begin())))
                return r;
            r.consumed = true;
            if (checksum(data) != m[6 + count])
            {
                r.error = "checksum error";
                return r;
            }
            if (!isVced)
                data = data.subspan(kAcedTag.size());
            const char *block = isVced ? "vced" : "aced";
            if (data.size() != patch_.block(block).size())
            {
                r.error = "unexpected dump size";
                return r;
            }
            patch_.setBlock(block, data);
            (isVced ? haveVced_ : haveAced_) = true;
            if (haveVced_ && haveAced_)
                r.patch = patch_;
            return r;
        }

    private:
        Patch patch_;
        std::uint8_t channel_;
        bool haveVced_ = false, haveAced_ = false;
    };

    // 32 voices in one message, each packed into 128 bytes. Banks from a DX21, DX27
    // or DX100 are the same but have zeros where the TX81Z keeps its ACED part.
    class BankReceiver final : public DumpReceiver {
    public:
        BankReceiver(std::shared_ptr<const DeviceDescription> d, std::uint8_t ch) : device_(std::move(d)), channel_(ch)
        {}

        Result feed(std::span<const std::uint8_t> m) override
        {
            Result r;
            if (m.size() < 8 || m.front() != 0xF0 || m.back() != 0xF7 || m[1] != 0x43 || m[2] != channel_ ||
                m[3] != 0x04)
                return r;
            r.consumed = true;
            // Goes by the real length: the manual misprints the byte count in the header.
            if (m.size() != kVoices * kPacked + 8)
            {
                r.error = "truncated dump";
                return r;
            }
            const auto data = m.subspan(6, kVoices * kPacked);
            if (checksum(data) != m[m.size() - 2])
            {
                r.error = "checksum error";
                return r;
            }
            for (std::size_t i = 0; i < kVoices; ++i)
                r.bank.push_back(unpack(data.subspan(i * kPacked, kPacked)));
            return r;
        }

        static Bytes pack(const Patch &p)
        {
            const auto &vced = p.block("vced");
            const auto &aced = p.block("aced");
            Bytes packed(kPacked);
            const auto copy = [&](std::span<const Field> fields, std::size_t to, const Bytes &in, std::size_t from) {
                for (const auto &f : fields)
                    packed[to + f.from] |= static_cast<std::uint8_t>((in[from + f.to] & f.mask) << f.shift);
            };
            for (std::size_t op = 0; op < 4; ++op)
            {
                copy(kOperator, 10 * op, vced, 13 * op);
                copy(kOperatorAced, 2 * op, aced, 5 * op);
            }
            copy(kCommon, 0, vced, 0);
            copy(kCommonAced, 0, aced, 0);
            std::copy_n(vced.begin() + 71, 22, packed.begin() + 51);
            return packed;
        }

    private:
        static constexpr std::size_t kVoices = 32, kPacked = 128;

        struct Field {
            std::uint8_t from, shift, mask, to;
        };
        // One operator: 10 packed bytes to 13 of VCED, and 2 to 5 of ACED.
        static constexpr Field kOperator[] = {
            {0, 0, 31, 0}, {1, 0, 31, 1}, {2, 0, 31, 2}, {3, 0, 15, 3},   {4, 0, 15, 4},  {5, 0, 127, 5}, {9, 3, 3, 6},
            {6, 3, 7, 7},  {6, 6, 1, 8},  {6, 0, 7, 9},  {7, 0, 127, 10}, {8, 0, 63, 11}, {9, 0, 7, 12}};
        static constexpr Field kOperatorAced[] = {
            {73, 3, 1, 0}, {73, 0, 7, 1}, {74, 0, 15, 2}, {74, 4, 7, 3}, {73, 4, 3, 4}};
        static constexpr Field kCommon[] = {{40, 0, 7, 52},   {40, 3, 7, 53},   {41, 0, 127, 54}, {42, 0, 127, 55},
                                            {43, 0, 127, 56}, {44, 0, 127, 57}, {40, 6, 1, 58},   {45, 0, 3, 59},
                                            {45, 4, 7, 60},   {45, 2, 3, 61},   {46, 0, 63, 62},  {48, 3, 1, 63},
                                            {47, 0, 15, 64},  {48, 0, 1, 65},   {49, 0, 127, 66}, {50, 0, 127, 67},
                                            {48, 2, 1, 68},   {48, 1, 1, 69},   {48, 4, 1, 70}};
        static constexpr Field kCommonAced[] = {{81, 0, 7, 20}, {82, 0, 127, 21}, {83, 0, 127, 22}};

        std::shared_ptr<const DeviceDescription> device_;
        std::uint8_t channel_;

        Patch unpack(std::span<const std::uint8_t> packed) const
        {
            Bytes vced(93), aced(23);
            const auto copy = [&](std::span<const Field> fields, std::size_t from, Bytes &out, std::size_t to) {
                for (const auto &f : fields)
                    out[to + f.to] = static_cast<std::uint8_t>((packed[from + f.from] >> f.shift) & f.mask);
            };
            for (std::size_t op = 0; op < 4; ++op) // in the same order as in VCED
            {
                copy(kOperator, 10 * op, vced, 13 * op);
                copy(kOperatorAced, 2 * op, aced, 5 * op);
            }
            copy(kCommon, 0, vced, 0);
            copy(kCommonAced, 0, aced, 0);
            // Wheel, breath, name and pitch EG are not packed.
            std::copy_n(packed.begin() + 51, 22, vced.begin() + 71);
            Patch p(device_);
            p.setBlock("vced", vced);
            p.setBlock("aced", aced);
            return p;
        }
    };

    // A program change selects a voice only if the synth's "P. Change" setting is
    // not off, and then through the user's program change table, which need not
    // be the factory one. So read both. If they do not lead to the voice, borrow
    // the setting and table entry 128, check that the synth took them, and put
    // them back after the program change.
    //
    // A program change is ignored in edit and utility mode. A VCED change always
    // leads to SINGLE edit mode, a setting or table change to utility mode, and
    // from both the PLAY button leads to SINGLE play mode. PLAY in play mode would
    // toggle to performances, so it is only pressed after such a change.
    class Selector final : public VoiceSelector {
    public:
        Selector(const Patch &current, std::uint8_t ch, int memory) : marked_(current), channel_(ch), memory_(memory)
        {}

        std::vector<Message> start() override
        {
            // Besides changing the mode, this marks the edit buffer: if the mark
            // is still there at the end, no voice was loaded.
            auto vced = marked_.block("vced");
            vced[kPolyMono] ^= 1;
            marked_.setBlock("vced", vced);
            return {change({0x12, kPolyMono, vced[kPolyMono]}), request(kSystemTag)};
        }

        Step feed(std::span<const std::uint8_t> m) override
        {
            Step step;
            if (m.size() < 18 || m[0] != 0xF0 || m[1] != 0x43 || m[2] != channel_ || m[3] != 0x7E)
                return step;
            const auto is = [&](std::string_view tag) { return std::equal(tag.begin(), tag.end(), m.begin() + 6); };
            const bool system = is(kSystemTag);
            if (!system && !is(kTableTag))
                return step;
            step.consumed = true;
            const auto data = m.subspan(16, m.size() - 18);
            if (checksum(m.subspan(6, m.size() - 8)) != m[m.size() - 2] || data.size() != (system ? 27u : 256u))
            {
                step.error = "the synth's settings were not received correctly";
                return step;
            }
            if (system)
            {
                mode_ = data[kProgramChange];
                step.send = {request(kTableTag)};
                return step;
            }
            for (int i = 0; i < 128; ++i)
                table_[static_cast<std::size_t>(i)] =
                    (data[static_cast<std::size_t>(2 * i)] << 7) | data[static_cast<std::size_t>(2 * i + 1)];
            advance(step);
            return step;
        }

        std::vector<Message> cancel() override
        {
            return borrowed_ ? restore() : std::vector<Message>{};
        }

        std::string cancelHint() const override
        {
            static constexpr const char *kModes[] = {"off", "com", "ind"};
            static constexpr const char *kBanks[] = {"I", "A", "B", "C", "D", "PF"};
            if (!borrowed_)
                return {};
            const int number = oldEntry_ % 32 + 1;
            return std::string("On the synth, check that P. Change is ") + (oldMode_ < 3 ? kModes[oldMode_] : "off") +
                   " and that PGM 128 in the program change table is " +
                   (oldEntry_ < 192 ? kBanks[oldEntry_ / 32] : "?") + (number < 10 ? "0" : "") +
                   std::to_string(number) + ".";
        }

        bool succeeded(const Patch &p) const override
        {
            return p.block("vced") != marked_.block("vced") || p.block("aced") != marked_.block("aced");
        }

    private:
        static constexpr std::string_view kSystemTag = "LM  8976S0", kTableTag = "LM  8976S1";
        static constexpr std::uint8_t kPolyMono = 63;     // VCED
        static constexpr std::uint8_t kProgramChange = 3; // system: 0 off, 1 common, 2 individual
        static constexpr int kBorrowedEntry = 127;

        Patch marked_;
        std::uint8_t channel_;
        int memory_; // 0-159: I01-D32
        enum class State {
            Reading,
            Borrowing,
            Restoring
        } state_ = State::Reading;
        int mode_ = 0;
        std::array<int, 128> table_{};
        bool borrowed_ = false;
        int oldMode_ = 0, oldEntry_ = 0;

        // Called when setting and table have been read.
        void advance(Step &step)
        {
            switch (state_)
            {
            case State::Reading: {
                const auto entry = std::find(table_.begin(), table_.end(), memory_);
                if (mode_ == 1 && entry != table_.end())
                {
                    step.send = play();
                    step.send.push_back(programChange(static_cast<int>(entry - table_.begin())));
                    step.done = true;
                    return;
                }
                oldMode_ = mode_;
                oldEntry_ = table_[kBorrowedEntry];
                borrowed_ = true;
                step.send = write(1, memory_);
                state_ = State::Borrowing;
                break;
            }
            case State::Borrowing:
                if (mode_ != 1 || table_[kBorrowedEntry] != memory_)
                {
                    step.error = "the synth did not accept the settings needed to select a voice";
                    return;
                }
                step.send = {programChange(kBorrowedEntry)};
                for (auto &m : restore())
                    step.send.push_back(std::move(m));
                state_ = State::Restoring;
                break;
            case State::Restoring:
                if (mode_ != oldMode_ || table_[kBorrowedEntry] != oldEntry_)
                    step.error = "the synth's settings could not be put back";
                else
                {
                    borrowed_ = false;
                    step.done = true;
                }
                return;
            }
            step.send.push_back(request(kSystemTag)); // read both again
        }

        Message change(std::initializer_list<std::uint8_t> body) const
        {
            Bytes m{0xF0, 0x43, static_cast<std::uint8_t>(0x10 | channel_)};
            m.insert(m.end(), body);
            m.push_back(0xF7);
            return {std::move(m)};
        }

        Message request(std::string_view tag) const
        {
            Bytes m{0xF0, 0x43, static_cast<std::uint8_t>(0x20 | channel_), 0x7E};
            m.insert(m.end(), tag.begin(), tag.end());
            m.push_back(0xF7);
            return {std::move(m)};
        }

        // The synth needs over 50 ms to load a voice.
        Message programChange(int program) const
        {
            return {{static_cast<std::uint8_t>(0xC0 | channel_), static_cast<std::uint8_t>(program)}, Millis(100)};
        }

        std::vector<Message> play() const // press and release
        {
            return {change({0x13, 68, 0x7F}), change({0x13, 68, 0})};
        }

        std::vector<Message> write(int mode, int entry) const
        {
            std::vector<Message> out{change({0x10, 0x7B, kProgramChange, static_cast<std::uint8_t>(mode)}),
                                     change({0x10, 0x7F, kBorrowedEntry, static_cast<std::uint8_t>(entry >> 7),
                                             static_cast<std::uint8_t>(entry & 0x7F)})};
            for (auto &m : play())
                out.push_back(std::move(m));
            return out;
        }

        std::vector<Message> restore() const
        {
            return write(oldMode_, oldEntry_);
        }
    };
};

} // namespace synth
