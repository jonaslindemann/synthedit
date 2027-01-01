// yamaha4op_driver.hpp - TX81Z edit-buffer protocol (VCED + ACED).
#pragma once

#include <algorithm>
#include <string_view>

#include "synthcore.hpp"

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
};

} // namespace synth
