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
                partial_.assign(1, b);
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
                partial_.push_back(b);
        }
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
    std::deque<Bytes> complete_;
};

struct FetchResult {
    std::optional<Patch> patch;
    std::vector<Bytes> dump;   // the messages that made up the patch, as received
    std::size_t unrelated = 0; // SysEx that was not part of the dump
    std::string error;         // set when patch is empty
};

// Requests the edit buffer and blocks until it is complete, fails or times out.
// Messages already queued in the sender go out first.
inline FetchResult fetchEditBuffer(const SynthDriver &driver, PacedSender &sender, SysexInbox &inbox, Millis timeout)
{
    FetchResult r;
    while (sender.pending() > 0)
        if (!sender.pump(Clock::now()))
            inbox.waitPop(Millis(1));
    inbox.clear();
    const auto receiver = driver.makeReceiver();
    for (auto &m : driver.requestEditBuffer())
        sender.enqueue(std::move(m));

    const auto deadline = Clock::now() + timeout;
    while (Clock::now() < deadline)
    {
        sender.pump(Clock::now());
        const auto m = inbox.waitPop(Millis(5));
        if (!m)
            continue;
        auto step = receiver->feed(*m);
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
        if (step.patch)
        {
            r.patch = std::move(step.patch);
            return r;
        }
    }
    r.error = "timed out";
    return r;
}

// Loads a stored voice into the edit buffer and reads it. If that fails, the edit
// buffer and the synth's settings are put back as they were.
inline FetchResult selectVoice(const SynthDriver &driver, PacedSender &sender, SysexInbox &inbox, std::size_t bank,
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

// Decodes saved SysEx, e.g. a .syx file holding one dump. Throws if the data has
// no complete, valid dump for this driver (including its channel).
inline Patch decodeDump(const SynthDriver &driver, std::span<const std::uint8_t> sysex)
{
    SysexInbox messages;
    messages.push(sysex);
    const auto receiver = driver.makeReceiver();
    while (const auto m = messages.waitPop(Millis(0)))
    {
        auto step = receiver->feed(*m);
        if (!step.error.empty())
            throw std::runtime_error(step.error);
        if (step.patch)
            return std::move(*step.patch);
    }
    throw NoDumpError("no complete voice dump found");
}

using DriverFactory = std::function<std::unique_ptr<SynthDriver>(int deviceId)>;

// Same, for a file that may come from a synth on any device id (channel).
inline Patch decodeDumpFromAnyDevice(const DriverFactory &makeDriver, std::span<const std::uint8_t> sysex)
{
    for (int id = 0; id < 16; ++id)
        try
        {
            return decodeDump(*makeDriver(id), sysex);
        } catch (const NoDumpError &)
        {}
    throw NoDumpError("no complete voice dump found");
}

// Reads a value as the user sees it (a label, or a number including
// displayOffset) and returns the raw value.
inline int parseDisplayValue(const ParameterDef &p, std::string_view text)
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
                return p.min + static_cast<int>(i);
            choices += (i ? ", " : "") + p.labels[i];
        }
        throw std::invalid_argument(p.id + " must be one of: " + choices);
    }
    int shown = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), shown);
    if (ec != std::errc{} || end != text.data() + text.size() || shown < p.min + p.displayOffset ||
        shown > p.max + p.displayOffset)
        throw std::invalid_argument(p.id + " must be a number from " + p.display(p.min) + " to " + p.display(p.max));
    return shown - p.displayOffset;
}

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

} // namespace synth
