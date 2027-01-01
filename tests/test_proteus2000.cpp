// Checks the Proteus 2000 messages against E-mu's specification, and the description against
// what a real synth reported, without a synth.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>

#include "core/midi_session.hpp"
#include "devices/proteus2000_protocol.hpp"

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

void testDescription(const char *json, const char *ranges)
{
    std::ifstream in(json);
    const auto device =
        std::make_shared<const DeviceDescription>(DeviceDescription::fromJson(nlohmann::json::parse(in)));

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
    CHECK(used.size() == 107 + 4 * 158); // the whole preset but the name

    Patch patch(device);
    const auto &volume = device->parameter("layer3.volume");
    patch.set(volume, -96);
    CHECK(patch.get(volume) == -96 && patch.block("preset")[volume.offset] == 0x20);
    CHECK(patch.block("preset")[volume.offset + 1] == 0x7F);
    CHECK(device->parameter("layer4.cord23.amount").offset == 1492);
    CHECK(device->parameter("layer2.cord5.source").group == "Cord 5");

    const auto &filter = device->parameter("layer1.filter.type");
    CHECK(filter.labels.size() == 51 && filter.display(127) == "Off" && filter.display(163) == "KlangKling 12 SFX");
    CHECK(filter.display(3) == "3" && !filter.accepts(3) && filter.accepts(0));
    CHECK(parseDisplayValue(filter, "off") == 127);
    const auto &rate = device->parameter("layer1.lfo1.rate");
    CHECK(rate.display(-25) == "8/1" && rate.display(-1) == "1/32" && rate.display(0) == "0");
    CHECK(parseDisplayValue(rate, "1/4") == -10 && parseDisplayValue(rate, "64") == 64);
    CHECK(device->parameter("layer1.keyHigh").display(127) == "G8");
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
    testDescription(argv[1], argv[2]);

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
