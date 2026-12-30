# PRISME 02 · Playing guide

> This guide documents **PRISME 02** (`PRISME.html`, commit `1119be6`). The PRISME 03 Prototype 1 preview has its own in-page quick guide; see the [README](../README.md) for both emulators and their separate browser saves.

This guide is the reference companion to the [README](../README.md): everything you need at the panel — navigation, modulation, filters, play and MIDI, the bank and its history — plus headphone sessions for judging the sounds by ear. Screen pictures are the instrument's own 240 × 240 display, captured while performing the gesture they show; captions name the page, the row, the move, and whether the session was edited — the small amber square after the sound name being the panel's own "edited, not saved yet" marker.

## Playing on a computer

Open [PRISME.html](../PRISME.html) in Chrome and press **Switch on**. The page is self-contained: it works from `file://`, offline, with no server and no account.

- **Keys.** Once the panel has focus, the letter rows `Q W E R T Y U I` and `A S D F G H J K` play white keys and the number row `1 2 3 4 5 6 7 8 9 0` plus `-` plays black keys. Hold **P** for the audition note, **Esc** returns to HOME, **Z** and **X** are OCT− and OCT+. The *Keyboard shortcuts* checkbox in the top bar turns the letter keys off when you need them for something else.
- **Knobs and buttons.** Drag a knob vertically or use the wheel. Tab moves through knobs, buttons and keys; arrows turn the focused knob, Page Up / Page Down faster; Space or Enter holds while pressed; Shift+Enter — or Shift-click, or right-click — latches a key or button until you press it again.
- **Top bar.** *Mute* cuts the output, *Copy session* copies what you just played as a simulator script (handy when reporting a problem), *Factory reset* forgets saved data after a confirming second press.

## Audition, presets, octaves

- **PLAY / P** sounds MIDI note 57 (A3, 220 Hz) at a fixed velocity while held. It is a tuning and audition aid; your keyboard and MIDI notes carry velocity.
- **PRESETS** turns through the four sounds — GLASS, FLINT, MIST, SINE — and wraps in both directions. Each slot keeps its own working edits while you visit the others. The amber square after the sound name and the lit SAVE button mean edits are waiting; pressing SAVE stores the four sounds and the CC map together.
- **OCT− / OCT+** shift the panel keyboard by up to ±3 octaves without moving notes you already hold.
- **MASTER** sets the output level; for a moment after you touch it the header shows `VOL` instead of `OCT`. The four small squares at the top right light with the active voices.

## Navigation reference

The six family buttons open **HOME**, **EDIT**, **FX** (PD and FILTER), **ENV**, **LFO** and **GLO**:

- **SELECT** moves one row per detent and wraps in both directions. On GLO each detent steps to the next page instead of a row: Play → Sound → Bend → MIDI → DSP, wrapping; SELECT −1 from Play lands on the read-only DSP page.
- **ALGORITHM** moves the focus — the column the big value and the curve belong to — without changing the sound.
- **HOME** returns to the HOME page and resets it to the PM Amount row.
- **FX** opens PD the first time; after that it recalls the last FX section used (PD or FILTER), and pressing FX while already inside FX toggles PD ↔ FILTER. The header hint (`FX > PD` or `FX > FILTER`) names the section the next press opens. Each family and each FX section remembers its last row.

| Page | Rows (SELECT) | K1 to K4 |
|---|---|---|
| **HOME** | PM Amount · Color · Level · Ratio | Operators 1 to 4 |
| **EDIT** | Ratio · Fine · Level · PM Source · PM Amount · PM Mod | Operators 1 to 4; PM Source reassigns by direct turn; SEL applies on PM Amount and PM Mod |
| **FX · PD** | Color · PD Amount · PD Source · Shape A · Shape B | Operators 1 to 4; PD Source reassigns by direct turn; SEL applies on Color and PD Amount |
| **FX · FILTER** | Filter · Cutoff Mod · Mod Source | Filter row (mixed): Cutoff / Res / Drive / On-Off; Cutoff Mod and Mod Source: one cutoff link per column, M1 to M4 |
| **ENV** | Attack · Decay · Sustain · Release | Envelopes E1 to E4 |
| **LFO** | Rate · Shape · Start | LFOs L1 to L4 |
| **GLO · Play** | SELECT walks the five GLO pages instead of rows | The four cells: Mode (Poly or Mono), Steal (Oldest or Quietest), Legato (Off or On), Glide (Off to 2 s) |
| **GLO · Sound** | same | Filter (K35 or Ladder), Env Mode (Snappy, Normal or Analog), Spread (0–100 %), Bend Range (0–48 semitones, default ±2) |
| **GLO · Bend** | same | One bend target per oscillator, all on by default |
| **GLO · MIDI** | same | External CC for X1 to X4, defaults CC 1 / 2 / 11 / 64, choices 0–119 |
| **GLO · DSP** | same | Read-only: Block, Peak, Xrun, Master |

