// proteus2000_protocol.hpp - SysEx messages of the E-mu Proteus 2000 family.
// From E-mu's "Proteus Family System Exclusive Specification 2.2". Requests and their
// replies, and changing the edit buffer; nothing here writes to stored presets.
#pragma once

#include <array>
#include <numeric>

#include "core/synthcore.hpp"

namespace synth::p2k {

constexpr int kUserRom = 0;         // "ROM id" of the presets in the synth's memory
constexpr int kEditBuffer = 0x3FFF; // preset number: -1. Not in the specification.
constexpr std::size_t kNameLength = 16;

enum class ObjectType : std::uint8_t {
    Preset = 1,
    Instrument,
    Arpeggio,
    Setup,
    Demo,
    Riff
};

// 14 bits, least significant 7 first.
inline int word(std::span<const std::uint8_t> m, std::size_t at)
{
    return m[at] | m[at + 1] << 7;
}

inline int signedWord(std::span<const std::uint8_t> m, std::size_t at)
{
    const int v = word(m, at);
    return v < 0x2000 ? v : v - 0x4000;
}

inline Bytes message(int deviceId, std::initializer_list<int> bytes, std::initializer_list<int> words = {})
{
    Bytes m{0xF0, 0x18, 0x0F, static_cast<std::uint8_t>(deviceId), 0x55};
    for (const int b : bytes)
        m.push_back(static_cast<std::uint8_t>(b));
    for (const int w : words)
    {
        m.push_back(w & 0x7F);
        m.push_back(w >> 7 & 0x7F);
    }
    m.push_back(0xF7);
    return m;
}

inline Bytes identityRequest(int deviceId)
{
    return {0xF0, 0x7E, static_cast<std::uint8_t>(deviceId), 0x06, 0x01, 0xF7};
}

inline Bytes configurationRequest(int deviceId)
{
    return message(deviceId, {0x0A});
}

inline Bytes nameRequest(int deviceId, ObjectType type, int number, int romId)
{
    return message(deviceId, {0x0C, static_cast<int>(type)}, {number, romId});
}

// Open loop: the synth sends all packets without waiting for acknowledgements.
inline Bytes presetRequest(int deviceId, int number, int romId)
{
    return message(deviceId, {0x11, 0x04}, {number, romId});
}

// Parameters that say what the other parameter ids refer to.
constexpr int kPresetSelect = 897;  // -1: the edit buffer. Otherwise edits go to a stored preset!
constexpr int kLayerSelect = 898;   // 0-3, -1: all layers
constexpr int kChannelSelect = 129; // 0-15, for the next two
constexpr int kChannelPreset = 130;
constexpr int kChannelRom = 138; // always read as 0

// The MIDI control changes that the realtime controllers A-L listen to.
constexpr std::array kControllerNumbers{391, 392, 393, 394, 395, 396, 397, 398, 406, 407, 408, 409};

inline Bytes parameterEdit(int deviceId, int id, int value)
{
    return message(deviceId, {0x01, 0x02}, {id, value});
}

// Given as id, value, id, value...
inline Bytes parameterEdits(int deviceId, const std::vector<int> &words)
{
    auto m = message(deviceId, {0x01, static_cast<int>(words.size())});
    m.pop_back();
    for (const int w : words)
    {
        m.push_back(w & 0x7F);
        m.push_back(w >> 7 & 0x7F);
    }
    m.push_back(0xF7);
    return m;
}

// Makes a stored preset the current one of a channel. All of it must be in one message: a ROM
// sent separately is forgotten.
inline Bytes presetSelection(int deviceId, int channel, int rom, int number)
{
    return parameterEdits(deviceId, {kChannelSelect, channel, kChannelRom, rom, kChannelPreset, number});
}

// Changes parameters of the edit buffer, given as id, value, id, value...; layer: 0-3, or -1 for
// those that belong to none.
// One message selects and edits, so that the edit cannot go anywhere else. The selection is
// also what makes edits heard after a whole preset was sent.
inline Bytes editBufferEdit(int deviceId, int layer, const std::vector<int> &edits)
{
    std::vector<int> words{kPresetSelect, -1};
    if (layer >= 0)
        words.insert(words.end(), {kLayerSelect, layer});
    words.insert(words.end(), edits.begin(), edits.end());
    return parameterEdits(deviceId, words);
}

inline Bytes parameterRequest(int deviceId, int id)
{
    return message(deviceId, {0x02, 0x01}, {id});
}

// The synth answers with one message for each.
inline Bytes parameterRequests(int deviceId, std::span<const int> ids)
{
    auto m = message(deviceId, {0x02, static_cast<int>(ids.size())});
    m.pop_back();
    for (const int id : ids)
    {
        m.push_back(id & 0x7F);
        m.push_back(id >> 7 & 0x7F);
    }
    m.push_back(0xF7);
    return m;
}

inline Bytes rangeRequest(int deviceId, int id)
{
    return message(deviceId, {0x04}, {id});
}

// Is it a message of this family with this command, and at least this long?
inline bool isCommand(std::span<const std::uint8_t> m, int command, std::size_t minSize = 7)
{
    return m.size() >= std::max<std::size_t>(minSize, 7) && m[0] == 0xF0 && m[1] == 0x18 && m[2] == 0x0F &&
           m[4] == 0x55 && m[5] == command && m.back() == 0xF7;
}

struct Identity {
    int deviceId = 0;
    int family = 0, member = 0; // 0x204 (04 04) and 3 (Proteus), 2 (Audity)
    std::string version;        // e.g. "2.26"
};

inline std::optional<Identity> parseIdentity(std::span<const std::uint8_t> m)
{
    if (m.size() != 15 || m[1] != 0x7E || m[3] != 0x06 || m[4] != 0x02 || m[5] != 0x18)
        return std::nullopt;
    return Identity{m[2], word(m, 6), word(m, 8), std::string(m.begin() + 10, m.begin() + 14)};
}

struct Configuration {
    struct Rom {
        int id = 0, presets = 0, instruments = 0;
    };
    int userPresets = 0;
    std::vector<Rom> roms;
};

inline std::optional<Configuration> parseConfiguration(std::span<const std::uint8_t> m)
{
    if (!isCommand(m, 0x09))
        return std::nullopt;
    const std::size_t general = m[6], simms = 7 + general;
    if (general < 2 || m.size() < simms + 3)
        return std::nullopt;
    const std::size_t count = m[simms], size = m[simms + 1];
    if ((count > 0 && size < 6) || m.size() < simms + 2 + count * size + 1)
        return std::nullopt;
    Configuration c{word(m, 7), {}};
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto at = simms + 2 + i * size;
        c.roms.push_back({word(m, at), word(m, at + 2), word(m, at + 4)});
    }
    return c;
}

