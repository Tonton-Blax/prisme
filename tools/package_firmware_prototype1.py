#!/usr/bin/env python3
"""make chip, identify a normal dual-core Prototype 1 firmware, and test it.

No PRISME_BENCH_* flags are used. Files are only copied under
prisme/build/prototype-1/; nothing is installed or flashed.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "prisme/build/prototype-1"
LIVE = ROOT / ".upstream/fm1-emu/target/release/fm1-live"
NM = ROOT / ".upstream/llvm/bin/llvm-nm"
EVENTS = ["1000:e6:+2", "1100:m903c64904054904370904748",
          "1500:mB0017F", "1600:mE07F7F"]


def run(cmd, cwd, env=None, timeout=300):
    print("+", " ".join(map(str, cmd)), flush=True)
    r = subprocess.run([str(x) for x in cmd], cwd=cwd, env=env, text=True,
                       capture_output=True, timeout=timeout)
    if r.returncode:
        raise SystemExit(f"command failed ({r.returncode})\nstdout:\n{r.stdout[-4000:]}\nstderr:\n{r.stderr[-4000:]}")
    if r.stdout.strip():
        print(r.stdout.strip()[-2500:], flush=True)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    public = [ROOT / "PRISME.html", ROOT / "PRISME-sources.zip"]
    before = {str(p): sha(p) for p in public}
    env = dict(os.environ, FM1B_OPEN_TC=str(ROOT / ".upstream/llvm/bin"))
    for key in ("FM1B_OPEN_CFLAGS", "FM1B_CPU2", "PRISME_BENCH_FILTER", "PRISME_BENCH_CASCADE"):
        env.pop(key, None)
    run(["make", "chip"], ROOT, env)
    OUT.mkdir(parents=True, exist_ok=True)
    copies = {
        "prisme.fwsc": "PRISME-03-Prototype-1.fwsc",
        "prisme.elf": "PRISME-03-Prototype-1.elf",
        "prisme.bin": "PRISME-03-Prototype-1.bin",
        "sizes.json": "sizes.json",
        "firmware.json": "firmware.json",
    }
    for src, dst in copies.items():
        shutil.copy2(ROOT / "prisme/build" / src, OUT / dst)
    (OUT / "PROTOTYPE-1.txt").write_text(
        "PRISME 03 Prototype 1 — normal firmware\n"
        "Built by: make chip (fm1.toml cpu2 = true)\n"
        "Instrumentation: no PRISME_BENCH_FILTER or PRISME_BENCH_CASCADE flags\n"
        "Installation: NONE. No hardware access and no flash write performed.\n"
        "Source: current working tree.\n")
    sums = []
    for name in sorted(copies.values()):
        sums.append(f"{sha(OUT / name)}  {name}")
    (OUT / "SHA256SUMS.txt").write_text("\n".join(sums) + "\n")
    fwsc = OUT / "PRISME-03-Prototype-1.fwsc"
    elf = OUT / "PRISME-03-Prototype-1.elf"
    syms = {}
    for line in subprocess.check_output([str(NM), str(elf)], text=True).splitlines():
        parts = line.split()
        if len(parts) == 3:
            syms[parts[-1]] = int(parts[0], 16) - 0x1C00000
    assert "work" in syms, "normal dual-core worker missing"
    assert "bench_cascade" not in syms and "bench_fsrc" not in syms, "bench hook present in normal firmware"

    run_dir = OUT / "normal-test"
    run_dir.mkdir(exist_ok=True)
    test_env = dict(os.environ, FM1_STRICT="1", FM1_BENCH_KEYS=",".join(EVENTS),
                    FM1_DUMPRAM="ram.bin", FM1_BENCH_WAV="test.raw", FM1_BENCH_JSON="bench.json")
    print("normal firmware short strict test: 2000 ms, timeout 60 s", flush=True)
    run([str(LIVE), "--fwsc", str(fwsc), "--bench", "2000"], run_dir, test_env, timeout=60)
    ram = (run_dir / "ram.bin").read_bytes()
    bench = json.loads((run_dir / "bench.json").read_text())
    u32 = lambda sym, off=0: struct.unpack_from("<I", ram, syms[sym] + off)[0]
    i32 = lambda sym, off=0: struct.unpack_from("<i", ram, syms[sym] + off)[0]
    f32 = lambda sym, off=0: struct.unpack_from("<f", ram, syms[sym] + off)[0]
    raw = (run_dir / "test.raw").read_bytes()
    samples = struct.unpack("<%dh" % (len(raw) // 2), raw)
    peak = max(abs(x) for x in samples)
    rt_src = struct.unpack_from("<12i", ram, syms["syn"] + 3264)
    checks = {
        "dual_worker": "work" in syms,
        "four_voices": u32("voice_count") == 4,
        "preset_slot": i32("pr_ui", 64) == 2,
        "normal_k35": ram[syms["syn"] + 649] == 0,
        "no_forced_routes": all(x == 0 for x in rt_src),
        "no_forced_chorus": f32("chorus", 8228) == 0,
        "no_forced_plate": f32("plate", 25256) == 0,
        "cc_and_bend": f32("syn", 500) > .9 and f32("syn", 516) > .9,
        "no_late": u32("fm1b_dbg", 20) == 0 and u32("audio_xruns") == 0,
        "no_starved": bench.get("starvedHalves") == 0,
        "audible": peak > 500,
    }
    ok = all(checks.values())
    report = {"ok": ok, "checks": checks, "bench": bench, "peak": peak,
              "sizes": json.loads((OUT / "sizes.json").read_text()),
              "maxISR_us": u32("fm1b_dbg", 8), "late": u32("fm1b_dbg", 20),
              "xruns": u32("audio_xruns"), "events": EVENTS}
    (OUT / "normal-test-report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2), flush=True)
    assert before == {str(p): sha(p) for p in public}, "public artifacts changed"
    assert ok, "normal firmware test failed"
    print("NORMAL PROTOTYPE 1 FIRMWARE PASS — no bench hooks, no installation")
    print("firmware directory:", OUT)


if __name__ == "__main__":
    main()
