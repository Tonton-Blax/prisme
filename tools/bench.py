"""Exercise the actual pi32v2 package, including IRQ, display and keyboard.

The scripted input is FM1_BENCH_KEYS: MIDI note-ons through the DIN jack
(0x90), a four-note chord replayed after PRESETS +2 (GLASS -> FLINT mono ->
MIST), MIDI CC1 (X1) and pitch bend, plus panel/screen gestures.  The
emulator schedules each action on the emulated clock; see README / architecture
for the script timing limits (encoder Gray steps, MIDI 31250-baud bytes, key
debounce).  The final RAM image is checked to prove the events reached the
firmware: preset slot 2, a known edited bank field, the final screen, CC and
bend state, four live voices and the two-core/one-core choice.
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
# MIDI: C4 E4 G4 B4 (velocities 100, 84, 112, 72); then a replayed chord.
CHORD = '903c64904054904370904748'
REPLAY = '803c00804000804300804700903c7090405e904368904750'
events = [
    '1100:m' + CHORD, '1300:e2:+9', '1500:e3:+7',
    '1750:FX', '1850:FX^', '1900:e0:+1', '2100:e2:+8', '2300:e3:-7',
    '2500:e4:+7', '2700:e5:+8', '2900:ENV', '3000:ENV^', '3100:e0:+2',
    '3300:e2:+10', '3600:e6:+2',             # GLASS -> FLINT (mono) -> MIST
    '3900:LFO', '4000:LFO^', '4100:e4:+6',
    '4250:m' + REPLAY,                       # release the old chord, replay 4 notes
    '4400:HOME', '4500:HOME^', '4600:e2:-8',
    '4800:GLO', '4900:GLO^', '5000:e0:+4',   # Play -> Sound -> Bend -> MIDI -> DSP
    '5600:HOME', '5700:HOME^',
    '6000:FX', '6100:FX^',                   # opens PD
    '6300:FX', '6400:FX^',                   # toggles to FILTER
    '6500:e0:+1',                            # FILTER: Cutoff Mod row
    '6700:e2:+5', '6900:e3:-4', '7100:e4:+3', '7300:e5:-2',
    '7450:e0:+1',                            # Mod Source row
    '7550:e3:+1',
    '7700:mB0017F',                           # CC1 = 127 -> X1
    '7750:mE07F7F',                           # pitch bend maximum
    '7800:HOME', '7900:HOME^',
]
env = dict(os.environ, FM1_STRICT='1', FM1_BENCH_KEYS=','.join(events),
           FM1_DUMPRAM='ram.bin', FM1_BENCH_PANEL='panel.ppm', FM1_BENCH_WAV='test.raw',
           FM1_BENCH_JSON='bench.json')
subprocess.run([live, '--fwsc', out / 'prisme.fwsc', '--bench', '8000'],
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
# pr_ui: screen, row[11], focus, octave, slot, dirty ... glo_last at offset 80.
# bank: version (4), four Patches of 97 bytes (76 v + 21 g), extcc (4).
ui = syms['pr_ui']
bank = syms['bank']
PATCH = 97
G_OFF = 76
CUT2_DEPTH = 10
slot2 = 4 + 2 * PATCH
checks = {
    'slot': i32('pr_ui', 14 * 4),
    'dirty': i32('pr_ui', 15 * 4),
    'screen': i32('pr_ui', 0),
    'glo_last': i32('pr_ui', 20 * 4),
    'mist_cut2_depth': i8('bank', slot2 + G_OFF + CUT2_DEPTH),
    'x1': round(f32('syn', 500), 3),
    'bend': round(f32('syn', 516), 3),
}
report.update(voices=word('voice_count'), xruns=word('audio_xruns'),
              maxISR_us=word('fm1b_dbg', 8),
              dspPeakTicks=word('peak_ticks'),
              maxDSP_us=round(word('peak_ticks') / 24, 2),
              maxISR_pct=round(word('fm1b_dbg', 8) * .0441 / 128 * 100, 2),
              peak=peak, cpu2=tag, checks=checks)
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
# Scripted input must have reached the firmware: 4 voices, preset 2 (MIST),
# filter-screen edit on slot 2, HOME at the end, GLO->DSP remembered.
assert report['voices'] == 4
assert report['xruns'] == report['starvedHalves'] == 0
assert peak > 500
assert checks['slot'] == 2 and checks['dirty'] == 1
assert checks['screen'] == 0 and checks['glo_last'] == 10
assert checks['mist_cut2_depth'] < 35   # MIST factory CUT2_DEPTH is +35
assert checks['x1'] > 0.9 and checks['bend'] > 0.9
# Retained two-core build must meet the <70% target.  The one-core build is an
# explicit comparison: report its actual peak even when it exceeds 70%.
if tag == 'dual':
    assert report['target_met'], 'retained dual-core build exceeds 70% target'
