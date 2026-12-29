#!/usr/bin/env python3
"""Reproducible pi32v2 benchmark of both filter models at four voices.

Each configuration is built from an isolated copy of prisme/ under
prisme/build/filter-bench/, with the test-only compile definition
PRISME_BENCH_FILTER=1 (K35) or 2 (Ladder).  The normal firmware and make
strict are untouched: factory presets still start with the filter off.

The test-only macro in engine.c forces the filter on with Cutoff 55 %,
Resonance 50 %, Drive 50 %, four active cutoff links (L1 +35 %, L2 -30 %,
X1 +45 %, KEY +60 %) and PM Mod on all four operators (VEL +75 %).  The
scripted run lasts 30 s: four-note chords, a PRESETS +2 pass through FLINT
(mono) followed by a replayed chord, voice-stealing bursts, MIDI CC1 (X1)
and pitch bend, and screen/encoder gestures across HOME, EDIT, FX PD/FILTER,
ENV, LFO and GLO.  The final RAM is checked for all of these.

Mono is built with FM1B_CPU2=0 (prisme/fm1.toml now defaults to the second
core); the one-core run is reported honestly as a comparison, including any
70 % or missed-block exceedance.  The retained two-core configuration must
stay under 70 % with zero missed blocks.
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


def build_events():
    ev = []

    def add(t, action):
        ev.append((t, action))

    # Opening gestures and edits (before the preset change).
    add(1100, "m" + CHORD)
    add(1300, "e2:+9")
    add(1500, "e3:+7")
    add(1750, "FX")
    add(1850, "FX^")
    add(1900, "e0:+1")
    add(2100, "e2:+8")
    add(2300, "e3:-7")
    add(2500, "e4:+7")
    add(2700, "e5:+8")
    add(2900, "ENV")
    add(3000, "ENV^")
    add(3100, "e0:+2")
    add(3300, "e2:+10")

    # PRESETS +2: GLASS -> FLINT (mono) -> MIST (poly).  The four-note chord
    # is released and replayed after the transient mono preset.
    add(3600, "e6:+2")
    add(3900, "LFO")
    add(4000, "LFO^")
    add(4000, "m" + OFF + CHORD2)
    add(4100, "e4:+6")
    add(4400, "HOME")
    add(4500, "HOME^")
    add(4600, "e2:-8")
    add(4800, "GLO")
    add(4900, "GLO^")
    add(5000, "e0:+4")          # Play -> Sound -> Bend -> MIDI -> DSP

    # FX pages: PD then FILTER, all four cutoff links and sources, base knobs.
    add(6000, "HOME")
    add(6100, "HOME^")
    add(6200, "FX")
    add(6300, "FX^")
    add(6500, "FX")
    add(6600, "FX^")
    add(6700, "e0:+1")
    add(6900, "e2:+12")
    add(7100, "e3:-10")
    add(7300, "e4:+8")
    add(7500, "e5:-6")
    add(7700, "e0:+1")
    add(7900, "e3:+2")
    add(8100, "e0:+1")
    add(8300, "e2:+20")
    add(8500, "e3:+15")
    add(8700, "e4:+12")
    add(8900, "e5:+1")
    add(9100, "e5:+1")
    add(9300, "HOME")
    add(9400, "HOME^")
    add(9500, "e2:+4")

    # ENV, LFO, ALGO and GLO page cycling.
    add(10000, "ENV")
    add(10100, "ENV^")
    add(10200, "e2:+8")
    add(10400, "e0:+2")
    add(10600, "e3:-6")
    add(10800, "HOME")
    add(10900, "HOME^")
    add(11000, "e2:+5")
    add(11500, "LFO")
    add(11600, "LFO^")
    add(11700, "e4:+5")
    add(11900, "e0:+1")
    add(12100, "e5:-4")
    add(12300, "HOME")
    add(12400, "HOME^")
    add(12500, "e1:+2")
    add(12700, "e2:-3")

    # GLO page sweep: enter remembered DSP, cycle all five pages back to DSP.
    add(13200, "GLO")
    add(13300, "GLO^")
    for t in (13400, 13550, 13700, 13850, 14000):
        add(t, "e0:+1")
    add(14200, "HOME")
    add(14300, "HOME^")

    # EDIT pages, FX PD, ENV, LFO, more GLO and filter gestures.
    add(14800, "EDIT")
    add(14900, "EDIT^")
    add(15000, "e0:+4")
    add(15200, "e2:+3")
    add(15400, "e0:+1")
    add(15600, "e2:+2")
    add(15800, "HOME")
    add(15900, "HOME^")
    add(16000, "e2:+6")
    add(16400, "FX")
    add(16500, "FX^")
    add(16700, "FX")
    add(16800, "FX^")
    add(17000, "e0:+1")
    add(17200, "e2:+4")
    add(17400, "e3:-3")
    add(17600, "e0:+1")
    add(17800, "e4:+2")
    add(18000, "HOME")
    add(18100, "HOME^")
    add(18200, "e2:-5")
    add(18600, "ENV")
    add(18700, "ENV^")
    add(18800, "e0:+2")
    add(19000, "e3:+4")
    add(19200, "e0:+1")
    add(19400, "e5:-2")
    add(19600, "HOME")
    add(19700, "HOME^")
    add(19800, "e1:-2")
    add(20000, "e2:+3")
    add(20400, "HOME")
    add(20500, "HOME^")
    add(20600, "GLO")
    add(20700, "GLO^")
    for t in (20850, 21000, 21150, 21300, 21450):
        add(t, "e0:+1")
    add(21700, "HOME")
    add(21800, "HOME^")
    add(21900, "e2:+4")
    add(22400, "LFO")
    add(22500, "LFO^")
    add(22600, "e4:+4")
    add(22800, "e1:+1")
    add(22900, "e2:-2")
    add(23100, "HOME")
    add(23200, "HOME^")
    add(23300, "e2:+2")
    add(23800, "FX")
    add(23900, "FX^")
    add(24000, "e0:+1")
    add(24200, "e2:+5")
    add(24400, "e3:-4")
    add(24600, "HOME")
    add(24700, "HOME^")
    add(24800, "e2:+3")

    # Final screen gestures after the last steal burst.
    add(25100, "EDIT")
    add(25200, "EDIT^")
    add(25300, "e0:+2")
    add(25400, "e2:+2")
    add(25600, "HOME")
    add(25700, "HOME^")
    add(26200, "GLO")
    add(26300, "GLO^")
    add(26800, "HOME")
    add(26900, "HOME^")
    add(27000, "ENV")
    add(27100, "ENV^")
    add(27200, "e0:+2")
    add(27300, "e2:+5")
    add(27500, "LFO")
    add(27600, "LFO^")
    add(27700, "e4:-4")
    add(27900, "EDIT")
    add(28000, "EDIT^")
    add(28100, "e0:+1")
    add(28200, "e2:+3")
    add(28400, "HOME")
    add(28500, "HOME^")
    add(28600, "e2:+5")
    add(28900, "GLO")           # remembered GLO page is DSP
    add(29000, "GLO^")

    # Voice stealing bursts: release chord, six note-ons (two steals), release
    # all, then restore the four-note chord.
    for t in (7000, 13000, 19000, 25000):
        add(t, "m" + OFF + BURST6)
        add(t + 600, "m" + ALL_OFF)
        add(t + 700, "m" + CHORD2)

    # CC1 (X1) and 14-bit pitch bend across the run; final states are probed.
    cc_times = [1600, 2800, 4200, 5600, 6800, 8200, 9800, 11400, 13400,
                15200, 16800, 18600, 20400, 22200, 24000, 26200, 27800, 29400]
    for i, t in enumerate(cc_times):
        v = 127 if i == len(cc_times) - 1 else CC_VALUES[i % len(CC_VALUES)]
        add(t, f"mB001{v:02X}")
    bend_times = [1800, 3200, 4600, 6000, 7600, 9000, 10800, 12400, 14000,
                  15800, 17400, 19200, 21000, 22800, 24600, 26400, 28000, 29500]
    bend = ["E07F7F", "E00000", "E00040"]
    for i, t in enumerate(bend_times):
        add(t, "m" + (bend[0] if i == len(bend_times) - 1 else bend[i % 3]))

    ev.sort(key=lambda x: x[0])
    return [f"{t}:{a}" for t, a in ev]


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
        # pr_ui screen 0, slot 14*4, dirty 15*4, glo_last 20*4;
        # bank slot 2 at 4 + 2*97, g[] at +76, INDEX at +0, CUT2_DEPTH at +10;
        # syn x 500, bend 516, pmmodsrc 416, pmmod 432, f_tsrc 664,
        # f_tdepth 680, f_cutoff/res/drive 696, f_src 708, f_depth 724,
        # spread_t 740, play_mode 744.
        patch = 4 + 2 * 97
        checks = {
            "slot": i32("pr_ui", 14 * 4),
            "dirty": i32("pr_ui", 15 * 4),
            "screen": i32("pr_ui", 0),
            "glo_last": i32("pr_ui", 20 * 4),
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
