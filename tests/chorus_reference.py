#!/usr/bin/env python3
"""Targeted lot 13.1 comparison against the read-only DeepSeek 13A reference.

Usage:
  .venv/bin/python tests/chorus_reference.py --reference /path/to/fx-study

Builds only in a new external temporary directory. The reference harness calls
Chorus A only. It reproduces the normalized MIST dry excerpt, compares the repo
A output byte-for-byte with the original A output, then checks both against the
original 44.1 kHz stereo PCM16 WAVs. No repository or reference file is written.
"""
import argparse
import math
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import wave

ROOT = Path(__file__).resolve().parents[1]
PARAMS = "0.30f, 0.55f, 0.85f, 0.35f"

REFERENCE_C = r'''
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "study/prisme_dry.h"
#include "fx/fx_chorus.h"
#define FS 44100
#define MAX_DRY (10 * FS)
static float dryL[MAX_DRY], dryR[MAX_DRY], wetL[MAX_DRY], wetR[MAX_DRY];
static double peak_lr(int n)
{
    double p = 0;
    for (int i = 0; i < n; i++) {
        double a = fabs((double)dryL[i]), b = fabs((double)dryR[i]);
        if (a > p) p = a;
        if (b > p) p = b;
    }
    return p;
}
static void write_raw(const char *path, const float *l, const float *r, int n)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    for (int i = 0; i < n; i++) {
        if (fwrite(&l[i], sizeof(float), 1, f) != 1 ||
            fwrite(&r[i], sizeof(float), 1, f) != 1) exit(1);
    }
    if (fclose(f)) exit(1);
}
int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    const int midi[3] = {55, 62, 67};
    const int vel[3] = {95, 85, 90};
    int n = prisme_dry_render(2, midi, vel, 3, 2.2, 2.3, dryL, dryR, MAX_DRY);
    if (n < 0) return 1;
    double gain = 0.35 / peak_lr(n);
    for (int i = 0; i < n; i++) {
        dryL[i] = (float)(dryL[i] * gain);
        dryR[i] = (float)(dryR[i] * gain);
        wetL[i] = dryL[i];
        wetR[i] = dryR[i];
    }
    char path[512];
    snprintf(path, sizeof path, "%s/reference-dry.raw", argv[1]);
    write_raw(path, dryL, dryR, n);
    FxChorusDouble s;
    fx_chorus_double_init(&s, PARAMS);
    for (int off = 0; off < n; off += 128)
        fx_chorus_double_process(&s, wetL + off, wetR + off, 128);
    snprintf(path, sizeof path, "%s/reference-wet.raw", argv[1]);
    write_raw(path, wetL, wetR, n);
    printf("reference MIST frames=%d gain=%.9f\n", n, gain);
    return 0;
}
'''.replace("PARAMS", PARAMS)

REPO_C = r'''
#include <stdio.h>
#include <stdlib.h>
#include "fx_chorus.h"
#define MAX_DRY (10 * 44100)
static float dryL[MAX_DRY], dryR[MAX_DRY], wetL[MAX_DRY], wetR[MAX_DRY];
static void write_raw(const char *path, int n)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    for (int i = 0; i < n; i++) {
        if (fwrite(&wetL[i], sizeof(float), 1, f) != 1 ||
            fwrite(&wetR[i], sizeof(float), 1, f) != 1) exit(1);
    }
    if (fclose(f)) exit(1);
}
int main(int argc, char **argv)
{
    if (argc != 3) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    if (fseek(f, 0, SEEK_END)) return 1;
    long bytes = ftell(f);
    if (bytes < 0 || bytes % (2 * (long)sizeof(float))) return 1;
    int n = (int)(bytes / (2 * (long)sizeof(float)));
    if (n > MAX_DRY || fseek(f, 0, SEEK_SET)) return 1;
    for (int i = 0; i < n; i++) {
        if (fread(&dryL[i], sizeof(float), 1, f) != 1 ||
            fread(&dryR[i], sizeof(float), 1, f) != 1) return 1;
        wetL[i] = dryL[i];
        wetR[i] = dryR[i];
    }
    if (fclose(f)) return 1;
    FxChorusDouble s;
    fx_chorus_double_init(&s, PARAMS);
    for (int off = 0; off < n; off += 128)
        fx_chorus_double_process(&s, wetL + off, wetR + off, 128);
    write_raw(argv[2], n);
    return 0;
}
'''.replace("PARAMS", PARAMS)