On the GLO pages and on the Filter main row, each column is its own parameter — Cutoff, Res, Drive, On/Off on Filter — and the big display follows the focused cell; on every other page the row chooses the parameter and the four cells show it for the four columns.

### Rewiring a modulation: two paths

**Dedicated source rows** reassign a column by turning its knob directly, hint `TURN=SRC`: PM Source on EDIT, PD Source on PD, Mod Source on FILTER. For an external controller the band prints the real CC number under the X.

**Value rows** carry a SEL shortcut instead: PM Amount and Color on HOME, PM Amount and PM Mod on EDIT, Color and PD Amount on PD, Cutoff Mod on FILTER (hint `SEL+K SRC`). A short tap on SEL locks the four knobs onto source selection — the hint turns to `SRC LOCK` — and a second tap returns them to values. Holding SEL while turning writes the new source on the spot and, on release, restores the mode that was active before the hold — locked `SRC LOCK` or value mode — not always unlocked: the source change stays, only the temporary use of SEL ends. On any other continuous control, holding SEL simply removes acceleration for careful moves.

### How encoders feel

Continuous values accelerate when consecutive detents arrive in the same direction on the same control and sound: ×2 under 62 ms, ×5 under 30 ms. Discrete choices, shapes and ratios stay one per detent. Signed values stop at zero on their way across, so you can park a modulation at neutral by ear. A reversal starts from the current value, and the audio ramp continues from where it was.

### Reading the screen

The display keeps a fixed frame: header, title and big target value, curve, then the four cells. The amber number is the target your knob is heading to; the engine smooths the audible value towards it. The turquoise trace draws the focused row — an envelope, an LFO, a filter response, a glide ramp. Mixed columns are named by their real function (OSC, E, L, M, X), the filter pages print the model and the cutoff in Hz or kHz, bypass is spelled out rather than implied, and options that do not apply to the current mode are dimmed without losing their value — Steal on GLO · Play greys out in mono, for instance.

## Modulation reference

**The catalogue.** OFF; O1–O4 (the audio operators, read one sample late so routings stay deterministic); E1–E4 (unipolar envelopes, 0…1); L1–L4 (bipolar LFOs, −1…+1); VEL (key velocity, 0…1); KEY (the played note as a semitone offset from MIDI 60, after transpose, independent of ratio and bend); and X1–X4, the bank-wide external CC inputs. Each destination accepts a slice of it: PD keeps the original set through L4, PM Source accepts the whole catalogue, and PM Mod and the filter links accept control sources only (E, L, VEL, KEY, X).

**PM Source and PM Mod are different jobs.** The PM index is `1.5 × m × |m|` with signed `m`. *PM Source* shifts the operator's phase directly: a constant source mostly moves phase rather than adding partials, which is why a steady CC there can feel subtle. *PM Mod* scales the index with a controller instead: with a unipolar source at +100 % (say VEL), the index fades from zero up to PM Amount as the source rises; at −100 % the response inverts; with a bipolar source it follows the signed source. Depth 0 or OFF restores the plain PM sound exactly — useful as an A/B switch while you tune.

**KEY behaves per destination.** In PM and PM Mod it is clamped to ±1 (±48 semitones). In Cutoff Mod it is *not* clipped: at +100 % depth the cutoff follows the keyboard exactly one octave per octave around C4 across the whole range, before the final clamp.

**Cutoff Mod** sums four signed contributions, in octaves, before clamping to 50 Hz–18 kHz; other sources reach four octaves at full scale. Each of the four links switches off independently; a source change routes through zero, while depths and incoming CC values are smoothed.

**Phase distortion.** `color + depth × source` warps the operator's free phase, clamped 0…1; at zero Color and PD Amount the warp is exactly zero, but a pure sine also requires no phase modulation (PM) on that operator — choosing shapes alone changes nothing audible. Shapes A and B are the two warp curves: while B stays on `SAME` one curve shapes every cycle, and a different B makes the two deformations alternate cycle by cycle. With phase distortion active, that alternation can add a component one octave below the operator's own frequency.

![Envelope page](ecrans/env.png)

*ENV, Attack row: the four attack times in milliseconds, E1 focused. The label at the right of the curve names the sound's envelope mode — NORMAL here — and the drawn curve follows that mode's shape. Snappy halves attacks and tightens decay and release; Analog rounds the attack and stretches the tail.*

![LFO page](ecrans/lfo.png)

*LFO, Rate row in Hz with L2 focused; the band under the curve names its shape and start (TRI, FREE). Rates are per LFO, so a slow swell and a fast ripple can share one sound.*

