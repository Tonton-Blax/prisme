#!/usr/bin/env python3
"""Strict dual-core cascade stress, including P2.2 response and P2.3 LFO Rate routes.

Default: one short 4 s Ladder scenario (unchanged command).
Long:    --long runs 30 s for K35 AND Ladder, dual core only, with renewed
         notes/voice steals, CC/bend, screen gestures and both FX active.

Every scenario checks final RAM state, output headroom, ISR/DSP peaks, late
blocks, xruns and starved halves. No hardware and no repository source writes.
"""
import argparse
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BASE = ROOT / ".upstream/fm1-base"
LIVE = ROOT / ".upstream/fm1-emu/target/release/fm1-live"
LLVM = ROOT / ".upstream/llvm/bin"
NM = LLVM / "llvm-nm"

EVENTS = [
    "700:m903c64904054904370904748",   # first notes after splash, with active Rate routes
    "1000:e6:+2",
    "1100:m803c00804000804300804700",
    "1150:m903c64904054904370904748",
    "1500:mB0017F",
    "1600:mE07F7F",
]
BENCH_MS = 4000
CHORD_OFF = "803c00804000804300804700"
CHORD_ON = "903c64904054904370904748"


def long_events():
    """30 s of renewed workload; final chord/CC/bend are held for RAM checks."""
    events = list(EVENTS)
    cc_values = [127, 64, 0, 96, 32]
    for t in range(2000, 30000, 2000):
        index = t // 2000 - 1
        events += [
            f"{t}:m{CHORD_OFF}",
            f"{t + 100}:m{CHORD_ON}",
            # Two extra notes temporarily request six voices and exercise steals.
            f"{t + 200}:m904555905558",
            f"{t + 500}:m804500805500",
            f"{t + 700}:mB001{cc_values[index % len(cc_values)]:02X}",
            f"{t + 800}:m" + ("E07F7F" if index % 2 == 0 else "E00040"),
            # Navigation only: no sound parameter is edited by these gestures.
            f"{t + 900}:HOME", f"{t + 1000}:HOME^",
            f"{t + 1100}:EDIT", f"{t + 1200}:EDIT^",
            f"{t + 1300}:FX", f"{t + 1400}:FX^",
            f"{t + 1500}:GLO", f"{t + 1600}:GLO^",
            f"{t + 1700}:e0:+1", f"{t + 1800}:e1:+1",
        ]
    events += [
        "29900:m" + CHORD_OFF,
        "29950:m" + CHORD_ON,
        "29970:mB0017F",
        "29980:mE07F7F",
    ]
    return events


def run(cmd, cwd, env=None, timeout=300):
    r = subprocess.run([str(x) for x in cmd], cwd=cwd, env=env, text=True,
                       capture_output=True, timeout=timeout)
    if r.returncode:
        raise SystemExit("command failed (%d): %s\nstdout:\n%s\nstderr:\n%s" %
                         (r.returncode, " ".join(map(str, cmd)),
                          r.stdout[-4000:], r.stderr[-4000:]))
    if r.stdout.strip():
        print(r.stdout.strip()[-2500:], flush=True)
    return r