def run(cmd, cwd):
    r = subprocess.run([str(x) for x in cmd], cwd=cwd, text=True, capture_output=True)
    if r.returncode:
        raise SystemExit("command failed: %s\nstdout:\n%s\nstderr:\n%s" %
                         (" ".join(map(str, cmd)), r.stdout[-3000:], r.stderr[-3000:]))
    if r.stdout.strip():
        print(r.stdout.strip())


def floats(raw):
    assert len(raw) % 8 == 0
    return struct.unpack("<%df" % (len(raw) // 4), raw)


def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def pcm16(values):
    out = bytearray()
    for x in values:
        x = min(1.0, max(-1.0, x))
        # The reference C rounds both float operations before converting to long.
        y = f32(x * 32767.0)
        y = f32(y + (0.5 if x >= 0 else -0.5))
        v = min(32767, max(-32768, int(y)))
        out += struct.pack("<h", v)
    return bytes(out)


def wav_bytes(path, frames):
    with wave.open(str(path), "rb") as w:
        assert w.getframerate() == 44100 and w.getnchannels() == 2 and w.getsampwidth() == 2
        assert w.getnframes() == frames
        return w.readframes(frames)


def metrics(values):
    n = len(values) // 2
    peak = 0.0
    energy = el = er = ec = em = es = 0.0
    for i in range(n):
        l, r = values[2 * i:2 * i + 2]
        peak = max(peak, abs(l), abs(r))
        m, s = 0.5 * (l + r), 0.5 * (l - r)
        energy += l * l + r * r
        el += l * l; er += r * r; ec += l * r; em += m * m; es += s * s
    return {
        "peak": peak,
        "rms_db": 20 * math.log10(math.sqrt(energy / (2 * n))),
        "corr": ec / math.sqrt(el * er),
        "width_db": 10 * math.log10(es / em),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reference", required=True, type=Path)
    args = ap.parse_args()
    ref = args.reference.resolve()
    assert (ref / "fx/fx_chorus.c").is_file() and (ref / "study/prisme_dry.c").is_file()
    temp_root = os.environ.get("PRISME_TEMP_DIR")
    work = Path(tempfile.mkdtemp(prefix="prisme-chorus-a-", dir=temp_root)).resolve()
    (work / "reference.c").write_text(REFERENCE_C)
    (work / "repo.c").write_text(REPO_C)
    flags = ["-std=c99", "-O2", "-ffp-contract=off", "-Wall", "-Wextra", "-Werror"]
    run(["cc", *flags, "-DPLAT_HOST", "-I" + str(ref), "-I" + str(ref / "fx"),
         "-I" + str(ref / "study"), "-I" + str(ref / "ref/prisme"),
         "-I" + str(ROOT / ".upstream/fm1-base/include"),
         work / "reference.c", ref / "study/prisme_dry.c", ref / "fx/fx_chorus.c",
         "-lm", "-o", work / "reference"], work)
    run(["cc", *flags, "-I" + str(ROOT / "prisme"), work / "repo.c",
         "-lm", "-o", work / "repo"], work)
    run([work / "reference", work], work)
    dry_raw = (work / "reference-dry.raw").read_bytes()
    reference_wet = (work / "reference-wet.raw").read_bytes()
    run([work / "repo", work / "reference-dry.raw", work / "repo-wet.raw"], work)
    repo_wet = (work / "repo-wet.raw").read_bytes()
    assert repo_wet == reference_wet, "repo Chorus A differs from original DeepSeek A float output"
    frames = len(dry_raw) // 8
    assert frames == 198528
    dry_values = floats(dry_raw)
    wet_values = floats(repo_wet)
    assert pcm16(dry_values) == wav_bytes(ref / "out/wav/01_chorus_dry_MIST.wav", frames), \
        "normalized dry does not reproduce the reference WAV"
    assert pcm16(wet_values) == wav_bytes(ref / "out/wav/02_chorus_A_double_MIST.wav", frames), \
        "repo Chorus A does not reproduce the reference A WAV"
    m = metrics(wet_values)
    assert abs(m["peak"] - 0.2903) < 0.001
    assert abs(m["rms_db"] + 27.36) < 0.05
    assert abs(m["corr"] - 0.550) < 0.01
    assert abs(m["width_db"] + 5.26) < 0.05
    print("Chorus A reference PASS: float output byte-identical; dry and wet PCM16 WAVs identical")
    print("MIST frames=%d peak=%.4f rms=%.2f dBFS corr=%.3f width=%.2f dB" %
          (frames, m["peak"], m["rms_db"], m["corr"], m["width_db"]))
    print("external comparison files:", work)


if __name__ == "__main__":
    main()
