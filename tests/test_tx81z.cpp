// Round-trip test against simulated messages; needs no hardware.
#include <fstream>
#include <iostream>
#include <set>

#include "devices/yamaha4op_driver.hpp"
#include "devices/yamaha4op_fm.hpp"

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

struct FakeTransport : MidiTransport {
    std::vector<Bytes> sent;
    void send(std::span<const std::uint8_t> m) override
    {
        sent.emplace_back(m.begin(), m.end());
    }
};

int main(int argc, char **argv)
{
    std::ifstream in(argc > 1 ? argv[1] : "tx81z.json");
    auto device = std::make_shared<const DeviceDescription>(DeviceDescription::fromJson(nlohmann::json::parse(in)));

    DriverRegistry registry;
    registry.add("yamaha4op", [](auto d, int ch, int) { return std::make_unique<Yamaha4OpDriver>(std::move(d), ch); });
    auto driver = registry.create(device, 0);

    // No two parameters may share a byte.
    std::set<std::pair<std::string, std::size_t>> used;
    for (const auto &p : device->parameters)
        CHECK(used.emplace(p.block, p.offset).second);

    // The factory names must fit in a voice.
    for (const auto &b : device->banks)
        for (const auto &name : b.voices)
            CHECK(!name.empty() && name.size() <= device->patchName.length);

    Patch patch(device);
    patch.setName("LatelyTest");
    patch.set("op1.level", 99);
    patch.set("op1.waveform", 4);
    patch.set("algorithm", 4);
    CHECK(device->parameter("algorithm").display(4) == "5");
    CHECK(device->parameter("op1.waveform").display(4) == "W5");

    // Dump out, dump in.
    const auto dump = driver->encodeEditBuffer(patch);
    CHECK(dump.size() == 2 && dump[0].size() == 41 && dump[1].size() == 101);
    auto rx = driver->makeReceiver();
    CHECK(!rx->feed(dump[0]).patch);
    const auto result = rx->feed(dump[1]);
    CHECK(result.patch && result.patch->name() == "LatelyTest");
    CHECK(result.patch->block("vced") == patch.block("vced"));
    CHECK(result.patch->block("aced") == patch.block("aced"));

    // Corruption and truncation are reported.
    auto bad = dump[1];
    bad[20] ^= 1;
    CHECK(driver->makeReceiver()->feed(bad).error == "checksum error");
    bad = dump[1];
    bad.erase(bad.begin() + 20);
    CHECK(driver->makeReceiver()->feed(bad).error == "truncated dump");

    // Live edit: VCED parameter 39+10, value 99.
    const auto &level = device->parameter("op1.level");
    CHECK((driver->encodeParameterChange(patch, level) == Bytes{0xF0, 0x43, 0x10, 0x12, 49, 99, 0xF7}));

    // Pacing and coalescing.
    FakeTransport port;
    PacedSender sender(port, device->messageGap);
    const auto t0 = Clock::now();
    sender.enqueue(dump[1]);
    for (int v = 0; v <= 99; ++v)
    {
        patch.set(level, v);
        sender.enqueue(driver->encodeParameterChange(patch, level), level.id);
    }
    CHECK(sender.pending() == 2);
    CHECK(sender.pump(t0));
    CHECK(!sender.pump(t0 + Millis(80))); // 101 bytes = 32 ms wire time + 50 ms gap
    CHECK(sender.pump(t0 + Millis(83)));
    CHECK(port.sent.back()[5] == 99);

    // FM: the manual's text, example display and ranges.
    using namespace fm;
    CHECK(algorithms()[0].carriers == std::vector{1});
    CHECK(algorithms()[4].links.size() == 2 && algorithms()[4].links[0].from == 4 && algorithms()[4].links[0].to == 3);
    CHECK(algorithms()[5].links.size() == 3 && algorithms()[5].carriers.size() == 3);
    CHECK(algorithms()[7].links.empty() && algorithms()[7].carriers.size() == 4);
    for (const auto &a : algorithms())
        for (int op = 1; op <= 4; ++op) // either heard or modulating
        {
            CHECK(a.isCarrier(op) !=
                  std::any_of(a.links.begin(), a.links.end(), [&](const auto &l) { return l.from == op; }));
            for (const auto &l : a.links) // modulators are drawn above
                CHECK(l.from != op ||
                      a.places[static_cast<std::size_t>(op - 1)][1] > a.places[static_cast<std::size_t>(l.to - 1)][1]);
        }
    CHECK(ratio(0, 0) == 0.5);
    CHECK(ratio(4, 0) == 1);
    CHECK(std::abs(ratio(63, 15) - 27.57) < 0.005);
    for (int i = 1; i < 64; ++i)
        CHECK(ratio(i, 0) > ratio(i - 1, 0));
    CHECK(fixedFrequency(0, 0, 0) == 8 && fixedFrequency(63, 15, 0) == 255);
    CHECK(fixedFrequency(0, 0, 7) == 1024 && fixedFrequency(63, 15, 7) == 32640);
    CHECK(std::abs(waveform(0, 0.25) - 1) < 1e-9 && std::abs(waveform(0, 0.75) + 1) < 1e-9);
    CHECK(waveform(2, 0.75) == 0 && waveform(6, 0.375) > 0.99);

    std::cout << "OK: " << device->parameters.size() << " parameters\n";
}
