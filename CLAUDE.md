# Synth patch editor/librarian

Modular patch editors and a librarian in C++20/Qt 6 for four hardware synths:
Roland JV-1080, Roland JV-2080, E-mu Proteus 2000, Yamaha TX81Z.
All are connected through WIDI Bluetooth MIDI adapters.

## Status

- Done: Qt-free core, TX81Z edit-buffer driver, TX81Z description (96 parameters),
  simulated round-trip test (passes; clean with -Wall -Wextra, ASan and UBSan),
  Windows command-line tool with libremidi port code.
- Works on a real TX81Z over WIDI (2027-01-01, channel 1): reading the edit buffer
  and changing one VCED (op1.level) and one ACED (op1.waveform) parameter, both
  verified by read-back.
- NOT yet tested on hardware: sending a whole voice (encodeEditBuffer).
- Missing: Qt UI, SQLite librarian, TX81Z banks (VMEM) and
  performances (PCED/PMEM), JV and Proteus drivers.

## Build and test

    cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure

nlohmann/json is found on the system or fetched by CMake. On Windows, libremidi is
fetched too, pinned to a commit after v5.4.3 because v5.4.3 does not compile with
MSVC 14.52.

## Files

- `synthcore.hpp`: DeviceDescription, Patch, DumpReceiver, SynthDriver,
  DriverRegistry, MidiTransport, PacedSender
- `yamaha4op_driver.hpp`: TX81Z protocol (VCED + ACED)
- `tx81z.json`: parameter description; operators use a template with instances
- `midi_session.hpp`: SysexInbox (reassembles SysEx, thread-safe), fetchEditBuffer,
  value parsing and patch comparison; no MIDI library or synth specifics
- `tx81z_cli.cpp`: command-line tool (list, params, get, set); Windows only
- `test_tx81z.cpp`, `test_midi_session.cpp`: hardware-free tests

## Design decisions

- Core stays free of Qt. Qt wraps it (models, QUndoStack, timers, threads).
- Raw bytes are the truth; parameters are a view, so unknown bytes survive.
- One C++ driver per protocol family, one JSON description per device. UI pages
  are generated from the description; custom widgets only where useful.
- DumpReceiver can return replies mid-dump, for the Proteus 2000 handshake.
- PacedSender is single-threaded: call `pump()` from a timer. It spaces messages
  by DIN wire time plus a per-device gap and coalesces queued edits by key.
- MIDI library: libremidi, WinMM backend (the WIDI Uhost is a normal USB MIDI port).
- SysEx is reassembled by SysexInbox from libremidi's raw data: libremidi's own
  reassembly keeps active-sensing bytes that arrive inside a split message.
- Librarian: SQLite, no synth-specific code.

## TX81Z protocol facts

Checked against Edisyn's source and, where legible, the Yamaha manual:

- Operator order in VCED and ACED is 4, 2, 3, 1. Confirmed against the front panel
  of a real TX81Z (the manual scan is ambiguous).
- Request `F0 43 2n 7E "LM  8976AE" F7`. Expected reply: ACED, then VCED.
- When sending, ACED goes first: VCED received alone initialises ACED.
- Parameter change `F0 43 1n gg pp dd F7`, gg = 12 (VCED) or 13 (ACED).
- Operator 1 has no EG shift (excluded in the JSON).
- Edisyn notes manual errors: the PCED group is 10 hex, and the VMEM header size
  byte is 20 hex, not 10.
- The 50 ms message gap is a starting guess.

## Unverified, check the MIDI implementation charts first

- JV-1080/2080: address-mapped Roland SysEx (RQ1/DT1), about 40 ms between
  packets. Needs block addresses added to the description format.
- Proteus 2000: numbered 14-bit parameters; dumps can use a packet handshake.

## Prior art

- Edisyn (Java, github.com/eclab/edisyn): TX81Z and Proteus 2000 editors
- KnobKraft Orm (C++/JUCE, AGPL): librarian with per-synth adaptations
- Use these as protocol references; check licences before copying any code.

## Next step

Reading and single-parameter edits are confirmed on the TX81Z, so UI work can
start. Before the librarian relies on it, test sending a whole voice: read the
edit buffer, send it back and compare. The TX81Z is connected through the WIDI
Uhost, not the UMC1820.
