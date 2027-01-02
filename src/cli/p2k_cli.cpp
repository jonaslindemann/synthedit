// Command-line tool for checking the Proteus 2000's protocol against real hardware.
// It never changes stored presets.
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>

#include "cli_ports.hpp"
#include "devices/proteus2000_driver.hpp"

using namespace synth;

namespace {

constexpr const char *kUsage = R"(Usage:
  p2k_cli list                              list MIDI ports
  p2k_cli info [options]                    firmware version and sound ROMs
  p2k_cli preset [options]                  read the current preset, print its name
  p2k_cli preset N ROM [options]            read a stored preset; ROM 0 is user memory
  p2k_cli show FILE...                      print a saved preset; of several, only what is odd
  p2k_cli names TYPE ROM FIRST COUNT [options]
                                            TYPE: preset, instrument, arp, setup, demo, riff
  p2k_cli controllers [options]             the MIDI control changes of the controllers A-L
  p2k_cli select N ROM [options]            select a stored preset on --channel, as the editor does
  p2k_cli value ID [options]                read one parameter that belongs to no layer
  p2k_cli value ID LAYER [options]          read one parameter of the current preset
  p2k_cli table FIRST LAST LAYER [options]  ID, value, minimum, maximum and default of many
  p2k_cli set ID LAYER VALUE [options]      change it, then read it back
                                            ID: see E-mu's specification, LAYER: 1-4
  p2k_cli edit PARAM VALUE [options]        change a parameter by name, as the editor does, e.g.
                                            edit layer1.filter.type Off; "show" lists the names
  p2k_cli editall [options]                 change every parameter, compare, put the preset back
  p2k_cli stream ID LAYER COUNT INTERVAL    many changes, one every INTERVAL ms, then the old value
  p2k_cli listen [options]                  guided test: which changes of the preset are heard?
  p2k_cli send FILE [options]               load a saved preset as the current one, then read it back

Options:
  --port P       port for both directions: a number or part of the name
  --in P         input port, overrides --port
  --out P        output port, overrides --port
  --id N         the synth's device ID, 0-126 (default 0)
  --timeout MS   how long to wait for an answer (default 3000)
  --channel N    listen, select: MIDI channel, 1-16 (default 1)
  --pause MS     send: pause after each part of the preset (default 150)
  --save FILE    preset: write the received SysEx to a new file

set, edit, editall, select, stream, listen and send change the current preset only, until another one is selected.
Nothing is stored.
)";

struct Options {
    std::vector<std::string> args;
    std::string in, out, save;
    int id = 0;
    int timeoutMs = 3000;
    int pauseMs = 150;
    int channel = 1;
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
        else if (a == "--channel")
            o.channel = parseInt(a, value(), 1, 16);
        else if (a == "--pause")
            o.pauseMs = parseInt(a, value(), 0, 5000);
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
    explicit Session(const Options &o) : id_(o.id), timeout_(o.timeoutMs)
    {
        const auto ports = WinMidiTransport::list();
        midi_ = std::make_unique<WinMidiTransport>(choosePort(ports.inputs, o.in, "input"),
                                                   choosePort(ports.outputs, o.out, "output"), inbox_);
    }

    // For messages without an answer.
    void send(const Bytes &message, Millis pause = Millis(50))
    {
        midi_->send(message);
        std::this_thread::sleep_for(pause);
    }

    // What has arrived without having been asked for, e.g. errors.
    std::vector<Bytes> unasked()
    {
        std::vector<Bytes> out;
        while (auto m = inbox_.waitPop(Millis(0)))
            out.push_back(std::move(*m));
        return out;
    }

    int read(int parameter)
    {
        int value = 0;
        ask(p2k::parameterRequest(id_, parameter), [&](const Bytes &m) {
            const auto p = p2k::parseParameter(m);
            if (!p || p->id != parameter)
                return false;
            value = p->value;
            return true;
        });
        return value;
    }

    p2k::ParameterRange range(int parameter)
    {
        p2k::ParameterRange range;
        ask(p2k::rangeRequest(id_, parameter), [&](const Bytes &m) {
            const auto found = p2k::parseRange(m);
            if (!found || found->id != parameter)
                return false;
            range = *found;
            return true;
        });
        return range;
    }

    // An edit must never reach a stored preset, so this checks where it would go.
    void selectEditBuffer(int layer)
    {
        const auto point = [&](const char *name, int selector, int value) {
            const int before = read(selector);
            // Even if it is selected already: without this, edits after sending a whole preset
            // were read back but not heard.
            send(p2k::parameterEdit(id_, selector, value));
            const int now = read(selector);
            std::cout << name << ": was " << before << ", is " << now << "\n";
            if (now != value)
                throw std::runtime_error("the synth did not select the edit buffer and layer; nothing was changed");
        };
        point("Preset select", p2k::kPresetSelect, -1);
        point("Layer select", p2k::kLayerSelect, layer);
    }

