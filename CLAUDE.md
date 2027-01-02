# Synth patch editor/librarian

Modular patch editors and a librarian in C++20/Qt 6 for four hardware synths:
Roland JV-1080, Roland JV-2080, E-mu Proteus 2000, Yamaha TX81Z.
All are connected through WIDI Bluetooth MIDI adapters.

## Status

- Done: Qt-free core, TX81Z edit-buffer driver, TX81Z description (96 parameters),
  simulated round-trip test (passes; clean with -Wall -Wextra, ASan and UBSan),
  Windows command-line tool with libremidi port code, Qt UI (live edits, undo, note
  keyboard, voice names, .syx files with one or many voices, loading stored voices,
  reading the internal bank).
- Works on a real TX81Z over WIDI (2027-01-01, channel 1), all of the UI and, verified
  by read-back: reading the edit buffer, selecting stored voices from every bank
  (names match the manual, settings restored), changing one VCED (op1.level) and one
  ACED (op1.waveform) parameter, and sending a whole voice.
- Reading the internal bank works on the real TX81Z with `tx81z_cli`; the UI's bank
  panel is tested only against the simulated synth. Unpacking was compared with six
  voices loaded one by one: a valid voice is identical, and five damaged ones differ
  only where the synth forces values into range while loading.
- Initializing bank I (all voices replaced with I01) works on the real TX81Z with
  `tx81z_cli init`, verified by read-back; the UI button is tested only against the
  simulated synth.
- Editing voices in the bank list and storing them ("Write bank to synth") works on the
  real TX81Z.
- Writing a bank file to the synth works on the real TX81Z from the UI; `tx81z_cli write`
  uses the same code but has not been run on it.
- Loading presets into the bank list ("Load into") works on the real TX81Z.
- Voice library (UI): imports files and folders, searches by name, loads voices. Works on the
  real TX81Z.
- Adding the window's voice to the library, favourites and deleting work with the
  real TX81Z.
- FM editor page (drawn algorithm, draggable envelope) and the tabbed side panel: tested
  against the simulated synth; no result from the real one noted yet.
- Compare (A/B) is tested only against the simulated synth.
- Renaming in the library is tested automatically only; it does not involve the synth.
- Launch Control XL 3 as a controller: works with the real one, both with
  the real TX81Z and the real Proteus 2000.
