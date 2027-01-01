// Command-line tool for checking the Proteus 2000's protocol against real hardware.
// It never changes stored presets.
#include <filesystem>
#include <fstream>
#include <iostream>

#include "cli_ports.hpp"
#include "devices/proteus2000_protocol.hpp"

using namespace synth;

namespace {

constexpr const char *kUsage = R"(Usage:
  p2k_cli list                              list MIDI ports
  p2k_cli info [options]                    firmware version and sound ROMs
  p2k_cli preset [options]                  read the current preset, print its name
  p2k_cli preset N ROM [options]            read a stored preset; ROM 0 is user memory
  p2k_cli names TYPE ROM FIRST COUNT [options]
                                            TYPE: preset, instrument, arp, setup, demo, riff
  p2k_cli value ID LAYER [options]          read one parameter of the current preset
  p2k_cli set ID LAYER VALUE [options]      change it, then read it back
                                            ID: see E-mu's specification, LAYER: 1-4

Options:
  --port P       port for both directions: a number or part of the name
  --in P         input port, overrides --port
  --out P        output port, overrides --port
  --id N         the synth's device ID, 0-126 (default 0)
  --timeout MS   how long to wait for an answer (default 3000)
  --save FILE    preset: write the received SysEx to a new file

set changes the current preset only, until another one is selected. Nothing is stored.
)";

struct Options {
    std::vector<std::string> args;
    std::string in, out, save;
    int id = 0;
    int timeoutMs = 3000;
};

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
        else if (a == "--id")
            o.id = parseInt(a, value(), 0, 126);
        else if (a == "--timeout")
            o.timeoutMs = parseInt(a, value(), 1, 60000);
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

class Session {
public:
    explicit Session(const Options &o) : timeout_(o.timeoutMs)
    {
        const auto ports = WinMidiTransport::list();
        midi_ = std::make_unique<WinMidiTransport>(choosePort(ports.inputs, o.in, "input"),
                                                   choosePort(ports.outputs, o.out, "output"), inbox_);
    }

    // For messages without an answer.
    void send(const Bytes &message)
    {
        midi_->send(message);
        std::this_thread::sleep_for(Millis(50)); // a guess
    }

    // Sends a request and passes what arrives to take() until that returns true.
    void ask(const Bytes &request, const std::function<bool(const Bytes &)> &take)
    {
        inbox_.clear();
        midi_->send(request);
        // A WIDI adapter holds back short messages until more data follows, see fetchDump.
        midi_->send(Bytes{0xF0, 0x7D, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xF7});
        const auto start = Clock::now();
        std::size_t others = 0;
        while (Clock::now() < std::max(start, inbox_.lastData()) + timeout_)
        {
            const auto m = inbox_.waitPop(Millis(5));
            if (!m)
                continue;
            if (p2k::isCommand(*m, 0x70))
                throw std::runtime_error("the synth reports an error: " + hex(*m));
            if (take(*m))
                return;
            ++others;
        }
        throw std::runtime_error("no complete answer (" + std::to_string(others) +
                                 " SysEx messages arrived). Check the cables, the port and the device ID");
    }

    static std::string hex(const Bytes &m)
    {
        std::string out;
        for (const auto b : m)
        {
            out += "0123456789ABCDEF"[b >> 4];
            out += "0123456789ABCDEF"[b & 15];
            out += ' ';
        }
        return out;
    }

private:
    Millis timeout_;
    SysexInbox inbox_; // before midi_, which uses it until it is closed
    std::unique_ptr<WinMidiTransport> midi_;
};

int info(const Options &o)
{
    Session s(o);
    s.ask(p2k::identityRequest(o.id), [](const Bytes &m) {
        const auto i = p2k::parseIdentity(m);
        if (i)
            std::cout << "Device ID " << i->deviceId << ", family " << i->family << ", member " << i->member
                      << ", version " << i->version << "\n";
        return i.has_value();
    });
    s.ask(p2k::configurationRequest(o.id), [](const Bytes &m) {
        const auto c = p2k::parseConfiguration(m);
        if (!c)
            return false;
        std::cout << "User presets: " << c->userPresets << "\n";
        for (const auto &rom : c->roms)
            std::cout << "ROM " << rom.id << ": " << rom.presets << " presets, " << rom.instruments << " instruments\n";
        return true;
    });
    return 0;
}

