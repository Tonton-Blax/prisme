"""Exercise the actual pi32v2 package, including IRQ, display and keyboard.

The scripted input is FM1_BENCH_KEYS: MIDI note-ons through the DIN jack
(0x90), PRESETS changes GLASS -> FLINT (mono) -> MIST with replayed chords,
MIDI CC1 (X1) and pitch bend, plus Lot 12 panel gestures: Perform aliases
and SEL-less row 0, PM row borrow (SEL+K keeps chosen setting and VALUE mode),
EDIT OSC Ratio/Fine v3 modulation routes (source + depth states, active DSP),
HOME Level v3 route, Filter base/sources/depths SEL states with cutoff depth
edit on MIST, Chorus and Plate sections with mix edits, GLO sweep to DSP and
HOME return. The final RAM image is checked to prove the events reached the
firmware (PRISME 03 Lot 12 pr_ui offsets pinned by _Static_assert in app.c).
"""
import json, os, re, struct, subprocess
from pathlib import Path
from PIL import Image

root = Path(__file__).resolve().parents[1]
out = root / 'prisme/build'
live = root / '.upstream/fm1-emu/target/release/fm1-live'
nm = root / '.upstream/llvm/bin/llvm-nm'
syms = {line.split()[-1]: int(line.split()[0], 16) - 0x1c00000
        for line in subprocess.check_output([nm, out / 'prisme.elf'], text=True).splitlines()
        if len(line.split()) == 3}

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
    """Cursor-based FM1_BENCH_KEYS script with exact Lot-12 navigation model."""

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

    def btn(self, name, hold=110, after=110):
        t0 = self.t
        self.emit(t0, name)
        self.btn_down(name)
        self.emit(t0 + hold, name + '^')
        self.btn_up(name)
        self.t = t0 + hold + after

    def sel_tap(self):
        assert row_sel_states(self.screen, self.row[self.screen]) > 0
        self.btn('SEL', hold=110, after=120)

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
        self.t = t0 + (after if after is not None else max(170, 24 * abs(d) + 70))

    def midi(self, hx, after=120):
        t0 = self.t
        self.emit(t0, 'm' + hx)
        self.t = t0 + after

    def goto_fx(self, s):
        guard = 0
        while self.screen != s and guard < 6:
            self.btn('FX')
            guard += 1
        assert self.screen == s

    def strings(self):
        return [f"{t}:{a}" for t, a in sorted(self.ev, key=lambda x: x[0])]


