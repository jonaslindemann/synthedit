// launch_control_xl3.hpp - messages of Novation's Launch Control XL 3 in its DAW mode.
// Knows nothing about synths. From Novation's programmer's reference guide, version 1.0.
#pragma once

#include <optional>
#include <string_view>

#include "core/midi_ports.hpp"

namespace synth::lcxl3 {

// Control numbers, for lights and displays. Rows have 8 controls.
inline constexpr int kFaders = 5, kKnobs = 13, kUpperButtons = 37, kLowerButtons = 45;
inline constexpr int kStationary = 0x35, kOverlay = 0x36; // displays that belong to no control

struct Color {
    std::uint8_t red = 0, green = 0, blue = 0; // 0-127
    bool operator==(const Color &) const = default;
};

inline Bytes sysex(std::initializer_list<int> data, std::string_view text = {})
{
    Bytes m{0xF0, 0x00, 0x20, 0x29, 0x02, 0x15};
    for (const int b : data)
        m.push_back(static_cast<std::uint8_t>(b & 0x7F));
    for (const char c : text)
        m.push_back(c >= 32 && c < 127 ? static_cast<std::uint8_t>(c) : std::uint8_t{'?'});
    m.push_back(0xF7);
    return m;
}

inline Bytes dawMode(bool on)
{
    return {0x9F, 0x0C, static_cast<std::uint8_t>(on ? 0x7F : 0x00)};
}

// The controller then reports its mode, as it does when its Mode button is used.
inline Bytes selectControlMode()
{
    return {0xB6, 0x1E, 0x02};
}

// Knobs of a row (0-2) report how far they were turned instead of a position.
inline Bytes relativeKnobs(int row, bool on)
{
    constexpr std::array<std::uint8_t, 3> ids{0x45, 0x48, 0x49};
    return {0xB6, ids.at(static_cast<std::size_t>(row)), static_cast<std::uint8_t>(on ? 0x7F : 0x00)};
}

inline Bytes light(int control, Color c)
{
    return sysex({0x01, 0x53, control, c.red, c.green, c.blue});
}

// Three lines: title, name and value. A control's display appears when it is moved.
inline Bytes threeLines(int target)
{
    const bool control = target < kStationary;
    return sysex({0x04, target, control ? 0x62 : 0x02});
}

// Line 0-2.
inline Bytes text(int target, int line, std::string_view text)
{
    return sysex({0x06, target, line}, text);
}

inline Bytes show(int target)
{
    return sysex({0x04, target, 0x7F});
}

struct Event {
    enum class Type {
        Knob,   // index 0-23, by row; value: steps, positive is clockwise
        Fader,  // index 0-7; value: position 0-127
        Button, // index 0-15, the two rows below the faders; value: 1 pressed, 0 released
        Mode    // value: 1 if the knobs and faders are ours, 0 in one of the user's custom modes
    };
    Type type;
    int index = 0;
    int value = 0;
    bool operator==(const Event &) const = default;
};

// One message with three bytes. Nothing for messages that are not used here.
inline std::optional<Event> parse(std::span<const std::uint8_t> m)
{
    if (m.size() != 3)
        return std::nullopt;
    const int number = m[1], value = m[2];
    if (m[0] == 0xBF && number >= kKnobs + 64 && number < kKnobs + 64 + 24)
        return Event{Event::Type::Knob, number - kKnobs - 64, value - 64};
    if (m[0] == 0xBF && number >= kFaders && number < kFaders + 8)
        return Event{Event::Type::Fader, number - kFaders, value};
    if (m[0] == 0xB0 && number >= kUpperButtons && number < kUpperButtons + 16)
        return Event{Event::Type::Button, number - kUpperButtons, value > 0 ? 1 : 0};
    if (m[0] == 0xB6 && number == 0x1E)
        return Event{Event::Type::Mode, 0, value == 1 || value == 2 ? 1 : 0};
    return std::nullopt;
}

// Any of the controller's ports, which no synth is connected to directly.
inline bool isPort(const std::string &name)
{
    return name.find("LCXL3") != std::string::npos;
}

// The second pair of ports, for programs. Empty if it is not there.
inline std::pair<std::string, std::string> findPorts(const PortNames &names)
{
    const auto find = [](const std::vector<std::string> &all, const std::string &start) {
        for (const auto &n : all)
            if (isPort(n) && n.starts_with(start))
                return n;
        return std::string();
    };
    return {find(names.inputs, "MIDIIN2"), find(names.outputs, "MIDIOUT2")};
}

} // namespace synth::lcxl3
