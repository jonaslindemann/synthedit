// synthcore.hpp - device-independent core for patch editors/librarians.
// No Qt here: the Qt layer wraps these types (models, undo commands, threads).
#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace synth {

using Bytes = std::vector<std::uint8_t>;
using Clock = std::chrono::steady_clock;
using Millis = std::chrono::milliseconds;

// ---------------------------------------------------------------- Description

// How a value is laid out in consecutive SysEx data bytes.
enum class Encoding {
    U7,     // 7 bits per byte, most significant first
    Nibbles // 4 bits per byte, most significant first (Roland wave numbers etc.)
};

struct ParameterDef {
    std::string id;    // stable key, e.g. "op1.level"
    std::string name;  // UI label
    std::string group; // UI section
    std::string page;  // UI page (tab) holding the section
    std::string block; // which data block it lives in
    std::size_t offset = 0;
    std::size_t size = 1;
    Encoding encoding = Encoding::U7;
    int min = 0;
    int max = 127;
    int displayOffset = 0;           // shown value = raw + displayOffset
    std::vector<std::string> labels; // enum names, indexed by raw - min

    std::string display(int raw) const
    {
        const auto i = static_cast<std::size_t>(raw - min);
        if (raw >= min && i < labels.size())
            return labels[i];
        return std::to_string(raw + displayOffset);
    }
};

struct BlockDef {
    std::string id;
    std::size_t size = 0;
};

// A bank of voices stored in the synth, in the order of its memory numbers.
struct BankDef {
    std::string id;   // as on the synth's display, e.g. "A"
    std::string name; // UI label
    int size = 0;
    std::vector<std::string> voices; // names of fixed voices; empty if they can change
};

struct NameField {
    std::string block;
    std::size_t offset = 0;
    std::size_t length = 0;
};

class DeviceDescription {
public:
    std::string id, manufacturer, model, driver;
    Millis messageGap{0}; // default pause after each SysEx message
    NameField patchName;
    std::vector<BlockDef> blocks;
    std::vector<BankDef> banks; // empty: voices cannot be selected
    std::vector<ParameterDef> parameters;

    const ParameterDef &parameter(const std::string &pid) const
    {
        return parameters.at(index_.at(pid));
    }

    static DeviceDescription fromJson(const nlohmann::json &j)
    {
        DeviceDescription d;
        d.id = j.at("id");
        d.manufacturer = j.at("manufacturer");
        d.model = j.at("model");
        d.driver = j.at("driver");
        d.messageGap = Millis(j.value("messageGapMs", 0));
        for (const auto &b : j.at("blocks"))
            d.blocks.push_back({b.at("id"), b.at("size")});
        for (const auto &b : j.value("banks", nlohmann::json::array()))
            d.banks.push_back({b.at("id"), b.at("name"), b.at("size"), b.value("voices", std::vector<std::string>{})});
        const auto &n = j.at("patchName");
        d.patchName = {n.at("block"), n.at("offset"), n.at("length")};

        for (const auto &p : j.at("parameters"))
            d.add(parseParameter(p));

        // A template describes one operator/tone; instances place it repeatedly.
        for (const auto &t : j.value("templates", nlohmann::json::array()))
            for (const auto &inst : t.at("instances"))
                for (const auto &p : t.at("parameters"))
                {
                    auto def = parseParameter(p);
                    const auto skip = inst.value("exclude", std::vector<std::string>{});
                    if (std::find(skip.begin(), skip.end(), def.id) != skip.end())
                        continue;
                    def.id = inst.at("id").get<std::string>() + "." + def.id;
                    def.group = inst.at("group");
                    def.page = t.value("page", def.page);
                    def.offset += inst.at("base").at(def.block).get<std::size_t>();
                    d.add(std::move(def));
                }
        d.validate();
        return d;
    }

private:
    std::map<std::string, std::size_t> index_;

    void add(ParameterDef p)
    {
        if (!index_.emplace(p.id, parameters.size()).second)
            throw std::runtime_error("duplicate parameter: " + p.id);
        parameters.push_back(std::move(p));
    }

    std::size_t blockSize(const std::string &b) const
    {
        for (const auto &def : blocks)
            if (def.id == b)
                return def.size;
        throw std::runtime_error("unknown block: " + b);
    }

    void validate() const
    {
        for (const auto &p : parameters)
            if (p.size < 1 || p.size > 4 || p.min > p.max || p.offset + p.size > blockSize(p.block))
                throw std::runtime_error("invalid parameter: " + p.id);
        for (const auto &b : banks)
            if (!b.voices.empty() && static_cast<int>(b.voices.size()) != b.size)
                throw std::runtime_error("wrong number of voice names: " + b.id);
        if (patchName.offset + patchName.length > blockSize(patchName.block))
            throw std::runtime_error("invalid patch name field");
    }

