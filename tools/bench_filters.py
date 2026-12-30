#!/usr/bin/env python3
"""Reproducible pi32v2 benchmark of both filter models at four voices (Lot 12 UI + v3 routes).

Each configuration is built from an isolated copy of prisme/ under
prisme/build/filter-bench/, with the test-only compile definition
PRISME_BENCH_FILTER=1 (K35) or 2 (Ladder). The normal firmware and make
strict are untouched; PRISME_BENCH_FILTER keeps all four engine cutoff
links active in the DSP engine on every engine_set (regardless of UI source
edits), while our gestures also activate production v3 Ratio/Fine/Level
modulation routes through the real Lot 12 UI (EDIT OSC and HOME Perform/Level).

The scripted run lasts 30 s: four-note chords, PRESETS +1 twice through FLINT
(mono) to MIST (poly), voice-stealing bursts, MIDI CC1 (X1) and pitch bend, and
Lot 12 screen/encoder gestures across HOME Perform/PM/Color/Level (4-state PM
SEL, Color PD Source/PD Amount, borrow), EDIT OSC and PD, FX Filter/Chorus/Plate
sections with SEL base/source/depth states, ENV, LFO and GLO. The final RAM is
checked for all of these, including active-route state fields and pr_ui offsets
pinned by _Static_assert in app.c.
"""
import json
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
base = root / ".upstream/fm1-base"
live = root / ".upstream/fm1-emu/target/release/fm1-live"
llvm = root / ".upstream/llvm/bin"
nm = llvm / "llvm-nm"
work = root / "prisme/build/filter-bench"

# MIDI helpers: note-on/off bytes and 14-bit bend / CC1.
CHORD = "903c64904054904370904748"          # C4 100, E4 84, G4 112, B4 72
CHORD2 = "903c7090405e904368904750"         # C4 112, E4 94, G4 104, B4 80
OFF = "803c00804000804300804700"
BURST6 = "903c7090405490436890475e904a64904e5c"  # + D5, F#5 => steals
ALL_OFF = "803c00804000804300804700804a00804e00"
CC_VALUES = [127, 64, 0, 96, 32]


S_HOME, S_EDIT_OSC, S_EDIT_PD, S_FILTER, S_ENV, S_LFO = 0, 1, 2, 3, 4, 5
S_G_PLAY, S_G_SOUND, S_G_BEND, S_G_MIDI, S_G_DSP = 6, 7, 8, 9, 10
S_FX_CHORUS, S_FX_PLATE = 11, 12
FX_ORDER = (S_FILTER, S_FX_CHORUS, S_FX_PLATE)
EDIT_ORDER = (S_EDIT_OSC, S_EDIT_PD)
GLO_ORDER = (S_G_PLAY, S_G_SOUND, S_G_BEND, S_G_MIDI, S_G_DSP)


def row_count(s):
    if s in (S_HOME, S_EDIT_OSC, S_ENV, S_G_PLAY, S_G_SOUND):
        return 4
    if s in (S_EDIT_PD, S_LFO):
        return 3
    return 1


def row_sel_states(s, row):
    if s == S_HOME:
        return 4 if row == 1 else (0 if row == 0 else 3)
    if s == S_EDIT_OSC:
        return 4 if row == 3 else 3
    if s == S_EDIT_PD:
        return 3 if row == 0 else 0
    if s == S_FILTER:
        return 3
    return 0