int preset(const Options &o)
{
    int number = p2k::kEditBuffer, rom = p2k::kUserRom;
    if (o.args.size() == 3)
    {
        number = parseInt("N", o.args[1], 0, p2k::kEditBuffer - 1);
        rom = parseInt("ROM", o.args[2], 0, 0x3FFF);
    }
    else if (o.args.size() != 1)
        throw UsageError("preset takes no arguments, or N and ROM");
    if (!o.save.empty() && std::filesystem::exists(o.save))
        throw std::runtime_error(o.save + " exists already");

    Session s(o);
    p2k::PresetReceiver receiver;
    Bytes received;
    int messages = 0;
    const auto start = Clock::now();
    s.ask(p2k::presetRequest(o.id, number, rom), [&](const Bytes &m) {
        const auto step = receiver.feed(m);
        if (step == p2k::PresetReceiver::Step::Ignored)
            return false;
        received.insert(received.end(), m.begin(), m.end());
        ++messages;
        return step == p2k::PresetReceiver::Step::Done;
    });
    const auto ms = std::chrono::duration_cast<Millis>(Clock::now() - start).count();
    const auto &d = receiver.dump();
    std::cout << "\"" << d.name() << "\", number " << d.number << ", ROM " << d.romId << "\n"
              << messages << " messages, " << received.size() << " bytes in " << ms << " ms\n"
              << "Data: " << d.data.size() << " bytes, " << d.expectedSize() << " according to the counts:";
    for (const int n : d.counts)
        std::cout << " " << n;
    std::cout << "\n";
    if (!o.save.empty())
    {
        std::ofstream f(o.save, std::ios::binary);
        f.write(reinterpret_cast<const char *>(received.data()), static_cast<std::streamsize>(received.size()));
        if (!f.flush())
            throw std::runtime_error("cannot write " + o.save);
    }
    return 0;
}

int names(const Options &o)
{
    if (o.args.size() != 5)
        throw UsageError("names needs TYPE ROM FIRST COUNT");
    static const std::vector<std::string> types{"preset", "instrument", "arp", "setup", "demo", "riff"};
    const auto type = std::find(types.begin(), types.end(), o.args[1]);
    if (type == types.end())
        throw UsageError("unknown type: " + o.args[1]);
    const auto object = static_cast<p2k::ObjectType>(type - types.begin() + 1);
    const int rom = parseInt("ROM", o.args[2], 0, 0x3FFF);
    const int first = parseInt("FIRST", o.args[3], 0, 0x3FFF);
    const int count = parseInt("COUNT", o.args[4], 1, 0x4000 - first);

    Session s(o);
    for (int n = first; n < first + count; ++n)
        s.ask(p2k::nameRequest(o.id, object, n, rom), [&](const Bytes &m) {
            const auto name = p2k::parseName(m);
            if (!name || name->type != static_cast<int>(object) || name->number != n || name->romId != rom)
                return false;
            std::cout << n << "  " << name->name << "\n";
            return true;
        });
    return 0;
}

// Reads or changes one parameter of a layer in the edit buffer.
int parameter(const Options &o, bool change)
{
    if (o.args.size() != (change ? 4 : 3))
        throw UsageError(change ? "set needs ID LAYER VALUE" : "value needs ID LAYER");
    const int id = parseInt("ID", o.args[1], 899, 0x3FFF);
    const int layer = parseInt("LAYER", o.args[2], 1, 4) - 1;

    Session s(o);
    const auto read = [&](int wanted) {
        int value = 0;
        s.ask(p2k::parameterRequest(o.id, wanted), [&](const Bytes &m) {
            const auto p = p2k::parseParameter(m);
            if (!p || p->id != wanted)
                return false;
            value = p->value;
            return true;
        });
        return value;
    };
    // An edit must never reach a stored preset, so check where it would go.
    const auto point = [&](const char *name, int selector, int value) {
        const int before = read(selector);
        if (before != value)
            s.send(p2k::parameterEdit(o.id, selector, value));
        const int now = before == value ? before : read(selector);
        std::cout << name << ": was " << before << ", is " << now << "\n";
        if (now != value)
            throw std::runtime_error("the synth did not select the edit buffer and layer; nothing was changed");
    };
    point("Preset select", p2k::kPresetSelect, -1);
    point("Layer select", p2k::kLayerSelect, layer);

    p2k::ParameterRange range;
    s.ask(p2k::rangeRequest(o.id, id), [&](const Bytes &m) {
        const auto found = p2k::parseRange(m);
        if (!found || found->id != id)
            return false;
        range = *found;
        return true;
    });
    const int old = read(id);
    std::cout << "Parameter " << id << ": " << old << " (" << range.min << " to " << range.max << ", default "
              << range.initial << (range.readOnly ? ", read only" : "") << ")\n";
    if (!change)
        return 0;
    if (range.readOnly)
        throw std::runtime_error("the synth does not allow changing this parameter");
    const int value = parseInt("VALUE", o.args[3], range.min, range.max);
    s.send(p2k::parameterEdit(o.id, id, value));
    const int now = read(id);
    std::cout << "Sent " << value << ", read back " << now << "\n";
    return now == value ? 0 : 1;
}

} // namespace

int main(int argc, char **argv)
try
{
    const auto o = parseOptions(argc, argv);
    const std::string command = o.args.empty() ? "" : o.args[0];
    if (command == "list")
        return listPorts();
    if (command == "info")
        return info(o);
    if (command == "preset")
        return preset(o);
    if (command == "names")
        return names(o);
    if (command == "value" || command == "set")
        return parameter(o, command == "set");
    std::cerr << kUsage;
    return 2;
} catch (const UsageError &e)
{
    std::cerr << e.what() << "\n\n" << kUsage;
    return 2;
} catch (const std::exception &e)
{
    std::cerr << "Error: " << e.what() << "\n";
    return 1;
}
