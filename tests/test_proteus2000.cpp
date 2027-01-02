// Checks the Proteus 2000 messages against E-mu's specification, and the description against
// what a real synth reported, without a synth.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>

#include "fake_proteus2000.hpp"

using namespace synth;
using namespace synth::p2k;

#define CHECK(x)                                                                                                       \
    if (!(x))                                                                                                          \
    {                                                                                                                  \
        std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);                                                       \
        std::exit(1);                                                                                                  \
    }

namespace {

bool fails(PresetReceiver r, const Bytes &m)
{
    try
    {
        r.feed(m);
    } catch (const std::runtime_error &)
    {
        return true;
    }
    return false;
}

Bytes packet(int number, std::span<const std::uint8_t> data)
{
    Bytes m{0xF0, 0x18, 0x0F, 18, 0x55, 0x10, 0x04};
    m.push_back(number & 0x7F);
    m.push_back(number >> 7 & 0x7F);
    m.insert(m.end(), data.begin(), data.end());
    m.push_back(~std::accumulate(data.begin(), data.end(), 0) & 0x7F);
    m.push_back(0xF7);
    return m;
}

// Where the synth puts a parameter in a preset dump: seen on the real one, by comparing all
// values of a layer with its dump.
std::size_t offsetOf(int number, int layer)
{
    struct Section {
        int first, count, word;
    };
    for (const auto &s : {Section{915, 52, 0}, {1025, 19, 52}, {1153, 16, 71}, {1281, 20, 87}})
        if (number >= s.first && number < s.first + s.count)
            return 16 + 2 * static_cast<std::size_t>(s.word + number - s.first);
    for (const auto &s : {Section{1409, 31, 0}, {1537, 3, 31}, {1665, 10, 34}, {1793, 42, 44}, {1921, 72, 86}})
        if (number >= s.first && number < s.first + s.count)
            return 16 + 2 * static_cast<std::size_t>(107 + 158 * (layer - 1) + s.word + number - s.first);
    return 0;
}

using Device = std::shared_ptr<const DeviceDescription>;

void testDriver(const Device &device)
{
    SysexInbox inbox;
    const Proteus2000Driver driver(device, 18, 2);
    FakeProteus2000 synth(device, 18, 2, inbox);
    PacedSender sender(synth, Millis(0));
    const auto read = [&] { return fetchEditBuffer(driver, sender, inbox, Millis(300)); };
    const auto send = [&](std::vector<Bytes> messages) {
        for (auto &m : messages)
            sender.enqueue(std::move(m));
    };

    // One message selects the edit buffer and the layer, then edits.
    Patch wanted(device);
    wanted.set("layer3.pan", -2);
    CHECK((driver.encodeParameterChange(wanted, device->parameter("layer3.pan")) ==
           Bytes{0xF0, 0x18, 0x0F, 18, 0x55, 1, 6, 1, 7, 0x7F, 0x7F, 2, 7, 2, 0, 3, 11, 0x7E, 0x7F, 0xF7}));
    CHECK((driver.encodeParameterChange(wanted, device->parameter("arp.status")) ==
           Bytes{0xF0, 0x18, 0x0F, 18, 0x55, 1, 4, 1, 7, 0x7F, 0x7F, 1, 8, 0, 0, 0xF7}));

    // Every parameter: each edit must arrive where it belongs, and nowhere else.
    auto before = read();
    CHECK(before.patch && before.patch->name() == "usr:0" && before.dump.size() == 8);
    wanted = *before.patch;
    for (const auto &p : device->parameters)
    {
        const int value = p.values.empty() ? p.max : p.values.back();
        // Together with what the synth changes by itself.
        wanted = driver.edited(wanted, p, wanted.get(p) == value ? p.min : value);
        synth.send(driver.encodeParameterChange(wanted, p));
    }
    CHECK(differences(wanted, synth.patch).empty() && differences(wanted, synth.heard).empty());
    CHECK(synth.editsOfStoredPresets == 0);

    // The settings of the effect are sent again, because the synth may load others.
    synth.loadsLate = true;
    wanted = driver.edited(wanted, device->parameter("fxA.algorithm"), 7);
    enqueueEdit(driver, sender, wanted, device->parameter("fxA.algorithm"));
    const auto effect = read();
    CHECK(effect.patch && effect.patch->get("fxA.decay") != 64 && differences(wanted, *effect.patch).empty());

    // A whole preset, then an edit that must be heard.
    wanted.setName("sfx:Sent");
    send(driver.encodeEditBuffer(wanted));
    wanted.set("layer1.volume", -96);
    sender.enqueue(driver.encodeParameterChange(wanted, device->parameter("layer1.volume")));
    const auto after = read();
    CHECK(after.patch && differences(wanted, *after.patch).empty() && differences(wanted, synth.heard).empty());

    // Saved and loaded again, also as a dump with handshake.
    Bytes file, closed;
    for (auto m : after.dump)
    {
        file.insert(file.end(), m.begin(), m.end());
        m[6] -= 2;
        closed.insert(closed.end(), m.begin(), m.end());
    }
    file.insert(file.end(), closed.begin(), closed.end());
    const auto makeDriver = [&](int ch, int id) { return std::make_unique<Proteus2000Driver>(device, id, ch); };
    const auto loaded = decodeVoicesFromAnyDevice(makeDriver, file);
    CHECK(loaded.size() == 2 && differences(loaded[0], wanted).empty() && differences(loaded[1], wanted).empty());

    // Stored presets, in user memory and ROM.
    const auto get = [&](Bytes request, const auto &parse) {
        return ask(std::move(request), parse, sender, inbox, Millis(300));
    };
    const auto banks = get(driver.requestBanks(), [&](auto m) { return driver.parseBanks(m); });
    CHECK(banks && banks->size() == 13 && (*banks)[3].name == "User 3" && (*banks)[4].name == "Composer 0");
    CHECK((*banks)[11].rom == FakeProteus2000::kRom && (*banks)[11].first == 896 && (*banks)[11].size == 128);
    CHECK(Proteus2000Driver::banksOf({512, {{2, 1000, 1174}}})[11].size == 104);
    CHECK((*banks)[12].instruments && (*banks)[12].size == 1174 && !(*banks)[12].complete());
    const auto name = [&](std::size_t bank, int number) {
        const auto &b = banks->at(bank);
        return get(driver.requestVoiceName(b, number), [&](auto m) { return driver.parseVoiceName(m, b, number); });
    };
    CHECK(name(1, 72) == "usr:200" && name(11, 127) == "rom:1023" && name(1, 73) == "");
    CHECK(name(12, 0) == "None" && name(12, 1173) == "ins:1173");
    CHECK((presetSelection(18, 2, 4, 700) ==
           Bytes{0xF0, 0x18, 0x0F, 18, 0x55, 1, 6, 1, 1, 2, 0, 10, 1, 4, 0, 2, 1, 60, 5, 0xF7}));

    CHECK((fetchControllers(driver, sender, inbox, 12, Millis(300)) ==
           std::vector<int>{31, 32, 33, 34, 35, 36, 37, 38, 46, 47, 48, 49}));

    const Proteus2000Driver selecting(device, 18, 2);
    const auto select = [&](std::size_t bank, int number) {
        return selectVoice(selecting, sender, inbox, banks->at(bank), number, Millis(300));
    };
    auto r = select(1, 72);
    CHECK(r.patch && r.patch->name() == "usr:200" && synth.heard.name() == "usr:200");
    r = select(11, 127);
    CHECK(r.patch && r.patch->name() == "rom:1023");

    // Failures: the edit buffer is as before.
    r = select(0, 5);
    CHECK(!r.patch && r.error.find("no such preset") != std::string::npos && synth.patch.name() == "rom:1023");
    synth.ignoresSelection = true;
    r = select(0, 0);
    CHECK(!r.patch && r.error.find("channel 3") != std::string::npos && synth.patch.name() == "rom:1023");
    synth.corrupt = true;
    CHECK(read().error.find("checksum") != std::string::npos);
    synth.corrupt = false;
    synth.losesPacket = true;
    CHECK(read().error.find("missing") != std::string::npos);
    synth.losesPacket = false;
    CHECK(read().patch);
    synth.silent = true;
    r = read();
    CHECK(r.error == "timed out" && !r.incomplete);
}

// A preset with other sizes, as from a Proteus 2500, must not be taken for one of ours.
void testOtherModel(const Device &device)
{
    PresetDump other;
    other.counts = {56, 19, 16, 20, 4, 31, 3, 10, 42, 72};
    other.data.assign(other.expectedSize(), 0);
    const auto receiver = Proteus2000Driver(device, 0).makeReceiver();
    DumpReceiver::Result last;
    for (const auto &m : encodeForEditBuffer(0, other))
        last = receiver->feed(m);
    CHECK(!last.patch && last.error.find("another model") != std::string::npos);
}

void testDescription(const Device &device, const char *ranges)
{
    std::map<int, std::pair<int, int>> reported;
    std::ifstream file(ranges);
    for (std::string line; std::getline(file, line);)
    {
        int id = 0, min = 0, max = 0;
        if (std::istringstream(line) >> id >> min >> max)
            reported[id] = {min, max};
    }
    CHECK(reported.size() == 107 + 158);

    // Lists with gaps: the synth only gives their limits. The others depend on the installed
    // ROMs or, for the delay of effect B, on the algorithm.
    const auto differs = [](int number) {
        return number == 928 || number == 1027 || number == 1281 || number == 1290 || number == 1409 || number == 1163;
    };
    std::set<std::size_t> used;
    for (const auto &p : device->parameters)
    {
        const int layer = p.id.starts_with("layer") ? p.id[5] - '0' : 0;
        CHECK(p.size == 2 && p.number > 0 && p.offset == offsetOf(p.number, layer));
        CHECK((layer > 0) == (p.number >= 1409));
        CHECK(used.insert(p.offset).second);
        const auto [min, max] = reported.at(p.number);
        if (!p.values.empty())
        {
            CHECK(p.min >= min && p.max <= max);
        }
        else if (!differs(p.number) && (p.min != min || p.max != max))
        {
            std::printf("FAIL %s: %d to %d, reported %d to %d\n", p.id.c_str(), p.min, p.max, min, max);
            std::exit(1);
        }
        CHECK(std::set(p.labels.begin(), p.labels.end()).size() == p.labels.size());
        CHECK(std::set(p.values.begin(), p.values.end()).size() == p.values.size());
    }
    CHECK(used.size() == 107 + 4 * 157); // the whole preset but the name

    Patch patch(device);
    const auto &volume = device->parameter("layer3.volume");
    patch.set(volume, -96);
    CHECK(patch.get(volume) == -96 && patch.block("preset")[volume.offset] == 0x20);
    CHECK(patch.block("preset")[volume.offset + 1] == 0x7F);
    CHECK(device->parameter("layer4.cord24.amount").offset == 1492);
    CHECK(device->parameter("layer2.cord6.source").group == "Cord 6");

    const auto &filter = device->parameter("layer1.filter.type");
    CHECK(filter.labels.size() == 51 && filter.display(127) == "Off" && filter.display(163) == "KlangKling 12 SFX");
    CHECK(filter.display(3) == "3" && !filter.accepts(3) && filter.accepts(0));
    CHECK(parseDisplayValue(filter, "off") == 127);
    const auto &rate = device->parameter("layer1.lfo1.rate");
    CHECK(rate.display(-25) == "8/1" && rate.display(-1) == "1/32" && rate.display(0) == "0");
    CHECK(parseDisplayValue(rate, "1/4") == -10 && parseDisplayValue(rate, "64") == 64);
    CHECK(device->parameter("layer1.keyHigh").display(127) == "G8");

    // Units, computed as the specification does.
    const auto &frequency = device->parameter("layer2.filter.frequency"),
               &type = device->parameter("layer2.filter.type");
    const auto shown = [&](int t, int raw) {
        patch.set(type, t);
        patch.set(frequency, raw);
        return patch.display(frequency);
    };
    struct Table {
        int type, top, factor;
    };
    for (const auto &t : {Table{0, 20000, 1002},
                          {1, 20000, 1002},
                          {2, 20000, 1002},
                          {8, 18000, 1003},
                          {9, 18000, 1003},
                          {16, 10000, 1006},
                          {18, 10000, 1006},
                          {34, 10000, 1006}})
        for (int raw = 255, hz = t.top; raw >= 0; --raw, hz = hz * t.factor / 1024)
        {
            const auto text = shown(t.type, raw);
            CHECK(text == std::to_string(hz) + " Hz");
            CHECK(parseDisplayValue(frequency, text, patch.scaleOf(frequency)) == raw);
        }
    CHECK(shown(127, 100) == "100" && shown(80, 100) == "100" && shown(163, 100) == "100");
    CHECK(parseDisplayValue(frequency, "100", patch.scaleOf(frequency)) == 100);
    const auto refuses = [](const ParameterDef &p, const char *text, const Scale *scale) {
        try
        {
            parseDisplayValue(p, text, scale);
        } catch (const std::invalid_argument &)
        {
            return true;
        }
        return false;
    };
    const auto *hz = frequency.scaleFor(0);
    CHECK(parseDisplayValue(frequency, "1000", hz) == 118 && parseDisplayValue(frequency, "58.9hz", hz) == 1);
    for (const char *text : {"56", "20001", "", "Hz", "100 s", "100 Hzz", "nan"})
        CHECK(refuses(frequency, text, hz));
    const auto &glide = device->parameter("layer1.glideRate");
    CHECK(glide.display(0) == "0.000 s/oct" && glide.display(24) == "0.050 s/oct");
    CHECK(glide.display(48) == "0.208 s/oct" && glide.display(127) == "32.738 s/oct");
    for (int raw = 0; raw <= 127; ++raw)
        CHECK(parseDisplayValue(glide, glide.display(raw)) == raw);
    CHECK(parseDisplayValue(glide, "0,05 s") == 24 && refuses(glide, "33", glide.scale.get()));

    bool refused = false;
    try
    {
        patch.set(filter, 3);
    } catch (const std::out_of_range &)
    {
        refused = true;
    }
    CHECK(refused);
}

} // namespace