    static ParameterDef parseParameter(const nlohmann::json &j)
    {
        ParameterDef p;
        p.id = j.at("id");
        p.name = j.at("name");
        p.group = j.value("group", "");
        p.page = j.value("page", "Voice");
        p.block = j.at("block");
        p.offset = j.at("offset");
        p.size = j.value("size", std::size_t{1});
        const auto enc = j.value("encoding", std::string("u7"));
        if (enc == "nibbles")
            p.encoding = Encoding::Nibbles;
        else if (enc != "u7")
            throw std::runtime_error("bad encoding: " + enc);
        p.min = j.value("min", 0);
        p.labels = j.value("labels", std::vector<std::string>{});
        p.max = p.labels.empty() ? j.at("max").get<int>() : p.min + static_cast<int>(p.labels.size()) - 1;
        p.displayOffset = j.value("displayOffset", 0);
        return p;
    }
};

// ---------------------------------------------------------------------- Patch

// Raw bytes are the truth; parameters are only a view. Unknown or reserved
// bytes therefore survive a load/edit/save round trip.
class Patch {
public:
    explicit Patch(std::shared_ptr<const DeviceDescription> d) : device_(std::move(d))
    {
        for (const auto &b : device_->blocks)
            data_[b.id] = Bytes(b.size, 0);
    }

    const DeviceDescription &device() const
    {
        return *device_;
    }
    const Bytes &block(const std::string &id) const
    {
        return data_.at(id);
    }

    void setBlock(const std::string &id, std::span<const std::uint8_t> bytes)
    {
        auto &b = data_.at(id);
        if (b.size() != bytes.size())
            throw std::runtime_error("block size mismatch: " + id);
        b.assign(bytes.begin(), bytes.end());
    }

    int get(const ParameterDef &p) const
    {
        const auto &b = data_.at(p.block);
        const int bits = p.encoding == Encoding::U7 ? 7 : 4;
        int v = 0;
        for (std::size_t i = 0; i < p.size; ++i)
            v = (v << bits) | b[p.offset + i];
        return v;
    }

    void set(const ParameterDef &p, int v)
    {
        if (v < p.min || v > p.max)
            throw std::out_of_range(p.id);
        restore(p, v);
    }

    // Like set, but accepts any value that get returned, even one outside the
    // described range.
    void restore(const ParameterDef &p, int v)
    {
        auto &b = data_.at(p.block);
        const int bits = p.encoding == Encoding::U7 ? 7 : 4;
        for (std::size_t i = p.size; i-- > 0; v >>= bits)
            b[p.offset + i] = static_cast<std::uint8_t>(v & ((1 << bits) - 1));
    }

    int get(const std::string &id) const
    {
        return get(device_->parameter(id));
    }
    void set(const std::string &id, int v)
    {
        set(device_->parameter(id), v);
    }

    std::string name() const
    {
        const auto &f = device_->patchName;
        const auto &b = data_.at(f.block);
        std::string s(b.begin() + static_cast<std::ptrdiff_t>(f.offset),
                      b.begin() + static_cast<std::ptrdiff_t>(f.offset + f.length));
        s.erase(s.find_last_not_of(std::string(" \0", 2)) + 1);
        return s;
    }

    void setName(const std::string &s)
    {
        const auto &f = device_->patchName;
        auto &b = data_.at(f.block);
        for (std::size_t i = 0; i < f.length; ++i)
        {
            const char c = i < s.size() ? s[i] : ' ';
            b[f.offset + i] = (c >= 32 && c < 127) ? static_cast<std::uint8_t>(c) : '?';
        }
    }

private:
    std::shared_ptr<const DeviceDescription> device_;
    std::map<std::string, Bytes> data_;
};

// A name from a damaged or foreign voice may contain control characters.
inline std::string printable(std::string s)
{
    for (auto &c : s)
        if (c < 32 || c >= 127)
            c = '?';
    return s;
}

// How many parameters have a value the synth's own editor could not produce.
inline std::size_t countOutOfRange(const Patch &patch)
{
    const auto &all = patch.device().parameters;
    return static_cast<std::size_t>(std::count_if(all.begin(), all.end(), [&](const ParameterDef &p) {
        const int v = patch.get(p);
        return v < p.min || v > p.max;
    }));
}

// --------------------------------------------------------------------- Driver

// State of one dump in progress. Keeping it out of the driver lets a handshake
// protocol (Proteus 2000) return ACK/NAK replies while packets arrive.
class DumpReceiver {
public:
    struct Result {
        bool consumed = false;      // false: message was not for this receiver
        std::vector<Bytes> replies; // send these back (ACK, next request...)
        std::optional<Patch> patch; // set when the dump of a voice is complete
        std::vector<Patch> bank;    // set when the dump of a bank is complete
        std::string error;          // checksum failure etc.; caller may retry
    };
    virtual ~DumpReceiver() = default;
    virtual Result feed(std::span<const std::uint8_t> sysex) = 0;
};

