# PRISME 02 · Design notes and measurements

PRISME 02 keeps the core idea of PRISME 01: while a note is sounding, one encoder changes the timbre, another chooses what modulates it, and the four columns never lose their meaning. It adds the PRISME 02 filter and play-model work: per-voice K35 and Moog-style ladder low-pass filters, four signed cutoff links, a per-oscillator PM index controller, poly/mono allocation with legato and glide, three envelope modes, stereo spread, 14-bit bend with per-oscillator targets, a bank-wide external CC map, a v2 bank with v1 migration, English firmware text, four factory sounds, and the embedded **Signal** boot splash. The same C sources run in the host simulator, in the standalone browser emulator and in the emulated pi32v2 firmware.

Everything reported here was measured in emulation (host simulator, WebAssembly and emulated pi32v2). No physical FM-1 was flashed or modified, no audio was captured from hardware, no human listening test was claimed, and nothing was published.

## Where it comes from

GitHub survey of 28 December 2026 UTC over 17 targeted repositories; counters cover the default branch history including merges, and the recent column starts on 28 November at 00:00 UTC. The sample was used to find active code to study. Each repository below has a local `fmsynth` working branch in `.upstream/`, with shallow history. No GitHub publication was made.

| Project and revision examined | Total | Recent | Use |
|---|---:|---:|---|
| [Tessera](https://github.com/Rastapopolix/tessera/blob/9e851fa1cc201d34a23a72aaa4ecb91f55644357/firmware/src/fm6_core.c) | 4 942 | 1 203 | Gain interpolation and a RAM-resident core; per-voice buffers |
| [Matryoshka](https://github.com/glvno/matryoshka/blob/d485b392e28763c0c3869ef7637443007b05f30e/firmware/src/engine.c#L5415) | 3 268 | 476 | Separation of edited and rendered values; ramps restart from the current level |
| [fm1-base](https://github.com/tidelands/fm1-base/tree/7bc43d485ee4bc3e2735f05beab88d5e897e4940) | 793 | 247 | Direct dependency: panel, velocity, LEDs, drawing, MIDI, audio, storage, scripted tests and browser emulator |
| [fm1-emu](https://github.com/joakimeriksson/fm1-emu/tree/80943d68cb508865701e057a755be468e51d8837) | 817 | 122 | Runs the target package with the `fm1-live` front end in strict mode |
| [Fune](https://github.com/hugelton/Fune/blob/b8e818712bb9e9eec5c968c49e3d98a6ca01e6e8/src/eng_kphase.c) | 29 | 18 | Cost of curve computation and coefficient pre-calculation |
| [CZ-PHASE](https://github.com/maestroaamann/fm1-cz-phase/blob/ea908f91c4afe2d6a3cefa59c0707867a161280/dsp/cz_dsp.c) | 5 | 5 | Cycle alternation and compiling DSP separately at -O2 |

The PRISME engine, panel layout, display and splash are project-specific. The hardware layer comes from the [BSP pinned by fm1-base](https://github.com/hugelton/felucca-bsp/tree/e2b245b032017b5978aca1dcdffe2be7933d0f48). The [fork patch](../tools/fm1-base.patch) fixes a signed-shift undefined behaviour in `fastmath.h` and holds very short Web panel clicks visible for 45 ms. The [standalone packager](../tools/standalone.py) embeds the panel, AudioWorklet processor, resampler and WebAssembly, and keeps the system screen reader without an embedded speech engine.

The PRISME 02 filter equations were transcribed from the Cmajor reference `filters.cmajor`, sections `onepole`, `kthreefive`, `moog_ladder` and `FilterSelector`: the two paths used by the selector, with no Cmajor runtime dependency and no separate high-pass output. The original selector disables saturation, so Drive = 0 is the linear reference. Gain, progressive saturation and stable resonance ceilings are then tuned separately per model.

The old PRISME 01 figures (45.55 % one core / 25.05 % two cores on a 5.5 s run) described the earlier engine without the new presets and filter workload; they are historical reference points, not PRISME 02 results.

## Build and test

Run from the project root. For a new environment use Python 3.12, a C compiler, Make, Git and recent Node, plus Cargo for the pi32v2 emulator.

```sh
sh tools/setup.sh                                  # new environment: host and Web
make test                                          # host panel/UI/data/splash, DSP, filter, play, bank
make wasm                                          # rebuild PRISME.html and test 44.1/48 kHz
npm install --no-save playwright                   # with Chrome installed
node tests/browser.cjs                             # optional Chrome file:// and Web MIDI tests
sh tools/setup.sh strict                           # add LLVM pi32v2, SDK and fm1-live
make strict                                        # retained build: two cores (fm1.toml cpu2 = true)
FM1B_CPU2=1 make strict                            # same two-core build, explicit
FM1B_CPU2=0 make strict                            # explicit one-core comparison (not retained)
.venv/bin/python tests/check_early_midi_target.py  # target early-MIDI/splash check, after make strict
make bench-filter                                  # 30 s per model, one and two cores
```

- `make test` compiles the host engine and runs the scripted panel, UI, data and splash suites (`tests/panel.txt`, `tests/ui.txt`, `tests/data.txt`, `tests/splash.txt`), `tests/check_splash.py`, plus the DSP, filter, play and bank reference programs.
- `make wasm` rebuilds the standalone `PRISME.html` through `tools/standalone.py` and checks the AudioWorklet at 44 100 and 48 000 Hz.
- `node tests/browser.cjs` drives Chrome through Playwright with ephemeral profiles: offline `file://` start, audition, a knob turn, SAVE and reload, optional Web MIDI CC/bend and release on switch/unplug/disable, refusal without blocking audio, and v1 bank migration on SAVE.
- `make strict` runs [tools/bench.py](../tools/bench.py), the 8 s scripted scenario on the emulated pi32v2 package described in [Strict 8 s scenario](#strict-8-s-scenario), and asserts the retained two-core peak stays strictly below 70 % of the 2 902.5 µs block budget with zero missed blocks.
- `.venv/bin/python tests/check_early_midi_target.py` must follow a current target build (`make strict` or `build.py prisme`). It runs the pi32v2 early-MIDI and in-animation note-on scenarios in `fm1-live`, checks the RAM state and writes `prisme/build/early-midi/target_check_results.json`.
- `make bench-filter` runs [tools/bench_filters.py](../tools/bench_filters.py), 30 s per filter model on one and two cores, detailed in [30 s filter benchmark](#30-s-filter-benchmark).

No build target installs anything on an instrument, and no release identity has been published. The measurements produced by these commands are reported in the sections below.

## Panel, gestures and display

The [panel roles](https://github.com/tidelands/fm1-base/blob/7bc43d485ee4bc3e2735f05beab88d5e897e4940/include/plat.h#L54-L70) distinguish SELECT, ALGORITHM, PRESETS, the four K encoders and the buttons. The left hand moves between rows, sounds and columns; the buttons under the four encoders select families. No action requires pressing an encoder. A short SEL tap locks source/controller selection, a second tap returns to the value, and holding SEL while turning makes a temporary choice or removes acceleration. Continuous values accelerate ×2 under 62 ms and ×5 under 30 ms in the same direction on the same control and slot; discrete choices, shapes and ratios remain one per detent. Signed values stop at zero. A reversal restarts from the current value.

The pages and rows are listed in the [playing guide](guide.md). FX opens PD on first access; inside FX a second press toggles PD/FILTER and each section remembers its row. GLO is a five-page family (Play, Sound, Bend, MIDI and read-only Diagnostics): one SELECT detent moves from one GLO page to the next, wrapping in both directions, rather than stepping through four rows within a page; SELECT −1 from Play reaches Diagnostics. On FX FILTER, Cutoff Mod shows all four signed depths (including OFF) at once and Mod Source exposes the same four links. On Cutoff Mod, SEL + K selects a source. The LCD names the real function of a mixed column, displays the active filter model, cutoff in Hz/kHz, resonance/drive and the selected link's excursion, distinguishes bypass explicitly, and dims options that do not apply to the current mode without discarding their values.

The display keeps the camera-viewfinder frame: fixed bands of 28, 52, 64 and 32 lines, four 60 × 64 cells, amber edit target, turquoise traces and cyan voice markers. The editor curves are generated from the patch, even at silence, and simplify modulators and loops; they are not output captures. The audio interrupt performs no spectral analysis or continuous animation. Editing publishes a complete snapshot and the audio interrupt ramps to it; the main loop is the only writer.

## Signal splash

The boot splash **Signal** is a procedural C renderer embedded in `prisme/prisme_splash.c` and `prisme/prisme_splash.h`, included by `app.c` for host, Web and target builds. It is an integer-only procedural renderer (Q4/Q15, a 65-entry quarter-sine table, no libm, no heap, no mutable globals, no bitmap/full-screen framebuffer). There is no GIF or image asset in the firmware: the same drawing code produces the sine input, the threaded prism, the arcs, the output wave and the wordmark from geometry. It is split into four horizontal bands (heights 64, 64, 64 and 48) matching the existing 240 × 64 panel canvas; it reuses the panel's `cv_begin` / `cv_rect` / `cv_blit` band path, holds only the existing band buffer, and redraws only the bands marked dirty by elapsed time.

`APP_SPLASH` / `app_splash()` draws the static frame at 0 ms before `app_init()`, without starting the engine, reading the bank or waiting. `app_ui_init()` starts the animation once (`t0 = plat_ms()`), draws all bands at 0 ms, and advances at a 62 ms elapsed-time cadence (~16.1 fps, never a frame counter). 520 ms marks the logical end of the drawing; with the 62 ms cadence the last redraw occurs at 558 ms, after which the finished sign is held without redraw until the animation ends at 650 ms (`SPLASH_END_MS`), presenting HOME. On the 1 ms host tick the test keeps an active expectation at 639 ms (`splash_ms = 620`) and observes it finished at 650 ms, and verifies an `app_ui_init()` screen restore at 100 ms: it restores the current phase without changing `t0` or restarting the animation; once done, the splash never replays after HOME, preset recall or screen restore. Those are host-simulated `plat_ms()` figures. On the emulated pi32v2 target, `plat_ms()`/`fm1_ms` is at 985–992 ms when `app_ui_init()` runs because the BSP/board boot and its own initialisation delays precede the UI; that boot delay is distinct from the 650 ms animation measured from `t0`. Emulator wall speed is reported separately and is not an instrument latency figure.

The first panel gesture (button, key or encoder, counted in `pr_input()`) or a MIDI note-on ends the animation immediately. The requested page or action is preserved, the complete UI is drawn once (`ui_redraw` is consumed, no double draw), and CC/pitch bend during the splash are processed without cutting it. A note-on consumed in `app_render()` after the boot enables interrupts but before `app_ui_init()` is kept: `app_ui_init()` sees it, skips the animation entirely (`SPLASH_DONE`, zero animation starts, only the four static bands) and presents HOME with the voice still sounding. The target check [tests/check_early_midi_target.py](../tests/check_early_midi_target.py), run after `make strict`, passes both cases:

- **A — note before `app_ui_init`**: note-on at 800 ms, `splash_t0 = 992` emulated ms, checked at `fm1_ms = 1 140`: `voice_count = 1`, `midi_note_seq = 1`, `splash_state = 2` (done), `splash_starts = 0`, `splash_band_draws = 4`.
- **B — note during animation**: note-on at `t0 + 80` ms (`splash_t0 = 985`), checked at `fm1_ms = 1 225`: `voice_count = 1`, `midi_note_seq = 1`, `splash_state = 2`, `splash_starts = 1`, `splash_band_draws = 10`, `splash_prev_ms = 62`.

The host suite (`tests/splash.txt` and [tests/check_splash.py](../tests/check_splash.py)) verifies the static boot screen, phases at 0, 62, 124, 186, 248, 310, 372, 434, 496 and 558 ms (the last after the logical 520 ms end of the trace), screen restore at 100 ms, no replay, the early-MIDI `early_midi_boot` regression and `ui_redraw == 0`. Its autonomous image check reports 12 splash captures matching the prototype's 57 600 palette-index SHA-256 (five RGB565 flats), 15 interruption-versus-post-splash control pairs identical in RGB, clean HOME after early note and resets, and byte-identical flash dumps before/after (no bank write). Against the state before Signal (retained two-core sizes: 100 788 B flash, 45 132 B RAM), Signal adds **+4 052 B flash** and **+48 B RAM**; RAM code (5 416 B), pool (30 984 B) and the application slot are unchanged. All timing figures are from the host's simulated milliseconds or the emulated pi32v2 `plat_ms()` clock; no physical LCD/DMA timing was measured.

## Bank, migration and snapshots

- **Patch v2** is 97 bytes: `v[19][4]` (76 bytes) plus `g[21]` (21 bytes). **Bank v2** is 396 bytes: version `0x50525302`, four patches and four external CC bytes. The defaults are CC 1 / 2 / 11 / 64.
- **Bank v1** is 276 bytes: version `0x50525301` and four 68-byte sound payloads (17 parameter rows × 4 operators). `bank_decode` validates size, version and every field's range before accepting. A v1 bank is migrated in RAM by copying all 17 rows per sound and adding the neutral v2 fields: filter off, model K35, cutoff 100, resonance 0, drive 0, all cutoff links OFF, Normal envelopes, Poly, Oldest, legato off, glide 0, spread 0, bend range ±2 with all operator targets on, PM Mod source OFF and depth 0, and default CC map. No platform or flash access occurs during decode.
- Invalid v1 or v2 data is rejected without leaving a partially decoded output; the app then loads factory defaults in RAM and does not write. A migrated bank is **not** the factory bank: it keeps the old four sounds.
- **SAVE** writes the whole bank (four sounds plus CC map) in one `plat_store_save`. A call with no change writes nothing; a failed save reports `SAVE ERROR` and keeps the edit and dirty flag in RAM for a retry. The browser page exposes a second-press **Factory reset** that forgets saved browser storage and the emulator data area. The snapshot mailbox uses two complete `{Patch, extcc[4]}` buffers and a revision counter; the audio interrupt applies a published revision atomically.

The host and browser tests cover valid v2 round trip, invalid ranges/sizes, v1 migration with modified fixtures and exact v1 render-hash reference only when fields are neutral, failed SAVE retry after reboot, no automatic write, corrupt flash fallback and old-web-bank migration on SAVE and reload.

## Modulation, play and stereo

- **Sources**: OFF, O1–O4, E1–E4, L1–L4, VEL, KEY, X1–X4. PD accepts the original set through L4. PM Source accepts the full catalogue and reads oscillators with the existing one-sample delay, so order and self-loops are deterministic. Control sources for PM Mod and filters exclude oscillators. E1–E4, VEL and X1–X4 are unipolar 0…1; L1–L4 are bipolar −1…+1; KEY is the played transposed note as a semitone offset `(note − 60)`, independent of ratio and bend. In **PM and PM Mod**, KEY is normalised by 1/48 and **clamped** to −1…+1 (±48 semitones, `key_norm`), so the bipolar PM Mod law stays bounded. In **Cutoff Mod**, KEY uses the **unclipped** semitone offset divided by 48: at +100 % cutoff depth it follows exactly one octave per octave around C4 even beyond ±48 semitones, and only the final summed cutoff is clamped to 50 Hz–18 kHz.
- **PM law**: `pm = 1.5 × m × |m|`, `m` signed in −1…+1. PM Source shifts phase directly; a constant source moves phase without necessarily adding partials. PM Mod multiplies the index by `pm_mod_factor`: OFF gives 1; for unipolar sources `depth ≥ 0: 1 − depth × (1 − source)` and `depth ≤ 0: 1 + depth × source`, so +100 % VEL fades from zero to the PM Amount and −100 % inverts it; for bipolar sources `1 − |depth| + depth × source`, giving source at +100 %, −source at −100 %, and 0 depth gives 1. Depth 0 or OFF restores the original PM exactly.
- **Cutoff Mod** sums `depth × source × 4 / 8.491853` in normalised log-frequency span, then clamps to 50 Hz–18 kHz. Its KEY source is the unclipped semitone offset, so KEY at +100 % follows exactly one octave per octave around C4 (verified: C4 948.68 Hz to C5 1897.39 Hz, ratio 2.0000; MIDI 0 and 120 retain 1:32 and 32:1 ratios before the final cutoff clamp); other sources span ±4 octaves at full scale. The four links add before clipping. X1 at full scale moves cutoff ×16.000 and E1 fast attack ×16.00. Every source change routes through zero, and depth/source changes are smoothed.
- **Envelopes**: Normal keeps the original linear stage curves and exact times. Snappy halves attack and scales decay/release by 0.65, with a (1−u)² decay curve. Analog rounds attack and scales decay/release by 1.25 with an exponential decay/release that reaches zero exactly. Whole-millisecond times are floored at one control tick (32 samples = 0.726 ms). Example at one parameter set: Normal attack/decay/release 82/198/127 ticks, Snappy 42/129/83, Analog 82/247/159.
- **Play modes**: Poly has four voices; allocation prefers free, then released, then held voices; Oldest uses age, Quietest uses a smoothed recent estimated output level (`level += 0.2 × (avg − level)`), with age as tie-break. Repeated note-on retriggers the held voice; note-off releases matching held voices. Mono keeps a last-note-priority stack up to 32 held notes; releasing the top returns to the previous held note, legato ties pitch without retriggering and Glide interpolates semitone pitch linearly per control tick from current pitch, including mid-glide retarget, with Off = 0 ms and 100 = 2000 ms (Glide 50 = 44 ms). Mode changes, panic, CC120/123 and CC64-as-modulation are tested.
- **Bend/CC**: 14-bit bend centre 8192 maps symmetrically to ±1 and then to each enabled oscillator's Bend Range in semitones, smoothed and applied only to enabled targets. Frequencies are capped at 0.45 × sample rate and the existing high-frequency guard scales PM/PD for played frequencies including bend. CC 0–119 only are assignable; X values are smoothed with factor 0.135 per 32-sample tick. CC64 is only a modulation source; CC120/123 call the stop panic.
- **Stereo**: fixed slot pan positions `{-1, -1/3, +1, +1/3}`; allocation order `{0, 2, 1, 3}` puts the first pair hard left/right and the next pair symmetric inner positions. Detached poly phrases alternate left/right preference when Spread is non-zero; neutral spread preserves the old slot order. Mono forces pan to centre; pan approaches target at 0.135 per tick and snaps exactly to zero for L == R. Spread 0 is verified bit-identical left/right. Stolen voices keep a short decaying tail and crossfade pan positions.

## Filter port

Both filters sit per voice after the four operator envelopes are summed and multiplied by velocity, and before panning into the stereo buses. PM and PD returns are therefore not filtered. A separate filter state exists per voice, including on the second core's private copies. Voice stealing clears the new note's filter state; a released voice keeps its resonance for a bounded tail.

The implementation is in `prisme/filter.h`, included only by `engine.c`:

- **K35**: two trapezoidal one-pole integrators, a high-pass feedback branch (`hpf1` state feeding back into the input sum), Cmajor's auto-normalisation reference, resonance 0…1 mapped to K 0.01…1.98 with the top 20 % compressed, gain ×1.0.
- **Ladder**: four trapezoidal one-pole poles with a weighted state feedback sum, resonance mapped to K 0…3.8 with the top 20 % compressed, gain ×1.25 (Cmajor reference).
- **Coefficients**: cutoff 50 Hz–18 kHz is uniform in log frequency; a 513-entry table stores `G = g / (1 + g)` (2 052 bytes), interpolated linearly at each 32-sample control tick. Per-sample coefficient, resonance and drive changes ramp linearly across the tick; no `tan`, `tanh`, allocation or division is done per sample in the inner loop. Filter sweep tests measure maximum per-sample coefficient steps of 0.01209 (K35) and 0.01184 (Ladder).
- **Drive**: Drive = 0 is the exact linear reference. Above zero, a soft clip `x − x³/12` up to |x| = 2, then ±4/3, is blended inside the feedback path with model gain/compensation so small-signal slope stays one and loop gain does not rise. Drive 1 % difference from linear at the test point is 0.00520 (K35) and 0.00438 (Ladder); full drive lowers RMS from 0.669 to 0.371 (K35) and 0.631 to 0.307 (Ladder).
- **Transitions, bypass and tails**: filter off bypasses the filter path and matches v1 PCM when settings are neutral. Switching model fades out through dry over four control ticks (128 samples, ~2.9 ms) and fades in the other model with fresh states; max sample step 0.00195 in the transition test. Releasing a resonant voice keeps it until states fall below 1e-5 or the one-second bound (1 378 control ticks), then drains to dry (measured 11 and 28 ticks in the release test, residual energy 0). Extreme sweeps leave residual peak 0 for both models; max-resonance square-LFO tests keep states and buses finite and return to exact silence.
- **Reference validation**: tests include an independent float32 transcription of the Cmajor equations with nonlinearity disabled. At moderate resonance the maximum band gain difference against that reference is 0.000 dB (tolerance 0.5 dB), and slopes at resonance 0 are −12.17 dB/oct (K35) and −24.34 dB/oct (Ladder). KEY tracking, four-route addition (expected 1 584.6 Hz, got 1 584.7 Hz), E1 routing, independent voices and two-note isolation are checked.

The filter test-only benchmark macro `PRISME_BENCH_FILTER` (defined only by `tools/bench_filters.py` in isolated copies) forces the filter on at Cutoff 55 %, Resonance 50 %, Drive 50 %, four active cutoff links (L1 +35 %, L2 −30 %, X1 +45 %, KEY +60 %) and PM Mod VEL +75 % on all four operators. These engine targets are reapplied every time `engine_set` runs, independently of the facade knob/filter-screen gestures: those gestures still exercise UI, snapshots and redraws in the bank, but the benchmarked base cutoff stays at 55 % and cutoff movement is produced by the four active modulation sources around that fixed base, not by moving the base Cutoff control. Normal firmware builds do not define the macro and keep the patch's filter settings.

## Signal path and engine structure

For each oscillator, a free phase advances independently of PM; each cycle alternates shapes A and B. SAW, SQR, IMP, 2P and HALF are original warp tables; B may follow A. At zero color/depth the warp is exactly zero.

```text
d       = clamp(color + depth_PD * source_PD, 0, 1)
phase   = free_phase + d * displacement_A_or_B(free_phase)
index   = 1.5 * m * |m|                     m signed, -1..+1
mod_i   = envelope_i * cos(2*pi*(phase + index * source_PM * pm_mod_factor))
sum     = velocity * sum(level_i * mod_i)
dry     = sum (or filtered sum per voice)
out_L/R = pan_L/R * (filtered_voice + steal_tail) -> stereo buses
```

O1–O4 supply the previous sample's oscillator value before mixing. Envelopes and LFOs update every 32-sample control tick (1 378.125 Hz at 44.1 kHz) with per-sample interpolation; oscillator outputs update at 44.1 kHz. Above 1.8 kHz for a carrier or active audio PM modulator, depth and color are progressively reduced by 1 800 / f; frequency is capped at 0.45 × sample rate. The L/R buses get independent DC blockers and MASTER gain, then a soft knee above −6 dB and a bounded output in signed 24-bit range. There is no oversampling or reconstruction filter; strong FM feedback can still alias.

Memory in the host test: `Engine` 2 816 bytes, one `Voice` 412 bytes (including a 96-byte `Filter`), one `Patch` 97 bytes, cosine + bend tables 9 240 bytes, filter coefficient table 2 052 bytes; a v2 bank is 396 bytes. The splash adds state outside `pr_ui` and the bank (so their RAM offsets used by benchmarks are preserved) and reuses the existing 240 × 64 display canvas. The four oscillators of each voice stay active so a live link added on a note finds coherent phase and envelopes. The kernel performs no allocation, I/O or per-sample division in the oscillator loop; table-driven fast math avoids libm calls. The second core is optional: every tick the first core copies voices 3–4 into private work memory and a private stereo bus pair, calls the worker, computes voices 1–2 locally, waits for the worker, commits its states and sums the buses. If the wait fails, the saved states are restored and voices 3–4 are recomputed locally. The host unit test injects the fallback path; a hardware failure was not injected.

## Emulated pi32v2 measurements

Both tools run the real compiled package in `fm1-live` with `FM1_STRICT=1`. The emulator applies modelled instruction costs, cache and LCD timing at a 240 MHz emulated clock; audio frames are 44.1 kHz. The two counters are distinct: `maxISR_us` comes from the firmware BSP diagnostic timer (budget 2 902.5 µs per 128-frame block), `maxDSP_us` comes from the callback's internal `peak_ticks` divided by 24, and `realtime` measures how fast the host emulates the chip, not the instrument's deadline or an LCD latency. The browser runs WebAssembly directly. Each run writes RAM and audio dumps for checks.

### Strict 8 s scenario

[tools/bench.py](../tools/bench.py) sends a four-note MIDI chord with varied velocities, turns knobs on HOME, FX·PD, ENV and LFO, passes PRESETS +2 (GLASS → FLINT mono → MIST), **releases and replays the four-note chord** after the mono transient, visits the GLO pages through DSP, opens FX PD then toggles to FILTER and edits the Cutoff Mod/Mod Source rows, sends CC1 = 127 and maximum 14-bit bend, and returns HOME. It does **not** open EDIT. Its final RAM assertions are limited to: 4 voices, slot 2 (MIST), dirty, final screen HOME, remembered GLO page DSP, one changed MIST filter depth (CUT2_DEPTH below the factory +35), X1 ≈ 1 and bend ≈ 1. It does not probe four cutoff sources/depths, PM Mod, spread or the benchmark filter base values; those are asserted by the filter benchmark below. JSON results are in [dual.json](dual.json) and [mono.json](mono.json).

| Measure | [Two cores](dual.json) retained | [One core](mono.json) comparison |
|---|---:|---:|
| Emulated duration | 8 000 ms | 8 000 ms |
| Audio frames | 352 256 | 352 384 |
| Host emulation speed (`realtime` / `steadyRealtime`) | 0.442× / 0.411× | 0.665× / 0.637× |
| Final voices | 4 | 4 |
| Longest audio interrupt (`maxISR_us`) | 1 178 µs | 2 206 µs |
| Callback peak ticks / `maxDSP_us` | 28 257 / 1 177.38 µs | 52 931 / 2 205.46 µs |
| Share of 2 902.5 µs budget | **40.59 %** | **76.00 % — exceeds 70 %** |
| Emulator `xruns` / firmware xruns | 0 / 0 | 0 / 0 |
| Emulator starved halves | 0 | 0 |
| Audio peak (PCM16) | 19 632 | 19 632 |
| App image / 581 564 B slot | 104 840 B | 102 904 B |
| RAM code / 32 768 B | 5 416 B | 5 164 B |
| Static RAM / 98 304 B | 45 180 B | 40 884 B |
| Pool / 344 064 B | 30 984 B | 30 984 B |

The one-core figure is an honest comparison, not a hidden pass: it misses no block in this 8 s run but exceeds the 70 % peak target, so the retained configuration is the two-core build (`cpu2 = true` in `prisme/fm1.toml`). The strict runs captured 352 256 audio frames on two cores and 352 384 on one core; the audio peak is identical (19 632).

### 30 s filter benchmark

[tools/bench_filters.py](../tools/bench_filters.py) builds isolated test copies with `PRISME_BENCH_FILTER=1` (K35) or `2` (Ladder), for one core (`FM1B_CPU2=0` forced) and two cores (`FM1B_CPU2=1`), and runs 30 000 ms each. The 30 s is the whole emulated scenario: startup, the transient FLINT mono pass on PRESETS +2, release/replay of the four-note chord, gestures and the final held chord, not 30 s of uninterrupted four-voice sound. At each voice-steal burst the script sends note-offs for the held four-note chord and then six note-ons (the four chord notes plus D5 and F#5, so the fifth and sixth steal voices), followed by note-offs for all six and restoration of the four-note chord; it does not add six notes on top of a still-held chord. It also sends CC1 automation, 14-bit bend extremes and screen gestures across HOME, EDIT, FX PD/FILTER, ENV, LFO and all five GLO pages including DSP. Its final RAM checks assert four active cutoff sources `[L1, L2, X1, KEY]` with non-zero depths, PM Mod active on all four operators, base Cutoff/Resonance/Drive 55/50/50, spread 0.8, Play Poly, X1 ≈ 1, bend ≈ 1, slot 2 MIST, final screen DSP and edited bank values. Complete JSON is in [filter-bench.json](filter-bench.json).

| Model / configuration | Emulated ms | Audio frames | Host realtime / steady | `maxISR_us` | Callback `maxDSP_us` (ticks) | Budget share | xruns / starved | Audio peak |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| K35 two cores, **retained** | 30 000 | 1 322 880 | 0.403× / 0.395× | 1 289 µs | 1 288.25 µs (30 918) | **44.41 %** | 0 / 0 | 16 830 |
| K35 one core, comparison | 30 000 | 1 322 880 | 0.645× / 0.638× | 2 337 µs | 2 335.79 µs (56 059) | **80.52 % — exceeds 70 %** | 0 / 0 | 16 830 |
| Ladder two cores, **retained** | 30 000 | 1 322 880 | 0.398× / 0.390× | 1 324 µs | 1 323.92 µs (31 774) | **45.62 %** | 0 / 0 | 8 682 |
| Ladder one core, comparison | 30 000 | 1 322 880 | 0.649× / 0.643× | 2 404 µs | 2 403.67 µs (57 688) | **82.83 % — exceeds 70 %** | 0 / 0 | 8 406 |

All four runs use 1 322 880 audio frames and end with 4 voices. The one-core runs exceed 70 % (and still miss no block in this scenario); they are reported as comparisons only. Both retained two-core runs are below 70 % with zero missed blocks. The Ladder audio peak differs by configuration (8 406 on one core, 8 682 on two cores), while K35 is 16 830 in both. Test builds use 104 640 B (K35 dual) / 104 644 B (Ladder dual) images, likewise 102 704 B (K35 mono) / 102 708 B (Ladder mono); 5 416 B RAM code and 45 180 B static RAM on two cores, 5 164 B and 40 884 B on one core, and 30 984 B pool in all four. Host emulation speeds were 0.390–0.649× (tables above); the emulated clock and deadlines are unchanged by host speed.

**Memory ceilings** reported by the build are the BSP limits: app image 581 564 B, RAM code 32 768 B, static `.data+.bss` 98 304 B, pool 344 064 B. The retained firmware uses 104 840 B / 5 416 B / 45 180 B / 30 984 B, with comfortable headroom on every ceiling; the Signal splash accounts for +4 052 B flash and +48 B RAM over the state before Signal (100 788 B / 45 132 B).

## Event transfer in `fm1-live`: conditions and limits

The benchmark scripts inject events through `FM1_BENCH_KEYS`; `fm1-soc` schedules each timestamp on the emulated clock. The verified conditions and limits are:

- **MIDI** actions enter the modelled DIN UART at 31 250 baud (~0.32 ms per byte) with a 3 125-byte queue (~1 s backlog; excess bytes are dropped). Bytes sharing one timestamp are therefore serialized over a few milliseconds (for example 24 bytes ≈ 7.7 ms). The scenarios space their messages and use the final RAM probes `syn.x[0] ≈ 1.0`, `syn.bend ≈ 1.0` and `voices == 4` to prove that CC, 14-bit bend and notes arrived. The DIN path is not the USB host path; Web MIDI is covered separately in the browser test.
- **Encoders** are emulated as Gray-code transitions: one detent is four transitions, one every 2 ms, so a turn of N detents spans ~8N ms. Pending clicks accumulate; opposite turns arriving before the previous turn drains can cancel or retime. The 30 s script's largest turn (20 detents) spans 160 ms and same-encoder events are spaced by at least ~150 ms. Because the firmware consumes steps from its main loop, encoder acceleration can produce different net values between builds/loads (for example the same scripted turn moved a MIST cutoff depth differently on one and two cores); the scripts therefore assert direction/change and screen/slot state rather than exact accelerated counts.
- **Buttons and keys** pass through the 10 kHz matrix scan: presses count after 1.1–2.2 ms debounce, releases after ~8.8 ms; scripted press/release pairs are 100 ms apart. The scripts use button names (`FX`, `GLO`, `HOME`), not raw key ids, and verify the final screen and remembered GLO page in RAM.
- **Scheduling limits**: timestamps are nominal emulated milliseconds, not the instant the app's main loop or LCD render completes. Events at the same millisecond are applied in stable queue order; events for the same subsystem must respect the durations above. Scripted input cannot reproduce physical switch contact bounce, a human's irregular fast back-and-forth gestures or multi-touch: the emulator models a fixed key debounce and fixed four-transition encoder steps, the host scripts feed deterministic commands, and the browser test uses pointer/keyboard events. No human contact-bounce or real-hardware contact test was performed. `--bench` runs as fast as the host allows; host emulation speed was 0.39–0.66× in these runs, which is not a hardware performance or UI-timing claim.

The strict script's final RAM checks are the subset listed above (4 voices, slot 2, dirty, HOME screen, remembered GLO DSP, edited MIST depth, X1 and bend). The filter script additionally asserts four active cutoff links with non-zero depths, active PM Mod on all four operators, the fixed filter base 55/50/50, spread 0.8 and Poly mode as well as slot 2, dirty, final DSP screen and edited bank values. These RAM checks are the direct evidence that the scripted events reached the firmware, not just that the emulator accepted them.

## Verification summary and open points

- **Host `make test`** covers panel/UI/data/splash scripts (764 successful host checks and commands: panel 43, UI 335, data 101, splash 285), `tests/check_splash.py` (12 prototype-identical captures, 15 interruption/control pixel pairs, clean HOME, byte-identical flash), DSP reference and ramps, filter reference/slopes/routing/voices/transitions/tails/drive/extremes/max-resonance stability, play modes/stealing/envelopes/glide/panic/bend/CC/stereo/CPU2 fallback, and bank v1 migration/v2 validation/SAVE failure paths. `dsp.c` prints Engine 2 816 B, tables 9 240 B, Voice 412 B, Patch 97 B; `filter.c` prints Filter table 2 052 B, Voice 412 B; `bank.c` prints Patch 97 B, Bank 396 B.
- **Splash target check** (`tests/check_early_midi_target.py`, after `make strict`): `status: PASS`; scenario A (note at 800 ms before `app_ui_init`, `splash_t0 = 992`, `fm1_ms = 1 140`) and scenario B (note at `t0 + 80`, `t0 = 985`, `fm1_ms = 1 225`) both keep `voice_count = 1` and `midi_note_seq = 1` and finish at `splash_state = 2`; A has `splash_starts = 0` with 4 static band draws, B has `splash_starts = 1` with 10 band draws. The emulator wall-clock speed in those runs is host simulation speed, not UI latency.
- **WebAssembly `make wasm`** tests the AudioWorklet at 44.1 and 48 kHz: measured A4 439.40 Hz (crossing-count quantization at 44.1 kHz, within the 1 Hz tolerance) and 440.00 Hz, release returns to silence. **Chrome** tests (Playwright with the installed Chrome channel; run `node tests/browser.cjs` after installing Playwright locally) verify offline `file://` start, audition, knob turn, SAVE/reload, optional Web MIDI CC/bend/switch/unplug/disable, refusal without blocking audio, no network requests, and old v1 web bank migration on SAVE/reload.
- **Open limits**: no physical FM-1 flashing or measurement, no hardware second-core failure injection, no human listening test, no published release or identity. Splash timing is validated on the host's simulated clock and the emulated pi32v2 `plat_ms()` clock, not on physical LCD/DMA hardware; the BSP boot delay before `app_ui_init` is reported separately from the 650 ms animation and must not be read as a hardware boot-time guarantee. FM aliasing remains possible without oversampling. Web MIDI is opt-in and browser-dependent; the standalone page is tested in Chrome. The one-core build exceeds the 70 % target in both final scenarios (76.00 % strict, 80.52 % K35 and 82.83 % Ladder) even with zero missed blocks; the retained profile is two cores with local fallback. Instrument scope: four voices, four factory slots, one filter model active at a time, no sequencer or effects, no DX7 bank support, no sustain pedal.
