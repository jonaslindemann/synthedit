// Tests request/reply handling against a simulated TX81Z; needs no hardware.
#include <fstream>
#include <iostream>

#include "fake_tx81z.hpp"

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

    // Select stored voices: by plain program change, and through a borrowed table
    // entry for bank D or if the user's settings do not lead there.
    using Mode = FakeTx81z::Mode;
    const auto select = [&](std::size_t bank, int number) {
        return selectVoice(driver, sender, inbox, bank, number, Millis(120));
    };
    for (const auto mode : {Mode::Play, Mode::Performance, Mode::Edit, Mode::Utility})
    {
        synth.mode = mode;
        const auto r = select(1, 4);
        CHECK(r.patch && r.patch->name() == "A5" && synth.mode == Mode::Play);
    }
    const auto factoryTable = synth.table;
    auto picked = select(4, 31);
    CHECK(picked.patch && picked.patch->name() == "D32" && synth.mode == Mode::Play);
    CHECK(synth.table == factoryTable && synth.system[3] == 1);
    for (const auto programChange : std::initializer_list<std::uint8_t>{0, 1, 2})
    {
        synth.system[3] = programChange;
        synth.table.fill(0);
        synth.table[127] = 143;
        const auto userTable = synth.table;
        picked = select(0, 6);
        CHECK(picked.patch && picked.patch->name() == "I7" && synth.mode == Mode::Play);
        CHECK(synth.table == userTable && synth.system[3] == programChange);
    }

    // When it fails, the edit buffer and the settings are as before.
    const auto unchanged = [&, table = synth.table, was = synth.patch] {
        return synth.table == table && synth.system[3] == 2 && differences(synth.patch, was).empty();
    };
    synth.tableLocked = true;
    picked = select(1, 0);
    CHECK(!picked.patch && picked.error.find("did not accept") != std::string::npos && unchanged());
    CHECK(picked.error.find("P. Change is ind") != std::string::npos);
    CHECK(picked.error.find("D16") != std::string::npos);
    synth.tableLocked = false;
    synth.ignoresProgramChanges = true;
    picked = select(1, 0);
    CHECK(!picked.patch && picked.error == "the synth did not load the voice" && unchanged());
    synth.ignoresProgramChanges = false;
    for (int answers = 0; answers < 8; ++answers) // it stops answering at any point
    {
        synth.answersLeft = answers;
        picked = select(1, 0);
        CHECK(!picked.patch && synth.table[127] == 143 && synth.system[3] == 2);
        CHECK(answers == 7 || unchanged());
        synth.answersLeft = 1000;
    }

    // Damaged, incomplete, wrong-channel and empty files are refused.
    using Error = std::runtime_error;
    auto bad = file;
    bad[60] ^= 1;
    CHECK(throws<Error>([&] { decodeDump(driver, bad); }));
    CHECK(throws<Error>([&] { decodeDump(driver, std::span(file).first(41)); }));
    CHECK(throws<Error>([&] { decodeDump(Yamaha4OpDriver(device, 3), file); }));
    CHECK(throws<Error>([&] { decodeDump(driver, Bytes{}); }));

    // ... unless any channel will do.
    const DriverFactory anyDriver = [&](int id) { return std::make_unique<Yamaha4OpDriver>(device, id); };
    CHECK(differences(decodeDumpFromAnyDevice(anyDriver, file), loaded).empty());
    CHECK(throws<Error>([&] { decodeDumpFromAnyDevice(anyDriver, bad); }));
    CHECK(throws<NoDumpError>([&] { decodeDumpFromAnyDevice(anyDriver, std::span(file).first(41)); }));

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