## Filters on the panel

From HOME press **FX** (PD opens), then **FX** again to reach **FILTER**. The main row is mixed: K1 Cutoff, K2 Resonance, K3 Drive, K4 On/Off. SELECT +1 shows **Cutoff Mod** with all four signed depths at once, including OFF, and SEL + a knob picks a source per column; SELECT +1 again shows **Mod Source**, where the knobs reassign the four links directly (`TURN=SRC`). The filter model lives in **GLO · Sound**.

![K35 active](ecrans/filter.png)

*The Filter row with K35 active: cutoff 949 Hz, resonance 50 %, drive 30 %, on. The trace is the response you are editing, dashed cursor at the cutoff; the band repeats model, pole count and cutoff.*

![Ladder active](ecrans/filter-ladder.png)

*Same row after choosing Ladder in GLO · Sound: four poles, steeper slope, more resonance emphasis — here 416 Hz at 68 % resonance with drive back to 0, the linear reference point of both models.*

![Explicit bypass](ecrans/filter-bypass.png)

*On/Off at OFF: the trace goes flat and dashed and the band reads BYPASS. Bypass is a stated state, not a guess, and leaves the signal untouched.*

K35 is the two-pole 12 dB/oct path with a high-pass feedback branch; Ladder is the four-pole 24 dB/oct path at its reference gain. Drive 0 is the exact linear reference for both; above zero a progressive saturation blends in. Changing model crossfades through the dry signal with fresh states, and a released resonant note keeps its tail briefly, bounded, before the voice goes silent.

![GLO Sound](ecrans/glo-sound.png)

*GLO · Sound on an untouched GLASS (no amber square): filter model, envelope mode, spread and bend range share one row of four cells, and the curve previews the selected filter.*

## Play, stereo and MIDI

- **Poly** holds four voices. Free voices come first, then released ones, then held voices by Steal policy: Oldest by age, or Quietest by recent estimated level. Repeated note-ons retrigger; a stolen voice keeps a short fading tail and the new note starts with clean filter states.
- **Mono** gives priority to the last note held and returns to the previous one when you release. **Legato** ties overlapping notes without retriggering envelopes; **Glide** interpolates pitch in semitones between tied notes, from Off to 2 s on an exponential curve (FLINT ships around 20 ms on that curve; the capture in the README shows the far end).
- **Spread** places poly voices at stable symmetric positions — first pair hard left/right, next pair inside — and alternates the preference between detached phrases; Mono stays centred, and Spread 0 makes left and right identical.
- **Bend** is 14-bit, centred on 8192, symmetric, smoothed, and applied only to the oscillators ticked in GLO · Bend, over the Bend Range set in GLO · Sound.

![Bend targets](ecrans/glo-bend.png)

*GLO · Bend mid-edit: OSC4's target switched off (its square goes dark), so the wheel moves the other three operators only. The band names the column and the hint reads TURN=ON/OFF.*

- **External controllers.** GLO · MIDI maps X1–X4 to any CC 0–119 for the whole bank; the screen prints the real CC number under each X, and incoming values are smoothed and remapped without a jump. Values received live are not saved with the sound.

![External CC map](ecrans/glo-midi.png)

*GLO · MIDI after remapping X1 to CC119 in this session; X2–X4 still show the defaults CC2, CC11 and CC64. The band plots the four assignments on the 0–119 scale.*

- **CC64 is a modulation source**, not an imposed sustain pedal: route it like any X once mapped, or leave it alone. CC120 and CC123 stop all notes. No mode CC is assignable. CC and bend work in omni mode alongside the local keys.
- **Diagnostics.** GLO · DSP is read-only: block load, peak, xruns and master. Nothing on it can be edited, which is the point.

![DSP diagnostics](ecrans/glo-dsp.png)

*GLO · DSP at idle: block and peak at 0 %, no xrun, master 50 %. The `READ ONLY` band and the 250 ms window label are permanent.*

### Web MIDI input (browser)

Permission is requested **only** when you click **Enable MIDI input**; the page never asks for SysEx. After granting, the selector next to the button fills with your ports: a single connected port is chosen automatically, with several you pick yours. The button then reads *MIDI input on*. Switching device, unplugging the selected port, or turning the input off releases only the notes held by that port and recentres bend, leaving local panel keys alone. Refusing permission leaves the panel and the audio fully working, and enabling again reuses the grant.

## Bank, SAVE and old data

