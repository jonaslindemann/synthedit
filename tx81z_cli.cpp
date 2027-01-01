// Command-line tool for checking the TX81Z driver against real hardware.
#include <fstream>
#include <iostream>
#include <iterator>

#include <libremidi/configurations.hpp>
#include <libremidi/libremidi.hpp>

#include "midi_session.hpp"
#include "yamaha4op_driver.hpp"

using namespace synth;

namespace {

constexpr const char *kUsage = R"(Usage:
  tx81z_cli list                        list MIDI ports
  tx81z_cli params                      list parameter ids and ranges
  tx81z_cli get [options]               read the current voice, print its name
  tx81z_cli set PARAM VALUE [options]   change one parameter, then read it back
  tx81z_cli send FILE [options]         load a saved voice, then read it back

Options:
  --port P       port for both directions: a number or part of the name
  --in P         input port, overrides --port
  --out P        output port, overrides --port
  --channel N    the TX81Z's basic receive channel, 1-16 (default 1)
  --timeout MS   how long to wait for a dump (default 3000)
  --all          get: also print every parameter
  --save FILE    get: write the received SysEx to FILE
                 send: first save the voice that is about to be replaced

set and send change the edit buffer only; stored voices are not touched.
)";

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Options {
    std::vector<std::string> args;
    std::string in, out, save;
    int channel = 1;
    int timeoutMs = 3000;
    bool all = false;
};

int parseInt(const std::string &name, const std::string &text, int min, int max)
{
    int v = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
    if (ec != std::errc{} || end != text.data() + text.size() || v < min || v > max)
        throw UsageError(name + " must be " + std::to_string(min) + "-" + std::to_string(max));
    return v;
}

Options parseOptions(int argc, char **argv)
{
    Options o;
    std::string port;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        const auto value = [&]() -> std::string {
            if (++i >= argc)
                throw UsageError(a + " needs a value");
            return argv[i];
        };
        if (a == "--port")
            port = value();
        else if (a == "--in")
            o.in = value();
        else if (a == "--out")
            o.out = value();
        else if (a == "--save")
            o.save = value();
        else if (a == "--channel")
            o.channel = parseInt(a, value(), 1, 16);
        else if (a == "--timeout")
            o.timeoutMs = parseInt(a, value(), 1, 60000);
        else if (a == "--all")
            o.all = true;
        else if (a.starts_with("--"))
            throw UsageError("unknown option: " + a);
        else
            o.args.push_back(a);
    }
    if (o.in.empty())
        o.in = port;
    if (o.out.empty())
        o.out = port;
    return o;
}

