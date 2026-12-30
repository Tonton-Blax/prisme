# Changelog

PRISME is a phase-modulation and phase-distortion synthesizer for the M-VAVE FM-1. Entries are newest first. PRISME 03 Prototype 1 is a dated pre-release; PRISME 02 is identified by its commit; PRISME 01 predates this repository's Git history. No release or tag has been published.

## 03 Prototype 1 — 30 December 2026

**Status.** Playable pre-release prototype, not a stable release. Tested in the host simulator, WebAssembly and offline Chrome, and on the emulated pi32v2 firmware only; this firmware has not been flashed onto an FM-1. Measurements are emulated. No arpeggiator or sequencer is included: PLAY remains an audition note.

### Added

- **128-preset bank:** `001 GLASS`, `002 FLINT`, `003 MIST`, `004 SINE` and 124 independent playable `INIT` presets (`005`–`128`), with a bank-wide external CC map.
- **Perform and revised navigation:** HOME opens Perform (Cutoff, Resonance, Chorus Mix, Plate Mix); SELECT then walks PM Amount, Color and Level. EDIT alternates OSC (Ratio, Fine, Level, PM Amount) and PD (Color, Shape A, Shape B); FX cycles Filter, Chorus and Plate. Each section remembers its last row and section.
- **SEL sub-pages:** on modulation rows SEL cycles Value → Source → signed Depth; PM uses four states (PM Amount → PM Source → Index Control → Control Depth). Holding SEL while turning temporarily borrows Source, and leaving the row keeps the new setting.
- **More modulation:** signed modulation of Ratio (continuous semitones), Fine (cents) and Level (%) per operator, alongside PM, PD and the four cutoff links; new routes default to OFF. Control sources are E1–E4, L1–L4, VEL, KEY and X1–X4; existing oscillator-based PM and PD sources are kept.
- **Stereo effects:** Double chorus (Rate, Depth, Width, Mix) followed by Plate 22 reverb (22.05 kHz: Size, Decay, Tone, Mix), after the voice sum and before output protection. Mix 0 is an exact dry bypass; the reverb's conversion filter affects only the wet signal; effects have no user modulation routes.
- **Panic:** CC120/CC123 or stop clears all notes and effect tails; the next note starts immediately with the current preset's effect settings.
- **Web prototype:** standalone offline `PRISME-03-Prototype-1.html` with an English quick guide and optional Web MIDI input.

### Changed

- **Bank workflow:** stored in v3; old v1/v2 banks migrate in RAM with their four sounds preserved, and nothing is written until explicit SAVE. SAVE writes groups first and the manifest last, reports `SAVE ERROR` on failure and keeps edits in RAM for retry; a clean SAVE writes nothing.
- **PRESETS navigation:** PRESETS steps one preset at a time; SEL + PRESETS jumps ±16.
- **Filter and alias values:** SEL on the Filter base row cycles base → four cutoff sources → four signed cutoff depths → base. HOME and EDIT expose the same values and routes without copies; OFF keeps its stored depth.

### Compatibility

- The PRISME 02 emulator (`PRISME.html`, key `prisme-emu-store`, four factory sounds) is left intact. PRISME 03 Prototype 1 uses key `prisme-03-prototype-1-store` and does not automatically import a PRISME 02 browser save.
- Old banks load in RAM without writing: v1 is 276 bytes (`0x50525301`) with four 68-byte sounds; v2 is 396 bytes (`0x50525302`). A migrated bank keeps its old four sounds and is not the factory bank; SAVE converts it to v3.
- Web playback is tested at 44.1 and 48 kHz; the page has no network dependency.

### Known limitations

- Emulated verification only: host `make test`, Node WASM at 44.1/48 kHz, offline Chrome and emulated pi32v2 (`fm1-live`). No PRISME 03 firmware was flashed to an FM-1, no hardware audio or SAVE timing was measured, and no human listening test is claimed.
- No arpeggiator or sequencer (deferred; see `docs/backlog.md`).
- Only the Double chorus and the Plate 22 reverb are included. Preset names are fixed (no rename/copy menu) and effect parameters are not modulation destinations.
- Web MIDI is optional and browser-dependent (tested in Chrome). Web persistence depends on the browser's `localStorage`; quota or blocked storage is not surfaced by the page. FM aliasing remains possible at extreme settings because there is no oversampling.

