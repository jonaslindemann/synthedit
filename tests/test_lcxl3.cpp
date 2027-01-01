// Checks the controller's messages against Novation's guide and a recording of a real one.
#include <cstdio>
#include <cstdlib>

#include "controllers/launch_control_xl3.hpp"

using namespace synth;
using namespace synth::lcxl3;

#define CHECK(x)                                                                                                       \
    if (!(x))                                                                                                          \
    {                                                                                                                  \
        std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);                                                       \
        std::exit(1);                                                                                                  \
    }

int main()
{
    // The guide's examples.
    CHECK((dawMode(true) == Bytes{0x9F, 0x0C, 0x7F}));
    CHECK((dawMode(false) == Bytes{0x9F, 0x0C, 0x00}));
    CHECK((selectControlMode() == Bytes{0xB6, 0x1E, 0x02}));
    CHECK((relativeKnobs(0, true) == Bytes{0xB6, 0x45, 0x7F}));
    CHECK((relativeKnobs(2, false) == Bytes{0xB6, 0x49, 0x00}));
    CHECK((light(13, {1, 2, 127}) == Bytes{0xF0, 0, 0x20, 0x29, 2, 0x15, 1, 0x53, 13, 1, 2, 127, 0xF7}));
    CHECK((text(13, 2, "A\xE5") == Bytes{0xF0, 0, 0x20, 0x29, 2, 0x15, 6, 13, 2, 'A', '?', 0xF7}));
    CHECK((threeLines(13) == Bytes{0xF0, 0, 0x20, 0x29, 2, 0x15, 4, 13, 0x62, 0xF7}));
    CHECK((show(kOverlay) == Bytes{0xF0, 0, 0x20, 0x29, 2, 0x15, 4, 0x36, 0x7F, 0xF7}));

    // Recorded from the real controller.
    const auto is = [](Bytes m, std::optional<Event> expected) { return parse(m) == expected; };
    using enum Event::Type;
    CHECK(is({0xBF, 77, 65}, Event{Knob, 0, 1}));
    CHECK(is({0xBF, 78, 62}, Event{Knob, 1, -2}));
    CHECK(is({0xBF, 85, 63}, Event{Knob, 8, -1}));
    CHECK(is({0xBF, 100, 68}, Event{Knob, 23, 4}));
    CHECK(is({0xBF, 5, 126}, Event{Fader, 0, 126}));
    CHECK(is({0xB0, 37, 127}, Event{Button, 0, 1}));
    CHECK(is({0xB0, 45, 0}, Event{Button, 8, 0}));
    CHECK(is({0xB6, 30, 2}, Event{Mode, 0, 1}));
    CHECK(is({0xB6, 30, 6}, Event{Mode, 0, 0}));
    CHECK(is({0xB0, 106, 127}, std::nullopt)); // a button on the side
    CHECK(is({0xB6, 63, 127}, std::nullopt));  // Shift
    CHECK(is({0x9F, 12, 127}, std::nullopt));
    CHECK(is({0xBF, 77}, std::nullopt));
    CHECK(is({}, std::nullopt));

    const PortNames names{
        {"WIDI Uhost 1", "LCXL3 1 MIDI 1", "MIDIIN2 (LCXL3 1 MIDI) 1", "MIDIIN2 (Other) 1"},
        {"MIDIOUT2 (Other) 1", "LCXL3 1 MIDI 1", "MIDIOUT2 (LCXL3 1 MIDI) 1", "MIDIOUT3 (LCXL3 1 MIDI) 1"}};
    CHECK((findPorts(names) == std::pair<std::string, std::string>{names.inputs[2], names.outputs[2]}));
    CHECK(findPorts({{"WIDI Uhost 1"}, {}}).first.empty());
    CHECK(isPort(names.inputs[1]) && !isPort(names.inputs[0]));
    std::puts("ok");
}