// Makes the synth load one of its stored voices into the edit buffer. A
// conversation, because the driver may first have to look at settings.
class VoiceSelector {
public:
    struct Message {
        Bytes data;
        Millis pause{0}; // wait this much longer than usual afterwards
    };
    struct Step {
        bool consumed = false;     // false: message was not for this selector
        std::vector<Message> send; // next messages
        bool done = false;         // finished once these are sent
        std::string error;         // gave up; the caller then sends cancel()
    };
    virtual ~VoiceSelector() = default;
    virtual std::vector<Message> start() = 0;
    virtual Step feed(std::span<const std::uint8_t> sysex) = 0;
    // Puts back whatever was changed temporarily, after an error or timeout.
    virtual std::vector<Message> cancel() = 0;
    // What the user should check on the synth if cancel() might not get through.
    virtual std::string cancelHint() const = 0;
    // Given the edit buffer read afterwards: did the synth load a voice at all?
    virtual bool succeeded(const Patch &) const = 0;
};

class SynthDriver {
public:
    virtual ~SynthDriver() = default;
    virtual const DeviceDescription &description() const = 0;
    virtual std::vector<Bytes> requestEditBuffer() const = 0;
    virtual std::unique_ptr<DumpReceiver> makeReceiver() const = 0;
    // Asks for all voices of a bank at once. Empty if the synth cannot do that.
    virtual std::vector<Bytes> requestBank(std::size_t bank) const = 0;
    virtual std::unique_ptr<DumpReceiver> makeBankReceiver() const = 0;
    // Replaces all stored voices of a bank; there must be as many as it holds.
    virtual std::vector<Bytes> encodeBank(std::size_t bank, const std::vector<Patch> &voices) const = 0;
    // What the user should check on the synth if it does not take a bank.
    virtual std::string bankWriteHint() const = 0;
    virtual std::vector<Bytes> encodeEditBuffer(const Patch &) const = 0;
    virtual Bytes encodeParameterChange(const Patch &, const ParameterDef &) const = 0;
    // current: the edit buffer, which the selected voice will replace.
    virtual std::unique_ptr<VoiceSelector> selectVoice(const Patch &current, std::size_t bank, int number) const = 0;
};

// Maps the JSON "driver" key to a C++ protocol implementation.
class DriverRegistry {
public:
    using Factory = std::function<std::unique_ptr<SynthDriver>(std::shared_ptr<const DeviceDescription>, int deviceId)>;

    void add(const std::string &key, Factory f)
    {
        factories_[key] = std::move(f);
    }

    std::unique_ptr<SynthDriver> create(std::shared_ptr<const DeviceDescription> d, int deviceId) const
    {
        const auto it = factories_.find(d->driver);
        if (it == factories_.end())
            throw std::runtime_error("no driver: " + d->driver);
        return it->second(std::move(d), deviceId);
    }

private:
    std::map<std::string, Factory> factories_;
};

// ------------------------------------------------------------------ Transport

// Implement with RtMidi/libremidi. Deliver only complete SysEx messages, and
// post received data to the owning thread (e.g. a queued Qt signal).
class MidiTransport {
public:
    virtual ~MidiTransport() = default;
    virtual void send(std::span<const std::uint8_t> message) = 0;
};

// Spaces messages by DIN wire time plus a device gap, so that Bluetooth cannot
// burst into a small input buffer. Edits with the same key that are still
// queued are replaced, which keeps slider drags from building up a backlog.
// Call pump() from a timer; single-threaded by design.
class PacedSender {
public:
    PacedSender(MidiTransport &t, Millis gap) : transport_(t), gap_(gap)
    {}

    // pause: extra time after this message, for slow operations.
    void enqueue(Bytes message, std::string coalesceKey = {}, Millis pause = Millis(0))
    {
        // Only replace within the trailing run of edits: never move an edit
        // across a dump or request queued in between.
        if (!coalesceKey.empty())
            for (auto it = queue_.rbegin(); it != queue_.rend() && !it->key.empty(); ++it)
                if (it->key == coalesceKey)
                {
                    it->data = std::move(message);
                    return;
                }
        queue_.push_back({std::move(message), std::move(coalesceKey), pause});
    }

    // Sends at most one message. Returns true if something was sent.
    bool pump(Clock::time_point now)
    {
        if (queue_.empty() || now < nextSend_)
            return false;
        const Bytes m = std::move(queue_.front().data);
        const auto pause = queue_.front().pause;
        queue_.pop_front();
        transport_.send(m);
        // 31250 baud, 10 bits per byte = 320 us per byte.
        nextSend_ = now + std::chrono::microseconds(320 * m.size()) + gap_ + pause;
        return true;
    }

    std::size_t pending() const
    {
        return queue_.size();
    }

private:
    struct Item {
        Bytes data;
        std::string key;
        Millis pause;
    };
    MidiTransport &transport_;
    Millis gap_;
    std::deque<Item> queue_;
    Clock::time_point nextSend_{};
};

} // namespace synth