struct ParameterValue {
    int id = 0, value = 0;
};

inline std::optional<ParameterValue> parseParameter(std::span<const std::uint8_t> m)
{
    if (!isCommand(m, 0x01) || m.size() != 12 || m[6] != 2)
        return std::nullopt;
    return ParameterValue{word(m, 7), signedWord(m, 9)};
}

struct ParameterRange {
    int id = 0, min = 0, max = 0, initial = 0;
    bool readOnly = false;
};

inline std::optional<ParameterRange> parseRange(std::span<const std::uint8_t> m)
{
    if (!isCommand(m, 0x03) || m.size() != 16)
        return std::nullopt;
    return ParameterRange{word(m, 6), signedWord(m, 8), signedWord(m, 10), signedWord(m, 12), m[14] != 0};
}

struct ObjectName {
    int type = 0, number = 0, romId = 0;
    std::string name;
};

inline std::optional<ObjectName> parseName(std::span<const std::uint8_t> m)
{
    if (!isCommand(m, 0x0B, 11 + kNameLength + 1))
        return std::nullopt;
    return ObjectName{m[6], word(m, 7), word(m, 9), std::string(m.begin() + 11, m.begin() + 11 + kNameLength)};
}

struct PresetDump {
    // Numbers of parameters, as the header states them.
    enum Section {
        Common,
        Reserved,
        Effects,
        Links,
        Layers,
        LayerGeneral,
        Filter,
        Lfo,
        Envelope,
        Cords,
        kSections
    };
    int number = 0, romId = 0;
    std::array<int, kSections> counts{};
    Bytes data; // the name, one byte per character, then 14-bit values

