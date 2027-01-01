// Tests request/reply handling against a simulated TX81Z; needs no hardware.
#include <fstream>
#include <iostream>

#include "midi_session.hpp"
#include "yamaha4op_driver.hpp"

#define CHECK(x)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(x))                                                                                                      \
        {                                                                                                              \
            std::cerr << "FAILED line " << __LINE__ << ": " #x "\n";                                                   \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (0)

using namespace synth;

// Answers dump requests in small pieces with active sensing in between, and
// applies parameter changes.
struct FakeTx81z : MidiTransport {
    Yamaha4OpDriver driver;
    Patch patch;
    SysexInbox &inbox;
    bool silent = false, corrupt = false, acedOnly = false;

    FakeTx81z(std::shared_ptr<const DeviceDescription> d, int channel, SysexInbox &i)
        : driver(d, channel), patch(d), inbox(i)
    {}

    void send(std::span<const std::uint8_t> m) override
    {
        if (silent)
            return;
        const auto request = driver.requestEditBuffer().front();
        if (std::equal(m.begin(), m.end(), request.begin(), request.end()))
        {
            auto dump = driver.encodeEditBuffer(patch);
            if (corrupt)
                dump[1][20] ^= 1;
            if (acedOnly)
                dump.pop_back();
            for (const auto &message : dump)
                for (std::size_t i = 0; i < message.size(); i += 16)
                {
                    inbox.push(std::span(message).subspan(i, std::min<std::size_t>(16, message.size() - i)));
                    inbox.push(Bytes{0xFE});
                }
        }
        else if (m.size() == 41) // ACED dump
            patch.setBlock("aced", m.subspan(16, 23));
        else if (m.size() == 101) // VCED dump
            patch.setBlock("vced", m.subspan(6, 93));
        else if (m.size() == 7 && (m[3] == 0x12 || m[3] == 0x13))
        {
            const std::string block = m[3] == 0x12 ? "vced" : "aced";
            auto data = patch.block(block);
            data.at(m[4]) = m[5];
            patch.setBlock(block, data);
        }
    }
};

template <typename E = std::invalid_argument, typename F> bool throws(F f)
{
    try
    {
        f();
    } catch (const E &)
    {
        return true;
    }
    return false;
}

int main(int argc, char **argv)
{
    std::ifstream in(argc > 1 ? argv[1] : "tx81z.json");
    auto device = std::make_shared<const DeviceDescription>(DeviceDescription::fromJson(nlohmann::json::parse(in)));

    // Reassembly: stray data, an aborted message, then two in one buffer.
    SysexInbox inbox;
    inbox.push(Bytes{0x01, 0xF7, 0xF0, 0x01, 0x90, 0x40, 0x40, 0xF0, 0x02, 0xF8, 0xF7, 0xF0, 0x03, 0xF7});
    CHECK((inbox.waitPop(Millis(0)) == Bytes{0xF0, 0x02, 0xF7}));
    CHECK((inbox.waitPop(Millis(0)) == Bytes{0xF0, 0x03, 0xF7}));
    CHECK(!inbox.waitPop(Millis(0)));

    // Values are entered as displayed.
    CHECK(parseDisplayValue(device->parameter("algorithm"), "5") == 4);
    CHECK(parseDisplayValue(device->parameter("op1.detune"), "-3") == 0);
    CHECK(parseDisplayValue(device->parameter("op1.waveform"), "w5") == 4);
    CHECK(throws([&] { parseDisplayValue(device->parameter("algorithm"), "0"); }));
    CHECK(throws([&] { parseDisplayValue(device->parameter("algorithm"), "9"); }));
    CHECK(throws([&] { parseDisplayValue(device->parameter("op1.level"), "5x"); }));
    CHECK(throws([&] { parseDisplayValue(device->parameter("op1.waveform"), "W9"); }));

    const Yamaha4OpDriver driver(device, 2);
    FakeTx81z synth(device, 2, inbox);
    synth.patch.setName("LatelyTest");
    PacedSender sender(synth, Millis(5));

    // Read, change one parameter in each block, read back.
    auto before = fetchEditBuffer(driver, sender, inbox, Millis(2000));
    CHECK(before.patch && before.patch->name() == "LatelyTest");
    CHECK(before.dump == driver.encodeEditBuffer(synth.patch));
    for (const auto *id : {"op1.level", "op1.waveform"})
    {
        auto wanted = *before.patch;
        wanted.set(id, 6);
        CHECK(differences(*before.patch, wanted).size() == 1);
        sender.enqueue(driver.encodeParameterChange(wanted, device->parameter(id)));
        const auto after = fetchEditBuffer(driver, sender, inbox, Millis(2000));
        CHECK(after.patch && differences(wanted, *after.patch).empty());
        before = after;
    }

    // Save a voice to a file image, load it and send it over a different one.
    Bytes file;
    for (const auto &m : before.dump)
        file.insert(file.end(), m.begin(), m.end());
    const auto loaded = decodeDump(driver, file);
    CHECK(differences(loaded, *before.patch).empty());
    synth.patch = Patch(device);
    for (auto &m : driver.encodeEditBuffer(loaded))
        sender.enqueue(std::move(m));
    const auto sent = fetchEditBuffer(driver, sender, inbox, Millis(2000));
    CHECK(sent.patch && sent.patch->name() == "LatelyTest" && differences(loaded, *sent.patch).empty());

    // Damaged, incomplete, wrong-channel and empty files are refused.
    using Error = std::runtime_error;
    auto bad = file;
    bad[60] ^= 1;
    CHECK(throws<Error>([&] { decodeDump(driver, bad); }));
    CHECK(throws<Error>([&] { decodeDump(driver, std::span(file).first(41)); }));
    CHECK(throws<Error>([&] { decodeDump(Yamaha4OpDriver(device, 3), file); }));
    CHECK(throws<Error>([&] { decodeDump(driver, Bytes{}); }));

    // Failures are told apart.
    synth.corrupt = true;
    CHECK(fetchEditBuffer(driver, sender, inbox, Millis(2000)).error == "checksum error");
    synth.corrupt = false;
    synth.acedOnly = true;
    auto failed = fetchEditBuffer(driver, sender, inbox, Millis(100));
    CHECK(!failed.patch && failed.error == "timed out" && failed.dump.size() == 1);
    synth.silent = true;
    failed = fetchEditBuffer(driver, sender, inbox, Millis(100));
    CHECK(!failed.patch && failed.error == "timed out" && failed.dump.empty());

    std::cout << "OK\n";
}
