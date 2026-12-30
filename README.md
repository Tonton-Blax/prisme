<p align="center">
  <img src="docs/poster.jpeg" alt="Synthé Spree poster art: four square modules in ochre and brick on a slate ground, an ivory wave threading between their centres and concentric arcs sweeping off the corners, with the SPREE wordmark and PM/PD legend" width="440">
</p>

# Synthé Spree

Synthé Spree is the former PRISME instrument: the published PRISME 02 and PRISME 03 Prototype 1 pages, files and browser saves keep their original names and identifiers.

> **PRISME 03 Prototype 1 — playable preview, 30 December 2026.**
> **Try it:** [open locally](PRISME-03-Prototype-1.html) or [download from GitHub](https://github.com/Tonton-Blax/prisme/raw/main/PRISME-03-Prototype-1.html); save the file, open it in Chrome and press **Switch on**. Tested in emulation only — this firmware has not been flashed onto an FM-1.
> The preview adds 128 presets (001–004 GLASS, FLINT, MIST, SINE and 124 INIT), a Perform page on HOME, SEL step-through for Value → Source → signed Depth, modulation of Ratio, Fine and Level, a Double chorus into a Plate 22 reverb, and explicit SAVE with old banks migrating in RAM first. PLAY remains an audition note; no arpeggiator or sequencer is included (see the [backlog](docs/backlog.md)). Its in-page quick guide covers the gestures. Browser saves use key `prisme-03-prototype-1-store`, separate from PRISME 02's `prisme-emu-store`, so it does not import a PRISME 02 save.

## PRISME 02

**PRISME 02 is a phase-modulation synthesizer for the M-VAVE FM-1:** four voices, four operators per voice — each with its own envelope, its own LFO and its own column under your fingers — and one low-pass filter per voice, after the operators are summed. Hold a chord with one hand while the other bends its colour live.

**In development.** PRISME 02 (commit `1119be6`) was the first PRISME firmware flashed to and rebooted on an FM-1; that establishes boot only, and no musical validation on hardware is attested. Everything reported for this version was measured in emulation: the browser instrument below, a host simulator, and the FM-1's emulated pi32v2 firmware.

**Play PRISME 02.** Save [PRISME.html](PRISME.html) or [download it from GitHub](https://github.com/Tonton-Blax/prisme/raw/main/PRISME.html), open it in Chrome and press **Switch on** — no server, no account, no cable. Hold **P** for a fixed-velocity audition note; the two letter rows of your keyboard play white keys, the number row plays black keys, and **PRESETS** turns through the four sounds.

### Where the sound comes from

At zero Color and zero PD Amount the warp is exactly zero, but a pure sine also requires no phase modulation (PM) on that operator. Phase distortion warps its phase along a chosen curve — a little for a hollow flute, a lot for a reed or a bell — and any operator can modulate another one's phase: the glass and the metal live here.

**Two curves, alternating every cycle.** Each operator carries a warp shape A and a warp shape B. While B stays on `SAME`, one curve shapes every cycle; give B a different shape and the two deformations alternate, cycle after cycle. With phase distortion active, that alternation can add a component one octave below the operator's own frequency — a low shadow a single curve never gives. MIST's operator 1 ships with such a pair.

**One filter per voice.** The four operators are summed first, then filtered — a two-pole K35 or a four-pole ladder, one per voice — so a held bass note keeps its colour when you strike a loud high note above it. The cutoff accepts up to four signed links at once: an LFO here, your mod wheel there, the keyboard tracking octave for octave.

![Phase distortion on the PD page](docs/ecrans/pd.png)

*PD as the FX key opens it, in an edited GLASS session: the Color row sets each operator's warp, here with envelope E2 feeding operator 1's. The Shape A and Shape B rows below choose the two curves that alternate every cycle.*

### One column, one number

On the operator, envelope and LFO pages, K1 to K4 keep their column: K2 is operator 2, envelope 2, LFO 2 — and cutoff link M2 on the modulation rows of FILTER. Two families are mixed: the Filter main row gives each column its own job (Cutoff, Res, Drive, On/Off), and the GLO pages put one setting per column. Everywhere, the four cells show the row's four values, the big amber number is the target your knob is heading to, and the turquoise trace draws what the row does.

![GLASS on the HOME page](docs/ecrans/home.png)

*GLASS as shipped, HOME, PM Amount row: the band reads `OSC2 → PM OSC1` — operator 2 is not in the mix, it bends operator 1, and K1 rides that index, +32 % here. The `SEL+K SRC` hint marks the rows where SEL applies.*

Rewiring a modulation goes two ways. On **HOME**, turn **K1** to set PM Amount; a short **SEL** tap locks the four knobs onto source choice (`SRC LOCK`), **K1** picks the new source, and a second **SEL** tap returns them to values. Holding **SEL** while turning **K1** is the shortcut: the source changes on the spot and the knobs return to their previous mode when you let go. **EDIT → PM Source** does the same job directly: turn **K1** on that row to reassign operator 1's modulator without SEL (hint `TURN=SRC`).

![Reassigning a PM source by turning K1](docs/ecrans/edit.png)

*EDIT, PM Source row — a dedicated source row: turning K1 reassigns operator 1's modulator, here X4 with its remapped CC printed underneath. No SEL in this path; the hint says `TURN=SRC`.*

**SELECT** steps through the rows and wraps at both ends; on GLO it steps from page to page instead — Play, Sound, Bend, MIDI, then the read-only DSP page. **ALGORITHM** slides the focus, and its curve, to another column without touching the sound. **HOME** returns to PM Amount from anywhere.

### Four sounds, four ways in

**PRESETS** turns through the four sounds, and each one keeps its own working edits while you visit the others. Nothing is written to the bank until you press **SAVE**, so wandering is free.

- **GLASS** — a struck, bellish attack over an open K35 filter. *Try this:* hold a chord and sweep K1 on HOME — you hear operator 2 bending operator 1, never operator 2 itself. Then play soft and hard from a MIDI controller: velocity opens operator 1's index, while P stays a fixed-velocity audition note.
- **FLINT** — a mono ladder bass with snappy envelopes. *Try this:* hold a note and play the next one before releasing it. Legato ties them and a short glide slides the pitch — one continuous line instead of two strikes.

![Mono, legato and glide on GLO · Play](docs/ecrans/glo-play.png)

*GLO · Play in an edited GLASS session, focus on Glide: mono, legato on, glide at the far end of its Off–2 s curve — and Steal dimmed, since mono leaves nothing to steal.*

- **MIST** — a wide, slow stereo pad in Analog envelope mode. *Try this:* ride the mod wheel (CC1, wired to X1) under a held chord: the cutoff opens and closes over the LFO that already breathes on it. Headphones reward this one.

![Four signed cutoff links at once](docs/ecrans/filter-cutmod.png)

*Cutoff Mod in the same edited session: four signed links together, one per column — an external CC at +100 %, an envelope at −50 %, one off, the keyboard at +60 %. MIST as shipped puts link 1 on LFO 1 and link 2 on X1, your mod wheel.*

- **SINE** — a single operator, filter off, nothing else. The neutral starting point for sounds of your own, and a tuning reference: played A4 is 440 Hz.

### Going further

- **[PRISME 02 playing guide](docs/guide.md)** — the navigation reference, modulation routing, filters, MIDI and Web MIDI, SAVE and old-bank migration, playing on a computer, and headphone sessions to judge all this by ear.
- **[PRISME 02 technical notes](docs/architecture.md)** — how the engine and filters work, the bank format, and the reproducible build and test commands.
- **[PRISME 03 bank and storage notes](docs/bank-v3.md)** — the 128-preset v3 format, explicit SAVE and migration.
- **[Changelog](CHANGELOG.md)** — version history: PRISME 03 Prototype 1 preview, PRISME 02 and pre-Git PRISME 01.

### Acknowledgements & inspiration

PRISME owes a great deal to the work of Urs Heckmann and the team at u-he, particularly their extraordinary synthesizer Bazille.
The interplay between phase modulation and phase distortion, the freedom of modular routing, and the sheer musical possibilities that emerge from a handful of interconnected oscillators have been a profound source of inspiration for this project.
PRISME is an attempt to bring a little of that spirit of exploration to a very different instrument, with a much smaller screen, a handful of knobs and a decidedly modest processor.
Thank you, Urs, for making synthesizers that make us want to build synthesizers.
