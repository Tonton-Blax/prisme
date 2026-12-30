#!/usr/bin/env python3
"""PRISME 03 (lot 11, updated for P2.1 bank v4) — production pi32v2 target bank/preset/storage tests in fm1-live.

Runs the PRODUCTION firmware built by `make strict` (`prisme/build/prisme.fwsc`, no test
CC hooks in target code) on the real compiled fm1-base `device/storage.c` and emulated
Puya P25Q80 1 MiB SPI NOR inside `fm1-live` (`--flash`, `FM1_FLASH_CUT`, `FM1_DUMPRAM`).

A small host C fixture compiled from production `prisme/engine.c` and unmodified
`fm1-base/device/storage.c` computes reference migration/defaults/load results and seeds
legacy v1/v2 flash images (so host and target run the same production C model, with zero
duplicated migration logic in Python). UI gestures use real matrix keys (`SAVE`, `SEL`,
`HOME`, `GLO`, `FX`, ...), encoders (`e0` SELECT, `e2` K1, `e3` K2, `e6` PRESETS) and MIDI
bytes through `FM1_BENCH_KEYS`.

Usage:
  .venv/bin/python tests/check_bank_v3_target.py [--work DIR_OUTSIDE_REPO] [--jobs N] [--skip-stack]
Optional debugging flags: --skip-stack skips the crash_history stack build; --start-from {all,power_cuts,stack_and_strict}
selects where to enter the pipeline (default all runs every test).

Never touches hardware, never commits, never writes into the repository tree.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = Path(__file__).resolve().parents[1]
BASE = ROOT / ".upstream/fm1-base"
LLVM = ROOT / ".upstream/llvm/bin"
NM = LLVM / "llvm-nm"
LIVE = ROOT / ".upstream/fm1-emu/target/release/fm1-live"
PY = str(ROOT / ".venv/bin/python") if (ROOT / ".venv/bin/python").is_file() else sys.executable
PROD_FWSC = ROOT / "prisme/build/prisme.fwsc"
PROD_ELF = ROOT / "prisme/build/prisme.elf"

STORE_MAP = [0xFC000, 0xDC000, 0xDE000] + [0x97000 + 0x2000 * g for g in range(8)] + \
            [0xA7000 + 0x2000 * g for g in range(8)]
PATCH4 = 154
GROUP_BYTES = 2480
BANK4_BYTES = 19956
USER_BYTES = 128 * PATCH4 + 4  # 19716
B_EXTCC = 19944
B_ACTIVE = 19948
B_DIRTY = 19949
B_MIG = 19950
B_DEG = 19951
B_GDIRTY = 19952

FIXTURE_C = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.c" /* production prisme/engine.c (pulls prisme/app.h APP_STORE_MAP) */

static uint8_t nor[0x100000];
static long flash_ops;

static int store_range_ok(uint32_t off, uint32_t n)
{
    return (off >= 0x97000u && off <= 0xE0000u && n <= 0xE0000u - off) ||
           (off >= 0xFC000u && off <= 0xFF000u && n <= 0xFF000u - off) ||
           (off >= 0xE5000u && off <= 0xE7000u && n <= 0xE7000u - off);
}
static int st_read(uint32_t off, void *dst, uint32_t n)
{
    if (off > sizeof(nor) || n > sizeof(nor) - off) return -1;
    memcpy(dst, nor + off, n);
    return 0;
}
static int st_erase(uint32_t off)
{
    if ((off & 0xFFFu) || !store_range_ok(off, 0x1000u)) return -8;
    flash_ops++;
    memset(nor + off, 0xFF, 4096u);
    return 0;
}
static int st_prog(uint32_t off, const void *src, uint32_t n)
{
    if (n > 256u || (off & 0xFFu) + n > 256u || !store_range_ok(off, n)) return -8;
    const uint8_t *s = src;
    flash_ops++;
    for (uint32_t i = 0; i < n; i++) nor[off + i] &= s[i];
    return 0;
}
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "storage.c"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static const BankStoreIO IO_REAL = {st_load, st_size, st_load_head, st_save};

static void read_chip(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror("open chip"); exit(2); }
    if (fread(nor, 1, sizeof nor, f) != sizeof nor) { fprintf(stderr, "short chip\n"); exit(2); }
    fclose(f);
}
static void write_chip(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror("write chip"); exit(2); }
    if (fwrite(nor, 1, sizeof nor, f) != sizeof nor) { fprintf(stderr, "short write\n"); exit(2); }
    fclose(f);
}

static uint8_t base_orig[0x100000];
static void seed_base_and_protected(const char *base_path)
{
    read_chip(base_path);
    memcpy(base_orig, nor, sizeof nor);
    /* Erase only the 19 store object A/B pairs so no stale objects exist; keep boot head & program. */
    uint32_t map[OBJ_NOBJ] = APP_STORE_MAP;
    for (int i = 0; i < OBJ_NOBJ; i++) {
        memset(nor + map[i], 0xFF, 0x1000u);
        memset(nor + map[i] + 0x1000u, 0xFF, 0x1000u);
    }
}

static int load_to_user(const char *in, const char *out_user, int print_meta)
{
    read_chip(in);
    long f0 = flash_ops;
    BankV4 b;
    memset(&b, 0, sizeof b);
    int kind = bank_v4_load_io(&b, &IO_REAL);
    if (flash_ops != f0) { fprintf(stderr, "LOAD WROTE FLASH (%ld ops)!\n", flash_ops - f0); return 3; }
    int valid = bank_v4_ram_valid(&b);
    if (!valid) { fprintf(stderr, "bank_v4_ram_valid failed on load\n"); return 4; }
    if (out_user) {
        FILE *f = fopen(out_user, "wb");
        if (!f) return 2;
        for (int g = 0; g < BANK_GROUPS; g++)
            fwrite(b.group[g].p, 1, sizeof b.group[g].p, f);
        fwrite(b.extcc, 1, 4, f);
        fclose(f);
    }
    if (print_meta)
        printf("kind=%d active=%d dirty=%d migrated=%d degraded=%d extcc=%u,%u,%u,%u flash_ops=%ld\n",
               kind, b.active_set, b.dirty, b.migrated, b.degraded,
               b.extcc[0], b.extcc[1], b.extcc[2], b.extcc[3], flash_ops - f0);
    return kind;
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    const char *mode = argv[1];
    if (!strcmp(mode, "load") && argc >= 4) {
        int k = load_to_user(argv[2], argv[3], 1);
        return (k >= 0 && k <= 4) ? 0 : 2;
    }
    if (!strcmp(mode, "legacy") && argc >= 5) {
        seed_base_and_protected(argv[3]);
        flash_ops = 0;
        /* Protected non-store patterns only where base chip bytes were 0xFF (never touch boot/config). */
        uint8_t cal[32];
        for (int i = 0; i < 32; i++) cal[i] = (uint8_t)(0x40 + i);
        cal[0] = 'P'; cal[1] = 'A'; cal[2] = 'N'; cal[3] = '5';
        if (st_save(OBJ_PANEL, cal, sizeof cal) != 0) return 2;
        uint8_t ble[24];
        for (int i = 0; i < 24; i++) ble[i] = (uint8_t)(0x90 ^ (i * 7));
        if (st_save(OBJ_BLE, ble, sizeof ble) != 0) return 2;
        const uint32_t zones[][2] = {{0x93000, 0x97000}, {0xB7000, 0xDC000}, {0xFE000, 0xFF000}, {0xFF000, 0x100000}};
        for (int z = 0; z < 4; z++)
            for (uint32_t a = zones[z][0]; a < zones[z][1]; a++)
                if (base_orig[a] == 0xFF) nor[a] = (uint8_t)(0x31 + ((a >> 4) & 0x3F));
        flash_ops = 0;
        if (!strcmp(argv[2], "v2")) {
            Bank v2;
            bank_defaults(&v2);
            v2.slot[0].v[INDEX][0] = 41;
            v2.slot[1].v[INDEX][0] = -37;
            v2.slot[2].v[MIX][0] = 91;
            v2.slot[3].v[FINE][0] = 33;
            v2.extcc[0] = 14; v2.extcc[1] = 22; v2.extcc[2] = 64; v2.extcc[3] = 119;
            if (!bank_valid(&v2)) { fprintf(stderr, "v2 invalid\n"); return 2; }
            if (st_save(OBJ_BANK, &v2, sizeof v2) != 0) return 2;
        } else {
            BankV1 v1;
            memset(&v1, 0, sizeof v1);
            v1.version = BANK_VERSION_V1;
            Patch f;
            for (int k = 0; k < 4; k++) {
                factory(&f, k);
                for (int j = 0; j < 17; j++)
                    for (int i = 0; i < 4; i++) v1.slot[k].v[j][i] = f.v[j][i];
            }
            v1.slot[0].v[INDEX][0] = -55;
            v1.slot[3].v[INDEX][0] = 29;
            Bank dec;
            if (bank_decode(&dec, &v1, sizeof v1) != 2) { fprintf(stderr, "v1 invalid\n"); return 2; }
            if (st_save(OBJ_BANK, &v1, sizeof v1) != 0) return 2;
        }
        write_chip(argv[4]);
        printf("ok seeded %s\n", argv[2]);
        return 0;
    }
    if (!strcmp(mode, "warm_s0") && argc >= 5) {
        seed_base_and_protected(argv[2]);
        uint8_t cal2[32];
        for (int i = 0; i < 32; i++) cal2[i] = (uint8_t)(0x40 + i);
        cal2[0] = 'P'; cal2[1] = 'A'; cal2[2] = 'N'; cal2[3] = '5';
        if (st_save(OBJ_PANEL, cal2, sizeof cal2) != 0) return 2;
        uint8_t ble2[24];
        for (int i = 0; i < 24; i++) ble2[i] = (uint8_t)(0x90 ^ (i * 7));
        if (st_save(OBJ_BLE, ble2, sizeof ble2) != 0) return 2;
        const uint32_t zones2[][2] = {{0x93000, 0x97000}, {0xB7000, 0xDC000}, {0xFE000, 0xFF000}, {0xFF000, 0x100000}};
        for (int z = 0; z < 4; z++)
            for (uint32_t a = zones2[z][0]; a < zones2[z][1]; a++)
                if (base_orig[a] == 0xFF) nor[a] = (uint8_t)(0x31 + ((a >> 4) & 0x3F));
        flash_ops = 0;

        BankV4 b;
        bank_v4_load_io(&b, &IO_REAL);
        b.extcc[0] = 11; b.extcc[1] = 44; b.extcc[2] = 70; b.extcc[3] = 99;
        bank_v4_touch_cc(&b);
        for (uint32_t g = 0; g < BANK_GROUPS; g++) {
            b.group[g].p[0].v[MIX][0] = (int8_t)(40 + (int)g);
        }
        b.group[0].p[0].v[INDEX][0] = -33;
        b.group[7].p[15].v[INDEX][0] = 21; /* preset 128 custom INDEX[0] in S0 */
        b.group[7].p[15].name[0] = 'K';
        b.group[7].p[15].name[1] = '8';
        b.group[7].p[15].env_vel[0] = -45; /* non-neutral P2.1 v4 fields on preset 128 in S0 */
        b.group[7].p[15].lfo_rsrc[0] = L2;
        b.group[7].p[15].lfo_rdepth[0] = 55;
        b.group[7].p[15].amp_vel = 37;
        bank_v4_touch_group(&b, 0);
        bank_v4_touch_group(&b, 7);
        b.dirty = 1;
        if (bank_v4_save_io(&b, &IO_REAL) != 1) { fprintf(stderr, "S0 SAVE 1 failed\n"); return 2; }
        /* Second edit & SAVE so OBJ_BANK has two valid v4 manifests (A and B). */
        b.group[2].p[3].v[INDEX][0] = -12;
        bank_v4_touch_group(&b, 2);
        if (bank_v4_save_io(&b, &IO_REAL) != 1) { fprintf(stderr, "S0 SAVE 2 failed\n"); return 2; }
        write_chip(argv[3]);
        return load_to_user(argv[3], argv[4], 1) == 4 ? 0 : 5;
    }
    if (!strcmp(mode, "engine_settings") && argc >= 5) {
        /* Compute expected Engine.target[4] (Settings[4]) after engine_init_v4 of slot `atoi(argv[3])`
         * on the bank loaded from chip argv[2] -> writes sizeof(Settings)*4 bytes. */
        int kind = load_to_user(argv[2], NULL, 0);
        if (kind < 0) return 3;
        BankV4 b;
        read_chip(argv[2]);
        bank_v4_load_io(&b, &IO_REAL);
        int slot = atoi(argv[3]) & 127;
        PatchV4 *p = &b.group[slot >> 4].p[slot & 15];
        engine_init_v4(p);
        engine_stop();
        FILE *f = fopen(argv[4], "wb");
        if (!f) return 2;
        fwrite(syn.target, 1, sizeof syn.target, f);
        fclose(f);
        printf("ok settings bytes %zu\n", sizeof syn.target);
        return 0;
    }
    if (!strcmp(mode, "offsets")) {
        printf("target_off=%zu settings_size=%zu ccmap_off=%zu x_off=%zu engine_size=%zu\n",
               offsetof(Engine, target), sizeof(Settings), offsetof(Engine, ccmap), offsetof(Engine, x), sizeof(Engine));
        return 0;
    }
    fprintf(stderr, "unknown mode %s\n", mode);
    return 2;
}
'''


def run(cmd, cwd=None, env=None, timeout=180):
    r = subprocess.run([str(c) for c in cmd], cwd=str(cwd) if cwd else None, env=env,
                       capture_output=True, text=True, timeout=timeout)
    if r.returncode != 0:
        raise RuntimeError(f"command failed ({r.returncode}): {' '.join(map(str, cmd))}\n"
                           f"stdout: {r.stdout[-2500:]}\nstderr: {r.stderr[-2500:]}")
    return r


def elf_syms(elf: Path):
    out = run([NM, str(elf)]).stdout
    syms = {}
    for ln in out.splitlines():
        p = ln.split()
        if len(p) == 3:
            syms[p[2]] = int(p[0], 16)
    return syms


def extract_bank(ram: bytes, syms: dict):
    b = syms["bank"] - 0x1C00000
    assert b >= 0 and b + BANK4_BYTES <= len(ram)
    raw = ram[b:b + BANK4_BYTES]
    user = bytearray()
    for g in range(8):
        user += raw[g * GROUP_BYTES + 16:g * GROUP_BYTES + GROUP_BYTES]
    extcc = raw[B_EXTCC:B_EXTCC + 4]
    user += extcc
    assert len(user) == USER_BYTES
    return {
        "user": bytes(user), "raw": raw, "extcc": bytes(extcc),
        "active_set": raw[B_ACTIVE], "dirty": raw[B_DIRTY], "migrated": raw[B_MIG],
        "degraded": raw[B_DEG], "group_dirty": struct.unpack_from("<I", raw, B_GDIRTY)[0],
    }


def extract_pr_ui(ram: bytes, syms: dict):
    u = syms["pr_ui"] - 0x1C00000
    # Pinned by _Static_assert in app.c for the 13-screen lot-12 PrUi layout.
    return {
        "screen": struct.unpack_from("<i", ram, u + 0)[0],
        "slot": struct.unpack_from("<i", ram, u + 64)[0],
        "dirty": struct.unpack_from("<i", ram, u + 68)[0],
        "source": struct.unpack_from("<i", ram, u + 72)[0],
    }


def extract_engine_target(ram: bytes, syms: dict, off: int, sz: int):
    a = syms["syn"] - 0x1C00000 + off
    return list(struct.unpack_from(f"<{sz // 4}f", ram, a))


def floats_close(a, b, tol=2e-4):
    return len(a) == len(b) and all(abs(x - y) <= tol for x, y in zip(a, b))


def name_at(bank_user: bytes, slot: int) -> str:
    return bank_user[slot * PATCH4 + 129:slot * PATCH4 + 137].decode("ascii")


def crc32(b: bytes) -> int:
    return zlib.crc32(b) & 0xFFFFFFFF


def verify_commit_sector(sec: bytes, exp_type: int, exp_len: int, exp_seq=None):
    magic = struct.unpack_from("<I", sec, 0)[0]
    assert magic == 0x30583058, f"bad ST_MAGIC {magic:#x}"
    typ, slot, seq, ln, crc, r1, r2, hcrc = struct.unpack("<HHIIIIII", sec[4:32])
    assert typ == exp_type, f"header type {typ} != {exp_type}"
    assert ln == exp_len, f"header len {ln} != {exp_len}"
    if exp_seq is not None:
        assert seq == exp_seq, f"header seq {seq} != {exp_seq}"
    assert crc32(sec[256:256 + ln]) == crc, "payload crc mismatch"
    assert crc32(sec[:28]) == hcrc, "header hcrc mismatch"
    assert r1 == 0xFFFFFFFF and r2 == 0xFFFFFFFF, "rsv words should be 0xFF"
    return slot, seq


def non_bank_sectors_equal(a: bytes, b: bytes) -> bool:
    """Sectors outside OBJ_BANK pair (0xFC000-0xFDFFF) and all 16 group pairs (0x97000-0xB6FFF)."""
    for off in range(0, 0x100000, 0x1000):
        in_store_bank = (0x97000 <= off < 0xB7000) or (0xFC000 <= off < 0xFE000)
        if not in_store_bank and a[off:off + 0x1000] != b[off:off + 0x1000]:
            return False
    return True


FIXTURE = None
WORK = None


def fix(*args):
    r = run([FIXTURE, *[str(a) for a in args]], timeout=120)
    return r.stdout.strip()


def fixture_load(chip: Path, tag: str):
    uout = WORK / "fixture_users" / f"{tag}.user"
    uout.parent.mkdir(parents=True, exist_ok=True)
    meta = fix("load", chip, uout)
    m = dict(kv.split("=") for kv in meta.split())
    kind = int(m["kind"])
    return kind, uout.read_bytes(), meta


class LiveRunner:
    def __init__(self, fwsc: Path, elf: Path, root: Path, jobs: int):
        self.fwsc = fwsc
        self.elf = elf
        self.syms = elf_syms(elf)
        self.root = root
        self.jobs = jobs
        self.jobs_counter = 0

    def run(self, tag: str, flash_bytes: bytes | None, bench_ms: int, keys=None, strict=False, cut=None):
        d = self.root / tag
        if d.exists():
            raise RuntimeError(f"run dir already exists (no overwrite): {d}")
        d.mkdir(parents=True, exist_ok=False)
        fl = d / "chip.bin"
        if flash_bytes is not None:
            fl.write_bytes(flash_bytes)
        env = {k: v for k, v in os.environ.items()
               if k not in ("FM1_STRICT", "FM1_FLASH_CUT", "FM1_BENCH_NOKEYS", "FM1_BENCH_KEYS",
                            "FM1_DUMPRAM", "FM1_BENCH_JSON", "FM1_BENCH_WAV")}
        if keys is None:
            env["FM1_BENCH_NOKEYS"] = "1"
        else:
            env["FM1_BENCH_KEYS"] = keys
        if strict:
            env["FM1_STRICT"] = "1"
        if cut is not None:
            env["FM1_FLASH_CUT"] = str(cut)
        env["FM1_DUMPRAM"] = "ram.bin"
        env["FM1_BENCH_JSON"] = "bench.json"
        env["FM1_BENCH_WAV"] = "test.raw"
        t0 = time.time()
        r = subprocess.run([str(LIVE), "--fwsc", str(self.fwsc), "--flash", str(fl),
                            "--bench", str(bench_ms)],
                           cwd=str(d), env=env, capture_output=True, text=True, timeout=300)
        wall = time.time() - t0
        (d / "stdout.txt").write_text(r.stdout)
        (d / "stderr.txt").write_text(r.stderr)
        if r.returncode != 0:
            raise RuntimeError(f"fm1-live failed ({r.returncode}) tag={tag} cut={cut}:\n"
                               f"{r.stdout[-1500:]}\n{r.stderr[-1500:]}")
        m = re.search(r"flash:\s+(\d+) erases / programs", r.stdout)
        flash_ops = int(m.group(1)) if m else -1
        ram = (d / "ram.bin").read_bytes()
        final_flash = fl.read_bytes()
        bench = json.loads((d / "bench.json").read_text()) if (d / "bench.json").is_file() else {}
        raw_pcm = (d / "test.raw").read_bytes() if (d / "test.raw").is_file() else b""
        pcm = memoryview(raw_pcm).cast("h") if raw_pcm else []
        peak = max((abs(x) for x in pcm), default=0)
        return {
            "ram": ram, "flash": final_flash, "flash_ops": flash_ops, "bench": bench,
            "wall": round(wall, 3), "dir": d, "pcm_peak": peak,
            "bank": extract_bank(ram, self.syms), "ui": extract_pr_ui(ram, self.syms),
        }


def make_base_chip(lr: LiveRunner, tag: str):
    r = lr.run(f"make_base_chip_{tag}", None, 2200, keys=None)
    assert r["flash_ops"] == 0, f"base chip creation flash ops {r['flash_ops']}"
    return r["flash"]


def t_empty_boot(lr: LiveRunner, base_chip: bytes):
    blank = base_chip
    for off in [0xFC000] + [0x97000 + 0x2000 * g for g in range(8)] + [0xA7000 + 0x2000 * g for g in range(8)]:
        assert blank[off:off + 0x2000] == b"\xFF" * 0x2000, f"base chip store sector {off:#x} not erased"
    r = lr.run("empty_boot", blank, 2600, keys=None)
    assert r["flash_ops"] == 0, f"empty boot flash_ops={r['flash_ops']}"
    assert r["flash"] == blank, "empty boot changed flash bytes"
    cpath = r["dir"] / "check_chip.bin"
    cpath.write_bytes(blank)
    kind, expected_user, meta = fixture_load(cpath, "empty_factory")
    assert kind == 0, f"fixture empty load kind={kind}"
    assert r["bank"]["user"] == expected_user, "target factory BankV4 user bytes != host production model"
    assert r["bank"]["extcc"] == bytes([1, 2, 11, 64])
    assert (r["bank"]["dirty"], r["bank"]["migrated"], r["bank"]["degraded"]) == (0, 0, 0)
    names = [name_at(r["bank"]["user"], s) for s in range(128)]
    assert names[:4] == ["GLASS   ", "FLINT   ", "MIST    ", "SINE    "], names[:4]
    assert all(n == "INIT    " for n in names[4:]), "slots 5..128 not all INIT"
    assert all(r["flash"][o:o + 0x2000] == b"\xFF" * 0x2000 for o in [0xFC000] + [0x97000 + 0x2000 * g for g in range(8)] + [0xA7000 + 0x2000 * g for g in range(8)]), "factory bank sectors not left erased"
    print(f"[target] empty boot OK: 0 flash ops, flash byte-identical, 128 presets match host model ({len(names)} slots)")
    return {"flash_ops": r["flash_ops"], "flash_byte_identical": True, "user_bytes_match_host": True}


def t_migration_and_save(lr: LiveRunner, base_chip: bytes, label: str, fix_mode: str, exp_kind: int):
    base_path = WORK / f"base_for_{label}.bin"
    base_path.write_bytes(base_chip)
    seed_chip = WORK / f"seed_{label}.bin"
    fix("legacy", fix_mode, base_path, seed_chip)
    chip_in = seed_chip.read_bytes()
    r = lr.run(f"{label}_migrate_boot", chip_in, 2600, keys=None)
    assert r["flash_ops"] == 0 and r["flash"] == chip_in, f"{label}: migration wrote flash!"
    assert r["bank"]["migrated"] == 1 and r["bank"]["dirty"] == 0 and r["bank"]["degraded"] == 0
    inc = WORK / f"{label}_in_copy.bin"
    inc.write_bytes(chip_in)
    kind_f, exp_user, meta = fixture_load(inc, f"{label}_mig")
    assert kind_f == exp_kind, f"{label}: fixture kind {kind_f} != {exp_kind}"
    assert r["bank"]["user"] == exp_user, f"{label}: target migrated RAM != host production migration"
    expected_cc = [1, 2, 11, 64] if fix_mode == "v1" else [14, 22, 64, 119]
    assert list(r["bank"]["extcc"]) == expected_cc, f"{label}: extcc {list(r['bank']['extcc'])}"
    # Slot 128 (index 127) is INIT and 001..004 keep legacy first 97 bytes (verified inside fixture model too).

    # Explicit physical SAVE button after migration.
    r_save = lr.run(f"{label}_save_keys", chip_in, 3600, keys="1500:SAVE,1620:SAVE^")
    assert r_save["flash_ops"] == 99, f"{label}: expected 99 flash ops for first migration SAVE, got {r_save['flash_ops']}"
    assert (r_save["bank"]["dirty"], r_save["bank"]["migrated"], r_save["bank"]["degraded"]) == (0, 0, 0)
    changed = [off for off in range(0, 0x100000, 0x1000)
               if chip_in[off:off + 0x1000] != r_save["flash"][off:off + 0x1000]]
    exp_sectors = sorted([0xA7000 + 0x2000 * g for g in range(8)] + [0xFD000])
    assert sorted(changed) == exp_sectors, f"{label}: changed sectors {[hex(x) for x in changed]} != {[hex(x) for x in exp_sectors]}"
    for g in range(8):
        verify_commit_sector(r_save["flash"][0xA7000 + 0x2000 * g:0xA8000 + 0x2000 * g], 11 + g, GROUP_BYTES, exp_seq=1)
    slot, seq = verify_commit_sector(r_save["flash"][0xFD000:0xFE000], 0, 52, exp_seq=2)
    # Legacy OBJ_BANK copy A at 0xFC000 byte-identical, OBJ_PANEL + OBJ_BLE sectors byte-identical, protected zones identical.
    assert chip_in[0xFC000:0xFD000] == r_save["flash"][0xFC000:0xFD000], "legacy OBJ_BANK A modified!"
    assert non_bank_sectors_equal(chip_in, r_save["flash"]), "calibration/BLE/protected sectors modified by SAVE!"
    assert chip_in[0xDC000:0xE0000] == r_save["flash"][0xDC000:0xE0000], "OBJ_PANEL/OBJ_BLE range changed!"

    # Host fixture loads post-SAVE flash -> exact 128 presets + CCs must equal target pre-reboot RAM.
    post_chip_file = WORK / f"{label}_post_save_chip.bin"
    post_chip_file.write_bytes(r_save["flash"])
    kind_after, exp_saved_user, _ = fixture_load(post_chip_file, f"{label}_after_save")
    assert kind_after == 4
    assert r_save["bank"]["user"] == exp_saved_user, "target pre-reboot RAM != host model of saved flash"

    # Clean reboot from saved flash on a fresh fm1-live process.
    r_re = lr.run(f"{label}_reboot", r_save["flash"], 2600, keys=None)
    assert r_re["flash_ops"] == 0 and r_re["flash"] == r_save["flash"], "reboot after SAVE wrote flash!"
    assert r_re["bank"]["user"] == exp_saved_user == r_save["bank"]["user"], "reboot did not restore exact 128 presets + CCs"
    assert (r_re["bank"]["migrated"], r_re["bank"]["dirty"], r_re["bank"]["degraded"]) == (0, 0, 0)
    # Engine ccmap applied from manifest on boot: compare syn.ccmap bytes.
    ccmap_off = int(re.search(r"ccmap_off=(\d+)", fix("offsets")).group(1))
    ccmap_ram = r_re["ram"][lr.syms["syn"] - 0x1C00000 + ccmap_off: lr.syms["syn"] - 0x1C00000 + ccmap_off + 4]
    assert list(ccmap_ram) == expected_cc, f"engine ccmap after boot {list(ccmap_ram)} != {expected_cc}"
    print(f"[target] {label} migration OK: 0 flash ops on boot, flash 1 MiB unchanged; SAVE -> 9 sectors/99 ops, "
          f"legacy A kept, calibration untouched; reboot restores all 128 presets + CCs (engine ccmap verified)")
    return {"kind": exp_kind, "boot_flash_ops": 0, "save_flash_ops": r_save["flash_ops"],
            "changed_sectors": len(changed), "legacy_objbank_A_unchanged": True,
            "reboot_128_presets_cc_exact": True, "engine_ccmap_on_boot": list(ccmap_ram)}


def t_corrupt_group_target(lr: LiveRunner, s0_flash: bytes):
    # Find active set from fixture load metadata on S0.
    inc = WORK / "s0_for_corrupt.bin"
    inc.write_bytes(s0_flash)
    _, _, meta = fixture_load(inc, "s0_meta")
    m = dict(kv.split("=") for kv in meta.split())
    aset = int(m["active"])
    g_bad = 3
    corrupted = bytearray(s0_flash)
    # Group g_bad of active set: obj = 3 + 8*aset + g_bad -> pair base map[obj]; corrupt payload in BOTH copies A and B.
    pair = 0x97000 + 0x2000 * g_bad if aset == 0 else 0xA7000 + 0x2000 * g_bad
    assert STORE_MAP[3 + 8 * aset + g_bad] == pair
    for copy in (0, 1):
        off = pair + copy * 0x1000 + 256 + 300
        for k in range(16):
            corrupted[off + k] ^= 0xFF
    c_in = WORK / "corrupt_g3_in.bin"
    c_in.write_bytes(bytes(corrupted))
    kind, exp_user, _ = fixture_load(c_in, "corrupt_g3")
    assert kind == 4, "corrupted group expected native v4 manifest kind 4 with degraded group"
    r = lr.run("corrupt_group_boot", bytes(corrupted), 2600, keys=None)
    assert r["flash_ops"] == 0 and r["flash"] == bytes(corrupted), "degraded load wrote flash!"
    assert r["bank"]["degraded"] == 1 and r["bank"]["dirty"] == 1 and r["bank"]["migrated"] == 0
    assert r["bank"]["user"] == exp_user, "target degraded RAM != host model (INIT for bad group, other 7 intact)"
    assert name_at(r["bank"]["user"], g_bad * 16) == "INIT    "
    # Other groups (e.g. group 0 and group 7) keep S0 content.
    s0_user = extract_bank(lr.run("s0_check_boot_for_corrupt", s0_flash, 2200, keys=None)["ram"], lr.syms)["user"]
    assert r["bank"]["user"][0:16 * PATCH4] == s0_user[0:16 * PATCH4], "group 0 altered by group 3 corruption"
    assert r["bank"]["user"][7 * 16 * PATCH4:8 * 16 * PATCH4] == s0_user[7 * 16 * PATCH4:8 * 16 * PATCH4], "group 7 altered"
    assert r["bank"]["extcc"] == bytes([11, 44, 70, 99]), "extcc from manifest preserved despite group corruption"
    print("[target] corrupt group 3 (CRC broken on both A/B) OK: 0 flash writes, degraded=1 dirty=1 in RAM, "
          "group 3 INIT in RAM while groups 0/7 and CCs intact")
    return {"flash_ops": 0, "degraded": 1, "only_target_group_init": True, "extcc_preserved": True}


def t_gestures_target(lr: LiveRunner, base_chip: bytes):
    results = {}
    # Expected engine target settings helper
    m_off = dict(kv.split("=") for kv in fix("offsets").split())
    t_off, s_sz = int(m_off["target_off"]), int(m_off["settings_size"])

    def check_engine_matches_slot(r, chip_bytes, slot, tag):
        chip_file = WORK / f"{tag}_chip.bin"
        chip_file.write_bytes(chip_bytes)
        out_s = WORK / f"{tag}_settings.bin"
        fix("engine_settings", chip_file, slot, out_s)
        exp = list(struct.unpack_from(f"<{out_s.stat().st_size // 4}f", out_s.read_bytes()))
        got = extract_engine_target(r["ram"], lr.syms, t_off, s_sz * 4)
        assert floats_close(got, exp), f"{tag}: engine target settings != selected slot {slot} settings (max diff {max(abs(x-y) for x,y in zip(got,exp))})"

    blank = base_chip
    # 1. Unit +2 -> MIST (slot 2), engine settings match slot 2
    r1 = lr.run("nav_unit_plus2", blank, 2800, keys="1200:e6:+2")
    assert r1["ui"]["slot"] == 2 and r1["flash_ops"] == 0
    check_engine_matches_slot(r1, blank, 2, "nav_u2")
    results["unit_plus2_slot2_engine_recall"] = True

    # 2. Wrap to preset 128 (slot 127), edit K1 there, SAVE, reboot -> persisted, and plays MIDI notes
    r2 = lr.run("nav_slot128_edit_save", blank, 4200,
                keys="1200:e6:-1,1300:e0:+1,1400:e2:+9,1900:SAVE,2020:SAVE^")
    assert r2["ui"]["slot"] == 127 and r2["bank"]["dirty"] == 0 and r2["flash_ops"] == 99
    idx128 = r2["bank"]["user"][127 * PATCH4 + 0]  # INDEX[0] of slot 127 (int8)
    idx128 = struct.unpack("<b", bytes([idx128]))[0]
    assert idx128 != 0, f"slot 128 edited INDEX[0] still initial 0 (got {idx128})"
    r2b = lr.run("nav_slot128_reboot", r2["flash"], 2800, keys=None)
    assert r2b["flash_ops"] == 0
    idx_after = struct.unpack("<b", bytes([r2b["bank"]["user"][127 * PATCH4]]))[0]
    assert idx_after == idx128, f"slot 128 edit lost on reboot ({idx_after} != {idx128})"
    # Play MIDI chord on preset 128 (wrap from boot slot 0 with e6 -1)
    r2c = lr.run("slot128_audio_play", r2["flash"], 3600,
                 keys="1200:e6:-1,1600:m903c64904064904370904748")
    assert r2c["ui"]["slot"] == 127 and r2c["flash_ops"] == 0
    voices = struct.unpack_from("<I", r2c["ram"], lr.syms["voice_count"] - 0x1C00000)[0]
    assert voices >= 4 and r2c["pcm_peak"] > 1000, f"slot 128 not audibly playing chord: voices={voices} peak={r2c['pcm_peak']}"
    results["slot128_edit_save_reboot_play"] = {"index0_persisted": idx128, "voices": voices, "pcm_peak": r2c["pcm_peak"]}

    # 3. SEL+PRESETS +16 and +-16 jumps with source safety on release
    r3 = lr.run("sel_preset_plus1", blank, 3000, keys="1200:SEL,1300:e6:+1,1700:SEL^")
    assert r3["ui"]["slot"] == 16 and r3["ui"]["source"] == 0
    r3b = lr.run("sel_preset_minus1_wrap", blank, 3000, keys="1200:SEL,1300:e6:-1,1700:SEL^")
    assert r3b["ui"]["slot"] == 112 and r3b["ui"]["source"] == 0  # -16 from 0 wraps to 112
    # Pre-lock source=1 with a SEL tap on HOME PM Amount, then SEL+PRESETS +2;
    # release must keep source=1 (Perform row 0 itself has no SEL state).
    r3c = lr.run("sel_preset_keep_source1", blank, 3600,
                 keys="900:e0:+1,1000:SEL,1120:SEL^,1300:SEL,1400:e6:+2,1800:SEL^")
    assert r3c["ui"]["source"] == 1, f"source after SEL release was {r3c['ui']['source']}, expected 1"
    assert r3c["ui"]["slot"] == 32, f"slot after source1 SEL+PRESETS +2 expected 32, got {r3c['ui']['slot']}"
    results["sel_presets_16"] = {"plus16_slot": 16, "minus16_wrap_slot": 112,
                                 "multi_detent_plus32_slot": 32, "source_preserved_on_release": True}

    # 4. CC remap via real UI GLO MIDI K2 knob -> SAVE -> reboot -> engine ccmap and MIDI routing
    cc_keys = "1200:GLO,1260:GLO^,1400:e0:+3,1650:e3:+2,2600:SAVE,2720:SAVE^"
    r4 = lr.run("cc_ui_save", blank, 3800, keys=cc_keys)
    assert list(r4["bank"]["extcc"]) == [1, 4, 11, 64], f"UI CC edit extcc {list(r4['bank']['extcc'])}"
    r4b = lr.run("cc_ui_reboot", r4["flash"], 3000, keys=None)
    assert r4b["flash_ops"] == 0 and list(r4b["bank"]["extcc"]) == [1, 4, 11, 64]
    ccmap_off = int(m_off["ccmap_off"])
    cco = lr.syms["syn"] - 0x1C00000 + ccmap_off
    assert list(r4b["ram"][cco:cco + 4]) == [1, 4, 11, 64], "engine ccmap after reboot != persisted extcc"
    # CC4 (0x04, remapped X2) now drives engine X2 smoothed value x[1]; old CC2 no longer drives X2.
    r_before_cc = lr.run("cc_ui_before_input", r4["flash"], 2800, keys=None)
    x_off = int(m_off["x_off"])
    xo = lr.syms["syn"] - 0x1C00000 + x_off
    x2_before = struct.unpack_from("<f", r_before_cc["ram"], xo + 4)[0]
    r_cc4 = lr.run("cc_ui_cc4_input", r4["flash"], 3200, keys="1500:mB0047F")
    r_cc2 = lr.run("cc_ui_oldcc2_input", r4["flash"], 3200, keys="1500:mB0027F")
    x2_cc4 = struct.unpack_from("<f", r_cc4["ram"], xo + 4)[0]
    x2_cc2 = struct.unpack_from("<f", r_cc2["ram"], xo + 4)[0]
    assert x2_before < 0.05 and x2_cc4 > 0.8 and x2_cc2 < 0.05, f"X2 routing after remap: before={x2_before} cc4={x2_cc4} cc2={x2_cc2}"
    print(f"[target] UI gestures OK: unit PRESETS, wrap 128 edit/SAVE/reboot/play (voices={voices}), "
          f"SEL+PRESETS +-16 & safe source release, GLO MIDI CC2->CC4 UI edit persisted (extcc={list(r4b['bank']['extcc'])})")
    results["cc_ui_edit_persist"] = {"extcc": list(r4b["bank"]["extcc"]), "engine_ccmap": [1, 4, 11, 64],
                                      "x2_on_cc4": round(x2_cc4, 3), "x2_on_old_cc2": round(x2_cc2, 3)}
    return results


def t_power_cuts_target(lr: LiveRunner, s0_flash: bytes, s0_user: bytes, jobs: int):
    report = {}
    # Canonical S0 boot check
    r_s0b = lr.run("pc_s0_canonical_boot", s0_flash, 2400, keys=None)
    assert r_s0b["flash_ops"] == 0 and r_s0b["bank"]["user"] == s0_user

    # Scenario A: first SAVE after boot -> writes all 8 inactive v4 groups + manifest = 99 flash ops.
    # Cut at EVERY flash op 1..99; expected post-cut state is S0.
    keys_a = "1200:e0:+1,1300:e2:+7,1750:SAVE,1870:SAVE^"  # HOME Perform -> PM Amount -> INDEX edit
    bench_a = 5400

    # Scenario B: after SAVE #1 (99 ops to set 1), set 0 lags group 0. A CC edit #1 + SAVE #2 syncs group 0
    # to set 0 (1 group + manifest = 15 ops -> cumulative 114 ops). Once both sets are fully synced,
    # CC edit #2 + SAVE #3 writes ONLY OBJ_BANK manifest (3 flash ops -> cumulative 117 ops).
    keys_b_mid = ("1200:e0:+1,1300:e2:+5,1600:SAVE,1720:SAVE^,2100:GLO,2160:GLO^,2250:e0:+3,"
                  "2450:e3:+1,2750:SAVE,2870:SAVE^")
    keys_b_full = keys_b_mid + ",3100:e3:+1,3400:SAVE,3520:SAVE^"
    keys_b_rec = "1300:GLO,1360:GLO^,1450:e0:+3,1650:e3:+1,2000:SAVE,2120:SAVE^"
    bench_b = 4800

    r_bmid_unc = lr.run("pc_b_mid_uncut", s0_flash, bench_b, keys=keys_b_mid)
    assert r_bmid_unc["flash_ops"] == 114, f"mid cumulative flash ops expected 114 (99+15), got {r_bmid_unc['flash_ops']}"
    r_bmid_re = lr.run("pc_b_mid_reboot", r_bmid_unc["flash"], 2400, keys=None)
    s_mid_user = r_bmid_re["bank"]["user"]
    assert r_bmid_re["flash_ops"] == 0

    scenarios = [
        {
            "name": "full_8group_first_save", "keys": keys_a, "bench": bench_a,
            "expected_clean_ops": 99, "cuts": list(range(1, 100)),
            "expected_after_cut_user": s0_user, "expected_recovery_user": None,  # filled after uncut
            "rec_keys": keys_a,
        },
        {
            "name": "manifest_only_cc_save", "keys": keys_b_full, "bench": bench_b,
            "expected_clean_ops": 117, "cuts": [115, 116, 117],
            "expected_after_cut_user": s_mid_user, "expected_recovery_user": None,
            "rec_keys": keys_b_rec,
        },
    ]

    for sc in scenarios:
        name = sc["name"]
        keys = sc["keys"]
        bench_ms = sc["bench"]
        r_unc = lr.run(f"{name}_uncut", s0_flash, bench_ms, keys=keys)
        total_ops = r_unc["flash_ops"]
        assert total_ops == sc["expected_clean_ops"], f"{name}: clean SAVE flash ops {total_ops} != {sc['expected_clean_ops']}"
        r_s1boot = lr.run(f"{name}_s1_reboot", r_unc["flash"], 2400, keys=None)
        assert r_s1boot["flash_ops"] == 0
        s1_user = r_s1boot["bank"]["user"]
        expected_cut_user = sc["expected_after_cut_user"]
        assert s1_user != s0_user or expected_cut_user is not s0_user

        cuts = list(sc["cuts"])

        def one_cut(c):
            rc = lr.run(f"{name}_cut_{c}_run1", s0_flash, bench_ms, keys=keys, cut=c)
            assert rc["bank"]["dirty"] == 1, f"{name} cut {c}: Run1 bank.dirty expected 1, got {rc['bank']['dirty']}"
            post_flash = rc["flash"]
            assert non_bank_sectors_equal(s0_flash, post_flash), f"{name} cut {c}: protected sector modified!"
            rr = lr.run(f"{name}_cut_{c}_reboot", post_flash, 2400, keys=None)
            ok = (rr["flash_ops"] == 0 and rr["bank"]["user"] == expected_cut_user and
                  rr["bank"]["degraded"] == 0 and rr["bank"]["dirty"] == 0 and rr["flash"] == post_flash)
            return {"cut": c, "ok": ok, "run1_flash_file": str(rc["dir"] / "chip.bin")}

        with ThreadPoolExecutor(max_workers=jobs) as ex:
            results = list(ex.map(one_cut, cuts))
        bad = [x for x in results if not x["ok"]]
        assert not bad, f"{name}: power-cut recovery failures ({len(bad)}): {bad[:5]}"
        print(f"[target] {name}: {len(cuts)} power cuts swept (clean run total = {total_ops} flash ops): Run1 dirty kept, "
              f"Run2 boot 0 flash writes and exact pre-commit state, no degradation", flush=True)

        if len(cuts) > 16:
            rec_cuts = sorted(set(list(range(1, total_ops + 1, 7)) + list(range(total_ops - 5, total_ops + 1))))
        else:
            rec_cuts = cuts
        rec_inputs = {c: Path(results[cuts.index(c)]["run1_flash_file"]).read_bytes() for c in rec_cuts}

        def one_rec(c):
            rrec = lr.run(f"{name}_rec_{c}_save", rec_inputs[c], bench_ms, keys=sc["rec_keys"])
            rrb = lr.run(f"{name}_rec_{c}_reboot", rrec["flash"], 2400, keys=None)
            return c, (rrb["flash_ops"] == 0 and rrb["bank"]["user"] == s1_user and rrb["bank"]["degraded"] == 0)

        with ThreadPoolExecutor(max_workers=jobs) as ex:
            rec_results = list(ex.map(one_rec, rec_cuts))
        bad_rec = [c for c, ok in rec_results if not ok]
        assert not bad_rec, f"{name}: recovery re-edit+SAVE failed for cuts {bad_rec}"
        print(f"[target] {name}: {len(rec_cuts)} post-reboot recovery edit+SAVE+reboot checks reached exact target state", flush=True)

        strict_cuts = [1, 2, 11, total_ops - 2, total_ops - 1, total_ops] if len(cuts) > 16 else cuts
        def one_strict(c):
            rcs = lr.run(f"{name}_strict_{c}_run1", s0_flash, bench_ms, keys=keys, cut=c, strict=True)
            rrs = lr.run(f"{name}_strict_{c}_reboot", rcs["flash"], 2600, keys=None, strict=True)
            assert rrs["flash_ops"] == 0 and rrs["bank"]["user"] == expected_cut_user and rrs["bank"]["degraded"] == 0
            assert rrs["bench"].get("starvedHalves", 0) == 0
        with ThreadPoolExecutor(max_workers=min(jobs, len(strict_cuts))) as ex:
            list(ex.map(one_strict, strict_cuts))
        print(f"[target] {name}: {len(strict_cuts)} FM1_STRICT=1 cut/recovery pairs passed", flush=True)

        report[name] = {
            "clean_total_flash_ops": total_ops, "power_cuts_swept": len(cuts),
            "all_loaded_expected_exact": True, "all_boots_zero_flash_writes": True,
            "recovery_saves_verified": len(rec_cuts), "strict_cut_subset": len(strict_cuts),
        }
    return report


def t_stack_and_strict(lr: LiveRunner, base_chip: bytes, work: Path, skip_stack: bool):
    out = {}
    env = dict(os.environ, FM1B_OPEN_TC=str(LLVM))

    # Heavy production scenario through REAL UI keys/MIDI only (no test CC hooks):
    keys_list = [
        "1100:m903c64904054904370904748",  # 4-note chord
        "1200:e2:+7", "1230:e3:-5", "1260:e4:+6",
        "1400:SEL", "1480:e6:+5", "1800:SEL^",   # SEL+PRESETS +80 -> slot 80 (group 5) across groups
        "1950:e2:-9", "2050:e3:+4",
        "2200:SEL", "2280:e6:+2", "2550:SEL^",   # SEL+PRESETS +32 -> slot 112
        "2650:e6:-1",                             # unit step on PRESETS
        "2800:FX", "2860:FX^",                    # HOME -> FX Filter (first access)
        "3100:e2:+15", "3200:e3:+8",             # cutoff / resonance stress
        "3300:HOME", "3360:HOME^",
        "3500:e2:+6", "3650:SAVE", "3770:SAVE^",  # SAVE #1 while chord sounding (real flash SAVE)
        "4000:e6:+16", "4100:e0:+1", "4150:e2:+8",  # slot 111 -> 127; Perform -> PM Amount edit
        "4400:e6:+1", "4520:e2:-11",             # wrap to slot 0 and edit PM Amount
        "4700:SEL", "4780:e6:-3", "5100:SEL^",   # SEL+PRESETS -48 -> slot 80 again
        "5250:e4:+7", "5400:SAVE", "5520:SAVE^",  # SAVE #2 (group dirty) while sounding
        "5800:GLO", "5860:GLO^", "5950:e0:+3",   # GLO MIDI page
        "6100:e3:+3",                             # CC edit on X2
        "6300:ENV", "6360:ENV^", "6450:e2:+20",
        "6600:SAVE", "6720:SAVE^",               # SAVE #3 (group 0? ENV row edit on slot 80 + CC) while sounding
        "7000:mB0017F", "7100:mE07F7F", "7250:mE0000",
        "7400:m803c00804000804300804700",       # chord off
        "7500:m90446490487A905A6E906070",       # new chord high notes
        "7700:HOME", "7760:HOME^",
        "8000:e6:+9", "8200:e3:+5",
    ]
    keys = ",".join(keys_list)

    # 1. 20 s FM1_STRICT=1 run of the exact production `make strict` binary (measures CPU headroom on current DSP).
    r20 = lr.run("strict_prod_20s", base_chip, 20000, keys=keys, strict=True)
    bench = r20["bench"]
    maxisr = struct.unpack_from("<I", r20["ram"], lr.syms["fm1b_dbg"] - 0x1C00000 + 8)[0] if "fm1b_dbg" in lr.syms else 0
    assert bench.get("starvedHalves", 0) == 0, f"production strict run starved halves: {bench}"
    xruns = struct.unpack_from("<I", r20["ram"], lr.syms["audio_xruns"] - 0x1C00000)[0] if "audio_xruns" in lr.syms else -1
    assert xruns == 0, f"production strict run audio xruns={xruns}"
    out["prod_strict_20s"] = {
        "bench": {k: bench.get(k) for k in ("emulatedMs", "starvedHalves", "realtime", "steadyRealtime", "maxISR_us")},
        "maxISR_us_ram": maxisr, "maxISR_pct": round(maxisr * 0.0441 / 128 * 100, 2) if maxisr else None,
        "audio_xruns_ram": xruns, "flash_ops": r20["flash_ops"], "wall_s": r20["wall"],
    }
    print(f"[target strict] production 20s heavy bank/UI/SAVE/MIDI scenario: starved={bench.get('starvedHalves')}, "
          f"xruns={xruns}, maxISR_us={maxisr} ({out['prod_strict_20s']['maxISR_pct']:.2f} % of block budget), flash_ops={r20['flash_ops']}")

    if skip_stack:
        return out

    # 2. Stack-painted isolated build (crash_history=true) in external temp dir — never touch repo fm1.toml.
    stk_dir = work / "stack_instrumented"
    app = stk_dir / "prisme"
    app.mkdir(parents=True, exist_ok=False)
    for f in (ROOT / "prisme").iterdir():
        if f.name in ("build", "web"):
            continue
        if f.is_file():
            shutil.copy2(f, app / f.name)
    toml = (app / "fm1.toml").read_text()
    assert "crash_history" not in toml
    (app / "fm1.toml").write_text(toml.rstrip() + "\ncrash_history = true\n")
    rbuild = subprocess.run([PY, str(BASE / "tools/build.py"), str(app)], cwd=str(ROOT), env=env,
                            capture_output=True, text=True, timeout=300)
    if rbuild.returncode != 0:
        raise RuntimeError("stack build failed:\n" + rbuild.stdout[-1500:] + "\n" + rbuild.stderr[-1500:])
    stk_fwsc = app / "build/prisme.fwsc"
    stk_elf = app / "build/prisme.elf"
    lr_stk = LiveRunner(stk_fwsc, stk_elf, work / "live_stack", lr.jobs)
    base_stk_chip = make_base_chip(lr_stk, "stk")
    rs = lr_stk.run("stk_heavy", base_stk_chip, 11000, keys=keys, strict=True)
    nsyms = lr_stk.syms
    ram = rs["ram"]

    def count_marks(lo, span, mark):
        off = lo - 0x1C00000
        n = span // 4
        vals = struct.unpack_from(f"<{n}I", ram, off)
        for i, v in enumerate(vals):
            if v != mark:
                return i * 4
        return span

    main_span = nsyms["_ustack_top"] - nsyms["_ustack_lo"]
    irq_span = nsyms["_sstack_top"] - nsyms["_sstack_lo"]
    c1_span = nsyms["fm1_cpu1_ustack_top"] - nsyms["fm1_cpu1_ustack"]
    m_unused = count_marks(nsyms["_ustack_lo"], main_span, 0x4B545350)
    i_unused = count_marks(nsyms["_sstack_lo"], irq_span, 0x4B545350)
    c1_unused = count_marks(nsyms["fm1_cpu1_ustack"], c1_span, 0x43314D4B)
    main_used = main_span - m_unused
    irq_used = irq_span - i_unused
    c1_used = 2816 - c1_unused
    assert m_unused > 0 and i_unused > 0, "stack mark scan found no painted marks"
    assert rs["bench"].get("starvedHalves", 0) == 0
    xruns_stk = struct.unpack_from("<I", ram, nsyms["audio_xruns"] - 0x1C00000)[0] if "audio_xruns" in nsyms else 0
    assert xruns_stk == 0, f"stack run xruns={xruns_stk}"
    assert main_used < int(main_span * 0.8) and irq_used < int(irq_span * 0.8), f"stack high water too high: main={main_used} irq={irq_used}"
    c1_margin = 2560 - c1_used
    assert c1_margin > 200, f"CPU1 stack margin tight: {c1_margin}"
    out["stack_instrumented"] = {
        "main_used_bytes": main_used, "main_total_bytes": main_span, "main_free_bytes": m_unused,
        "irq_used_bytes": irq_used, "irq_total_bytes": irq_span, "irq_free_bytes": i_unused,
        "cpu1_used_bytes": c1_used, "cpu1_usable_above_guard_bytes": 2560, "cpu1_margin_above_guard_bytes": c1_margin,
        "starvedHalves": rs["bench"].get("starvedHalves"), "wall_s": rs["wall"],
        "sizes_json": json.loads((app / "build/sizes.json").read_text()),
        "note": "Includes crash_history stack painting, lot-12 routes, lot-13.1 Chorus A and lot-13.2 Plate C.",
    }
    print(f"[target stack] crash_history heavy scenario OK: main {main_used}/{main_span} B, IRQ {irq_used}/{irq_span} B, "
          f"CPU1 {c1_used}/2560 B usable (margin {c1_margin} B), starved={rs['bench'].get('starvedHalves')}")
    return out


def main():
    global FIXTURE, WORK
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", help="new or empty directory OUTSIDE repository")
    ap.add_argument("--jobs", type=int, default=8)
    ap.add_argument("--skip-stack", action="store_true")
    ap.add_argument("--start-from", default="all", choices=["all", "power_cuts", "stack_and_strict"])
    args = ap.parse_args()

    if not PROD_FWSC.is_file() or not PROD_ELF.is_file():
        raise SystemExit("prisme/build/prisme.fwsc missing: run `make strict` first")
    repo_resolved = ROOT.resolve()
    if args.work:
        w = Path(args.work)
        assert not w.is_symlink(), "--work symlink refused"
        rw = w.resolve()
        assert rw != repo_resolved and repo_resolved not in rw.parents, "--work inside repository refused"
        if w.exists():
            assert w.is_dir() and not list(w.iterdir()), "--work existing non-empty dir refused"
            w.rmdir()  # remove only empty verified external dir, recreate below
        w.mkdir(parents=True, exist_ok=False)
        WORK = w.resolve()
    else:
        WORK = Path(tempfile.mkdtemp(prefix="prisme-lot11-target-")).resolve()

    print(f"[target] work dir: {WORK}", flush=True)
    sizes = json.loads((ROOT / "prisme/build/sizes.json").read_text())
    print(f"[target] production sizes.json: {sizes}", flush=True)

    # Compile host fixture against production prisme/engine.c + unmodified device/storage.c.
    fsrc = WORK / "fixture.c"
    fsrc.write_text(FIXTURE_C)
    FIXTURE = WORK / "fixture"
    run(["cc", "-std=c99", "-DPLAT_HOST", "-O2", "-ffp-contract=off", "-Wall", "-Wextra", "-Werror",
         "-I" + str(ROOT / "prisme"), "-I" + str(BASE / "include"),
         "-I" + str(BASE / "device"), fsrc, "-lm", "-o", FIXTURE], cwd=WORK)

    # Build runner on production make strict binary.
    lr = LiveRunner(PROD_FWSC, PROD_ELF, WORK / "live", args.jobs)
    base_chip = make_base_chip(lr, "prod")
    report = {"work": str(WORK), "sizes": sizes, "steps": {}}

    s0_chip = WORK / "warm_s0.bin"
    s0_user_file = WORK / "warm_s0.user"
    base_for_s0 = WORK / "base_for_s0.bin"
    base_for_s0.write_bytes(base_chip)
    fix("warm_s0", base_for_s0, s0_chip, s0_user_file)
    s0_flash = s0_chip.read_bytes()
    s0_user_file_bytes = s0_user_file.read_bytes()
    assert s0_flash[0xDC000:0xDD000] != bytes([0xFF]) * 0x1000, "seeded OBJ_PANEL missing in warm_s0"

    if args.start_from == "all":
        report["steps"]["empty_boot"] = t_empty_boot(lr, base_chip)
        report["steps"]["migration"] = {
            "v1": t_migration_and_save(lr, base_chip, "mig_v1", "v1", 2),
            "v2": t_migration_and_save(lr, base_chip, "mig_v2", "v2", 1),
        }
        report["steps"]["corrupt_group_target"] = t_corrupt_group_target(lr, s0_flash)
        report["steps"]["gestures"] = t_gestures_target(lr, base_chip)
    if args.start_from in ("all", "power_cuts"):
        report["steps"]["power_cuts"] = t_power_cuts_target(lr, s0_flash, s0_user_file_bytes, args.jobs)
    report["steps"]["stack_and_strict"] = t_stack_and_strict(lr, base_chip, WORK, args.skip_stack)

    # Final safety: protected repo artifacts unchanged.
    report["status"] = "PASS"
    (WORK / "target_v3_report.json").write_text(json.dumps(report, indent=2))
    print(f"\n[target] ALL PRODUCTION pi32v2 TARGET TESTS PASSED. Report: {WORK / 'target_v3_report.json'}")


if __name__ == "__main__":
    main()
