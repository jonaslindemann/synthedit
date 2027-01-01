// Command-line tool for checking the TX81Z driver against real hardware.
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

#include "midi/winmm_backend.hpp"
#include "devices/yamaha4op_driver.hpp"

using namespace synth;

namespace {

constexpr const char *kUsage = R"(Usage:
  tx81z_cli list                        list MIDI ports
  tx81z_cli params                      list parameter ids and ranges
  tx81z_cli voices FILE                 list the voices in a .syx file
  tx81z_cli get [options]               read the current voice, print its name
  tx81z_cli select BANK N [options]     load a stored voice, e.g. select A 5, and read it
  tx81z_cli bank [options]              read and list the internal bank (I)
  tx81z_cli init --save FILE [options]  replace all 32 voices of bank I with voice I01
  tx81z_cli write FILE --save OLD [options]
                                        replace all 32 voices of bank I with those in FILE
  tx81z_cli set PARAM VALUE [options]   change one parameter, then read it back
  tx81z_cli send FILE [options]         load a saved voice, then read it back

Options:
  --port P       port for both directions: a number or part of the name
  --in P         input port, overrides --port
  --out P        output port, overrides --port
  --channel N    the TX81Z's basic receive channel, 1-16 (default 1)
  --timeout MS   how long to wait for a dump (default 3000)
  --all          get, select: also print every parameter
  --save FILE    get, select, bank: write the received SysEx to FILE
                 send: first save the voice that is about to be replaced
                 init, write: first save the old bank, to a new file (required)

get and bank change nothing. set, send and select change the edit buffer only.
init and write overwrite the stored voices.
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
std::string choosePort(const std::vector<std::string> &ports, const std::string &wanted, const std::string &kind)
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

int listPorts()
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

std::vector<Patch> loadVoices(const std::shared_ptr<const DeviceDescription> &device, const std::string &path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot open " + path);
    const Bytes data{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    try
    {
        return decodeVoicesFromAnyDevice([&](int id) { return std::make_unique<Yamaha4OpDriver>(device, id); }, data);
    } catch (const std::runtime_error &e)
    {
        throw std::runtime_error(path + ": " + e.what());
    }
}

void listVoices(const std::vector<Patch> &voices)
{
    for (std::size_t i = 0; i < voices.size(); ++i)
    {
        std::cout << (i < 9 ? "  0" : "  ") << i + 1 << "  " << printable(voices[i].name());
        if (const auto bad = countOutOfRange(voices[i]))
            std::cout << "  (" << bad << " values out of range)";
        std::cout << "\n";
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
    std::cerr << "Nothing received: " << r.error << "\n";
    if (r.error != "timed out")
        return;
    if (r.incomplete)
        std::cerr << "Only part of the dump arrived.\n";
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
    const std::map<std::string, std::size_t> commands{{"list", 1},  {"params", 1}, {"get", 1},  {"set", 3},
                                                      {"send", 2},  {"select", 3}, {"bank", 1}, {"init", 1},
                                                      {"write", 2}, {"voices", 2}};
    const auto known = commands.find(command);
    if (known == commands.end() || o.args.size() != known->second)
        throw UsageError(command.empty() ? "no command given" : "bad command or arguments");
    const bool reads = command == "get" || command == "select";
    if (o.all && !reads)
        throw UsageError("--all only works with get and select");
    const bool replaces = command == "init" || command == "write";
    if (!o.save.empty() && !reads && command != "send" && command != "bank" && !replaces)
        throw UsageError("--save only works with get, select, bank, init, write and send");
    if (replaces && (o.save.empty() || std::filesystem::exists(o.save)))
        throw UsageError(command + " needs --save with a file that does not exist yet, for the old voices");
    if (command == "list")
        return listPorts();

    std::ifstream json(TX81Z_JSON);
    if (!json)
        throw std::runtime_error("cannot open " TX81Z_JSON);
    const auto device =
        std::make_shared<const DeviceDescription>(DeviceDescription::fromJson(nlohmann::json::parse(json)));
    if (command == "params")
        return listParameters(*device);
    if (command == "voices")
    {
        listVoices(loadVoices(device, o.args[1]));
        return 0;
    }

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
    std::size_t bank = 0;
    int number = 0;
    if (command == "select")
    {
        while (bank < device->banks.size() && lower(device->banks[bank].id) != lower(o.args[1]))
            ++bank;
        if (bank == device->banks.size())
            throw UsageError("unknown bank: " + o.args[1]);
        number = parseInt("voice number", o.args[2], 1, device->banks[bank].size) - 1;
    }
    std::vector<Patch> newBank;
    if (command == "write")
    {
        newBank = loadVoices(device, o.args[1]);
        if (static_cast<int>(newBank.size()) != device->banks[0].size)
            throw std::runtime_error(o.args[1] + " holds " + std::to_string(newBank.size()) +
                                     " voices; write needs a file with " + std::to_string(device->banks[0].size));
    }
    std::optional<Patch> loaded;
    if (command == "send")
    {
        const auto voices = loadVoices(device, o.args[1]);
        if (voices.size() != 1)
            throw std::runtime_error(o.args[1] + " holds " + std::to_string(voices.size()) +
                                     " voices; send needs a file with one");
        loaded = voices.front();
    }

    const Yamaha4OpDriver driver(device, o.channel - 1);
    SysexInbox inbox;
    const auto ports = WinMidiTransport::list();
    const auto in = choosePort(ports.inputs, o.in, "input");
    const auto out = choosePort(ports.outputs, o.out, "output");
    std::cout << "In:  " << in << "\nOut: " << out << "\n";
    WinMidiTransport transport(in, out, inbox);
    PacedSender sender(transport, device->messageGap);
    const Millis timeout(o.timeoutMs);

    if (command == "bank" || replaces)
    {
        const auto r = fetchBank(driver, sender, inbox, 0, timeout);
        if (!r.error.empty())
        {
            explainFailure(r, o);
            return 1;
        }
        listVoices(r.bank);
        if (!o.save.empty())
            saveDump(r.dump, o.save);
        if (command == "bank")
            return 0;

        const auto voices = command == "init" ? filledWithFirst(r.bank) : newBank;
        std::cout << "Writing " << voices.size() << " voices, the first is " << printable(voices.front().name())
                  << "\n";
        const auto written = writeBank(driver, sender, inbox, 0, voices, timeout);
        if (!written.error.empty())
        {
            std::cerr << "Not verified: " << written.error
                      << "\nThe bank may be partly replaced; check it with tx81z_cli bank.\n";
            return 1;
        }
        std::cout << "Verified: the synth reports exactly the bank that was sent.\n";
        return 0;
    }

    const auto before = command == "select" ? selectVoice(driver, sender, inbox, bank, number, timeout)
                                            : fetchEditBuffer(driver, sender, inbox, timeout);
    if (!before.patch)
    {
        explainFailure(before, o);
        return 1;
    }
    std::cout << "Voice: " << printable(before.patch->name()) << "\n";

    if (o.all)
        for (const auto &p : device->parameters)
            std::cout << "  " << p.id << " = " << p.display(before.patch->get(p)) << "\n";
    if (!o.save.empty())
        saveDump(before.dump, o.save);
    if (reads)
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
        std::cout << "Sending: " << printable(wanted.name()) << "\n";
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
