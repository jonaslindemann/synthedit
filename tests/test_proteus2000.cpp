// Checks the Proteus 2000 messages against E-mu's specification, without a synth.
#include <cstdio>
#include <cstdlib>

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

} // namespace

int main()
{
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