class Plan:
    """Cursor-based FM1_BENCH_KEYS script with Lot-12 navigation model."""

    def __init__(self):
        self.t = 1100
        self.ev = []
        self.screen = S_HOME
        self.row = [0] * 13
        self.focus = 0
        self.slot = 0
        self.sel_state = 0
        self.sel_prev = 0
        self.sel_used = False
        self.btn_sel = False
        self.fx_last = 0
        self.edit_last = 0
        self.glo_last = S_G_PLAY

    def emit(self, t, action):
        self.ev.append((t, action))

    def at(self, t, action):
        self.ev.append((t, action))

    def switch(self, s):
        self.screen = s
        self.sel_state = 0
        if self.btn_sel:
            self.sel_used = True
        if s in FX_ORDER:
            self.fx_last = FX_ORDER.index(s)
        if s in EDIT_ORDER:
            self.edit_last = EDIT_ORDER.index(s)
        if S_G_PLAY <= s <= S_G_DSP:
            self.glo_last = s

    def btn_down(self, name):
        if name == 'HOME':
            self.row[S_HOME] = 0
            self.switch(S_HOME)
        elif name == 'EDIT':
            self.switch(EDIT_ORDER[1 - self.edit_last] if self.screen in EDIT_ORDER else EDIT_ORDER[self.edit_last])
        elif name == 'ENV':
            self.switch(S_ENV)
        elif name == 'LFO':
            self.switch(S_LFO)
        elif name == 'FX':
            self.switch(FX_ORDER[(self.fx_last + 1) % 3] if self.screen in FX_ORDER else FX_ORDER[self.fx_last % 3])
        elif name == 'GLO':
            if not (S_G_PLAY <= self.screen <= S_G_DSP):
                self.switch(self.glo_last)
        elif name == 'SEL':
            self.btn_sel = True
            self.sel_used = False
            self.sel_prev = self.sel_state

    def btn_up(self, name):
        if name == 'SEL':
            self.btn_sel = False
            nst = row_sel_states(self.screen, self.row[self.screen])
            if nst:
                base = self.sel_prev if 0 <= self.sel_prev < nst else 0
                self.sel_state = base if self.sel_used else (base + 1) % nst

    def btn(self, name, hold=100, after=80):
        t0 = self.t
        self.emit(t0, name)
        self.btn_down(name)
        self.emit(t0 + hold, name + '^')
        self.btn_up(name)
        self.t = t0 + hold + after

    def sel_tap(self):
        assert row_sel_states(self.screen, self.row[self.screen]) > 0
        self.btn('SEL', hold=100, after=90)

    def enc(self, e, d, after=None):
        t0 = self.t
        assert d != 0
        self.emit(t0, f"{e}:{d:+d}" if d > 0 else f"{e}:{d}")
        if e == 'e0':
            self.sel_state = 0
            if self.btn_sel:
                self.sel_used = True
            if S_G_PLAY <= self.screen <= S_G_DSP:
                k = GLO_ORDER.index(self.screen)
                self.glo_last = GLO_ORDER[(k + d) % 5]
                self.screen = self.glo_last
            else:
                n = row_count(self.screen)
                self.row[self.screen] = (self.row[self.screen] + d) % n
        elif e == 'e1':
            self.focus = (self.focus + d) % 4
        elif e == 'e6':
            self.slot = (self.slot + (d * 16 if self.btn_sel else d)) % 128
            if self.btn_sel:
                self.sel_used = True
        else:
            if self.btn_sel:
                self.sel_used = True
            self.focus = int(e[1]) - 2
        self.t = t0 + (after if after is not None else max(125, 14 * abs(d) + 40))

    def midi(self, hx, after=90):
        t0 = self.t
        self.emit(t0, 'm' + hx)
        self.t = t0 + after

    def goto_fx(self, s):
        guard = 0
        while self.screen != s and guard < 6:
            self.btn('FX')
            guard += 1
        assert self.screen == s

    def goto_edit(self, s):
        guard = 0
        while self.screen != s and guard < 4:
            self.btn('EDIT')
            guard += 1
        assert self.screen == s

    def strings(self):
        return [f"{t}:{a}" for t, a in sorted(self.ev, key=lambda x: x[0])]


