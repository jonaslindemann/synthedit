// midi_session.hpp - request/reply helpers on top of synthcore.
// Knows nothing about a particular MIDI library or synth.
#pragma once

#include <cctype>
#include <charconv>
#include <condition_variable>
#include <mutex>

#include "synthcore.hpp"

namespace synth {

// Turns raw MIDI input into complete SysEx messages. push() is called from the
// MIDI library's thread, the rest from the owning thread.
class SysexInbox {
public:
    // Accepts any fragmentation. Real-time bytes (active sensing, clock) may
    // legally appear inside a SysEx message and are dropped.
    void push(std::span<const std::uint8_t> bytes)
    {
        const std::lock_guard lock(mutex_);
        for (const auto b : bytes)
        {
            if (b >= 0xF8)
                continue;
            if (b == 0xF0)
            {
                partial_.assign(1, b);
                lastData_ = Clock::now();
            }
            else if (partial_.empty())
                continue;
            else if (b == 0xF7)
            {
                partial_.push_back(b);
                complete_.push_back(std::move(partial_));
                partial_.clear();
                ready_.notify_one();
            }
            else if (b & 0x80)
                partial_.clear(); // any other status byte aborts the SysEx
            else
            {
                partial_.push_back(b);
                lastData_ = Clock::now();
            }
        }
    }

    // Has a message begun but not ended?
    bool receiving()
    {
        const std::lock_guard lock(mutex_);
        return !partial_.empty();
    }

    // When SysEx data last arrived.
    Clock::time_point lastData()
    {
        const std::lock_guard lock(mutex_);
        return lastData_;
    }

    std::optional<Bytes> waitPop(Millis timeout)
    {
        std::unique_lock lock(mutex_);
        if (!ready_.wait_for(lock, timeout, [this] { return !complete_.empty(); }))
            return std::nullopt;
        auto m = std::move(complete_.front());
        complete_.pop_front();
        return m;
    }

