// synthcore.hpp - device-independent core for patch editors/librarians.
// No Qt here: the Qt layer wraps these types (models, undo commands, threads).
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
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
    U7,      // 7 bits per byte, most significant first
    Nibbles, // 4 bits per byte, most significant first (Roland wave numbers etc.)
    S14      // 2 bytes of 7 bits, least significant first, signed (E-mu)
};

// What raw values stand for, in a unit such as Hz.
struct Scale {
    std::string unit;
    int decimals = 0;
    std::vector<double> values; // rising, of the raw values from 0 on

    bool has(int raw) const
    {
        return raw >= 0 && static_cast<std::size_t>(raw) < values.size();
    }
    std::string text(int raw) const
    {
        char number[32];
        std::snprintf(number, sizeof number, "%.*f", decimals, values.at(static_cast<std::size_t>(raw)));
        return number + (" " + unit);
    }
    int nearest(double value) const
    {
        const auto closer = [&](double a, double b) { return std::abs(a - value) < std::abs(b - value); };
        return static_cast<int>(std::min_element(values.begin(), values.end(), closer) - values.begin());
    }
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
    int displayOffset = 0;              // shown value = raw + displayOffset
    int number = 0;                     // the synth's own number for it, if it has one
    std::vector<std::string> labels;    // a choice: the names of all its values
    std::vector<int> values;            // the raw value of each label; empty: min, min + 1...
    std::map<int, std::string> names;   // not a choice, but these values have names
    std::shared_ptr<const Scale> scale; // none: the numbers are shown
    // The scale can depend on the value of another parameter; without one there, numbers are shown.
    std::string scaleBy;
    std::map<int, std::shared_ptr<const Scale>> scales;

    const Scale *scaleFor(int valueOfOther) const
    {
        const auto it = scales.find(valueOfOther);
        return it == scales.end() ? nullptr : it->second.get();
    }

    int valueOfLabel(std::size_t i) const
    {
        return values.empty() ? min + static_cast<int>(i) : values[i];
    }

    std::optional<std::size_t> labelOf(int raw) const
    {
        if (!values.empty())
        {
            const auto it = std::find(values.begin(), values.end(), raw);
            if (it == values.end())
                return std::nullopt;
            return static_cast<std::size_t>(it - values.begin());
        }
        if (raw < min || static_cast<std::size_t>(raw - min) >= labels.size())
            return std::nullopt;
        return static_cast<std::size_t>(raw - min);
    }

    // Is it a value the synth's own editor could produce?
    bool accepts(int raw) const
    {
        return raw >= min && raw <= max && (values.empty() || labelOf(raw));
    }