- Proteus 2000: `p2k_cli` reads identity, ROMs, presets and names from the real synth (over
  WIDI), changes single parameters of the edit buffer (layer 1's volume) and sends whole
  presets to it, verified by read-back and by ear. The driver works there for reading, sending and editing: all 735
  parameters changed one by one ((`p2k_cli editall`). Selecting stored presets, user and ROM,
  works there too (`p2k_cli select`).
- The window works with the Proteus 2000 too (Synth menu): reading, sending, edits, files and
  library. Works with the real one, including the list of presets; the driver's rules for values
  that change others match the real one (`p2k_cli editall`). The Presets tab lists the banks of
  the synth and reads their names.
- Layers page for the Proteus 2000 (drawn envelopes, filter, LFOs, patchcords): works with the
  real one.
- Instrument names in the layers (Synth menu, or the button in the Instrument box): all 1174 were
  read from the real synth with `p2k_cli names`, and choosing from the list works there. Reading
  them in the window is tested only against the simulated synth.
- Controllers page for the Proteus 2000 (knobs for the realtime controllers A-L): works with the
  real one.
- Missing: TX81Z performances (PCED/PMEM), JV drivers.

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

`src/` is the include root ("core/synthcore.hpp"); files in one directory include
each other by plain name. `core` depends on nothing else here; `devices` and `midi`
depend only on `core`.

- `src/core/`: no Qt, MIDI library or synth specifics
  - `synthcore.hpp`: DeviceDescription, Patch, DumpReceiver, VoiceSelector,
    SynthDriver, DriverRegistry, MidiTransport, PacedSender
  - `midi_session.hpp`: SysexInbox (reassembles SysEx, thread-safe),
    fetchEditBuffer, fetchBank, writeBank, selectVoice, decodeVoices, value parsing and patch
    comparison
  - `midi_ports.hpp`: interface for listing and opening ports
- `src/devices/`: one driver per protocol family, one JSON description per device
  - `yamaha4op_driver.hpp`: TX81Z protocol (VCED + ACED, VMEM, voice selection)
  - `tx81z.json`: parameters, banks and preset names (all 128 as read
    from the real synth; the manual misspells some); operators use a template with instances
  - `proteus2000_protocol.hpp`: messages of the Proteus 2000; `proteus2000_driver.hpp`: the
    SynthDriver. It never writes to stored presets
  - `proteus2000.json`: a preset as one block of 1494 bytes, the order of the dump. `number` is
    the synth's parameter id. Lists with gaps are in `tables`, patchcords use `repeat`
  - `yamaha4op_fm.hpp`: algorithms, frequencies and waveforms, for drawing and display
- `src/controllers/launch_control_xl3.hpp`: messages of the MIDI controller, no synth or Qt
- `src/midi/winmm_backend.hpp`: `midi_ports.hpp` implemented with libremidi
  (input) and WinMM directly (output)
- `src/cli/`: `tx81z_cli` (list, params, voices, get, select, bank, init, write, set,
  send) and `p2k_cli` (list, info, preset, names, controllers, value, table, set, edit,
  editall, stream, listen, show, send; never changes stored presets);
  Windows only
- `src/ui/`: Qt UI. MainWindow builds the controls from the description (`page` =
  tab, `group` = box), PatchEditor holds the patch and undo stack, MidiWorker does
  all MIDI on its own thread. NoteKeyboard plays notes from the computer keyboard
  (Renoise layout, by scan code, through an application event filter) or the mouse;
  notes bypass PacedSender so that they are not late. Specific to
  some synths are `main.cpp` (`application.cpp` shows one window per synth, one after the other)
  and the editor pages, which MainWindow chooses by driver. They derive from EditorPage: FmPage
  (with fm_views) for `yamaha4op`, one operator at a time, algorithm and envelope drawn;
  LayerPage (with stage_envelope_view) and ControllersPage for `proteus2000`. Parameters they do
  not show get generated pages. VoiceLibrary keeps the library in SQLite through Qt Sql
  (`library.sqlite` in the user's application data folder).
- `tests/`: need no hardware; `fake_tx81z.hpp` and `fake_proteus2000.hpp` are simulated synths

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
- Library: SQLite, no synth-specific code. A voice is identified by its data without
  the name; every file it was found in is noted. Voices with impossible values are left
  out. Adding a sound the library has changes nothing. Renaming changes the library only, not
  files, the synth or the voice in the window. No tags: the user does not want them. Change `kVersion` and add a migration when changing the tables.

- Window layout: one row on top (voice name, Save menu, read, send, MIDI button), one side
  panel with the tabs Bank, Presets and Library, then the editor and keyboard, and messages in
  the status bar (`showProblem` for what went wrong, in the warning colour). MIDI ports are
  in a dialog. Every command is in the menus; a tab shows at most one button, and only when it
  can do something. Actions on one voice of a list are in its right-click menu. Add new
  commands to the menus, not as buttons.
- Knobs (`knob.hpp`) are for what one sweeps by ear (envelope, coarse, fine, feedback, LFO) and
  always have a number box. Output level is a slider, like the fader it will have on the
  controller. One drag or turn of the wheel is one undo step (sliderPressed to sliderReleased).
- Controller: switched on in the MIDI settings, off by default, as its DAW mode cannot be shared
  with other programs. SurfaceController has what all synths share,
  FmController and LayerController decide what its controls do and show; ControllerPort does
  its MIDI on a thread and drops outdated texts. Everything is sent again when the controller
  reports a mode change. Knobs are relative; faders wait until they pass the value. DAW mode is
  switched off when the window closes. Edits are ignored while locked or behind a dialog.
  It is on the ports MIDIIN2/MIDIOUT2 (LCXL3...). Guide: "Launch Control XL 3 programmer's
  reference guide" from Novation.
- Compare shows the original and sends it to the synth's edit buffer; PatchEditor keeps the
  edited voice. Everything but playing is disabled meanwhile (`locked` in setState). The
  original is the stored version for a voice of the bank, otherwise the voice as loaded.
- Colours are in `theme.cpp`: a palette and a small style sheet over Qt's Fusion style, dark
  (default) or light. Drawings take their colours from the palette; do not write colours
  elsewhere, and do not style number boxes in the sheet (Qt then drops their arrows).
  Font and menus follow Windows 11: Segoe UI Variable, semibold instead of bold, menu corners
  rounded by Windows, Alt letters underlined only after Alt.
- The UI is "live" while the synth is known to hold the window's voice; only then
  are edits sent. A failure ends that but keeps the voice in the window.
- Selecting a stored voice: see Selector in the Yamaha driver. It reads the
  synth's settings first, changes them only if needed and always puts them back.
- An unchanged bank is saved as the SysEx it came in, not packed again.
- Editing a voice from the bank changes it in the list at once (bankVoices_, marked *),
  without questions when switching voices. "Write bank to synth" stores all changes
  together, because the only tested way to store a voice is to send the whole bank. It
  first reads the bank and refuses if it is no longer the one that was shown. The user
  is asked only when changes would be lost (close, read or open another bank,
  initialize). Writing then continues with what the user wanted to do.
- Writing a bank overwrites stored voices: ask first, offer a backup, read back. The UI
  only overwrites a bank it has shown, on the connection it came from. Memory Protect
  (system setup byte 8) is never changed for the user.
- "Load into I07" (right click on a preset) loads it over the selected voice of the
  bank list. It is an edit that can be undone.
- Writing a bank file first reads the synth's bank, to offer a backup and to detect
  changes until it is overwritten. The list then becomes the synth's bank.
- Renaming sends the whole voice, which is confirmed on hardware; name bytes as
  parameter changes are not.

## TX81Z protocol facts

Checked against Edisyn's source and, where legible, the Yamaha manual:

- Operator order in VCED and ACED is 4, 2, 3, 1. Confirmed against the front panel
  of a real TX81Z (the manual scan is ambiguous).
- Request `F0 43 2n 7E "LM  8976AE" F7`. Expected reply: ACED, then VCED.
- When sending, ACED goes first: VCED received alone initialises ACED.
- Parameter change `F0 43 1n gg pp dd F7`, gg = 12 (VCED) or 13 (ACED).
- Operator 1 has no EG shift (excluded in the JSON).
- Edisyn notes manual errors: the PCED group is 10 hex, and the VMEM header size
  byte is 20 hex, not 10 (confirmed on the real synth).
- Bank request `F0 43 2n 04 F7`, internal bank only: 32 x 128 packed bytes with both
  VCED and ACED. Takes 1.4 s, so fetchDump's timeout counts from the last data.
- The WIDI adapter holds back a 5-byte SysEx until more data follows (a 15-byte one
  goes out at once). fetchDump therefore sends a filler `F0 7D ... F7` after a short
  request. Not measured for the 7-byte parameter changes.
- The adapter loses bursts of about 500 bytes or more, and the synth is then silent for
  10 s. WinMidiOutput therefore sends long messages in 48-byte pieces at 1000 us/byte;
  at 400 a bank broke off after 3518 bytes. libremidi cannot do that on Windows, so it
  only does input and port names.
- The synth stores a bank while receiving it: a broken transfer leaves it partly
  replaced. Unlike the manual says, Memory Protect stayed off after a bank was received.
- Voices are selected by program change, which goes through a user-editable table
  (request/bulk tag `LM  8976S1`, 128 x 2 bytes, 0-159 = I01-D32) and is ignored if
  "P. Change" (system setup `LM  8976S0`, byte 3: 0 off, 1 common, 2 individual) is
  off. The real synth here has it off, a non-factory table and
  random-looking voices in bank I, so expect out-of-range values from it.
- System setting: `F0 43 1n 10 7B pp dd F7`; table entry: `F0 43 1n 10 7F kk hh ll F7`.
  Both lead to utility mode, where program changes are ignored; the remote PLAY
  switch (`F0 43 1n 13 44 7F F7`, then 00) leads back. In play mode it toggles to
  performances.
- Algorithms 1, 5, 6 and 8 agree with the manual; 2, 3, 4 and 7 come from how the sound chip
  family is documented. Frequency ratios and fixed frequencies are computed; only their
  limits (0.50-27.57, 8-32640 Hz) are in the manual. Compare with the synth's display.
- The 50 ms message gap is a starting guess.

## Proteus 2000 protocol facts

From E-mu's "Proteus Family System Exclusive Specification 2.2"; items marked (E) are from
Edisyn's source only. The rest of this section was seen on the real synth here: device ID 18,
firmware 2.26, 512 user presets, one ROM with ID 4 (1024 presets, 1174 instruments).

- Header `F0 18 0F id 55 command`. Values are 14 bits, least significant 7 first, signed.
- The edit buffer is preset 16383 of ROM 0 (E, reading confirmed). User memory is ROM 0.
- There is no bank dump: one preset at a time, 1607 bytes in 8 messages, 0.93 s open loop. A
  name takes about 0.1 s.
- Data: name (16 bytes), then 52 common, 19 reserved (arpeggiator), 16 effects, 20 links and
  4 layers of 31 general, 3 filter, 10 LFO, 42 envelope and 72 patchcord values, in the order
  of the parameter ids. The header states the counts. Checked by comparing every parameter of
  layer 1 and the common part with the dump; Edisyn's "junk" value is parameter 1834.
- `tests/data/proteus2000_ranges.txt` has the ranges the synth reported (`p2k_cli table`); the
  description must agree. Not usable: the maximum -1 of ROM objects (instrument, riff...), and
  effect B's delay, which was 0 to 0 with the algorithm in use; it is -12 to 127 with others.
- 50 presets from ROM and user memory have no value that the description does not know.
- Seen on the display: cords are numbered from 1; the volume envelope has no repeat, so parameter
  1832 (not in the specification) is left out; the order of the keyboard tunings, which is
  Edisyn's and not the specification's (value 5 is Vallotti).
- Units: filter frequency (Hz) and glide (s/oct) follow the specification's formulas, as `scales`
  in the description; the table for the filter depends on its type. Vowel, phaser, flanger and
  12th-order filters have none and show the raw number. Not compared with the display yet: the
  specification says band-pass starts at 57 Hz, but its formula gives 83. LFO rates are raw numbers:
  the specification has no formula, only Edisyn has a list (0.08-18.14 Hz). Numbers are typed in
  the unit shown, also in `p2k_cli edit`.
- Envelopes play attack 1, attack 2, decay 1, decay 2, hold at decay 2's level until the key is
  released, then release 1 and 2; the parameter ids are in another order. Rate 0 as the fastest is
  inferred from a guitar preset with attack rates of 0, not confirmed. In mode "Factory" the
  volume envelope is the instrument's, so the page disables its values.
- Edits go to the preset that parameter 897 selects (-1: edit buffer) and the layer in 898 (0-3).
  The driver puts both and the edit in one message, so that an edit cannot reach a stored preset
  or the wrong layer.
- Values change others, in the synth: a new effect algorithm loads settings of the effect (the
  driver sends the patch's own along). A low limit (key, velocity, realtime, arpeggiator, links)
  above the high one pushes it up, and the other way round; a fade is cut to high - low. Effect
  B's delay is 0 except with algorithms 18-26. `SynthDriver::edited` does the same to the patch.
  The synth loads the settings of an algorithm late, often after it has taken those sent with it,
  so they are sent again after 120 ms (`followUp`; 20 ms was too short at times, 60 ms never).
- The device id (0-126) is not the MIDI channel: a connection needs both. Banks depend on the
  installed ROMs, so the window asks for them (`requestBanks`) and for the names, one bank when it
  is chosen (about 11 s). It keeps them in `emu.proteus2000.presets.json` beside the library.
- Instruments are numbered from 0 ("None") within their ROM; 1174 names take 100 s. They are a
  bank with `instruments` set, kept in `emu.proteus2000.instruments.json`. Names of presets are
  read first when both are wanted.
- Realtime controllers A-L are sources of patchcords. They listen to control changes that the
  user can assign (parameters 391-398 and 406-409; here 21-28, 78, 79, 91, 93), so the worker asks
  before it sends the first one. Turning them is not an edit of the preset. Parameters 915-922 and
  924-927 are where they start (-1: stay). The synth cannot be asked where they are. Whether it
  applies the starts when a preset is sent or edited is not known: the window sends them itself.
- Select a stored preset with one message that sets 129 (channel), 138 (ROM) and 130 (number), in
  this order; it takes effect at once. In separate messages the ROM is forgotten, and 138 always
  reads as 0. Bank select and program change, Edisyn's way, were ignored by the real synth although
  parameter 137 (receive program change) was 1; the reason is not known.
- The synth reports each parameter's range and default (command 04). Several ranges in the
  specification are wrong.
- Single edits arrive without errors every 5 ms for 2 s and every 10 ms for 20 s (volume only).
  Edisyn reports "Sysex too fast" for long streams; not seen here.
- A whole preset can be sent to the edit buffer and is heard; WinMidiOutput spreads it over
  1.6 s and no extra pause is needed (Edisyn: 150 ms per packet).
- After sending a whole preset, send parameter 897 = -1 again, even if it reads back as -1.
  Without it, edits were read back but not heard; with 897 and 898 sent before each edit they
  are heard (`p2k_cli listen`). That 897 is what matters is likely, not isolated. Edisyn's extra
  message (parameter 138) was not needed; do not send it.
- User presets are in flash memory, which wears out (E): never use one as scratch space.

## JV-1080/2080 protocol, nothing tried on a synth yet

From two open-source projects that cite the owner's manuals: hauti123/go-jv-1080 (a transcription
of the JV-1080's MIDI chapter, `doc/jv-1080-midi.md`) and tgoelles/jv2080-max-for-live (tested on a
JV-2080; non-commercial licence, do not copy from it). Compare with the manuals themselves: Roland's
site has both, but only after accepting its licence, which the user has to do.

- `F0 41 dev 6A cmd aa aa aa aa ... sum F7`, dev = unit number - 1 (17: 10 hex). cmd 11 asks for a
  size (RQ1, 4 bytes), cmd 12 is data (DT1), from and to the synth. Address, data and sum add up to
  0 modulo 128. Addresses have 7 bits per byte. Both models have the model ID 6A.
- At least 20 ms between messages when sending much (manual); the Max device sends one every 10 ms.
- The JV-1080 does not answer an identity request (KnobKraft). Ask for system common instead
  (address 0, size 28 hex). Byte 0 there is the mode: 0 performance, 1 patch, 2 GM.
- The patch being played is at 03 00 00 00 in patch mode. In performance mode each part has its own,
  complete, at 02 pp 00 00 (pp = part - 1; 02 09 is the rhythm set of part 10). Stored user patches
  are at 11 nn 00 00. The layout is the same everywhere, so the driver takes the base address.
- A patch is the common block at 00 00 and tones 1-4 at 10 00, 12 00, 14 00 and 16 00 of 129 bytes.
  Values marked # in the map are two bytes of 4 bits, high first (`Encoding::Nibbles`).
- Tones are the same in both models, except tone delay mode (0-6, JV-2080: 0-7). The common block
  has 72 bytes; the JV-2080 appends clock source and category (74). Its size tells the models apart.
- Performance: 01 00 00 00 (user: 10 nn), common (64 bytes, JV-2080: 68) and parts 1-16 at 10 00 to
  1F 00 (19 bytes, JV-2080: 26): receive switch, channel, patch group, id and number, level, pan,
  tuning, output, sends, receive switches, key range. Again the JV-2080 only appends.
- Patches are selected by bank select (80 user, 81 presets, 84 expansions) and program change. The
  JV-1080 has 4 expansion slots, the JV-2080 has 8 and preset bank E.

## Prior art

- Edisyn (Java, github.com/eclab/edisyn): TX81Z and Proteus 2000 editors
- KnobKraft Orm (C++/JUCE, AGPL): librarian with per-synth adaptations
- Use these as protocol references; check licences before copying any code.

## Next step

Possible for the controller: MIDI learn, the buttons on the side, and for the Proteus the upper
buttons 5-8.

Decided by the user (2027-01-02), in this order:
1. JV-1080 and JV-2080: one driver, a description for each. First a command-line tool that only
   reads (system common, current patch), then description, driver and editor page.
2. The multitimbral setups of all four synths (TX81Z performance, Proteus 2000 setup, JV
   performance), as a second kind of data beside the voice, with a description of its own.
3. A mixer per synth from one reusable part strip (sound, channel, volume, pan, on/off; it hides
   what a synth does not have), where a part opens its sound in the editor.
4. A window for playing live, with strips of any of the synths, and scenes saved on the computer
   that recall all synths without writing to their memories. This needs several connections at
   once; the window assumes one synth and one voice now. Whether the WIDI Uhost can serve all
   synths at the same time has to be tested.

LFO rates of the Proteus stay raw numbers: the user does not want them in Hz.

The synths are connected through the WIDI Uhost. `.syx` files are ignored by git; the factory banks
are in `assets/banks/` on the developer's computer only, the manuals in `../synthedit-manuals`.