def build_events():
    p = Plan()
    p.midi(CHORD, after=120)
    # HOME Perform row 0 (no SEL): Cutoff & Resonance aliases; SEL tap on Perform is a no-op for state.
    p.enc('e2', 9)
    p.enc('e3', 7)
    p.btn('SEL', hold=100, after=90)
    assert p.sel_state == 0
    # PM row 4-state SEL cycle with edits in each sub-state (INDEX, PM_SRC, Index Control, Control Depth).
    p.enc('e0', 1)
    for k in range(4):
        if k:
            p.sel_tap()
        p.enc('e2', 3 if k != 3 else 12)     # K1 edit in each of the 4 states (discrete sources small step)
    assert p.sel_state == 3
    p.enc('e0', 1)                          # Color row resets sel_state -> 0
    assert p.sel_state == 0
    # Color row: Color -> PD Source -> PD Amount -> Color; leave on PD Amount edited negative.
    p.sel_tap()
    p.enc('e2', 2)
    p.sel_tap()
    p.enc('e2', -18)
    # Level row: Level VALUE -> Source -> Depth (active v3 Level route on op0) -> VALUE.
    p.enc('e0', 1)
    p.sel_tap()
    p.enc('e2', 5)                          # Level source op0 -> L1
    p.sel_tap()
    p.enc('e2', 20)                         # Level depth op0 -> +20 %
    p.sel_tap()
    assert p.sel_state == 0

    # EDIT OSC: Ratio, Fine, Level routes + PM row (sources/depths active on operators 0 and 1).
    p.btn('EDIT')
    assert p.screen == S_EDIT_OSC and p.row[S_EDIT_OSC] == 0
    for r in range(4):
        # row r is current (row advances by +1 at the end of each iteration, wrapping 3->0).
        p.sel_tap()                         # SOURCE state (PM source for r=3)
        p.enc('e2', 4)                      # K1 source edit on op0
        if r < 3:
            p.sel_tap()                     # DEPTH state
            p.enc('e3', -20 if r == 1 else 20)  # K2 depth edit on op1
        else:
            p.sel_tap()                     # Index Control
            p.enc('e3', 3)
            p.sel_tap()                     # Control Depth
            p.enc('e3', 35)
        p.enc('e0', 1)                      # next row, resets sel_state -> 0
    assert p.screen == S_EDIT_OSC and p.row[S_EDIT_OSC] == 0 and p.sel_state == 0
    p.sel_tap()
    p.enc('e2', 6)                          # Ratio source op0 -> L2 (10)
    p.sel_tap()
    p.enc('e2', 15)                         # Ratio depth op0 -> +15 ST

    # EDIT PD section (repeated EDIT inside EDIT family toggles OSC <-> PD).
    p.goto_edit(S_EDIT_PD)
    p.sel_tap()                             # PD Source
    p.enc('e3', 3)                          # PD source op1
    p.sel_tap()                             # PD Amount
    p.enc('e3', 30)                         # PD Amount depth op1
    p.enc('e0', 1)                          # Shape A row (no SEL: tap SEL does nothing)
    p.btn('SEL', hold=100, after=80)
    assert p.sel_state == 0
    p.enc('e2', 2)                          # Shape A op0
    p.enc('e0', 1)                          # Shape B row
    p.enc('e3', -1)                         # Shape B op1

    # PRESETS +1 twice: slot 0 GLASS -> slot 1 FLINT (mono) -> slot 2 MIST (poly). Never touch e6 after.
    p.enc('e6', 1)
    assert p.slot == 1
    p.enc('e6', 1)
    assert p.slot == 2
    p.midi(OFF + CHORD2, after=150)         # release old chord, replay 4 notes on MIST

    # ENV and LFO pages.
    p.btn('ENV')
    p.enc('e2', 8)
    p.enc('e0', 2)
    p.enc('e3', -6)
    p.btn('LFO')
    p.enc('e4', 5)
    p.enc('e0', 1)
    p.enc('e5', -4)
    p.enc('e1', 2)                          # ALGO focus moves

    # GLO pages sweep (avoid PLAY_MODE on GLO PLAY K1 and SPREAD on GLO SOUND K3):
    p.btn('GLO')
    assert p.screen == S_G_PLAY
    p.enc('e0', 1)                          # -> GLO SOUND
    assert p.screen == S_G_SOUND
    p.enc('e2', 1)                          # FILTER_MODEL (forced by bench macro in engine; harmless)
    p.enc('e0', 1)                          # -> GLO BEND
    p.enc('e2', 1)                          # BEND target bit toggle
    p.enc('e0', 1)                          # -> GLO MIDI
    p.enc('e3', 2)                          # CC2 number edit on X2 (safe; extcc in bank)
    p.enc('e0', 1)                          # -> GLO DSP (glo_last = 10)
    assert p.screen == S_G_DSP and p.glo_last == S_G_DSP
    p.btn('HOME')

    # Filter page on MIST (slot 2): base knobs, 4 sources, 4 depths (CUT2_DEPTH edited down < 35),
    # plus SEL+K fine adjustment on Filter base.
    p.goto_fx(S_FILTER)
    p.enc('e2', 4)
    p.enc('e3', -3)
    p.sel_tap()
    assert p.sel_state == 1
    p.enc('e2', 1)
    p.enc('e3', -1)
    p.enc('e4', 2)
    p.enc('e5', -2)
    p.sel_tap()
    assert p.sel_state == 2
    p.enc('e2', 8)
    p.enc('e3', -6)                         # CUT2_DEPTH (col 1, K2 = e3) on MIST g[10]: < 35 guaranteed
    p.enc('e4', 10)
    p.enc('e5', 5)
    p.enc('e0', 1)                          # SELECT returns to Filter base (VALUE, sel_state = 0)
    assert p.sel_state == 0
    # SEL+K fine adjustment on Filter base: SEL held + fast small K1 turn edits Cutoff without accel.
    t0 = p.t
    p.emit(t0, 'SEL'); p.btn_down('SEL')
    p.t = t0 + 100
    p.emit(p.t, 'e2:+3')
    p.focus = 0
    if p.btn_sel:
        p.sel_used = True
    p.t += 160
    p.emit(p.t, 'SEL^'); p.btn_up('SEL')
    p.t += 160
    assert p.sel_state == 0

    # Chorus and Plate sections (all 4 params on each, ALGO focus changes, mix edits).
    p.goto_fx(S_FX_CHORUS)
    for e, d in (('e2', 6), ('e3', -5), ('e4', 7), ('e5', 9)):
        p.enc(e, d)
    p.enc('e1', 1)
    p.goto_fx(S_FX_PLATE)
    for e, d in (('e2', 5), ('e3', 6), ('e4', -4), ('e5', 8)):
        p.enc(e, d)
    p.btn('HOME')

    # Last MIDI/background stress bursts placed BEFORE final quiet settle window:
    # Schedule deterministic background bursts and CC/bend early enough to finish before final chord.
    t = p.t
    # Final focused edits on slot 2 (MIST):
    # 1) Filter CUT2_DEPTH second downward nudge via Filter depths (still < 35 and non-clamped check).
    p.goto_fx(S_FILTER)
    p.sel_tap()
    p.sel_tap()
    p.enc('e3', -3)
    p.btn('HOME')

    # 2) Final HOME PM Amount VALUE edit on MIST (K1 INDEX[0] from 12 upward -> mist_index > 12).
    # HOME puts row[0]=0; e0:+1 moves to PM Amount row (row 1) VALUE (INDEX) state.
    p.enc('e0', 1)
    assert p.screen == S_HOME and p.row[S_HOME] == 1 and p.sel_state == 0
    p.enc('e2', 5)                          # MIST INDEX[0] > 12

    # 3) Return to GLO DSP via GLO recall: first ensure glo_last is still S_G_DSP (10) — untouched since above.
    assert p.glo_last == S_G_DSP
    p.btn('GLO')
    assert p.screen == S_G_DSP and p.glo_last == S_G_DSP

    # Now schedule MIDI bursts/CC/bend AFTER all UI knob publishes, finishing >= 2.5 s before 30 s:
    t_end_ui = p.t
    burst_t0 = max(t_end_ui + 200, 21000)
    for k, tb in enumerate((burst_t0, burst_t0 + 1400, burst_t0 + 2800)):
        p.at(tb, 'm' + OFF + BURST6)
        p.at(tb + 500, 'm' + ALL_OFF)
        p.at(tb + 650, 'm' + CHORD2)        # last action leaves exactly 4 notes held
    # CC1 and pitch bend during settle window (CC/bend do not call engine_set/publish):
    t_last_chord = burst_t0 + 2800 + 650
    for i, dt in enumerate((300, 600, 950, 1300)):
        p.at(t_last_chord + dt, f"mB001{(127 if i == 3 else CC_VALUES[i]):02X}")
        p.at(t_last_chord + dt + 90, "m" + ("E07F7F" if i == 3 else "E00040"))
    assert t_last_chord + 1500 < 29800, f"timeline overflow: {t_last_chord}"
    return p.strings()