std::string lower(std::string s)
{
    for (auto &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// An exact name wins over a partial one; anything ambiguous is an error.
template <typename Port>
const Port &choosePort(const std::vector<Port> &ports, const std::string &wanted, const std::string &kind)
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
    const Port *match = nullptr;
    int matches = 0;
    for (const auto &p : ports)
    {
        const auto name = lower(p.display_name);
        if (name == lower(wanted))
            return p;
        if (name.find(lower(wanted)) != std::string::npos)
        {
            match = &p;
            ++matches;
        }
    }
    if (matches == 0)
        throw std::runtime_error("no MIDI " + kind + " port matches \"" + wanted + "\"");
    if (matches > 1)
        throw std::runtime_error("several MIDI " + kind + " ports match \"" + wanted + "\"; use its number");
    return *match;
}

libremidi::observer makeObserver()
{
    return libremidi::observer(libremidi::observer_configuration{}, libremidi::winmm_observer_configuration{});
}

// Both ports of one synth. Input bytes go to the inbox on WinMM's thread.
class WinMidiTransport final : public MidiTransport {
public:
    WinMidiTransport(const Options &o, SysexInbox &inbox)
        : in_(inputConfig(inbox), libremidi::winmm_input_configuration{}),
          out_(libremidi::output_configuration{}, libremidi::winmm_output_configuration{})
    {
        const auto observer = makeObserver();
        const auto inputs = observer.get_input_ports();
        const auto outputs = observer.get_output_ports();
        const auto &in = choosePort(inputs, o.in, "input");
        const auto &out = choosePort(outputs, o.out, "output");
        std::cout << "In:  " << in.display_name << "\nOut: " << out.display_name << "\n";
        if (in_.open_port(in) != stdx::error{})
            throw std::runtime_error("cannot open input port " + in.display_name + " (in use by another program?)");
        if (out_.open_port(out) != stdx::error{})
            throw std::runtime_error("cannot open output port " + out.display_name + " (in use by another program?)");
    }

    void send(std::span<const std::uint8_t> message) override
    {
        if (out_.send_message(message) != stdx::error{})
            throw std::runtime_error("sending MIDI failed");
    }

private:
    libremidi::midi_in in_;
    libremidi::midi_out out_;

    // Raw data, because libremidi's own reassembly keeps real-time bytes that
    // arrive between two parts of a split SysEx message.
    static libremidi::input_configuration inputConfig(SysexInbox &inbox)
    {
        libremidi::input_configuration c;
        c.on_raw_data = [&inbox](std::span<const std::uint8_t> bytes, libremidi::timestamp) { inbox.push(bytes); };
        c.ignore_sysex = false;
        return c;
    }
};

int listPorts()
{
    const auto observer = makeObserver();
    const auto print = [](const char *title, const auto &ports) {
        std::cout << title << "\n";
        for (std::size_t i = 0; i < ports.size(); ++i)
            std::cout << "  " << i << "  " << ports[i].display_name << "\n";
        if (ports.empty())
            std::cout << "  (none)\n";
    };
    print("Inputs:", observer.get_input_ports());
    print("Outputs:", observer.get_output_ports());
    return 0;
}

int listParameters(const DeviceDescription &device)
{
    for (const auto &p : device.parameters)
    {
        std::cout << p.id << "  (" << p.group << ", " << p.name << ")  ";
        if (p.labels.empty())
            std::cout << p.display(p.min) << " to " << p.display(p.max);
        else
            for (std::size_t i = 0; i < p.labels.size(); ++i)
                std::cout << (i ? " | " : "") << p.labels[i];
        std::cout << "\n";
    }
    return 0;
}

// The file may have been saved from a synth on another channel, so decode it with
// the channel it was recorded on.
Patch loadVoice(const std::shared_ptr<const DeviceDescription> &device, const std::string &path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot open " + path);
    const Bytes data{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const int channel = data.size() > 2 ? data[2] & 0x0F : 0;
    try
    {
        return decodeDump(Yamaha4OpDriver(device, channel), data);
    } catch (const std::runtime_error &e)
    {
        throw std::runtime_error(path + ": " + e.what());
    }
}

void saveDump(const std::vector<Bytes> &dump, const std::string &path)
{
    std::ofstream file(path, std::ios::binary);
    for (const auto &m : dump)
        file.write(reinterpret_cast<const char *>(m.data()), static_cast<std::streamsize>(m.size()));
    file.close();
    if (!file)
        throw std::runtime_error("cannot write " + path);
    std::cout << "Saved " << path << "\n";
}

void explainFailure(const FetchResult &r, const Options &o)
{
    std::cerr << "No voice received: " << r.error << "\n";
    if (r.error != "timed out")
        return;
    if (!r.dump.empty())
        std::cerr << "Only part of the dump arrived (" << r.dump.size() << " message).\n";
    else if (r.unrelated > 0)
        std::cerr << r.unrelated << " other SysEx message(s) arrived. Is the synth on channel " << o.channel << "?\n";
    else
        std::cerr << "No SysEx arrived. Check that MIDI In and Out are both connected, that the\n"
                     "synth's receive channel is "
                  << o.channel << " (--channel), and that it has SysEx enabled.\n";
}

} // namespace

int main(int argc, char **argv)
try
{
    const auto o = parseOptions(argc, argv);
    const std::string command = o.args.empty() ? "" : o.args[0];
    const std::map<std::string, std::size_t> commands{{"list", 1}, {"params", 1}, {"get", 1}, {"set", 3}, {"send", 2}};
    const auto known = commands.find(command);
    if (known == commands.end() || o.args.size() != known->second)
        throw UsageError(command.empty() ? "no command given" : "bad command or arguments");
    if (o.all && command != "get")
        throw UsageError("--all only works with get");
    if (!o.save.empty() && command != "get" && command != "send")
        throw UsageError("--save only works with get and send");
    if (command == "list")
        return listPorts();

    std::ifstream json(TX81Z_JSON);
    if (!json)
        throw std::runtime_error("cannot open " TX81Z_JSON);
    const auto device =
        std::make_shared<const DeviceDescription>(DeviceDescription::fromJson(nlohmann::json::parse(json)));
    if (command == "params")
        return listParameters(*device);

    // Validate the edit or file before touching any MIDI port.
    const ParameterDef *param = nullptr;
    int value = 0;
    if (command == "set")
    {
        for (const auto &p : device->parameters)
            if (p.id == o.args[1])
                param = &p;
        if (!param)
            throw UsageError("unknown parameter: " + o.args[1] + " (see tx81z_cli params)");
        value = parseDisplayValue(*param, o.args[2]);
    }
    std::optional<Patch> loaded;
    if (command == "send")
        loaded = loadVoice(device, o.args[1]);

    const Yamaha4OpDriver driver(device, o.channel - 1);
    SysexInbox inbox;
    WinMidiTransport transport(o, inbox);
    PacedSender sender(transport, device->messageGap);
    const Millis timeout(o.timeoutMs);

    const auto before = fetchEditBuffer(driver, sender, inbox, timeout);
    if (!before.patch)
    {
        explainFailure(before, o);
        return 1;
    }
    std::cout << "Voice: " << before.patch->name() << "\n";

    if (o.all)
        for (const auto &p : device->parameters)
            std::cout << "  " << p.id << " = " << p.display(before.patch->get(p)) << "\n";
    if (!o.save.empty())
        saveDump(before.dump, o.save);
    if (command == "get")
        return 0;

    auto wanted = *before.patch;
    if (command == "set")
    {
        wanted.set(*param, value);
        std::cout << param->id << ": " << param->display(before.patch->get(*param)) << " -> " << param->display(value)
                  << "\n";
        sender.enqueue(driver.encodeParameterChange(wanted, *param));
    }
    else
    {
        wanted = *loaded;
        std::cout << "Sending: " << wanted.name() << "\n";
        for (auto &m : driver.encodeEditBuffer(wanted))
            sender.enqueue(std::move(m));
    }

    const auto after = fetchEditBuffer(driver, sender, inbox, timeout);
    if (!after.patch)
    {
        std::cerr << "The data was sent but could not be read back.\n";
        explainFailure(after, o);
        return 1;
    }
    const auto diff = differences(wanted, *after.patch);
    if (!diff.empty())
    {
        std::cerr << "The voice read back is not what was expected (expected -> received):\n";
        for (const auto &d : diff)
            std::cerr << "  " << d << "\n";
        return 1;
    }
    std::cout << (command == "set" ? "Verified: the synth reports the new value and nothing else changed.\n"
                                   : "Verified: the synth reports exactly the voice that was sent.\n");
    return 0;
} catch (const UsageError &e)
{
    std::cerr << "Error: " << e.what() << "\n\n" << kUsage;
    return 2;
} catch (const std::exception &e)
{
    std::cerr << "Error: " << e.what() << "\n";
    return 1;
}