int main(int argc, char **argv)
{
    CHECK(argc == 3);
    std::ifstream in(argv[1]);
    const auto device =
        std::make_shared<const DeviceDescription>(DeviceDescription::fromJson(nlohmann::json::parse(in)));
    testDescription(device, argv[2]);
    testDriver(device);
    testOtherModel(device);

    CHECK((identityRequest(18) == Bytes{0xF0, 0x7E, 18, 6, 1, 0xF7}));
    CHECK((configurationRequest(18) == Bytes{0xF0, 0x18, 0x0F, 18, 0x55, 0x0A, 0xF7}));
    CHECK((presetRequest(18, kEditBuffer, 0) == Bytes{0xF0, 0x18, 0x0F, 18, 0x55, 0x11, 4, 0x7F, 0x7F, 0, 0, 0xF7}));
    CHECK((nameRequest(18, ObjectType::Instrument, 300, 13) ==
           Bytes{0xF0, 0x18, 0x0F, 18, 0x55, 0x0C, 2, 44, 2, 13, 0, 0xF7}));

    const auto id = parseIdentity(Bytes{0xF0, 0x7E, 18, 6, 2, 0x18, 4, 4, 3, 0, '2', '.', '2', '6', 0xF7});
    CHECK(id && id->deviceId == 18 && id->member == 3 && id->version == "2.26");

    const Bytes config{0xF0, 0x18, 0x0F, 18, 0x55, 9, 2, 0, 4, 1, 6, 13, 0, 0, 4, 100, 9, 0xF7};
    const auto c = parseConfiguration(config);
    CHECK(c && c->userPresets == 512 && c->roms.size() == 1);
    CHECK(c->roms[0].id == 13 && c->roms[0].presets == 512 && c->roms[0].instruments == 1252);
    CHECK(!parseConfiguration(std::span(config).first(12)));
    auto truncated = config;
    truncated.erase(truncated.end() - 3, truncated.end() - 1);
    CHECK(!parseConfiguration(truncated));

    Bytes name{0xF0, 0x18, 0x0F, 18, 0x55, 0x0B, 1, 5, 0, 13, 0};
    const std::string text = "bas:Sixteen char";
    name.insert(name.end(), text.begin(), text.end());
    CHECK(!parseName(name));
    name.push_back(0xF7);
    const auto n = parseName(name);
    CHECK(n && n->type == 1 && n->number == 5 && n->romId == 13 && n->name == text);

    // The specification's preset select (id 01h,07h), pointed at the edit buffer.
    const auto edit = parameterEdit(18, kPresetSelect, -1);
    CHECK((edit == Bytes{0xF0, 0x18, 0x0F, 18, 0x55, 1, 2, 1, 7, 0x7F, 0x7F, 0xF7}));
    CHECK(parseParameter(edit)->id == kPresetSelect && parseParameter(edit)->value == -1);
    CHECK((parameterRequest(18, 1410) == Bytes{0xF0, 0x18, 0x0F, 18, 0x55, 2, 1, 2, 11, 0xF7}));
    CHECK((rangeRequest(18, 1410) == Bytes{0xF0, 0x18, 0x0F, 18, 0x55, 4, 2, 11, 0xF7}));
    const auto range = parseRange(Bytes{0xF0, 0x18, 0x0F, 18, 0x55, 3, 2, 11, 0x20, 0x7F, 10, 0, 0, 0, 0, 0xF7});
    CHECK(range && range->id == 1410 && range->min == -96 && range->max == 10 && !range->readOnly);

    // A preset with the sizes that Edisyn documents: 1502 bytes, so 7 packets.
    Bytes data(text.begin(), text.end());
    while (data.size() < 1502)
        data.push_back(data.size() % 100);
    Bytes header{0xF0, 0x18, 0x0F, 18, 0x55, 0x10, 3, 0x7F, 0x7F, 1502 & 0x7F, 1502 >> 7, 0, 0};
    for (const auto v : Bytes{56, 19, 16, 20, 4, 31, 3, 10, 42, 72, 0})
    {
        header.push_back(v);
        header.push_back(0);
    }
    header.push_back(0xF7);
    PresetReceiver r;
    using enum PresetReceiver::Step;
    CHECK(r.feed(packet(1, std::span(data).first(244))) == Ignored); // no header yet
    CHECK(r.feed(name) == Ignored);
    CHECK(r.feed(header) == More);
    for (int i = 1; i <= 7; ++i)
    {
        const auto at = static_cast<std::size_t>(i - 1) * 244;
        const auto m = packet(i, std::span(data).subspan(at, std::min<std::size_t>(244, data.size() - at)));
        auto damaged = m;
        damaged[20] ^= 1;
        CHECK(fails(r, damaged));
        CHECK(fails(r, packet(i + 1, std::span(data).first(10))));
        CHECK(r.feed(m) == (i < 7 ? More : Done));
    }
    CHECK(r.dump().data == data);
    CHECK(r.dump().name() == text);
    CHECK(r.dump().number == kEditBuffer);
    CHECK(r.dump().expectedSize() == data.size());

    // Sent, it is the same dump again, for the edit buffer even if it came from a stored one.
    auto stored = r.dump();
    stored.number = 5;
    stored.romId = 4;
    const auto sent = encodeForEditBuffer(18, stored);
    CHECK(sent.size() == 8 && sent[0] == header && sent[1] == packet(1, std::span(data).first(244)));
    PresetReceiver back;
    for (const auto &m : sent)
        CHECK(back.feed(m) == (&m == &sent.back() ? Done : More));
    CHECK(back.dump().data == data && back.dump().number == kEditBuffer && back.dump().counts == r.dump().counts);

    std::printf("all tests passed\n");
}