    std::string display(int raw) const
    {
        return display(raw, scale.get());
    }
    std::string display(int raw, const Scale *s) const
    {
        if (const auto i = labelOf(raw))
            return labels[*i];
        if (const auto it = names.find(raw); it != names.end())
            return it->second;
        if (s && s->has(raw))
            return s->text(raw);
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
    int rom = 0;                     // for synths with sound ROMs: which one, 0 is user memory
    int first = 0;                   // number of the first voice within that memory
    bool fromZero = false;           // the synth shows 000-127, not 01-32
    bool instruments = false;        // not voices, but the sounds of a ROM that voices consist of

    bool complete() const // are all names known?
    {
        return static_cast<int>(voices.size()) >= size &&
               std::none_of(voices.begin(), voices.end(), [](const auto &v) { return v.empty(); });
    }

    static BankDef fromJson(const nlohmann::json &j)
    {
        return {j.at("id"),
                j.at("name"),
                j.at("size"),
                j.value("voices", std::vector<std::string>{}),
                j.value("rom", 0),
                j.value("first", 0),
                j.value("fromZero", false),
                j.value("instruments", false)};
    }
    nlohmann::json toJson() const
    {
        return {{"id", id},   {"name", name},   {"size", size},         {"voices", voices},
                {"rom", rom}, {"first", first}, {"fromZero", fromZero}, {"instruments", instruments}};
    }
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
    int deviceIds = 0;    // how many SysEx device ids there are; 0: the MIDI channel is used instead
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
        d.deviceIds = j.value("deviceIds", 0);
        for (const auto &b : j.at("blocks"))
            d.blocks.push_back({b.at("id"), b.at("size")});
        for (const auto &b : j.value("banks", nlohmann::json::array()))
            d.banks.push_back(BankDef::fromJson(b));
        const auto &n = j.at("patchName");
        d.patchName = {n.at("block"), n.at("offset"), n.at("length")};

        for (const auto &p : expand(j.at("parameters")))
            d.add(parseParameter(p, j));

        // A template describes one operator/tone; instances place it repeatedly.
        for (const auto &t : j.value("templates", nlohmann::json::array()))
            for (const auto &inst : t.at("instances"))
                for (const auto &p : expand(t.at("parameters")))
                {
                    auto def = parseParameter(p, j);
                    const auto skip = inst.value("exclude", std::vector<std::string>{});
                    if (std::find(skip.begin(), skip.end(), def.id) != skip.end())
                        continue;
                    def.id = inst.at("id").get<std::string>() + "." + def.id;
                    def.group = inst.value("group", def.group);
                    def.page = inst.value("page", t.value("page", def.page));
                    if (!def.scaleBy.empty())
                        def.scaleBy = inst.at("id").get<std::string>() + "." + def.scaleBy;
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
            if (p.size < 1 || p.size > 4 || p.min > p.max || p.offset + p.size > blockSize(p.block) ||
                (p.encoding == Encoding::S14 && p.size != 2) ||
                (!p.values.empty() && p.values.size() != p.labels.size()))
                throw std::runtime_error("invalid parameter: " + p.id);
        for (const auto &p : parameters)
            if (!p.scaleBy.empty() && !index_.contains(p.scaleBy))
                throw std::runtime_error("unknown parameter: " + p.scaleBy);
        for (const auto &b : banks)
            if (!b.voices.empty() && static_cast<int>(b.voices.size()) != b.size)
                throw std::runtime_error("wrong number of voice names: " + b.id);
        if (patchName.offset + patchName.length > blockSize(patchName.block))
            throw std::runtime_error("invalid patch name field");
    }

    // {"repeat": 24, "offsetStep": 6, "numberStep": 3, "first": 0, "parameters": [...]} stands for
    // its parameters 24 times, with {n} in their texts replaced by 0, 1, ...
    static std::vector<nlohmann::json> expand(const nlohmann::json &list)
    {
        std::vector<nlohmann::json> out;
        for (const auto &entry : list)
        {
            if (!entry.contains("repeat"))
            {
                out.push_back(entry);
                continue;
            }
            const int count = entry.at("repeat"), first = entry.value("first", 1);
            for (int i = 0; i < count; ++i)
                for (auto p : entry.at("parameters"))
                {
                    for (const char *key : {"id", "name", "group"})
                        if (p.contains(key))
                        {
                            auto text = p[key].get<std::string>();
                            if (const auto at = text.find("{n}"); at != std::string::npos)
                                p[key] = text.replace(at, 3, std::to_string(first + i));
                        }
                    p["offset"] = p.at("offset").get<int>() + i * entry.at("offsetStep").get<int>();
                    if (p.contains("number"))
                        p["number"] = p["number"].get<int>() + i * entry.value("numberStep", 0);
                    out.push_back(std::move(p));
                }
        }
        return out;
    }

    // Labels and names can be given in place or as the name of an entry in "tables", which
    // has "labels" and either "first" (the raw value of the first one) or "values".
    static ParameterDef parseParameter(const nlohmann::json &j, const nlohmann::json &device)
    {
        const auto table = [&](const char *key) -> nlohmann::json {
            const auto it = j.find(key);
            if (it == j.end())
                return nullptr;
            if (it->is_string())
                return device.at("tables").at(it->get<std::string>());
            return {{"labels", *it}};
        };
        ParameterDef p;
        p.id = j.at("id");
        p.name = j.at("name");
        p.group = j.value("group", "");
        p.page = j.value("page", "Voice");
        p.block = j.at("block");
        p.offset = j.at("offset");
        p.number = j.value("number", 0);
        const auto enc = j.value("encoding", device.value("encoding", std::string("u7")));
        p.size = j.value("size", std::size_t{enc == "s14" ? 2u : 1u});
        if (enc == "s14")
            p.encoding = Encoding::S14;
        else if (enc == "nibbles")
            p.encoding = Encoding::Nibbles;
        else if (enc != "u7")
            throw std::runtime_error("bad encoding: " + enc);
        p.min = j.value("min", 0);
        if (const auto t = table("labels"); !t.is_null())
        {
            p.labels = t.at("labels").get<std::vector<std::string>>();
            p.values = t.value("values", std::vector<int>{});
            p.min = t.value("first", p.min);
        }
        if (!p.values.empty())
        {
            p.min = *std::min_element(p.values.begin(), p.values.end());
            p.max = *std::max_element(p.values.begin(), p.values.end());
        }
        else
            p.max = p.labels.empty() ? j.at("max").get<int>() : p.min + static_cast<int>(p.labels.size()) - 1;
        if (const auto t = table("names"); !t.is_null())
        {
            int raw = t.value("first", p.min);
            for (const auto &name : t.at("labels"))
                p.names.emplace(raw++, name.get<std::string>());
        }
        p.displayOffset = j.value("displayOffset", 0);
        // The name of an entry in "scales", or {"by": PARAMETER, "of": {NAME: [its values]}}.
        if (const auto it = j.find("scale"); it != j.end())
        {
            const auto load = [&](const std::string &name) {
                const auto &s = device.at("scales").at(name);
                Scale scale{s.at("unit"), s.value("decimals", 0), s.at("values").get<std::vector<double>>()};
                if (scale.values.empty() || !std::is_sorted(scale.values.begin(), scale.values.end()))
                    throw std::runtime_error("invalid scale: " + name);
                return std::make_shared<const Scale>(std::move(scale));
            };
            if (it->is_string())
                p.scale = load(it->get<std::string>());
            else
            {
                p.scaleBy = it->at("by");
                for (const auto &[name, values] : it->at("of").items())
                    for (const auto scale = load(name); const int value : values.get<std::vector<int>>())
                        p.scales.emplace(value, scale);
            }
        }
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
        if (p.encoding == Encoding::S14)
        {
            const int v = b[p.offset] | b[p.offset + 1] << 7;
            return v < 0x2000 ? v : v - 0x4000;
        }
        const int bits = p.encoding == Encoding::U7 ? 7 : 4;
        int v = 0;
        for (std::size_t i = 0; i < p.size; ++i)
            v = (v << bits) | b[p.offset + i];
        return v;
    }

    const Scale *scaleOf(const ParameterDef &p) const
    {
        return p.scaleBy.empty() ? p.scale.get() : p.scaleFor(get(device_->parameter(p.scaleBy)));
    }
    // A value as the user sees it.
    std::string display(const ParameterDef &p) const
    {
        return p.display(get(p), scaleOf(p));
    }

    void set(const ParameterDef &p, int v)
    {
        if (!p.accepts(v))
            throw std::out_of_range(p.id);
        restore(p, v);
    }

    // Like set, but accepts any value that get returned, even one outside the
    // described range.
    void restore(const ParameterDef &p, int v)
    {
        auto &b = data_.at(p.block);
        if (p.encoding == Encoding::S14)
        {
            b[p.offset] = v & 0x7F;
            b[p.offset + 1] = v >> 7 & 0x7F;
            return;
        }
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
    return static_cast<std::size_t>(
        std::count_if(all.begin(), all.end(), [&](const ParameterDef &p) { return !p.accepts(patch.get(p)); }));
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
    // Sent some time after an edit, if the synth needs that. Such an edit should have no key.
    struct FollowUp {
        Bytes data; // empty: nothing
        Millis delay{0};
    };
    virtual FollowUp followUp(const Patch &, const ParameterDef &) const
    {
        return {};
    }
    // An edit that is still queued is replaced by a later one with the same key. Empty: never.
    virtual std::string editKey(const ParameterDef &p) const
    {
        return p.id;
    }
    // The patch after an edit, with everything else that the synth then changes by itself.
    virtual Patch edited(Patch patch, const ParameterDef &p, int value) const
    {
        patch.restore(p, value);
        return patch;
    }
    // current: the edit buffer, which the selected voice will replace.
    // number: from 0 within the bank.
    virtual std::unique_ptr<VoiceSelector> selectVoice(const Patch &current, const BankDef &bank, int number) const = 0;

    // For synths with realtime controllers that each voice uses in its own way: which MIDI control
    // change belongs to them is asked for with one message, and each has its own answer.
    virtual Bytes requestControllers() const
    {
        return {};
    }
    struct ControllerNumber {
        std::size_t index = 0;
        int number = -1;
    };
    virtual std::optional<ControllerNumber> parseController(std::span<const std::uint8_t>) const
    {
        return std::nullopt;
    }

    // For synths whose banks and names have to be asked for, one by one. Empty: they are in the
    // description. Banks of instruments can be among them.
    virtual Bytes requestBanks() const
    {
        return {};
    }
    virtual std::optional<std::vector<BankDef>> parseBanks(std::span<const std::uint8_t>) const
    {
        return std::nullopt;
    }
    virtual Bytes requestVoiceName(const BankDef &, int /*number*/) const
    {
        return {};
    }
    // Nothing if the message is not the answer.
    virtual std::optional<std::string> parseVoiceName(std::span<const std::uint8_t>, const BankDef &,
                                                      int /*number*/) const
    {
        return std::nullopt;
    }
};

// Maps the JSON "driver" key to a C++ protocol implementation.
class DriverRegistry {
public:
    using Factory = std::function<std::unique_ptr<SynthDriver>(std::shared_ptr<const DeviceDescription>, int channel,
                                                               int deviceId)>;

    void add(const std::string &key, Factory f)
    {
        factories_[key] = std::move(f);
    }

    std::unique_ptr<SynthDriver> create(std::shared_ptr<const DeviceDescription> d, int channel, int deviceId = 0) const
    {
        const auto it = factories_.find(d->driver);
        if (it == factories_.end())
            throw std::runtime_error("no driver: " + d->driver);
        return it->second(std::move(d), channel, deviceId);
    }

private:
    std::map<std::string, Factory> factories_;
};

// ------------------------------------------------------------------ Transport

// A WIDI adapter holds back a 5-byte SysEx until more data follows; at 15 bytes it does not. So
// push short requests with this one, which every synth ignores (7D: non-commercial).
inline Bytes filler()
{
    return {0xF0, 0x7D, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xF7};
}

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
