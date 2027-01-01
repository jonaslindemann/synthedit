# Synth patch editor/librarian

Modular patch editors and a librarian in C++20/Qt 6 for four hardware synths:
Roland JV-1080, Roland JV-2080, E-mu Proteus 2000, Yamaha TX81Z.
All are connected through WIDI Bluetooth MIDI adapters.

## Status

- Done: Qt-free core, TX81Z edit-buffer driver, TX81Z description (96 parameters),
  simulated round-trip test (passes; clean with -Wall -Wextra, ASan and UBSan),
  Windows command-line tool with libremidi port code, first Qt UI (reads the edit
  buffer, live edits, undo, note keyboard; confirmed on the real TX81Z).
- Works on a real TX81Z over WIDI (2027-01-01, channel 1), all verified by
  read-back: reading the edit buffer, changing one VCED (op1.level) and one ACED
  (op1.waveform) parameter, and sending a whole voice.
- Missing: UI for voice names and .syx files, SQLite librarian, TX81Z banks (VMEM) and
  performances (PCED/PMEM), JV and Proteus drivers.

## Build and test

Dependencies (nlohmann-json, libremidi) come from vcpkg in manifest mode. Set
VCPKG_ROOT, or define it in CMakeUserPresets.json (not in git; preset `local`).

    cmake --preset windows        # or: cmake --preset local
    cmake --build --preset release
    ctest --preset release

Qt 6 (6.5 or later, MSVC build) is not taken from vcpkg. Set the CMake cache variable
SYNTHEDIT_QT_DIR to the installation, e.g. `E:/Qt/6.12.1/msvc2022_64`, in
CMakeUserPresets.json, with -D, or as an environment variable before the first
configure. If it is empty, CMake searches the usual places and skips the UI when
there is no Qt. `SYNTHEDIT_BUILD_UI=OFF` always skips it.

`vcpkg-ports/libremidi` overrides vcpkg's libremidi 5.4.3 with a later commit that
fixes buffer handling when a WinMM input port is closed.

## Files

- `synthcore.hpp`: DeviceDescription, Patch, DumpReceiver, SynthDriver,
  DriverRegistry, MidiTransport, PacedSender
- `yamaha4op_driver.hpp`: TX81Z protocol (VCED + ACED)
- `tx81z.json`: parameter description; operators use a template with instances
- `midi_session.hpp`: SysexInbox (reassembles SysEx, thread-safe), fetchEditBuffer,
  decodeDump, value parsing and patch comparison; no MIDI library or synth specifics
- `midi_ports.hpp`, `winmm_backend.hpp`: port listing and opening; the interface
  and its libremidi implementation, shared by the tool and the UI
- `ui/`: Qt UI. MainWindow builds the controls from the description (`page` = tab,
  `group` = box), PatchEditor holds the patch and undo stack, MidiWorker does all
  MIDI on its own thread. NoteKeyboard plays notes from the computer keyboard
  (Renoise layout, by scan code, through an application event filter) or the mouse;
  notes bypass PacedSender so that they are not late. Nothing in it is specific to the TX81Z except `main.cpp`.
- `fake_tx81z.hpp`: simulated synth for the tests
- `tx81z_cli.cpp`: command-line tool (list, params, get, set, send); Windows only
- `test_tx81z.cpp`, `test_midi_session.cpp`, `ui/test_ui.cpp`: hardware-free tests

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

Add voice names and opening/saving .syx files to the UI, then the librarian. The
TX81Z is connected through the WIDI Uhost.