def build_plan():
    p = Plan()
    CHORD = '903c64904054904370904748'
    REPLAY = '803c00804000804300804700903c7090405e904368904750'
    p.midi(CHORD, after=130)
    p.enc('e2', 9)                       # Perform K1 Cutoff on GLASS (dirty=1)
    p.enc('e0', 1)                       # HOME row 1 PM Amount (sel_state=0)
    p.enc('e2', 5)                       # PM Amount INDEX[0] +5
    # SEL+K borrow on PM row from VALUE: borrows PM Source, keeps setting, restores VALUE on release.
    t0 = p.t
    p.emit(t0, 'SEL'); p.btn_down('SEL')
    p.t = t0 + 120
    p.enc('e2', 2, after=170)            # K1 edits borrowed PM Source (sets sel_used)
    p.emit(p.t, 'SEL^'); p.btn_up('SEL')
    p.t += 150
    assert p.sel_state == 0 and p.screen == S_HOME and p.row[S_HOME] == 1

    # EDIT OSC: Ratio and Fine active v3 routes.
    p.btn('EDIT')
    assert p.screen == S_EDIT_OSC and p.row[S_EDIT_OSC] == 0 and p.sel_state == 0
    p.sel_tap()                          # Ratio SOURCE
    assert p.sel_state == 1
    p.enc('e2', 5)                       # Ratio source op0 -> L1
    p.sel_tap()                          # Ratio DEPTH
    assert p.sel_state == 2
    p.enc('e2', 12)                      # Ratio depth op0 -> +12 ST
    p.enc('e0', 1)                       # Fine row (VALUE)
    p.sel_tap()                          # Fine SOURCE
    p.enc('e3', 6)                       # Fine source op1 (K2) -> L2
    p.sel_tap()                          # Fine DEPTH
    p.enc('e3', -25)                     # Fine depth op1 -> -25 ct (negative from 0)
    p.enc('e0', -1)                      # back to Ratio row

    # HOME Level route active on op2.
    p.btn('HOME')
    assert p.screen == S_HOME and p.row[S_HOME] == 0
    p.enc('e0', 3)                       # HOME row 3 Level (VALUE)
    p.sel_tap()                          # Level SOURCE
    p.enc('e4', 8)                       # Level source op2 (K3) -> L4
    p.sel_tap()                          # Level DEPTH
    p.enc('e4', 25)                      # Level depth op2 -> +25 %
    assert p.sel_state == 2

    # PRESETS unit +1 twice: GLASS (0) -> FLINT (1, mono) -> MIST (2, poly).
    p.enc('e6', 1)
    assert p.slot == 1
    p.enc('e6', 1)
    assert p.slot == 2

    # LFO page and chord replay (4 live voices on MIST).
    p.btn('LFO')
    p.enc('e4', 6)
    p.midi(REPLAY, after=220)

    # GLO sweep to DSP (glo_last = 10).
    p.btn('GLO')
    assert S_G_PLAY <= p.screen <= S_G_DSP
    while p.screen != S_G_DSP:
        p.enc('e0', 1, after=170)
    assert p.glo_last == S_G_DSP and p.screen == S_G_DSP

    # FX Filter on MIST (slot 2): base Cutoff, SEL sources, SEL depths with CUT2_DEPTH edit (K2).
    p.goto_fx(S_FILTER)
    assert p.sel_state == 0
    p.enc('e2', 5)
    p.sel_tap()
    assert p.sel_state == 1
    p.enc('e3', 1)                       # CUT2_SRC control-only step
    p.sel_tap()
    assert p.sel_state == 2
    p.enc('e3', -6)                      # CUT2_DEPTH K2 down from 35 -> < 35

    # Chorus and Plate sections via FX cycle, mix edits via K4 (col 3 = Mix on both pages).
    p.goto_fx(S_FX_CHORUS)
    p.enc('e5', 4)                       # Chorus Mix (fx[3]) > 0
    p.goto_fx(S_FX_PLATE)
    p.enc('e5', 5)                       # Plate Mix (fx[7]) > 0

    # Final CC1=127 and pitch bend max with settle, then HOME Perform.
    p.midi('B0017F', after=100)
    p.midi('E07F7F', after=160)
    p.btn('HOME', hold=110, after=400)
    assert p.screen == S_HOME and p.sel_state == 0 and p.glo_last == S_G_DSP and p.slot == 2
    p.bench_ms = p.t + 300
    return p


plan = build_plan()
events = plan.strings()
BENCH_MS = int(plan.bench_ms)


def cpu2_build():
    forced = os.getenv('FM1B_CPU2')
    if forced == '1':
        return True
    if forced == '0':
        return False
    toml = (root / 'prisme/fm1.toml').read_text()
    return bool(re.search(r'^\s*cpu2\s*=\s*true\b', toml, re.M))


tag = 'dual' if cpu2_build() else 'mono'
work = out / tag
work.mkdir(exist_ok=True)
env = dict(os.environ, FM1_STRICT='1', FM1_BENCH_KEYS=','.join(events),
           FM1_DUMPRAM='ram.bin', FM1_BENCH_PANEL='panel.ppm', FM1_BENCH_WAV='test.raw',
           FM1_BENCH_JSON='bench.json')
subprocess.run([live, '--fwsc', out / 'prisme.fwsc', '--bench', str(BENCH_MS)],
               cwd=work, env=env, check=True)
ram = (work / 'ram.bin').read_bytes()


def word(name, offset=0):
    return struct.unpack_from('<I', ram, syms[name] + offset)[0]


def i32(name, offset=0):
    return struct.unpack_from('<i', ram, syms[name] + offset)[0]


def f32(name, offset=0):
    return struct.unpack_from('<f', ram, syms[name] + offset)[0]