- **The v2 bank** is 396 bytes: version `0x50525302`, four 97-byte patches (19 operator rows × 4 operators, plus 21 sound-wide settings) and the four bank-wide CC numbers. In the browser it lives in local storage for that origin and profile under the same key as earlier versions; moving the file or clearing site storage can hide it from you.
- **An old v1 bank** (276 bytes, four 68-byte sounds) is migrated in RAM when read: all four sounds and their 68 bytes each are kept, and the new fields arrive neutral — filter off, PM Mod neutral, Normal envelopes, Poly, Oldest, legato off, glide and spread 0, CC 1 / 2 / 11 / 64. Reading never writes. A migrated bank keeps its old sounds; it is not the factory bank.
- **SAVE** writes the four sounds and the CC map together. A SAVE with nothing changed writes nothing. The first SAVE after a migration turns the old bank into v2 in place. A failed SAVE reports `SAVE ERROR`, keeps your edits and the dirty flag in RAM, and can be retried. Corrupt, wrong-length or out-of-range data is rejected in RAM: factory defaults load and nothing is written automatically.
- **Factory reset** (top bar, second press confirms) forgets the saved browser storage and the emulator data area, and restores the four factory sounds.

**Hearing the factory sounds without risking an old bank:**

- Just listen, and leave SAVE untouched: opening the instrument or walking the presets never writes. On a fresh browser profile or a private window, with no saved bank, the factory sounds load directly.
- If a profile already holds an old bank you want to keep, audition the factory sounds in a separate profile or private window; do not press SAVE or Factory reset in the profile holding the old bank. The page offers no export button.
- On the FM-1 itself (PRISME 02 has been flashed and rebooted on hardware, but no hardware musical validation is attested), back up the old flash image with your own method before any write. A migrated bank stays in RAM until you explicitly SAVE, which overwrites the old bank object with the v2 layout. There is no automatic factory overwrite.

## Headphone sessions

These are listening protocols for you to judge the instrument by ear; they are **not** the report of a human listening test. Match perceived loudness with **MASTER** before comparing, use headphones you know, and avoid saving unless a sound earns it.

1. **FLINT attack, envelope mode and legato.** Select FLINT. Play single notes at one velocity, and hold a second note before releasing the first: listen for the tied legato and the short glide. Temporarily set **GLO · Sound → Env Mode** to Normal, then back to Snappy, and compare attack and early decay at matched level. Snappy should feel faster and tighter; Analog softer and longer.
2. **A chord with different velocities.** Connect a velocity-sensitive MIDI controller and enable it with **Enable MIDI input**. On GLASS or MIST, play four notes together at clearly different velocities. On GLASS, O2 modulates O1 without being heard directly; leave **EDIT · PM Mod** on O1 at VEL +100, then set it to 0 and back: harder notes should raise the index and brighten the attack while O2 keeps modulating. Also listen that a loud high note does not close the bass voice's filter — each voice has its own.
3. **K35 versus Ladder, slow then fast sweeps.** With a chord held, open **FX · FILTER** (filter on) and set Resonance and Drive equal for both tests. Sweep Cutoff slowly with K1, then flick it quickly: the response must glide without zipper steps. Repeat after switching **GLO · Sound → Filter** to Ladder; expect 12 dB/oct versus 24 dB/oct and a different resonance character. Use **On/Off** (K4) as the transparent bypass reference.
4. **Drive and resonance, then silence.** On a held chord set Cutoff around 45–55 %, resonance high, Drive 0; then raise Drive to 40–60 % at the same loudness and compare K35 with Ladder for compression and edge. Release the keys: the resonance tail must die within its bounded tail, not ring forever, and both channels must return to silence. A glance at **GLO · DSP** should show xrun 0 after the pass.
5. **PM Source versus PM Mod.** On EDIT, keep O2 → O1 as PM Source on GLASS with a moderate PM Amount; then set **O1 PM Mod** to VEL +100 and to −100 with a lower PM Amount. Hear the difference between moving the phase directly and scaling the index with velocity. Set the depth to 0 or OFF: the original PM sound must return exactly.
6. **Stereo spread and mono centre.** On MIST set **GLO · Sound → Spread** to 80 %; play detached chords and single notes, then set Spread to 0 and compare in headphones. Voices should hold stable positions without delay or phase flips; at 0, left and right are identical. Select FLINT (mono) and confirm the voice stays centred. Then set a larger Bend Range, disable one oscillator in **GLO · Bend**, and check with a 14-bit bend source that only the enabled operators move.
7. **External controllers.** In **GLO · MIDI**, assign X1–X4 to your controller's CC numbers (0–119), then move them on MIST or any sound whose Cutoff Mod uses X1. The response should be smooth, and remapping should not jump. Confirm CC64 modulates rather than sustaining, and that CC120/123 stop notes.

## Under the hood

Build commands, the test suites, the emulated pi32v2 measurements and the design notes behind every behaviour above are in the [PRISME 02 technical notes](architecture.md).
