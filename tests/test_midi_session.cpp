// Tests request/reply handling against a simulated TX81Z; needs no hardware.
#include <fstream>
#include <iostream>
#include <thread>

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
    const auto voices = decodeVoices(driver, file);
    CHECK(voices.size() == 1);
    const auto loaded = voices[0];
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
        return selectVoice(driver, sender, inbox, device->banks.at(bank), number, Millis(120));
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
    CHECK(throws<Error>([&] { decodeVoices(driver, bad); }));
    CHECK(throws<Error>([&] { decodeVoices(driver, std::span(file).first(41)); }));
    CHECK(throws<Error>([&] { decodeVoices(Yamaha4OpDriver(device, 3), file); }));
    CHECK(throws<Error>([&] { decodeVoices(driver, Bytes{}); }));

    // ... unless any channel will do.
    const DriverFactory anyDriver = [&](int ch, int) { return std::make_unique<Yamaha4OpDriver>(device, ch); };
    CHECK(differences(decodeVoicesFromAnyDevice(anyDriver, file).at(0), loaded).empty());
    CHECK(throws<Error>([&] { decodeVoicesFromAnyDevice(anyDriver, bad); }));
    CHECK(throws<NoDumpError>([&] { decodeVoicesFromAnyDevice(anyDriver, std::span(file).first(41)); }));

    // A bank, each parameter at its maximum in a voice of its own and everything the
    // description leaves out (sustain, portamento, chorus, pitch EG) in the others.
    std::vector<Patch> packed;
    for (const auto &p : device->parameters)
    {
        packed.emplace_back(device);
        packed.back().setName(p.id);
        packed.back().set(p, p.max);
    }
    for (const std::size_t i : {68, 69, 70, 87, 88, 89, 90, 91, 92})
    {
        packed.emplace_back(device);
        auto vced = packed.back().block("vced");
        vced[i] = i < 71 ? 1 : 99;
        packed.back().setBlock("vced", vced);
    }
    while (packed.size() % 32 != 0)
        packed.emplace_back(device);
    Bytes banks;
    for (std::size_t i = 0; i < packed.size(); i += 32)
    {
        const auto first = packed.begin() + static_cast<std::ptrdiff_t>(i);
        const auto m = FakeTx81z::packBank({first, first + 32}, 2);
        CHECK(m.size() == 4104);
        banks.insert(banks.end(), m.begin(), m.end());
    }
    auto unpacked = decodeVoices(driver, banks);
    CHECK(unpacked.size() == packed.size());
    for (std::size_t i = 0; i < packed.size(); ++i)
        CHECK(differences(packed[i], unpacked[i]).empty());
    for (std::size_t i = 0; i < packed.size(); i += 32) // and back, byte for byte
    {
        const auto first = packed.begin() + static_cast<std::ptrdiff_t>(i);
        CHECK(driver.encodeBank(0, {first, first + 32}).at(0) == FakeTx81z::packBank({first, first + 32}, 2));
    }
    CHECK(throws([&] { driver.encodeBank(1, {packed.begin(), packed.begin() + 32}); }));
    CHECK(throws([&] { driver.encodeBank(0, {packed.begin(), packed.begin() + 31}); }));

    // Files may mix banks and single voices.
    auto mixed = file;
    mixed.insert(mixed.end(), banks.begin(), banks.begin() + 4104);
    mixed.insert(mixed.end(), file.begin(), file.end());
    unpacked = decodeVoicesFromAnyDevice(anyDriver, mixed);
    CHECK(unpacked.size() == 34 && differences(unpacked.front(), loaded).empty());
    CHECK(differences(unpacked.back(), loaded).empty() && differences(unpacked[1], packed[0]).empty());
    bad = mixed;
    bad[1000] ^= 1;
    CHECK(throws<Error>([&] { decodeVoices(driver, bad); }));
    bad = banks;
    bad.erase(bad.begin() + 1000);
    CHECK(throws<Error>([&] { decodeVoices(driver, bad); }));

    // Reading the internal bank leaves the edit buffer alone.
    const auto edited = synth.patch;
    auto bank = fetchBank(driver, sender, inbox, 0, Millis(2000));
    CHECK(bank.error.empty() && bank.bank.size() == 32 && bank.dump.size() == 1);
    for (int i = 0; i < 32; ++i)
        CHECK(differences(bank.bank[static_cast<std::size_t>(i)], synth.stored(i)).empty());
    CHECK(differences(edited, synth.patch).empty());
    CHECK(throws([&] { fetchBank(driver, sender, inbox, 1, Millis(100)); }));
    synth.corrupt = true;
    CHECK(fetchBank(driver, sender, inbox, 0, Millis(2000)).error == "checksum error");
    synth.corrupt = false;

    // Fill the bank with its first voice; a protected memory is noticed.
    Patch init(device);
    init.setName("INIT VOICE");
    for (const auto *id : {"op1.release", "op2.release", "op3.release", "op4.release"})
        init.set(id, 15);
    std::vector<Patch> mostlyDamaged(32, Patch(device));
    CHECK(throws<Error>([&] { filledWithFirst(mostlyDamaged); }));
    CHECK(throws<Error>([&] { filledWithFirst({}); }));
    mostlyDamaged[0] = init;
    const auto filled = filledWithFirst(mostlyDamaged);
    CHECK(filled.size() == 32 && differences(filled[31], init).empty());
    synth.memoryProtect = true;
    bank = writeBank(driver, sender, inbox, 0, filled, Millis(300));
    CHECK(bank.error.find("Memory Protect") != std::string::npos && synth.bankDump.empty());
    synth.memoryProtect = false;
    bank = writeBank(driver, sender, inbox, 0, filled, Millis(300));
    CHECK(bank.error.empty() && bank.bank.size() == 32 && differences(bank.bank[31], init).empty());
    CHECK(synth.bankDump == FakeTx81z::packBank(filled, 2));

    // The timeout counts from the last data, as a bank may take longer than that.
    struct SlowSynth : MidiTransport {
        SysexInbox &inbox;
        Bytes dump;
        std::size_t stopAt;
        std::thread thread;
        SlowSynth(SysexInbox &i, Bytes d, std::size_t stop) : inbox(i), dump(std::move(d)), stopAt(stop)
        {}
        ~SlowSynth() override
        {
            if (thread.joinable())
                thread.join();
        }
        void send(std::span<const std::uint8_t>) override
        {
            if (thread.joinable())
                return;
            thread = std::thread([this] {
                for (std::size_t i = 0; i < stopAt; i += 256)
                {
                    std::this_thread::sleep_for(Millis(40));
                    inbox.push(std::span(dump).subspan(i, std::min<std::size_t>(256, dump.size() - i)));
                }
            });
        }
    };
    for (const std::size_t stopAt : {4104, 2048})
    {
        SlowSynth slow(inbox, {banks.begin(), banks.begin() + 4104}, stopAt);
        PacedSender slowSender(slow, Millis(0));
        bank = fetchBank(driver, slowSender, inbox, 0, Millis(300));
        CHECK(bank.bank.size() == (stopAt == 4104 ? 32u : 0u) && bank.incomplete == (stopAt != 4104));
    }

    // Damaged voices can be listed.
    Patch damaged(device);
    CHECK(countOutOfRange(damaged) == 4); // release rates start at 1
    CHECK(printable("a\x01\x7f b") == "a?? b");

    // Failures are told apart.
    synth.corrupt = true;
    CHECK(fetchEditBuffer(driver, sender, inbox, Millis(2000)).error == "checksum error");
    synth.corrupt = false;
    synth.acedOnly = true;
    auto failed = fetchEditBuffer(driver, sender, inbox, Millis(100));
    CHECK(!failed.patch && failed.error == "timed out" && failed.incomplete);
    synth.silent = true;
    failed = fetchEditBuffer(driver, sender, inbox, Millis(100));
    CHECK(!failed.patch && failed.error == "timed out" && !failed.incomplete);

    std::cout << "OK\n";
}