def i8(name, offset=0):
    return struct.unpack_from('<b', ram, syms[name] + offset)[0]


report = json.loads((work / 'bench.json').read_text())
peak = max(memoryview((work / 'test.raw').read_bytes()).cast('h'))
# pr_ui offsets pinned by _Static_assert in app.c: screen 0, slot 64 (16*4), dirty 68 (17*4),
# source 72 (18*4), glo_last 88 (22*4), sel_state 216 (54*4).
# bank (BankV4): GroupObjV4 group[0] header (16 B) then 16 PatchV4 of 154 bytes
# (v3 137-byte prefix unchanged: v[76] + g[21] at 0..96, fx at +121).
ui = syms['pr_ui']
bank = syms['bank']
PATCH4 = 154
G_OFF = 76
FX_OFF = 121
CUT2_DEPTH = 10
slot2 = 16 + 2 * PATCH4
checks = {
    'slot': i32('pr_ui', 64),
    'dirty': i32('pr_ui', 68),
    'screen': i32('pr_ui', 0),
    'glo_last': i32('pr_ui', 88),
    'sel_state': i32('pr_ui', 216),
    'source': i32('pr_ui', 72),
    'mist_cut2_depth': i8('bank', slot2 + G_OFF + CUT2_DEPTH),
    'mist_ch_mix': i8('bank', slot2 + FX_OFF + 3),
    'mist_pl_mix': i8('bank', slot2 + FX_OFF + 7),
    'x1': round(f32('syn', 500), 3),
    'bend': round(f32('syn', 516), 3),
}
report.update(voices=word('voice_count'), xruns=word('audio_xruns'),
              maxISR_us=word('fm1b_dbg', 8),
              dspPeakTicks=word('peak_ticks'),
              maxDSP_us=round(word('peak_ticks') / 24, 2),
              maxISR_pct=round(word('fm1b_dbg', 8) * .0441 / 128 * 100, 2),
              peak=peak, cpu2=tag, bench_ms=BENCH_MS, checks=checks)
if (out / 'sizes.json').is_file():
    report['sizes'] = json.loads((out / 'sizes.json').read_text())
report['target_met'] = 0 < report['maxISR_pct'] < 70 and report['xruns'] == report['starvedHalves'] == 0
report['retained'] = tag == 'dual'
print(tag, report)
if not report['target_met']:
    print(f"{tag}: {'retained' if tag == 'dual' else 'comparison only'} "
          f"ISR peak {report['maxISR_pct']:.2f}% of budget "
          f"({'within' if report['maxISR_pct'] < 70 else 'EXCEEDS'} 70% target), "
          f"xruns={report['xruns']} starved={report['starvedHalves']}")
(work / 'result.json').write_text(json.dumps(report, indent=2) + '\n')
Image.open(work / 'panel.ppm').save(work / 'panel.png')
# Scripted input must have reached the firmware: 4 voices, preset MIST (slot 2),
# filter-depth SEL edit on MIST CUT2_DEPTH, Chorus/Plate mix edits on slot 2,
# HOME Perform at the end with VALUE mode, GLO->DSP remembered, CC1 and bend active.
assert report['voices'] == 4
assert report['xruns'] == report['starvedHalves'] == 0
assert peak > 500
assert checks['slot'] == 2 and checks['dirty'] == 1
assert checks['screen'] == 0 and checks['glo_last'] == 10
assert checks['sel_state'] == 0 and checks['source'] == 0
assert checks['mist_cut2_depth'] < 35   # MIST factory CUT2_DEPTH is +35
assert checks['mist_ch_mix'] > 0 and checks['mist_pl_mix'] > 0  # edited via Chorus/Plate K4 mix aliases
assert checks['x1'] > 0.9 and checks['bend'] > 0.9
# Retained two-core build must meet the <70% target (including early active v3 Ratio/Fine/Level route DSP).
# The one-core build is an explicit comparison: report its actual peak even when it exceeds 70%.
if tag == 'dual':
    assert report['target_met'], 'retained dual-core build exceeds 70% target'
