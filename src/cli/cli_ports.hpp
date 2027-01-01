// cli_ports.hpp - what the command-line tools share: numbers and MIDI ports as arguments.
#pragma once

#include <iostream>

#include "midi/winmm_backend.hpp"

namespace synth {

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

inline int parseInt(const std::string &name, const std::string &text, int min, int max)
{
    int v = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
    if (ec != std::errc{} || end != text.data() + text.size() || v < min || v > max)
        throw UsageError(name + " must be " + std::to_string(min) + "-" + std::to_string(max));
    return v;
}

inline std::string lower(std::string s)
{
    for (auto &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// An exact name wins over a partial one; anything ambiguous is an error.
inline std::string choosePort(const std::vector<std::string> &ports, const std::string &wanted, const std::string &kind)
{
    if (wanted.empty())
        throw UsageError("choose an " + kind + " port with --port or --" + (kind == "input" ? "in" : "out"));
    if (wanted.find_first_not_of("0123456789") == std::string::npos)
    {
        if (ports.empty())
            throw std::runtime_error("no MIDI " + kind + " ports");
        return ports[static_cast<std::size_t>(
            parseInt(kind + " port number", wanted, 0, static_cast<int>(ports.size()) - 1))];
    }
    std::vector<std::string> matches;
    for (const auto &p : ports)
    {
        if (lower(p) == lower(wanted))
            return p;
        if (lower(p).find(lower(wanted)) != std::string::npos)
            matches.push_back(p);
    }
    if (matches.empty())
        throw std::runtime_error("no MIDI " + kind + " port matches \"" + wanted + "\"");
    if (matches.size() > 1)
        throw std::runtime_error("several MIDI " + kind + " ports match \"" + wanted + "\"; use its number");
    return matches.front();
}

inline int listPorts()
{
    const auto names = WinMidiTransport::list();
    const auto print = [](const char *title, const std::vector<std::string> &ports) {
        std::cout << title << "\n";
        for (std::size_t i = 0; i < ports.size(); ++i)
            std::cout << "  " << i << "  " << ports[i] << "\n";
        if (ports.empty())
            std::cout << "  (none)\n";
    };
    print("Inputs:", names.inputs);
    print("Outputs:", names.outputs);
    return 0;
}

} // namespace synth