    std::string name() const
    {
        return data.size() < kNameLength ? "" : std::string(data.begin(), data.begin() + kNameLength);
    }

    // Size of the data according to the counts.
    std::size_t expectedSize() const
    {
        const int layer = std::accumulate(counts.begin() + LayerGeneral, counts.end(), 0);
        return kNameLength + 2 * static_cast<std::size_t>(counts[Common] + counts[Reserved] + counts[Effects] +
                                                          counts[Links] + counts[Layers] * layer);
    }
};

// A preset for the edit buffer, whatever its own number is: the header, then the packets.
// The synth needs a pause after each.
inline std::vector<Bytes> encodeForEditBuffer(int deviceId, const PresetDump &dump)
{
    constexpr std::size_t kPacket = 244;
    if (dump.data.size() != dump.expectedSize())
        throw std::invalid_argument("the preset has the wrong size");
    const int size = static_cast<int>(dump.data.size());
    auto header = message(deviceId, {0x10, 0x03}, {kEditBuffer, size, size >> 14});
    header.pop_back();
    for (const int v : dump.counts)
    {
        header.push_back(v & 0x7F);
        header.push_back(v >> 7 & 0x7F);
    }
    header.insert(header.end(), {kUserRom, kUserRom, 0xF7});
    std::vector<Bytes> out{std::move(header)};
    for (std::size_t at = 0; at < dump.data.size(); at += kPacket)
    {
        auto m = message(deviceId, {0x10, 0x04}, {static_cast<int>(out.size())});
        m.pop_back();
        const auto data = std::span(dump.data).subspan(at, std::min(kPacket, dump.data.size() - at));
        m.insert(m.end(), data.begin(), data.end());
        m.push_back(~std::accumulate(data.begin(), data.end(), 0) & 0x7F);
        m.push_back(0xF7);
        out.push_back(std::move(m));
    }
    return out;
}

// Puts a preset dump together; the synth sends open loop dumps, files may have the other kind.
class PresetReceiver {
public:
    enum class Step {
        Ignored,
        More,
        Done
    };

    // Throws if the dump is damaged.
    Step feed(std::span<const std::uint8_t> m)
    {
        if (!isCommand(m, 0x10))
            return Step::Ignored;
        if (m[6] == 0x03 || m[6] == 0x01)
        {
            if (m.size() < 36)
                throw std::runtime_error("the header of the preset dump is too short");
            dump_ = {};
            dump_.number = word(m, 7);
            size_ = static_cast<std::size_t>(word(m, 9) | word(m, 11) << 14);
            for (std::size_t i = 0; i < dump_.counts.size(); ++i)
                dump_.counts[i] = word(m, 13 + 2 * i);
            dump_.romId = word(m, 33);
            packets_ = 0;
            started_ = true;
            return Step::More;
        }
        if ((m[6] != 0x04 && m[6] != 0x02) || !started_)
            return Step::Ignored;
        if (m.size() < 11 || word(m, 7) != ++packets_)
            throw std::runtime_error("a part of the preset dump is missing");
        const auto data = m.subspan(9, m.size() - 11);
        const auto checksum = m[m.size() - 2]; // 7F: not used
        if (checksum != 0x7F && checksum != (~std::accumulate(data.begin(), data.end(), 0) & 0x7F))
            throw std::runtime_error("wrong checksum in the preset dump");
        dump_.data.insert(dump_.data.end(), data.begin(), data.end());
        if (dump_.data.size() < size_)
            return Step::More;
        started_ = false;
        if (dump_.data.size() > size_)
            throw std::runtime_error("the preset dump is longer than its header states");
        return Step::Done;
    }

    const PresetDump &dump() const
    {
        return dump_;
    }

private:
    PresetDump dump_;
    std::size_t size_ = 0;
    int packets_ = 0;
    bool started_ = false;
};

} // namespace synth::p2k