def run_scenario(model, value, duration, events, work, nested):
    scenario = work / model if nested else work
    app = scenario / "app"
    app.mkdir(parents=True)
    for f in (ROOT / "prisme").iterdir():
        if f.name not in ("build", "web") and f.is_file():
            shutil.copy2(f, app / f.name)
    env = dict(os.environ, FM1B_OPEN_TC=str(LLVM),
               FM1B_OPEN_CFLAGS=f"-DPRISME_BENCH_FILTER={value} -DPRISME_BENCH_CASCADE=1",
               FM1B_CPU2="1")
    print(f"[{model}] build isolated dual-core firmware", flush=True)
    run([sys.executable, str(BASE / "tools/build.py"), str(app)], ROOT, env, timeout=300)
    run_dir = scenario / "run"
    run_dir.mkdir()
    env2 = dict(os.environ, FM1_STRICT="1", FM1_BENCH_KEYS=",".join(events),
                FM1_DUMPRAM="ram.bin", FM1_BENCH_WAV="test.raw", FM1_BENCH_JSON="bench.json")
    print(f"[{model}] ONE strict emulation: {duration} ms, timeout 150 s", flush=True)
    run([str(LIVE), "--fwsc", str(app / "build/prisme.fwsc"), "--bench", str(duration)],
        run_dir, env2, timeout=150)

    syms = {}
    for line in subprocess.check_output([str(NM), str(app / "build/prisme.elf")], text=True).splitlines():
        parts = line.split()
        if len(parts) == 3:
            syms[parts[-1]] = int(parts[0], 16) - 0x1C00000
    assert "work" in syms, "dual-core worker missing from firmware"
    ram = (run_dir / "ram.bin").read_bytes()
    bench = json.loads((run_dir / "bench.json").read_text())

    def u32(sym, off=0): return struct.unpack_from("<I", ram, syms[sym] + off)[0]
    def i32(sym, off=0): return struct.unpack_from("<i", ram, syms[sym] + off)[0]
    def f32(sym, off=0): return struct.unpack_from("<f", ram, syms[sym] + off)[0]
    def ints(sym, off, n): return list(struct.unpack_from("<%di" % n, ram, syms[sym] + off))

    slot2 = syms["bank"] + 16 + 2 * 154
    fx = ram[slot2 + 121:slot2 + 129]
    rt_src = ints("syn", 3264, 12)
    rt_depth = ints("syn", 3312, 12)
    env_vel = list(struct.unpack_from("<4b", ram, slot2 + 137))
    env_key = list(struct.unpack_from("<4b", ram, slot2 + 141))
    amp_vel = struct.unpack_from("<b", ram, slot2 + 153)[0]
    response_targets = [f32("syn", 3360 + 4 * i) for i in range(4)]
    key_targets = [f32("syn", 3376 + 4 * i) for i in range(4)]
    amp_target = f32("syn", 3392)
    voice_env = [f32("syn", 3396 + 96 * slot + 16) for slot in range(4)]
    voice_env2 = [f32("syn", 3396 + 96 * slot + 20) for slot in range(4)]
    voice_amp = [f32("syn", 3396 + 96 * slot + 88) for slot in range(4)]
    lfo_src = ints("syn", 3780, 4)
    lfo_depth = [f32("syn", 3796 + 4 * i) for i in range(4)]
    lfo_mix = [[f32("syn", 3812 + 56 * slot + 32 + 4 * i) for i in range(4)] for slot in range(4)]
    lfo_rates = [[f32("syn", 3812 + 56 * slot + 16 + 4 * i) for i in range(4)] for slot in range(4)]
    lfo_phases = [[f32("syn", 3812 + 56 * slot + 4 * i) for i in range(4)] for slot in range(4)]
    expected_src = [9, 0, 0, 0, 0, 10, 0, 0, 0, 0, 12, 0]
    expected_depth = [12, 0, 0, 0, 0, -25, 0, 0, 0, 0, 25, 0]
    max_isr = u32("fm1b_dbg", 8)
    late_blocks = u32("fm1b_dbg", 20)
    dsp_ticks = u32("peak_ticks")
    max_isr_pct = round(max_isr * .0441 / 128 * 100, 2)
    max_dsp_us = round(dsp_ticks / 24, 2)
    voice_vels = (100, 112, 84, 72)  # slot order 0, 2, 1, 3 in the scripted chord
    checks = {
        "dual_worker": "work" in syms,
        "four_voices": u32("voice_count") == 4,
        "ladder" if value == 2 else "k35": ram[syms["syn"] + 649] == (1 if value == 2 else 0),
        "cutoff_routes": ints("syn", 664, 4) == [9, 10, 15, 14] and
                         ints("syn", 708, 4) == [9, 10, 15, 14],
        "ratio_fine_level_routes": rt_src == expected_src and rt_depth == expected_depth,
        "env_and_amp_response": response_targets == [1.0, -1.0, 0.0, 0.0] and
                                key_targets == [1.0, -1.0, 0.0, 0.0] and amp_target == 0.5 and
                                all(abs(x - v / 127) < 1e-5 for x, v in zip(voice_env, voice_vels)) and
                                all(abs(x - (1 - v / 127)) < 1e-5 for x, v in zip(voice_env2, voice_vels)) and
                                all(abs(x - (1 + .5 * (v / 127 - 1))) < 1e-5
                                    for x, v in zip(voice_amp, voice_vels)),
        "lfo_rate_routes": lfo_src == [9, 9, 13, 14] and lfo_depth == [.25, -.25, .25, -.25] and
                           all(mix == 1.0 for row in lfo_mix for mix in row) and
                           all(0 < rate <= .45 for row in lfo_rates for rate in row) and
                           all(0 <= phase < 1 for row in lfo_phases for phase in row),
        "preset_slot": i32("pr_ui", 64) == 2,
        "chorus_active": f32("chorus", 8212) > .05 and abs(f32("chorus", 8228) - .35) < 1e-5,
        "plate_active": f32("plate", 25252) > .05 and abs(f32("plate", 25256) - .30) < 1e-5,
        "cc_and_bend": f32("syn", 500) > .9 and f32("syn", 516) > .9,
        "no_late_blocks": u32("audio_xruns") == 0 and late_blocks == 0,
        "no_starved_halves": bench.get("starvedHalves") == 0,
    }

    raw = (run_dir / "test.raw").read_bytes()
    samples = struct.unpack("<%dh" % (len(raw) // 2), raw)
    peak = max(abs(x) for x in samples)
    clipped = sum(abs(x) >= 32767 for x in samples)
    def window_peak(start_ms, end_ms):
        a = int(start_ms * 44.1) * 2
        b = min(len(samples), int(end_ms * 44.1) * 2)
        assert a < b, "empty PCM analysis window"
        return max(abs(x) for x in samples[a:b])
    main_peak = window_peak(1000, duration - 1000)
    final_peak = window_peak(duration - 1000, duration)
    checks["output_headroom"] = peak > 500 and clipped == 0
    checks["active_audio"] = main_peak > 500 and final_peak > 500
    startup_peak = window_peak(700, 1200)
    checks["startup_audio"] = startup_peak > 500  # late/xrun/starved counters above include startup
    ok = all(checks.values())
    cost_target_met = 0 < max_isr_pct < 70
    report = {
        "model": model, "ok": ok, "cost_target_met": cost_target_met, "checks": checks,
        "bench": bench, "sizes": json.loads((app / "build/sizes.json").read_text()),
        "maxISR_us": max_isr, "maxISR_pct": max_isr_pct, "late_blocks": late_blocks,
        "xruns": u32("audio_xruns"),
        "dspPeakTicks": dsp_ticks, "maxDSP_us": max_dsp_us,
        "peak": peak, "main_peak": main_peak, "final_peak": final_peak,
        "startup_peak": startup_peak, "startup_window_ms": [700, 1200],
        "clipped_samples": clipped,
        "margin_dbfs": round(20 * math.log10(peak / 32768), 2) if peak else None,
        "events": events, "bench_ms": duration,
        "bank_fx": list(fx),
        "engine_fx": {"chorus_mix": f32("chorus", 8212), "chorus_target": f32("chorus", 8228),
                      "plate_mix": f32("plate", 25252), "plate_target": f32("plate", 25256)},
        "rt_src": rt_src, "rt_depth": rt_depth,
        "env_vel": env_vel, "env_key": env_key, "amp_vel": amp_vel,
        "response_targets": response_targets, "key_targets": key_targets, "amp_target": amp_target,
        "voice_env": voice_env, "voice_env2": voice_env2, "voice_amp": voice_amp,
        "voice_velocities": voice_vels,
        "lfo_src": lfo_src, "lfo_depth": lfo_depth, "lfo_mix": lfo_mix,
        "lfo_rates": lfo_rates, "lfo_phases": lfo_phases,
    }
    report_path = scenario / "report.json"
    report_path.write_text(json.dumps(report, indent=2) + "\n")
    print(f"[{model}]", json.dumps({k: report[k] for k in
          ("ok", "cost_target_met", "maxISR_us", "maxISR_pct", "late_blocks",
           "maxDSP_us", "peak", "main_peak", "final_peak", "clipped_samples", "margin_dbfs")}), flush=True)
    print(f"[{model}] checks:", checks, flush=True)
    print(f"[{model}] report: {report_path}", flush=True)
    if late_blocks or u32("audio_xruns"):
        print(f"[{model}] LATE BLOCK PRESENT: localize onset/preset timing and measure each FX separately.", flush=True)
    if not cost_target_met:
        print(f"[{model}] COST TARGET EXCEEDED: measure each FX separately and review RAM placement/CPU2 split; "
              "do not rewrite reference algorithms blindly.", flush=True)
    return report


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", type=Path, help="new or empty directory outside the repository")
    ap.add_argument("--long", action="store_true", help="30 s for both K35 and Ladder, dual core only")
    args = ap.parse_args()
    if args.work:
        work = args.work.resolve()
        assert work != ROOT and ROOT not in work.parents, "--work must be outside the repository"
        if work.exists():
            assert work.is_dir() and not list(work.iterdir()), "--work must be new or empty"
        work.mkdir(parents=True, exist_ok=True)
    else:
        work = Path(tempfile.mkdtemp(prefix="prisme-cascade-stress-",
                                    dir=os.environ.get("PRISME_TEMP_DIR"))).resolve()
    print("cascade strict work:", work, flush=True)
    if args.long:
        events = long_events()
        jobs = [("k35", 1, 30000, events), ("ladder", 2, 30000, events)]
    else:
        jobs = [("ladder", 2, BENCH_MS, EVENTS)]
    reports = {}
    for model, value, duration, events in jobs:
        reports[model] = run_scenario(model, value, duration, events, work, args.long)
    if args.long:
        summary = {
            "ok": all(r["ok"] for r in reports.values()),
            "cost_target_met": all(r["cost_target_met"] for r in reports.values()),
            "scenarios": reports,
        }
        (work / "report.json").write_text(json.dumps(summary, indent=2) + "\n")
        print("LONG SUMMARY:", json.dumps({"ok": summary["ok"],
              "cost_target_met": summary["cost_target_met"],
              "models": {m: {"maxISR_pct": r["maxISR_pct"], "late": r["late_blocks"],
                             "xruns": r["xruns"], "starved": r["bench"].get("starvedHalves")}
                         for m, r in reports.items()}}), flush=True)
        print("summary report:", work / "report.json", flush=True)
        return 0 if summary["ok"] and summary["cost_target_met"] else 2
    report = reports["ladder"]
    return 0 if report["ok"] and report["cost_target_met"] else 2


if __name__ == "__main__":
    sys.exit(main())