    void clear()
    {
        const std::lock_guard lock(mutex_);
        complete_.clear();
        partial_.clear();
    }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    Bytes partial_;
    Clock::time_point lastData_{};
    std::deque<Bytes> complete_;
};

// Bytes that differ between two patches, as "block[offset]: old -> new".
inline std::vector<std::string> differences(const Patch &a, const Patch &b)
{
    std::vector<std::string> out;
    for (const auto &def : a.device().blocks)
    {
        const auto &x = a.block(def.id);
        const auto &y = b.block(def.id);
        for (std::size_t i = 0; i < x.size(); ++i)
            if (x[i] != y[i])
                out.push_back(def.id + "[" + std::to_string(i) + "]: " + std::to_string(x[i]) + " -> " +
                              std::to_string(y[i]));
    }
    return out;
}

struct FetchResult {
    std::optional<Patch> patch;
    std::vector<Patch> bank;   // instead of patch, when a bank was requested
    std::vector<Bytes> dump;   // the messages that made up the result, as received
    std::size_t unrelated = 0; // SysEx that was not part of the dump
    bool incomplete = false;   // timed out after a part had arrived
    std::string error;         // empty if all went well
};

// Sends requests and blocks until the receiver has a complete dump, it fails or
// nothing arrives for the length of the timeout; a bank takes over a second to
// transmit. Messages already queued in the sender go out first.
inline FetchResult fetchDump(std::vector<Bytes> requests, DumpReceiver &receiver, PacedSender &sender,
                             SysexInbox &inbox, Millis timeout)
{
    FetchResult r;
    while (sender.pending() > 0)
        if (!sender.pump(Clock::now()))
            inbox.waitPop(Millis(1));
    inbox.clear();
    if (requests.back().size() < filler().size())
        requests.push_back(filler());
    for (auto &m : requests)
        sender.enqueue(std::move(m));

    auto start = Clock::now();
    while (Clock::now() < std::max(start, inbox.lastData()) + timeout)
    {
        sender.pump(Clock::now());
        if (sender.pending() > 0) // a long message before this may still be on its way
            start = Clock::now();
        const auto m = inbox.waitPop(Millis(5));
        if (!m)
            continue;
        auto step = receiver.feed(*m);
        for (auto &reply : step.replies)
            sender.enqueue(std::move(reply));
        if (!step.consumed)
        {
            ++r.unrelated;
            continue;
        }
        r.dump.push_back(*m);
        if (!step.error.empty())
        {
            r.error = step.error;
            return r;
        }
        if (step.patch || !step.bank.empty())
        {
            r.patch = std::move(step.patch);
            r.bank = std::move(step.bank);
            return r;
        }
    }
    r.error = "timed out";
    r.incomplete = !r.dump.empty() || inbox.receiving();
    return r;
}

// Sends a request and waits until parse returns something for a message that arrives; nothing
// if none does. Messages already queued in the sender go out first.
template <typename Parse>
auto ask(Bytes request, const Parse &parse, PacedSender &sender, SysexInbox &inbox, Millis timeout)
    -> decltype(parse(std::span<const std::uint8_t>{}))
{
    while (sender.pending() > 0)
        if (!sender.pump(Clock::now()))
            inbox.waitPop(Millis(1));
    inbox.clear();
    sender.enqueue(std::move(request));
    sender.enqueue(filler());
    auto start = Clock::now();
    while (Clock::now() < std::max(start, inbox.lastData()) + timeout)
    {
        sender.pump(Clock::now());
        if (sender.pending() > 0)
            start = Clock::now();
        if (const auto m = inbox.waitPop(Millis(2)))
            if (auto found = parse(std::span<const std::uint8_t>(*m)))
                return found;
    }
    return std::nullopt;
}

inline FetchResult fetchEditBuffer(const SynthDriver &driver, PacedSender &sender, SysexInbox &inbox, Millis timeout)
{
    return fetchDump(driver.requestEditBuffer(), *driver.makeReceiver(), sender, inbox, timeout);
}

// The control changes of the synth's realtime controllers, in their order; empty without an answer.
inline std::vector<int> fetchControllers(const SynthDriver &driver, PacedSender &sender, SysexInbox &inbox,
                                         std::size_t count, Millis timeout)
{
    std::vector<int> numbers(count, -1);
    std::size_t known = 0;
    const auto all = ask(
        driver.requestControllers(),
        [&](auto m) -> std::optional<bool> {
            if (const auto c = driver.parseController(m); c && c->index < count && numbers[c->index] < 0)
            {
                numbers[c->index] = c->number;
                ++known;
            }
            return known == count ? std::optional(true) : std::nullopt;
        },
        sender, inbox, timeout);
    return all ? numbers : std::vector<int>{};
}

// Sends the value that a parameter has in the patch.
inline void enqueueEdit(const SynthDriver &driver, PacedSender &sender, const Patch &patch, const ParameterDef &p)
{
    auto after = driver.followUp(patch, p);
    sender.enqueue(driver.encodeParameterChange(patch, p), driver.editKey(p), after.delay);
    if (!after.data.empty())
        sender.enqueue(std::move(after.data));
}

// Reads all voices of a bank. The edit buffer is not touched.
inline FetchResult fetchBank(const SynthDriver &driver, PacedSender &sender, SysexInbox &inbox, std::size_t bank,
                             Millis timeout)
{
    auto requests = driver.requestBank(bank);
    if (requests.empty())
        throw std::invalid_argument("this bank cannot be read in one go");
    return fetchDump(std::move(requests), *driver.makeBankReceiver(), sender, inbox, timeout);
}

// Replaces all stored voices of a bank, then reads it back and compares.
inline FetchResult writeBank(const SynthDriver &driver, PacedSender &sender, SysexInbox &inbox, std::size_t bank,
                             const std::vector<Patch> &voices, Millis timeout)
{
    for (auto &m : driver.encodeBank(bank, voices))
        sender.enqueue(std::move(m), {}, Millis(500)); // time to store it
    auto r = fetchBank(driver, sender, inbox, bank, timeout);
    if (!r.error.empty())
        return r;
    for (std::size_t i = 0; i < voices.size(); ++i)
        if (i >= r.bank.size() || !differences(voices[i], r.bank[i]).empty())
        {
            r.error = "the synth did not take the whole bank; a part may have been replaced. " + driver.bankWriteHint();
            r.bank.clear();
            break;
        }
    return r;
}

// A bank with the first voice in every place. Refuses to spread a damaged voice.
inline std::vector<Patch> filledWithFirst(const std::vector<Patch> &bank)
{
    if (bank.empty() || countOutOfRange(bank.front()) > 0)
        throw std::runtime_error("the first voice of the bank is damaged and cannot be used to initialize it");
    return std::vector<Patch>(bank.size(), bank.front());
}

// Loads a stored voice into the edit buffer and reads it. If that fails, the edit
// buffer and the synth's settings are put back as they were.
inline FetchResult selectVoice(const SynthDriver &driver, PacedSender &sender, SysexInbox &inbox, const BankDef &bank,
                               int number, Millis timeout)
{
    auto before = fetchEditBuffer(driver, sender, inbox, timeout);
    if (!before.patch)
        return before;
    const auto selector = driver.selectVoice(*before.patch, bank, number);
    const auto enqueue = [&](std::vector<VoiceSelector::Message> messages) {
        for (auto &m : messages)
            sender.enqueue(std::move(m.data), {}, m.pause);
    };
    const auto fail = [&](std::string error) {
        const auto hint = selector->cancelHint();
        enqueue(selector->cancel());
        for (auto &m : driver.encodeEditBuffer(*before.patch))
            sender.enqueue(std::move(m));
        while (sender.pending() > 0)
            if (!sender.pump(Clock::now()))
                inbox.waitPop(Millis(1));
        FetchResult r;
        r.error = std::move(error) + (hint.empty() ? "" : ". " + hint);
        return r;
    };

    enqueue(selector->start());
    auto deadline = Clock::now() + timeout;
    for (bool done = false; !done;)
    {
        sender.pump(Clock::now());
        // Waiting for an answer starts when everything has been sent.
        if (sender.pending() > 0)
            deadline = Clock::now() + timeout;
        else if (Clock::now() >= deadline)
            return fail("the synth stopped answering while selecting the voice");
        const auto m = inbox.waitPop(Millis(5));
        if (!m)
            continue;
        auto step = selector->feed(*m);
        if (!step.error.empty())
            return fail(std::move(step.error));
        enqueue(std::move(step.send));
        done = step.done;
    }
    auto after = fetchEditBuffer(driver, sender, inbox, timeout);
    if (after.patch && !selector->succeeded(*after.patch))
        return fail("the synth did not load the voice");
    return after;
}

struct NoDumpError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Decodes saved SysEx, e.g. a .syx file: all its voices, single or in banks, in
// file order. Throws if a dump is damaged or if there is no complete one for this
// driver (including its channel).
inline std::vector<Patch> decodeVoices(const SynthDriver &driver, std::span<const std::uint8_t> sysex)
{
    SysexInbox messages;
    messages.push(sysex);
    std::vector<Patch> voices;
    auto single = driver.makeReceiver();
    const auto bank = driver.makeBankReceiver();
    while (const auto m = messages.waitPop(Millis(0)))
    {
        auto step = single->feed(*m);
        if (!step.consumed)
            step = bank->feed(*m);
        if (!step.error.empty())
            throw std::runtime_error(step.error);
        if (step.patch)
        {
            voices.push_back(std::move(*step.patch));
            single = driver.makeReceiver();
        }
        for (auto &p : step.bank)
            voices.push_back(std::move(p));
    }
    if (voices.empty())
        throw NoDumpError("no complete voice dump found");
    return voices;
}

// channel: 0-15. deviceId: only for synths that have one, see DeviceDescription::deviceIds.
using DriverFactory = std::function<std::unique_ptr<SynthDriver>(int channel, int deviceId)>;

// Same, for a file that may come from a synth on any channel. Receivers take all device ids.
inline std::vector<Patch> decodeVoicesFromAnyDevice(const DriverFactory &makeDriver,
                                                    std::span<const std::uint8_t> sysex)
{
    for (int channel = 0; channel < 16; ++channel)
        try
        {
            return decodeVoices(*makeDriver(channel, 0), sysex);
        } catch (const NoDumpError &)
        {}
    throw NoDumpError("no complete voice dump found");
}

// Reads a value as the user sees it (a label, or a number including
// displayOffset) and returns the raw value. With a scale the number is in its unit, which can
// be left out, and the nearest value is taken.
inline int parseDisplayValue(const ParameterDef &p, std::string_view text, const Scale *scale)
{
    const auto lower = [](std::string_view s) {
        std::string out(s);
        for (auto &c : out)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    if (!p.labels.empty())
    {
        std::string choices;
        for (std::size_t i = 0; i < p.labels.size(); ++i)
        {
            if (lower(p.labels[i]) == lower(text))
                return p.valueOfLabel(i);
            choices += (i ? ", " : "") + p.labels[i];
        }
        throw std::invalid_argument(p.id + " must be one of: " + choices);
    }
    for (const auto &[raw, name] : p.names)
        if (p.accepts(raw) && lower(name) == lower(text))
            return raw;
    if (scale)
    {
        std::string number = lower(text);
        std::replace(number.begin(), number.end(), ',', '.');
        double value = 0;
        const auto [end, ec] = std::from_chars(number.data(), number.data() + number.size(), value);
        std::string_view unit(end, static_cast<std::size_t>(number.data() + number.size() - end));
        while (unit.starts_with(' '))
            unit.remove_prefix(1);
        if (ec != std::errc{} || !lower(scale->unit).starts_with(unit) || !(value >= scale->values.front()) ||
            value > scale->values.back())
            throw std::invalid_argument(p.id + " must be from " + scale->text(0) + " to " +
                                        scale->text(static_cast<int>(scale->values.size()) - 1));
        return scale->nearest(value);
    }
    int shown = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), shown);
    if (ec != std::errc{} || end != text.data() + text.size() || shown < p.min + p.displayOffset ||
        shown > p.max + p.displayOffset)
        throw std::invalid_argument(p.id + " must be a number from " + p.display(p.min) + " to " + p.display(p.max));
    return shown - p.displayOffset;
}
inline int parseDisplayValue(const ParameterDef &p, std::string_view text)
{
    return parseDisplayValue(p, text, p.scale.get());
}

} // namespace synth