## 02 — commit `1119be6`

**Status.** First PRISME firmware actually flashed to and rebooted on an FM-1; that establishes booting only — no musical validation on hardware is attested. Measurements are emulated (host, WebAssembly and emulated pi32v2). In development; no stable release published.

### Added

- **Per-voice low-pass filter** after the four operators are summed: K35 (two-pole, 12 dB/oct) or Ladder (four-pole, 24 dB/oct), cutoff 50 Hz–18 kHz, resonance, drive and On/Off bypass; four signed cutoff modulation links, with KEY tracking octave for octave.
- **PM index controller (PM Mod)** per operator; OFF or depth 0 restores the previous PM sound exactly.
- **Play and MIDI:** Poly/Mono, Oldest/Quietest voice stealing, Legato, Glide, Snappy/Normal/Analog envelopes, stereo Spread, 14-bit pitch bend with Bend Range and per-oscillator targets, bank-wide external CC map X1–X4 (defaults CC 1 / 2 / 11 / 64), CC120/123 stop, and optional Web MIDI input in the browser.
- **Sound and presentation:** English instrument text, panel and announcements; four factory sounds GLASS, FLINT, MIST and SINE; procedural **Signal** boot splash.
- **Bank v2** (`0x50525302`, 396 bytes) with four 97-byte sounds and the CC map; v1 migration in RAM.

### Changed

- Operator rows go from 17 to 19 (adding PM Mod source and depth), with sound-wide settings for filter, play and MIDI.
- Navigation: FX opens PD then toggles PD/FILTER; GLO becomes five pages (Play, Sound, Bend, MIDI and read-only DSP); SELECT steps and wraps rows; SEL shortcuts and source locking; ALGORITHM moves focus without changing the sound.
- The browser emulator `PRISME.html` continues with the 02 filter and play model; filter screens show model, cutoff in Hz/kHz and explicit BYPASS.
- Documentation: `docs/guide.md` and `docs/architecture.md` cover playing, the bank format and emulated measurements.

### Compatibility

- PRISME 02 browser saves use key `prisme-emu-store` in `PRISME.html`. Old v1 banks (276 bytes, `0x50525301`) are migrated in RAM on read; SAVE writes v2 in place. A migrated bank keeps its old four sounds and is not the factory bank.
- Invalid or oversized bank data is rejected to factory defaults in RAM without writing. PRISME 03 Prototype 1 uses a separate browser key and does not import PRISME 02's Web save automatically.

### Known limitations

- No hardware audio measurement or human listening test is claimed; measurements are emulated. The one-core build exceeded the 70 % peak audio budget target in the final emulated scenarios; the retained build is two-core with local fallback, and hardware second-core failure was not injected.
- FM aliasing remains possible (no oversampling). Web MIDI is opt-in and browser-dependent, tested in Chrome.
- Scope: four voices, four factory sounds, one filter model active at a time, no effects, no arpeggiator or sequencer, no DX7 bank import, no sustain pedal (CC64 is only a modulation source).

## 01 — pre-Git

**Status.** Initial PRISME synthesizer, created before this repository's Git history. No commit, tag, date or publication is recorded; the details below are limited to what the preserved v1 format and project notes establish.

### Added

- **Four-voice, four-operator phase-modulation and phase-distortion synthesizer** for the M-VAVE FM-1, with per-operator envelope, LFO, PM source and two cycle-alternating phase-distortion shapes.
- **Four editable presets** in the v1 bank: 276 bytes (`0x50525301`), four 68-byte sounds (17 parameter rows × 4 operators); modulation sources are OFF, O1–O4, E1–E4 and L1–L4.
- **Four-column panel concept:** K1–K4 keep their column, SELECT chooses rows, SEL+K changes a modulation source and ALGORITHM moves display focus; evaluation used a standalone offline Web emulator plus host and emulated pi32v2 builds.

### Compatibility

- PRISME 02 and 03 still read the v1 bank: migration preserves all four 68-byte sounds and adds newer settings neutral.

### Known limitations (historical)

- Emulation only; no hardware flash or release is attested in the repository.
- No filter, effects, external CC map or the later play modes; v1 has no VEL, KEY or X1–X4 sources.