    p2k::PresetDump readPreset(int number, int rom, Bytes *raw = nullptr)
    {
        p2k::PresetReceiver receiver;
        ask(p2k::presetRequest(id_, number, rom), [&](const Bytes &m) {
            const auto step = receiver.feed(m);
            if (step == p2k::PresetReceiver::Step::Ignored)
                return false;
            if (raw)
                raw->insert(raw->end(), m.begin(), m.end());
            return step == p2k::PresetReceiver::Step::Done;
        });
        return receiver.dump();
    }

    // Sends a request and passes what arrives to take() until that returns true.
    void ask(const Bytes &request, const std::function<bool(const Bytes &)> &take)
    {
        inbox_.clear();
        midi_->send(request);
        // See there.
        midi_->send(filler());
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
    int id_;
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
    Bytes received;
    const auto start = Clock::now();
    const auto d = s.readPreset(number, rom, &received);
    const auto ms = std::chrono::duration_cast<Millis>(Clock::now() - start).count();
    std::cout << "\"" << d.name() << "\", number " << d.number << ", ROM " << d.romId << "\n"
              << received.size() << " bytes in " << ms << " ms\n"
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

int controllers(const Options &o)
{
    if (o.args.size() != 1)
        throw UsageError("controllers takes no arguments");
    const auto &ids = p2k::kControllerNumbers;
    std::map<int, int> numbers;
    Session s(o);
    s.ask(p2k::parameterRequests(o.id, ids), [&](const Bytes &m) {
        if (const auto p = p2k::parseParameter(m))
            numbers[p->id] = p->value;
        return numbers.size() == ids.size();
    });
    for (std::size_t i = 0; i < ids.size(); ++i)
        std::cout << static_cast<char>('A' + i) << ": CC " << numbers.at(ids[i]) << "\n";
    return 0;
}

// Reads or changes one parameter of a layer in the edit buffer.
int parameter(const Options &o, bool change)
{
    if (!change && o.args.size() == 2)
    {
        const int id = parseInt("ID", o.args[1], 1, 0x3FFF);
        Session s(o);
        std::cout << "Parameter " << id << ": " << s.read(id) << "\n";
        return 0;
    }
    if (o.args.size() != (change ? 4 : 3))
        throw UsageError(change ? "set needs ID LAYER VALUE" : "value needs ID LAYER");
    const int id = parseInt("ID", o.args[1], 899, 0x3FFF);
    const int layer = parseInt("LAYER", o.args[2], 1, 4) - 1;

    Session s(o);
    s.selectEditBuffer(layer);
    const auto range = s.range(id);
    const int old = s.read(id);
    std::cout << "Parameter " << id << ": " << old << " (" << range.min << " to " << range.max << ", default "
              << range.initial << (range.readOnly ? ", read only" : "") << ")\n";
    if (!change)
        return 0;
    if (range.readOnly)
        throw std::runtime_error("the synth does not allow changing this parameter");
    const int value = parseInt("VALUE", o.args[3], range.min, range.max);
    s.send(p2k::parameterEdit(o.id, id, value));
    const int now = s.read(id);
    std::cout << "Sent " << value << ", read back " << now << "\n";
    return now == value ? 0 : 1;
}

p2k::PresetDump loadPreset(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
        throw std::runtime_error("cannot read " + path);
    const Bytes file{std::istreambuf_iterator<char>(f), {}};
    SysexInbox messages;
    messages.push(file);
    p2k::PresetReceiver receiver;
    while (const auto m = messages.waitPop(Millis(0)))
        if (receiver.feed(*m) == p2k::PresetReceiver::Step::Done)
            return receiver.dump();
    throw std::runtime_error("no complete preset found in " + path);
}

std::shared_ptr<const DeviceDescription> loadDevice()
{
    std::ifstream in(P2K_JSON);
    return std::make_shared<const DeviceDescription>(DeviceDescription::fromJson(nlohmann::json::parse(in)));
}

// Uses the driver, so that it is tested with the real synth.
int edit(const Options &o, bool every)
{
    if (o.args.size() != (every ? 1 : 3))
        throw UsageError(every ? "editall takes no arguments" : "edit needs PARAM VALUE");
    const auto device = loadDevice();
    const auto &all = device->parameters;
    const auto p =
        std::find_if(all.begin(), all.end(), [&](const ParameterDef &d) { return !every && d.id == o.args[1]; });
    if (!every && p == all.end())
        throw UsageError("unknown parameter: " + o.args[1]);
    const int value = every ? 0 : parseDisplayValue(*p, o.args[2]);

    const auto ports = WinMidiTransport::list();
    const Proteus2000Driver driver(device, o.id);
    SysexInbox inbox;
    WinMidiTransport midi(choosePort(ports.inputs, o.in, "input"), choosePort(ports.outputs, o.out, "output"), inbox);
    PacedSender sender(midi, device->messageGap);
    const auto read = [&] {
        auto r = fetchEditBuffer(driver, sender, inbox, Millis(o.timeoutMs));
        if (!r.patch)
            throw std::runtime_error(r.error);
        return *r.patch;
    };
    const auto before = read();
    auto wanted = before;
    // wanted also gets what the synth changes by itself.
    const auto change = [&](const ParameterDef &d, int raw) {
        wanted = driver.edited(wanted, d, raw);
        enqueueEdit(driver, sender, wanted, d);
    };
    const auto compare = [&] {
        const auto after = read();
        int wrong = 0;
        for (const auto &d : all)
            if (after.get(d) != wanted.get(d))
            {
                ++wrong;
                std::cout << d.id << ": expected " << wanted.get(d) << ", is " << after.get(d) << "\n";
            }
        wanted = after;
        return wrong;
    };
    if (every)
    {
        for (const auto &d : all)
        {
            // Not to ROMs or contents that may not exist.
            const int now = before.get(d);
            const int limit = d.max > 1000 ? 1 : d.values.empty() ? d.max : d.values.back();
            const int next = d.name.ends_with("ROM") ? now : now == limit ? d.valueOfLabel(0) : limit;
            change(d, next);
        }
        int wrong = compare();
        std::cout << all.size() << " parameters changed one by one, " << wrong << " not as expected\n";
        // Those that make the synth change others, again in any order.
        std::vector<const ParameterDef *> linked;
        for (const auto &d : all)
            if (driver.editKey(d) != d.id || d.id.starts_with("fx"))
                linked.push_back(&d);
        std::mt19937 random(1);
        for (int i = 0; i < 400; ++i)
        {
            const auto &d = *linked[random() % linked.size()];
            change(d, d.min + static_cast<int>(random() % static_cast<unsigned>(d.max - d.min + 1)));
        }
        const int more = compare();
        std::cout << "400 random changes of " << linked.size() << " linked parameters, " << more
                  << " not as expected\n";
        wrong += more;
        for (auto &message : driver.encodeEditBuffer(before))
            sender.enqueue(std::move(message));
        const bool restored = differences(before, read()).empty();
        std::cout << (restored ? "The preset is back as it was\n" : "Select the preset again on the synth\n");
        return wrong == 0 && restored ? 0 : 1;
    }
    change(*p, value);
    const auto after = read();
    std::cout << before.name() << ": " << p->id << " was " << p->display(before.get(*p)) << ", is "
              << p->display(after.get(*p)) << "\n";
    const bool ok = differences(wanted, after).empty();
    std::cout << (ok ? "Nothing else changed\n" : "NOT as expected:\n");
    for (const auto &d : differences(wanted, after))
        std::cout << "  " << d << "\n";
    return ok ? 0 : 1;
}

// Uses the driver. The preset replaces the current one of the channel.
int select(const Options &o)
{
    if (o.args.size() != 3)
        throw UsageError("select needs N ROM");
    const int number = parseInt("N", o.args[1], 0, p2k::kEditBuffer - 1);
    const int rom = parseInt("ROM", o.args[2], 0, 0x3FFF);
    const auto ports = WinMidiTransport::list();
    SysexInbox inbox;
    WinMidiTransport midi(choosePort(ports.inputs, o.in, "input"), choosePort(ports.outputs, o.out, "output"), inbox);
    const auto device = loadDevice();
    const Proteus2000Driver driver(device, o.id, o.channel - 1);
    PacedSender sender(midi, device->messageGap);
    const auto start = Clock::now();
    const auto r = selectVoice(driver, sender, inbox, {"", "", number + 1, {}, rom}, number, Millis(o.timeoutMs));
    if (!r.patch)
        throw std::runtime_error(r.error);
    std::cout << "Selected " << printable(r.patch->name()) << " in "
              << std::chrono::duration_cast<Millis>(Clock::now() - start).count() << " ms\n";
    return 0;
}

// Prints the parameters of saved presets; with several files only what is not understood.
int show(const Options &o)
{
    if (o.args.size() < 2)
        throw UsageError("show needs FILE");
    const auto device = loadDevice();
    for (std::size_t i = 1; i < o.args.size(); ++i)
    {
        Patch patch(device);
        patch.setBlock("preset", loadPreset(o.args[i]).data);
        std::cout << printable(patch.name()) << "\n";
        for (const auto &p : device->parameters)
        {
            const int value = patch.get(p);
            if (!p.accepts(value))
                std::cout << "  " << p.id << " = " << value << "  (unexpected)\n";
            else if (o.args.size() == 2)
                std::cout << "  " << p.id << " = " << p.display(value) << "\n";
        }
    }
    return 0;
}

// Loads a saved preset into the edit buffer and reads it back.
int send(const Options &o)
{
    if (o.args.size() != 2)
        throw UsageError("send needs FILE");
    const auto preset = loadPreset(o.args[1]);
    const auto out = p2k::encodeForEditBuffer(o.id, preset);
    Session s(o);
    const auto start = Clock::now();
    for (const auto &m : out)
        s.send(m, Millis(o.pauseMs));
    const auto ms = std::chrono::duration_cast<Millis>(Clock::now() - start).count();
    std::cout << "Sent \"" << preset.name() << "\" in " << ms << " ms\n";
    for (const auto &m : s.unasked())
        std::cout << "The synth says: " << Session::hex(m) << "\n";
    const auto now = s.readPreset(p2k::kEditBuffer, p2k::kUserRom);
    const bool same = now.data == preset.data;
    std::cout << (same ? "Read back: identical\n" : "Read back: DIFFERENT, \"" + now.name() + "\"\n");
    return same ? 0 : 1;
}

// Sends many changes of one parameter, like a knob being turned, to find out how fast the
// synth can take them. Puts the old value back.
int stream(const Options &o)
{
    if (o.args.size() != 5)
        throw UsageError("stream needs ID LAYER COUNT INTERVAL");
    const int id = parseInt("ID", o.args[1], 899, 0x3FFF);
    const int layer = parseInt("LAYER", o.args[2], 1, 4) - 1;
    const int count = parseInt("COUNT", o.args[3], 1, 10000);
    const Millis interval(parseInt("INTERVAL", o.args[4], 1, 1000));

    Session s(o);
    s.selectEditBuffer(layer);
    const int old = s.read(id);
    const auto range = s.range(id);
    if (range.readOnly || range.max <= range.min)
        throw std::runtime_error("this parameter cannot be changed");
    // Up to 20 values, going up and ending next to the old one.
    const int last = old > range.min ? old - 1 : old + 1;
    const int values = std::min(20, last - range.min + 1);
    const auto start = Clock::now();
    for (int i = 1; i <= count; ++i)
    {
        s.send(p2k::parameterEdit(o.id, id, last - (count - i) % values), Millis(0));
        std::this_thread::sleep_until(start + i * interval);
    }
    const auto sent = Clock::now();
    const auto answers = s.unasked();
    std::optional<int> now;
    std::string error;
    try
    {
        now = s.read(id);
    } catch (const std::exception &e)
    {
        error = e.what();
    }
    const auto ms = [](auto d) { return std::chrono::duration_cast<Millis>(d).count(); };
    std::cout << count << " changes in " << ms(sent - start) << " ms, last " << last << ", read back "
              << (now ? std::to_string(*now) : error) << " after " << ms(Clock::now() - sent) << " ms, "
              << answers.size() << " unasked messages\n";
    for (const auto &m : answers)
        std::cout << "  " << Session::hex(m) << "\n";
    std::this_thread::sleep_for(Millis(500));
    s.send(p2k::parameterEdit(o.id, id, old));
    const bool restored = s.read(id) == old;
    std::cout << (restored ? "Old value is back\n" : "The old value was NOT restored\n");
    return now == last && answers.empty() && restored ? 0 : 1;
}

// What the synth says about its parameters, one line each.
int table(const Options &o)
{
    if (o.args.size() != 4)
        throw UsageError("table needs FIRST LAST LAYER");
    const int first = parseInt("FIRST", o.args[1], 1, 0x3FFF);
    const int last = parseInt("LAST", o.args[2], first, 0x3FFF);
    const int layer = parseInt("LAYER", o.args[3], 1, 4) - 1;

    Session s(o);
    s.selectEditBuffer(layer);
    for (int id = first; id <= last; ++id)
        try
        {
            const auto r = s.range(id);
            std::cout << id << " " << s.read(id) << " " << r.min << " " << r.max << " " << r.initial
                      << (r.readOnly ? " read only" : "") << "\n";
        } catch (const std::exception &e)
        {
            std::cout << id << " error: " << e.what() << "\n";
        }
    return 0;
}

// Edisyn says that single changes are not heard after a whole preset was sent. Finds out
// with the help of the user's ears, by turning the volume of all layers down.
int listen(const Options &o)
{
    constexpr int kVolume = 1410, kSilent = -96, kRomOfChannel = 138;
    const auto ask = [](const std::string &question) {
        std::cout << question << std::flush;
        std::string line;
        if (!std::getline(std::cin, line))
            throw std::runtime_error("stopped. Select the preset again on the synth to undo the changes");
        return line;
    };
    ask("Close synthedit. Select another preset on the synth, then the one to test again.\nThen press Enter. ");

    Session s(o);
    const auto original = s.readPreset(p2k::kEditBuffer, p2k::kUserRom);
    std::cout << "The edit buffer holds \"" << original.name() << "\".\n";
    if (ask("Is that the preset on the display? (y/n) ") != "y")
        throw std::runtime_error("the edit buffer is not the preset on the display; nothing was changed");

    // Where the volumes are in the data.
    using D = p2k::PresetDump;
    const auto &n = original.counts;
    const int layerSize = std::accumulate(n.begin() + D::LayerGeneral, n.end(), 0);
    const auto volumeAt = [&](int layer) {
        const int words = n[D::Common] + n[D::Reserved] + n[D::Effects] + n[D::Links] + layer * layerSize + 1;
        return p2k::kNameLength + 2 * static_cast<std::size_t>(words);
    };
    auto silent = original;
    std::vector<int> volumes;
    for (int layer = 0; layer < n[D::Layers]; ++layer)
    {
        const auto at = volumeAt(layer);
        volumes.push_back(p2k::signedWord(original.data, at));
        silent.data[at] = kSilent & 0x7F;
        silent.data[at + 1] = kSilent >> 7 & 0x7F;
    }

    const auto setVolumes = [&](const std::vector<int> &values) {
        for (std::size_t layer = 0; layer < values.size(); ++layer)
            s.send(p2k::editBufferEdit(o.id, static_cast<int>(layer), {kVolume, values[layer]}));
    };
    const auto sendPreset = [&](const D &preset) {
        for (const auto &m : p2k::encodeForEditBuffer(o.id, preset))
            s.send(m, Millis(o.pauseMs));
    };
    const auto all = [&](int value) { return std::vector<int>(volumes.size(), value); };
    int step = 0;
    std::string summary;
    const auto heard = [&](const std::string &what) {
        const auto channel = static_cast<std::uint8_t>(o.channel - 1);
        for (;;)
        {
            s.send(Bytes{static_cast<std::uint8_t>(0x90 | channel), 60, 100}, Millis(1200));
            s.send(Bytes{static_cast<std::uint8_t>(0x80 | channel), 60, 0}, Millis(300));
            const auto answer = ask(std::to_string(step + 1) + ". Did you hear a note? (y/n, Enter: again) ");
            if (answer != "y" && answer != "n")
                continue;
            summary += std::to_string(++step) + ". " + what + ": " + (answer == "y" ? "heard" : "silent") + "\n";
            return answer == "y";
        }
    };

    heard("unchanged");
    setVolumes(all(kSilent));
    heard("turned down with single changes");
    setVolumes(volumes);
    heard("turned up with single changes");
    sendPreset(silent);
    heard("whole preset sent, turned down");
    sendPreset(original);
    heard("whole preset sent, unchanged");
    setVolumes(all(kSilent));
    if (heard("then turned down with single changes"))
    {
        // Edisyn's way out: writing the ROM of the channel's preset, here with the value it has.
        s.send(p2k::parameterEdit(o.id, kRomOfChannel, s.read(kRomOfChannel)));
        heard("after the extra message");
        setVolumes(all(kSilent + 1));
        heard("turned down again after it");
    }
    sendPreset(original);
    const bool restored = s.readPreset(p2k::kEditBuffer, p2k::kUserRom).data == original.data;
    std::cout << "\nResult for \"" << original.name() << "\":\n"
              << summary << (restored ? "The preset is back as it was.\n" : "Select the preset again on the synth.\n");
    return 0;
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
    if (command == "controllers")
        return controllers(o);
    if (command == "value" || command == "set")
        return parameter(o, command == "set");
    if (command == "listen")
        return listen(o);
    if (command == "table")
        return table(o);
    if (command == "edit" || command == "editall")
        return edit(o, command == "editall");
    if (command == "select")
        return select(o);
    if (command == "show")
        return show(o);
    if (command == "send")
        return send(o);
    if (command == "stream")
        return stream(o);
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