events = build_events()


def build_and_run(model, value):
    all_results = {}
    for tag, dual in (("mono", False), ("dual", True)):
        name = f"{model}-{tag}"
        d = work / name
        app = d / "app"
        if app.exists():
            shutil.rmtree(app)
        shutil.copytree(root / "prisme", app, ignore=shutil.ignore_patterns("build"))
        env = dict(os.environ, FM1B_OPEN_TC=str(llvm),
                   FM1B_OPEN_CFLAGS=f"-DPRISME_BENCH_FILTER={value}",
                   FM1B_CPU2="1" if dual else "0")
        subprocess.run([sys.executable, str(base / "tools/build.py"), str(app)],
                       cwd=root, env=env, check=True)
        out = app / "build"
        syms = {}
        for line in subprocess.check_output([str(nm), str(out / "prisme.elf")], text=True).splitlines():
            parts = line.split()
            if len(parts) == 3:
                syms[parts[-1]] = int(parts[0], 16) - 0x1c00000
        run = d / "run"
        run.mkdir(exist_ok=True)
        env2 = dict(os.environ, FM1_STRICT="1", FM1_BENCH_KEYS=",".join(events),
                    FM1_DUMPRAM="ram.bin", FM1_BENCH_PANEL="panel.ppm",
                    FM1_BENCH_WAV="test.raw", FM1_BENCH_JSON="bench.json")
        subprocess.run([str(live), "--fwsc", str(out / "prisme.fwsc"), "--bench", "30000"],
                       cwd=run, env=env2, check=True, stdout=subprocess.DEVNULL)
        ram = (run / "ram.bin").read_bytes()

        def word(sym, offset=0):
            return struct.unpack_from("<I", ram, syms[sym] + offset)[0]

        def i32(sym, offset=0):
            return struct.unpack_from("<i", ram, syms[sym] + offset)[0]

        def f32(sym, offset=0):
            return struct.unpack_from("<f", ram, syms[sym] + offset)[0]

        def i8(sym, offset=0):
            return struct.unpack_from("<b", ram, syms[sym] + offset)[0]

        report = json.loads((run / "bench.json").read_text())
        peak = max(memoryview((run / "test.raw").read_bytes()).cast("h"))
        report.update(voices=word("voice_count"), xruns=word("audio_xruns"),
                      maxISR_us=word("fm1b_dbg", 8), dspPeakTicks=word("peak_ticks"),
                      maxDSP_us=round(word("peak_ticks") / 24, 2),
                      maxISR_pct=round(word("fm1b_dbg", 8) * 0.0441 / 128 * 100, 2),
                      peak=peak, cpu2=tag)
        # RAM probes (offsets follow the structs in app.c / engine.c / engine.h):
        # pr_ui screen 0, slot 64 (16*4), dirty 68 (17*4), glo_last 88 (22*4);
        # BankV4 slot 2 at 16 + 2*154 = 324 (GroupObjV4.h 16 B + 2 PatchV4 of 154 B),
        # v3 prefix unchanged: g[] at +76, INDEX at +0, CUT2_DEPTH at +10;
        # syn x 500, bend 516, pmmodsrc 416, pmmod 432, f_tsrc 664,
        # f_tdepth 680, f_cutoff (smoothed current cutoff)/f_res/f_drive 696, f_src 708, f_depth 724,
        # spread_t 740, play_mode 744.
        patch = 16 + 2 * 154
        checks = {
            "slot": i32("pr_ui", 64),
            "dirty": i32("pr_ui", 68),
            "screen": i32("pr_ui", 0),
            "glo_last": i32("pr_ui", 88),
            "mist_index": i8("bank", patch),
            "mist_cut2_depth": i8("bank", patch + 76 + 10),
            "x1": round(f32("syn", 500), 3),
            "bend": round(f32("syn", 516), 3),
            "f_tsrc": list(struct.unpack_from("<4i", ram, syms["syn"] + 664)),
            "f_tdepth": [round(v, 3) for v in struct.unpack_from("<4f", ram, syms["syn"] + 680)],
            "f_base": [round(v, 3) for v in struct.unpack_from("<3f", ram, syms["syn"] + 696)],
            "f_src": list(struct.unpack_from("<4i", ram, syms["syn"] + 708)),
            "f_depth": [round(v, 3) for v in struct.unpack_from("<4f", ram, syms["syn"] + 724)],
            "pmmodsrc": list(struct.unpack_from("<4i", ram, syms["syn"] + 416)),
            "pmmod": [round(v, 3) for v in struct.unpack_from("<4f", ram, syms["syn"] + 432)],
            "spread": round(f32("syn", 740), 3),
            "play_mode": i32("syn", 744),
        }
        report["checks"] = checks
        sizes = {}
        if (out / "sizes.json").is_file():
            sizes = json.loads((out / "sizes.json").read_text())
        report["sizes"] = sizes
        report["retained"] = dual
        report["target_met"] = (0 < report["maxISR_pct"] < 70 and
                                report["xruns"] == 0 and report["starvedHalves"] == 0)
        all_results[tag] = report
        print(name, {k: report[k] for k in
                     ("emulatedMs", "audioFrames", "voices", "xruns", "starvedHalves",
                      "maxISR_us", "maxISR_pct", "peak")})
        # Event transfer and workload checks for both builds.
        assert report["voices"] == 4, "four voices at end"
        assert peak > 500
        assert checks["slot"] == 2 and checks["dirty"] == 1
        assert checks["screen"] == 10 and checks["glo_last"] == 10
        assert checks["mist_index"] > 12, "final HOME edit reached slot 2"
        assert checks["mist_cut2_depth"] < 35, "filter-screen edit reached slot 2"
        assert checks["x1"] > 0.9 and checks["bend"] > 0.9
        assert checks["f_tsrc"] == [9, 10, 15, 14], checks["f_tsrc"]
        assert checks["f_src"] == [9, 10, 15, 14], checks["f_src"]
        assert all(abs(d) > 0.2 for d in checks["f_depth"]), checks["f_depth"]
        assert checks["pmmodsrc"] == [13, 13, 13, 13], checks["pmmodsrc"]
        assert all(abs(d) > 0.6 for d in checks["pmmod"]), checks["pmmod"]
        for got, want in zip(checks["f_base"], (0.55, 0.5, 0.5)):
            assert abs(got - want) < 0.05, checks["f_base"]
        assert checks["spread"] > 0.7 and checks["play_mode"] == 0
        if dual:
            assert report["xruns"] == 0 and report["starvedHalves"] == 0
            assert report["target_met"], "retained two-core build exceeds 70% target"
        elif not report["target_met"]:
            print(f"  {name}: comparison only, "
                  f"{'EXCEEDS' if report['maxISR_pct'] >= 70 else 'within'} 70% target; "
                  f"xruns={report['xruns']} starved={report['starvedHalves']}")
    return all_results


def main():
    work.mkdir(parents=True, exist_ok=True)
    results = {}
    for model, value in (("k35", 1), ("ladder", 2)):
        results[model] = build_and_run(model, value)
    (work / "results.json").write_text(json.dumps(results, indent=2) + "\n")
    print("\nSummary (peak ISR % of 2,902.5 us budget, 30 s, four voices):")
    for model in results:
        mono = results[model]["mono"]
        dual = results[model]["dual"]
        print(f"  {model:6s} mono {mono['maxISR_pct']:6.2f}% (comparison only, "
              f"{'EXCEEDS' if mono['maxISR_pct'] >= 70 else 'within'} 70%, "
              f"xruns={mono['xruns']}, starved={mono['starvedHalves']})  "
              f"dual {dual['maxISR_pct']:6.2f}% (retained, "
              f"{'PASS' if dual['target_met'] else 'FAIL'})")
        assert dual["maxISR_pct"] < 70
        assert dual["xruns"] == 0 and dual["starvedHalves"] == 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
