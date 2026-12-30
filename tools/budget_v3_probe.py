#!/usr/bin/env python3
"""PRISME 03 lot 10 — reproducible data-model and memory/flash budget probe.

Runs ONLY from isolated temporary directories (never prisme/build, never touching
prisme/ runtime sources, v2 bank, existing docs, PRISME.html, PRISME-sources.zip,
dependencies or Makefile). No physical FM-1 access, no hardware flash, no hardware
MIDI access, no commit/push.

Usage:
  .venv/bin/python tools/budget_v3_probe.py [--work DIR] [--clean] [--skip-chrome] [--quick-flash]
                                           [--stages host,build,stack,flash,web] [--selftest-work-safety]
--work must be a new path or an existing EMPTY directory outside the repository (resolved
path; repo root and all descendants refused; symlinks refused). Pre-existing non-empty
directories are refused BEFORE any mkdir/rmtree/write. Work dir is kept by default.

Stages:
  host   Host C verification (tests/budget_v3.c + unmodified BSP device/storage.c)
         at -O2 -Werror and with UBSan; BSP build.store_errors cross-check.
  build  Isolated pi32v2 target builds (open toolchain, cpu2=true):
         base (v2 production), v3 (probe production), base_stk/v3_stk (crash_history
         stack painting only; production budgets read from base/v3).
  stack  fm1-live strict stack high-water runs (main, IRQ, CPU1 job stack).
  flash  fm1-live storage.c tests on real SPI NOR model: empty/migration boot with
         zero writes, explicit SAVE sector placement, legacy OBJ_BANK copy kept,
         FM1_FLASH_CUT power cuts at every flash op of a SAVE + clean reboots.
  web    Node WASM AudioWorklet multi-object checks + real Chrome CDP checks on
         an isolated standalone HTML (tools/budget_v3_web.mjs).
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BASE = ROOT / ".upstream/fm1-base"
LLVM = ROOT / ".upstream/llvm/bin"
LIVE = ROOT / ".upstream/fm1-emu/target/release/fm1-live"
PY = str(ROOT / ".venv/bin/python") if (ROOT / ".venv/bin/python").is_file() else sys.executable

PROTECTED = [
    "Makefile", "PRISME.html", "PRISME-sources.zip",
    "prisme/app.c", "prisme/app.h", "prisme/engine.c", "prisme/engine.h",
    "prisme/filter.h", "prisme/display.h", "prisme/fm1.toml",
    "prisme/prisme_splash.c", "prisme/prisme_splash.h", "prisme/web_probe.c",
    "docs/architecture.md", "docs/guide.md",
    "tools/standalone.py", "tools/bench.py", "tools/bench_filters.py",
    "tests/bank.c", "tests/dsp.c", "tests/filter.c", "tests/play.c",
    "tests/browser.cjs", "tests/wasm.mjs",
]


def sha256(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def protected_hashes():
    out = {}
    for rel in PROTECTED:
        f = ROOT / rel
        out[rel] = sha256(f) if f.is_file() else None
    sizes = ROOT / "prisme/build/sizes.json"
    out["__existing_sizes_json"] = json.loads(sizes.read_text()) if sizes.is_file() else None
    return out


REF_COMMIT = "1119be6"
REF_BASE_SIZES = {"flash": 104840, "ram": 45180, "pool": 30984, "ramtext": 5416, "app_slot": 581564}


def git_show_bytes(rel: str) -> bytes:
    return subprocess.check_output(["git", "show", f"{REF_COMMIT}:{rel}"], cwd=str(ROOT))


def copy_prisme(dst: Path) -> Path:
    """Copy REFERENCE 1119be6 prisme/ sources from git (read-only `git show`), never the
    working tree. Lot 11 made prisme/ native v3; the historical lot-10 probe must stay
    reproducible on reference 1119be6, isolated from the v3 runtime tree. Also copies the
    frozen tests/budget_v3.h into app/budget_v3.h."""
    app = dst / "prisme"
    if app.exists():
        raise RuntimeError(f"refusing to overwrite existing directory (no rmtree): {app}")
    names = subprocess.check_output(
        ["git", "ls-tree", "-r", "--name-only", "-z", REF_COMMIT, "--", "prisme"], cwd=str(ROOT)
    ).split(b"\0")
    created = False
    for nb in names:
        if not nb:
            continue
        rel = nb.decode("utf-8")
        assert rel.startswith("prisme/") and ".." not in rel
        target = dst / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(git_show_bytes(rel))
        created = True
    if not created or not app.is_dir():
        raise RuntimeError("git archive of reference prisme/ produced no files")
    shutil.copy2(ROOT / "tests/budget_v3.h", app / "budget_v3.h")
    return app


def run(cmd, cwd=None, env=None, check=True, timeout=600):
    r = subprocess.run([str(c) for c in cmd], cwd=str(cwd) if cwd else None,
                       env=env, capture_output=True, text=True, timeout=timeout)
    if check and r.returncode != 0:
        raise RuntimeError(f"command failed ({r.returncode}): {' '.join(map(str, cmd))}\n"
                           f"stdout:\n{r.stdout[-4000:]}\nstderr:\n{r.stderr[-4000:]}")
    return r


def elf_syms(elf: Path, size=False):
    cmd = [str(LLVM / "llvm-nm"), "--radix=d"] + (["-S"] if size else []) + [str(elf)]
    syms = {}
    for ln in run(cmd).stdout.splitlines():
        p = ln.split()
        if size and len(p) == 4:
            syms[p[3]] = (int(p[0], 10), int(p[1], 10))
        elif not size and len(p) >= 3:
            syms[p[-1]] = int(p[0], 10)
    return syms


def replace_once(text: str, old: str, new: str, count: int = 1) -> str:
    n = text.count(old)
    if n != count:
        raise RuntimeError(f"expected {count} occurrence(s), found {n} for anchor:\n{old[:220]}")
    return text.replace(old, new)


# ---------------------------------------------------------------------------
# Host stage
# ---------------------------------------------------------------------------

def stage_host(work: Path):
    work.mkdir(parents=True, exist_ok=True)
    out = {}
    # Compile frozen tests/budget_v3.c + tests/budget_v3.h against REFERENCE 1119be6 engine.c/engine.h
    # (working-tree engine.h now defines PatchV3/GroupObj/ManifestV3 for native v3, which would
    # collide with the lot-10 reference header's types). Put .c inside ref_app so quote-includes
    # of engine.c and budget_v3.h resolve only to reference files.
    ref_app = copy_prisme(work / "ref_src")
    shutil.copy2(ROOT / "tests/budget_v3.c", ref_app / "budget_v3.c")
    inc = ["-I" + str(ref_app), "-I" + str(BASE / "include"), "-I" + str(BASE / "device")]
    base_cmd = ["cc", "-std=c99", "-DPLAT_HOST", "-O2", "-ffp-contract=off",
                "-Wall", "-Wextra", "-Werror"] + inc + [ref_app / "budget_v3.c", "-lm"]

    bin_o2 = work / "budget_v3_o2"
    run(base_cmd + ["-o", bin_o2], cwd=work)
    t0 = time.time()
    r = run([bin_o2], cwd=work)
    dt = time.time() - t0
    out["o2"] = {"returncode": r.returncode, "wall_s": round(dt, 3), "stdout": r.stdout}
    print("[host C -O2] PASS\n" + r.stdout.strip(), flush=True)

    bin_ub = work / "budget_v3_ubsan"
    run(base_cmd + ["-fsanitize=undefined", "-fno-sanitize-recover=all", "-o", bin_ub], cwd=work)
    r_ub = run([bin_ub], cwd=work)
    out["ubsan"] = {"returncode": r_ub.returncode, "stdout_tail": r_ub.stdout.strip().splitlines()[-2:]}
    print("[host C UBSan] PASS", flush=True)

    sys.path.insert(0, str(BASE / "tools"))
    import build as fm1_build
    smap = [0xFC000, 0xDC000, 0xDE000] + [0x97000 + 0x2000 * i for i in range(8)] + \
           [0xA7000 + 0x2000 * i for i in range(8)]
    area = (0x97000, 0xE0000, 0, 0, 0, 0, 0, 0)
    errs_good = fm1_build.store_errors(smap, area)
    bad = list(smap)
    bad[3] = 0xDB000  # overlaps OBJ_PANEL at 0xDC000
    errs_overlap = fm1_build.store_errors(bad, area)
    out["store_errors"] = {
        "proposed_map_errors": errs_good,
        "overlap_0xDB000_errors_from_store_errors": errs_overlap,
    }
    assert errs_good == [], errs_good
    assert errs_overlap == [], "expected store_errors to miss pairwise overlap"
    print("[store_errors] proposed map: 0 errors; pairwise-overlap blind spot reproduced", flush=True)
    return out


# ---------------------------------------------------------------------------
# Target probe patches (temp copies only)
# ---------------------------------------------------------------------------

FX_C = r'''
/* ---- v3 lot-10 budget probe: simultaneous chorus + plate reserve and runnable FX ----
 * Written from published filter/delay equations (no third-party source copied).
 * Plate lines: Dattorro reference delay lengths scaled 44100/29700, +15 % Size
 * margin and +4 sample guard, plus a 100 ms pre-delay (line 14). */
#define PL_LINES 15u
static float ch_buf[2][2048] PLAT_POOL;
static float pl_buf[48975] PLAT_POOL;
static const uint16_t pl_len[PL_LINES] = {
    247, 187, 652, 477, 1152, 7608, 3079, 6357, 1555, 7206, 4540, 5406, 1555, 4540, 4414
};
static const uint16_t pl_off[PL_LINES] = {
    0, 247, 434, 1086, 1563, 2715, 10323, 13402, 19759, 21314, 28520, 33060, 38466, 40021, 44561
};
typedef struct {
    float ph[2];
    uint32_t w;
} ChProbeState;
typedef struct {
    float lp[4], lfo, dampc;
    uint32_t w[PL_LINES];
} PlProbeState;
static ChProbeState ch_st PLAT_POOL;
static PlProbeState pl_st PLAT_POOL;
volatile uint32_t v3_fx_calls;
volatile int v3_fx_force;

static inline float v3_delay_read(const float *line, uint32_t L, uint32_t w, float delay)
{
    /* Caller keeps 1 <= delay <= L-2: after optional +L wrap, 0 <= pos < L. */
    float pos = (float)w - delay;
    if (pos < 0.f)
        pos += (float)L;
    uint32_t i0 = (uint32_t)pos;
    uint32_t i1 = i0 + 1u;
    if (i1 >= L)
        i1 = 0;
    float f = pos - (float)i0;
    return line[i0] + f * (line[i1] - line[i0]);
}

static inline float v3_pl_ap(uint32_t idx, float in, float g, float delay)
{
    uint32_t L = pl_len[idx];
    uint32_t w = pl_st.w[idx];
    float *line = pl_buf + pl_off[idx];
    float b = v3_delay_read(line, L, w, delay);
    float out = b - g * in;
    line[w] = in + g * out;
    w++;
    if (w >= L)
        w = 0;
    pl_st.w[idx] = w;
    return out;
}

static inline float v3_pl_comb(uint32_t idx, uint32_t lslot, float in, float d, float fb, float dampc)
{
    uint32_t L = pl_len[idx];
    uint32_t w = pl_st.w[idx];
    float *line = pl_buf + pl_off[idx];
    float b = v3_delay_read(line, L, w, d);
    pl_st.lp[lslot] += dampc * (b - pl_st.lp[lslot]);
    line[w] = in + pl_st.lp[lslot] * fb;
    w++;
    if (w >= L)
        w = 0;
    pl_st.w[idx] = w;
    return b;
}

static void fx_probe_process(float *bus, float *bus_r, int n)
{
    v3_fx_calls++;
    float m_ch = v3_fx_force ? 0.35f : syn.fx_cur[V3_FX_CH_MIX];
    float m_pl = v3_fx_force ? 0.25f : syn.fx_cur[V3_FX_PL_MIX];
    if (m_ch <= 0.00001f && m_pl <= 0.00001f)
        return; /* Mix = 0 transparent bypass */
    float ch_rate = 0.2f + syn.fx_cur[V3_FX_CH_RATE] * 4.8f;
    float ch_dep = v3_fx_force ? 0.6f : syn.fx_cur[V3_FX_CH_DEPTH];
    float ch_wid = v3_fx_force ? 0.8f : syn.fx_cur[V3_FX_CH_WIDTH];
    float size_p = 0.3f + 0.68f * syn.fx_cur[V3_FX_PL_SIZE];
    float decay = 0.55f + 0.32f * syn.fx_cur[V3_FX_PL_DECAY];
    float tone = 0.2f + 0.6f * syn.fx_cur[V3_FX_PL_TONE];
    pl_st.dampc += (tone - pl_st.dampc) * 0.02f;
    float dampc = pl_st.dampc;

    for (int j = 0; j < n; j++) {
        float dl = bus[j], dr = bus_r[j];
        float wl = dl, wr = dr;
        if (m_ch > 0.00001f) {
            ch_st.ph[0] += ch_rate * (1.f / FS);
            ch_st.ph[1] += ch_rate * (1.f / FS);
            if (ch_st.ph[0] >= 1.f) ch_st.ph[0] -= 1.f;
            if (ch_st.ph[1] >= 1.f) ch_st.ph[1] -= 1.f;
            float d0 = 300.f + ch_dep * 900.f * (0.5f + 0.5f * wave(ch_st.ph[0]));
            float d1 = 300.f + ch_dep * 900.f * (0.5f + 0.5f * wave(ch_st.ph[1]));
            uint32_t w = ch_st.w;
            ch_buf[0][w] = dl;
            ch_buf[1][w] = dr;
            float y0 = v3_delay_read(ch_buf[0], 2048u, w, d0);
            float y1 = v3_delay_read(ch_buf[1], 2048u, w, d1);
            float outl = y0 * (0.5f + 0.5f * ch_wid) + y1 * (0.5f - 0.5f * ch_wid);
            float outr = y1 * (0.5f + 0.5f * ch_wid) + y0 * (0.5f - 0.5f * ch_wid);
            wl = dl * (1.f - m_ch) + outl * m_ch;
            wr = dr * (1.f - m_ch) + outr * m_ch;
            ch_st.w = (w + 1u) & 2047u;
        }
        if (m_pl > 0.00001f) {
            pl_st.lfo += 0.31f * (1.f / FS);
            if (pl_st.lfo >= 1.f) pl_st.lfo -= 1.f;
            float lfo = wave(pl_st.lfo);
            uint32_t wp = pl_st.w[14];
            float *pre = pl_buf + pl_off[14];
            pre[wp] = 0.5f * (wl + wr);
            float x = v3_delay_read(pre, pl_len[14], wp, 100.f + 3800.f * size_p);
            wp++;
            pl_st.w[14] = wp >= pl_len[14] ? 0u : wp;
            x = v3_pl_ap(0, x, 0.5f, 0.7f * pl_len[0]);
            x = v3_pl_ap(1, x, 0.5f, 0.7f * pl_len[1]);
            x = v3_pl_ap(2, x, 0.5f, 0.7f * pl_len[2]);
            x = v3_pl_ap(3, x, 0.5f, 0.7f * pl_len[3]);
            float am = v3_pl_ap(4, x, 0.5f, 0.6f * pl_len[4] + 10.f * lfo);
            float c5 = v3_pl_comb(5, 0, am, 0.9f * pl_len[5] * size_p + 20.f, decay, dampc);
            float a6 = v3_pl_ap(6, am * 0.5f, 0.5f, 0.65f * pl_len[6]);
            float c7 = v3_pl_comb(7, 1, a6, 0.85f * pl_len[7] * size_p + 20.f, decay, dampc);
            float bm_in = 0.5f * (c5 + c7);
            float bm = v3_pl_ap(8, bm_in, 0.5f, 0.6f * pl_len[8] + 10.f * lfo);
            float c9 = v3_pl_comb(9, 2, bm, 0.88f * pl_len[9] * size_p + 20.f, decay, dampc);
            float a10 = v3_pl_ap(10, bm_in, 0.5f, 0.65f * pl_len[10]);
            float c11 = v3_pl_comb(11, 3, a10, 0.82f * pl_len[11] * size_p + 20.f, decay, dampc);
            float wetl = v3_pl_ap(12, 0.5f * (c5 + a6), 0.5f, 0.7f * pl_len[12]);
            float wetr = v3_pl_ap(13, 0.5f * (c9 + a10), 0.5f, 0.7f * pl_len[13]);
            float outl = 0.5f * (c7 + wetl + c11 * 0.5f);
            float outr = 0.5f * (c11 + wetr + c5 * 0.5f);
            wl = wl * (1.f - m_pl) + outl * m_pl;
            wr = wr * (1.f - m_pl) + outr * m_pl;
        }
        bus[j] = wl;
        bus_r[j] = wr;
    }
}
'''

V3_HELPERS_C = r'''
void engine_set_v3(const PatchV3 *p)
{
    Patch q;
    memcpy(&q, p, sizeof q);
    engine_set(&q);
    for (int r = 0; r < 3; r++)
        for (int i = 0; i < 4; i++) {
            int k = r * 4 + i;
            int s = p->msrc[r][i];
            if (!control_source(s))
                s = NONE;
            syn.rt_tsrc[k] = s;
            syn.rt_tdepth[k] = (float)p->mdepth[r][i];
        }
    for (int k = 0; k < 8; k++)
        syn.fx_t[k] = p->fx[k] * .01f;
}

void engine_init_v3(const PatchV3 *p)
{
    Patch q;
    memcpy(&q, p, sizeof q);
    engine_init(&q);
    engine_set_v3(p);
    for (int k = 0; k < 12; k++) {
        syn.rt_src[k] = syn.rt_tsrc[k];
        syn.rt_depth[k] = syn.rt_tsrc[k] == NONE ? 0.f : syn.rt_tdepth[k];
        syn.rt_end[k] = syn.rt_depth[k];
    }
    for (int k = 0; k < 8; k++)
        syn.fx_cur[k] = syn.fx_t[k];
}

float preview_v3(const PatchV3 *p, int i, float t, int lfo)
{
    Patch q;
    memcpy(&q, p, sizeof q);
    return preview(&q, i, t, lfo);
}
'''

PROBE_HOOK_C = r'''
static void v3_probe_do_cmd(uint32_t cc, uint32_t val)
{
    if (cc == 100 || cc == 101) {
        /* cc 100: fill all 8 groups with pattern from seed val; cc 101: fill group (val & 7). */
        uint32_t lo = 0, hi = V3_GROUPS;
        if (cc == 101) {
            lo = val & 7u;
            hi = lo + 1u;
            val = (uint32_t)(++v3_fill_seq) * 37u + val;
        }
        for (uint32_t g = lo; g < hi; g++) {
            for (int k = 0; k < (int)V3_GROUP_SLOTS; k++) {
                PatchV3 *p = &v3bank.group[g].p[k];
                uint32_t slot = g * V3_GROUP_SLOTS + (uint32_t)k;
                uint32_t seed = val * 131u + slot * 2657u + 977u;
                v3_init_patch(p);
                p->v[MIX][0] = (int8_t)(30 + (int)(seed % 60u));
                p->v[INDEX][0] = (int8_t)((int)(seed % 61u) - 30);
                p->g[FILTER_ON] = (int8_t)((seed >> 2) & 1u);
                p->g[CUTOFF] = (int8_t)(40 + (seed % 50u));
                p->g[CUT1_SRC] = KEY;
                p->g[CUT1_DEPTH] = 40;
                p->v[PM_MOD_SRC][0] = VEL;
                p->v[PM_MOD][0] = 50;
                p->msrc[0][0] = L1;
                p->mdepth[0][0] = (int8_t)((int)(seed % 49u) - 24);
                p->msrc[1][1] = E2;
                p->mdepth[1][1] = (int8_t)((int)(seed % 101u) - 50);
                p->msrc[2][2] = VEL;
                p->mdepth[2][2] = (int8_t)(seed % 101u);
                p->fx[V3_FX_CH_MIX] = (int8_t)(20 + (seed % 40u));
                p->fx[V3_FX_PL_MIX] = (int8_t)(10 + (seed % 30u));
                p->name[0] = 'P';
                p->name[1] = (char)('0' + (slot / 100u) % 10u);
                p->name[2] = (char)('0' + (slot / 10u) % 10u);
                p->name[3] = (char)('0' + slot % 10u);
                if (!v3_patch_valid(p))
                    v3_probe_bad_patch++;
            }
            v3_bank_touch_group(&v3bank, g);
        }
        v3bank.extcc[0] = (uint8_t)(1 + (val % 100u));
        v3_bank_touch_cc(&v3bank);
        publish();
    } else if (cc == 102) {
        int rc = v3_bank_save(&v3bank, &V3_PLAT_IO);
        v3_save_rc = rc;
        v3_save_calls++;
        if (rc == 1) {
            v3_save_ok++;
            pr_ui.dirty = 0;
            bank_migrated = 0;
        } else if (rc < 0) {
            v3_save_err++;
        }
    } else if (cc == 103) {
        /* Stress preset on current slot: filter, 4 cutoff routes, PM Mod, 12 new routes on, FX on. */
        v3_fx_force = 1;
        PatchV3 *p = &CURRENT;
        p->g[FILTER_ON] = 1;
        p->g[FILTER_MODEL] = (int8_t)(val & 1u);
        p->g[CUTOFF] = 60;
        p->g[RESONANCE] = 55;
        p->g[DRIVE] = 30;
        for (int i = 0; i < 4; i++) {
            p->g[CUT1_SRC + i] = (int8_t)(i == 3 ? KEY : (L1 + i));
            p->g[CUT1_DEPTH + i] = (int8_t)(i & 1 ? -45 : 50);
            p->msrc[0][i] = (int8_t)(L1 + i);
            p->mdepth[0][i] = (int8_t)(i & 1 ? -18 : 20);
            p->msrc[1][i] = (int8_t)(E1 + i);
            p->mdepth[1][i] = (int8_t)(i & 1 ? -60 : 70);
            p->msrc[2][i] = (int8_t)(X1 + i);
            p->mdepth[2][i] = (int8_t)(i & 1 ? -50 : 60);
            p->v[PM_MOD_SRC][i] = VEL;
            p->v[PM_MOD][i] = 60;
            p->v[INDEX][i] = 35;
            p->v[AMOUNT][i] = 30;
            p->v[MIX][i] = 40;
        }
        v3_bank_touch_group(&v3bank, (uint32_t)(pr_ui.slot >> 4));
        publish();
    } else if (cc == 104) {
        v3_fx_force = 0;
    } else if (cc == 105) {
        pr_ui.slot = (int)(val & 127u);
        publish();
    }
}

void app_v3_probe_cc(uint32_t cc, uint32_t val)
{
    v3_probe_do_cmd(cc, val);
}

void *app_v3_ram_ptr(void)
{
    return (void *)&v3bank;
}

uint32_t app_v3_ram_size(void)
{
    return (uint32_t)sizeof(V3Bank);
}
'''


def patch_probe_app(app: Path, stack_instrument=False):
    # app.h: 16 new group object IDs after historical 0,1,2, flash map pairs
    h = (app / "app.h").read_text()
    h = replace_once(
        h,
        "enum { OBJ_BANK, OBJ_PANEL, OBJ_BLE, OBJ_NOBJ };",
        "enum { OBJ_BANK, OBJ_PANEL, OBJ_BLE, "
        + ", ".join(f"OBJ_GRP{i}" for i in range(16)) + ", OBJ_NOBJ };",
    )
    grp_bases = [0x97000 + 0x2000 * i for i in range(8)] + [0xA7000 + 0x2000 * i for i in range(8)]
    map_c = ", ".join(f"0x{x:X}u" for x in [0xFC000, 0xDC000, 0xDE000] + grp_bases)
    h = replace_once(h, "#define APP_STORE_MAP {0xFC000u, 0xDC000u, 0xDE000u}",
                     f"#define APP_STORE_MAP {{{map_c}}}")
    (app / "app.h").write_text(h)

    # engine.c
    e = (app / "engine.c").read_text()
    e = replace_once(e, '#include "filter.h"', '#include "filter.h"\n#include "budget_v3.h"')
    e = replace_once(e, "    int slot, gliding;\n} Voice;",
                     "    int slot, gliding;\n"
                     "    float mod_rsemi, mod_cents, mod_lfac; /* v3 probe per-voice route state */\n} Voice;")
    e = replace_once(e, "    uint32_t age;\n    Voice v[VOICES];\n} Engine;",
                     "    uint32_t age;\n"
                     "    int rt_tsrc[12], rt_src[12];\n"
                     "    float rt_tdepth[12], rt_depth[12], rt_end[12];\n"
                     "    float fx_t[8], fx_cur[8];\n"
                     "    Voice v[VOICES];\n} Engine;")
    e = replace_once(e, "/* Bank CC map and controller input are bounded: only 0..119 may be assigned",
                     V3_HELPERS_C + "\n/* Bank CC map and controller input are bounded: only 0..119 may be assigned")
    e = replace_once(
        e,
        "        float hz = v->hz * s->pitch;\n        if (bendf[i] != 1.f)\n            hz *= bendf[i];",
        "        float hz = v->hz * s->pitch;\n"
        "        if (bendf[i] != 1.f)\n"
        "            hz *= bendf[i];\n"
        "        float rsemi = 0.f, fcents = 0.f, lmod = 0.f;\n"
        "        int r0s = syn.rt_src[i], f1s = syn.rt_src[4 + i], l2s = syn.rt_src[8 + i];\n"
        "        if (r0s != NONE) rsemi = syn.rt_end[i] * cut_source_end(r0s, v);\n"
        "        if (f1s != NONE) fcents = syn.rt_end[4 + i] * cut_source_end(f1s, v);\n"
        "        if (l2s != NONE) lmod = syn.rt_end[8 + i] * .01f * cut_source_end(l2s, v);\n"
        "        v->mod_rsemi = approach(v->mod_rsemi, rsemi, .135f);\n"
        "        v->mod_cents = approach(v->mod_cents, fcents, .135f);\n"
        "        if (r0s != NONE || f1s != NONE || v->mod_rsemi != 0.f || v->mod_cents != 0.f)\n"
        "            hz *= fm_exp2f((v->mod_rsemi + v->mod_cents * .01f) * (1.f / 12.f));",
    )
    e = replace_once(e, "        q->step = (Gains){(end[i].mix - q->g.mix) / TICK,",
                     "        v->mod_lfac = approach(v->mod_lfac, lmod, .135f);\n"
                     "        float mix_end = end[i].mix * unit(1.f + v->mod_lfac);\n"
                     "        q->step = (Gains){(mix_end - q->g.mix) / TICK,")
    e = replace_once(
        e,
        "        syn.bend = approach(syn.bend, syn.bend_target, .135f);",
        "        for (int k = 0; k < 12; k++) {\n"
        "            int ts = syn.rt_tsrc[k];\n"
        "            syn.rt_end[k] = route(&syn.rt_src[k], ts, syn.rt_depth[k], ts == NONE ? 0.f : syn.rt_tdepth[k]);\n"
        "        }\n"
        "        for (int k = 0; k < 8; k++)\n"
        "            syn.fx_cur[k] = approach(syn.fx_cur[k], syn.fx_t[k], .135f);\n"
        "        syn.bend = approach(syn.bend, syn.bend_target, .135f);",
    )
    e = replace_once(
        e,
        "        for (int i = 0; i < 4; i++) {\n            syn.gain[i] = endpoint[i];\n"
        "            syn.pmmod[i] = pmmod_end[i];\n        }",
        "        for (int i = 0; i < 4; i++) {\n            syn.gain[i] = endpoint[i];\n"
        "            syn.pmmod[i] = pmmod_end[i];\n        }\n"
        "        for (int k = 0; k < 12; k++)\n            syn.rt_depth[k] = syn.rt_end[k];",
    )
    e = replace_once(e, "void engine_render(int32_t *lr, uint32_t n, uint32_t master)\n{",
                     FX_C + "\nvoid engine_render(int32_t *lr, uint32_t n, uint32_t master)\n{")
    e = replace_once(
        e,
        "        for (int j = 0; j < TICK; j++) {\n            syn.master += (master * (1.f / 4096) - syn.master) * .004f;",
        "        fx_probe_process(bus, bus_r, TICK);\n"
        "        for (int j = 0; j < TICK; j++) {\n            syn.master += (master * (1.f / 4096) - syn.master) * .004f;",
    )
    (app / "engine.c").write_text(e)

    # app.c
    a = (app / "app.c").read_text()
    a = replace_once(a, '#include "engine.h"', '#include "engine.h"\n#include "budget_v3.h"\n'
                     'void engine_set_v3(const PatchV3 *p);\n'
                     'void engine_init_v3(const PatchV3 *p);\n'
                     'float preview_v3(const PatchV3 *p, int i, float t, int lfo);\n'
                     'extern volatile uint32_t v3_fx_calls;\n'
                     'extern volatile int v3_fx_force;')
    a = replace_once(
        a,
        "static Bank bank;",
        "static V3Bank v3bank;\n"
        "static const V3StoreIO V3_PLAT_IO = {plat_store_load, plat_store_size, plat_store_head, plat_store_save};\n"
        "volatile int v3_load_kind, v3_save_rc, v3_save_calls, v3_save_ok, v3_save_err, v3_boot_kind;\n"
        "volatile int v3_probe_bad_patch;\n"
        "static uint32_t v3_fill_seq;\n"
        "static volatile uint32_t v3_test_cmd, v3_test_arg;\n"
        "volatile int32_t v3_stack_left[4];\n"
        "static void v3_probe_do_cmd(uint32_t cc, uint32_t val);\n"
        "static void cur_name(char out[9]) { memcpy(out, CURRENT_PLACEHOLDER, 8); out[8] = 0; }\n",
    )
    # Fix cur_name after CURRENT macro is defined: remove placeholder and add helper after CURRENT define
    a = a.replace("static void cur_name(char out[9]) { memcpy(out, CURRENT_PLACEHOLDER, 8); out[8] = 0; }\n", "")
    a = replace_once(a, "#define CURRENT (bank.slot[pr_ui.slot])",
                     "#define CURRENT (v3bank.group[pr_ui.slot >> 4].p[pr_ui.slot & 15])\n"
                     "static void cur_name(char out[9]) { memcpy(out, CURRENT.name, 8); out[8] = 0; }")
    a = a.replace("bank.extcc", "v3bank.extcc")
    a = replace_once(a, "typedef struct {\n    Patch patch;\n    uint8_t extcc[4];\n} Snapshot;",
                     "typedef SnapshotV3 Snapshot;")
    a = replace_once(a, "        engine_set(&m->patch);", "        engine_set_v3(&m->patch);")
    a = replace_once(a, "    engine_init(&CURRENT);", "    engine_init_v3(&CURRENT);")

    old_load = """static int load_bank(void)
{
    uint8_t raw[sizeof(Bank) > sizeof(BankV1) ? sizeof(Bank) : sizeof(BankV1)];
    int size = plat_store_size(OBJ_BANK);
    if (size <= 0 || size > (int)sizeof raw) {
        bank_defaults(&bank);
        return 0;
    }
    int n = plat_store_load(OBJ_BANK, raw, sizeof raw);
    if (n != size) {
        bank_defaults(&bank);
        return 0;
    }
    int kind = bank_decode(&bank, raw, (uint32_t)n);
    if (!kind)
        bank_defaults(&bank);
    return kind;
}"""
    a = replace_once(a, old_load,
                     "static int load_bank(void)\n{\n"
                     "    int kind = v3_bank_load(&v3bank, &V3_PLAT_IO);\n"
                     "    v3_load_kind = kind;\n"
                     "    return kind;\n}")
    a = replace_once(a, "    bank_migrated = load_bank() == 2;",
                     "    v3_boot_kind = load_bank();\n"
                     "    bank_migrated = v3bank.migrated;\n"
                     "    pr_ui.dirty = v3bank.dirty;")

    # pr_input test command pump (main loop only)
    a = replace_once(a, "static void pr_input(void)\n{\n    int gesture = 0;",
                     "static void pr_input(void)\n{\n"
                     "    uint32_t tc = v3_test_cmd, ta = v3_test_arg;\n"
                     "    if (tc) {\n"
                     "        v3_test_cmd = 0;\n"
                     "        v3_probe_do_cmd(tc, ta);\n"
                     "    }\n"
                     "    v3_stack_left[0] = plat_stack_left(PLAT_STK_MAIN);\n"
                     "    v3_stack_left[1] = plat_stack_left(PLAT_STK_IRQ);\n"
                     "    v3_stack_left[2] = plat_cpu2_stack();\n"
                     "    v3_stack_left[3] = (int32_t)v3_fx_calls;\n"
                     "    int gesture = 0;")
    a = replace_once(a, "    if ((st & 0xF0u) == 0x90u && ((pkt >> 24) & 0x7Fu) != 0)\n        midi_note_seq++;",
                     "    if ((st & 0xF0u) == 0x90u && ((pkt >> 24) & 0x7Fu) != 0)\n        midi_note_seq++;\n"
                     "    if ((st & 0xF0u) == 0xB0u) {\n"
                     "        uint32_t ccn = (pkt >> 16) & 0x7Fu;\n"
                     "        if (ccn >= 100u && ccn <= 105u) {\n"
                     "            v3_test_arg = (pkt >> 24) & 0x7Fu;\n"
                     "            v3_test_cmd = ccn;\n"
                     "            return;\n"
                     "        }\n"
                     "    }")

    a = replace_once(a, "pr_ui.slot = wrap_row(pr_ui.slot + d, 4);",
                     "pr_ui.slot = wrap_row(pr_ui.slot + d, 128);")

    old_save = """    if (down & BIT(B_SAVE)) {
        if ((pr_ui.dirty || bank_migrated) && plat_store_save(OBJ_BANK, &bank, sizeof bank))
            app_say("SAVE", "ERROR");
        else {
            pr_ui.dirty = 0;
            bank_migrated = 0;
            app_say("BANK", "SAVED");
        }
    }"""
    new_save = """    if (down & BIT(B_SAVE)) {
        int rc = (v3bank.dirty || v3bank.migrated) ? v3_bank_save(&v3bank, &V3_PLAT_IO) : 0;
        v3_save_rc = rc;
        v3_save_calls++;
        if (rc < 0)
            v3_save_err++;
        if (rc < 0) {
            app_say("SAVE", "ERROR");
        } else {
            v3_save_ok++;
            pr_ui.dirty = 0;
            bank_migrated = 0;
            app_say("BANK", "SAVED");
        }
    }"""
    a = replace_once(a, old_save, new_save)

    # item_write dirty/tag hooks
    a = replace_once(
        a,
        "    } else if (it.kind == IT_EXTCC)\n        v3bank.extcc[it.col] = (uint8_t)x;\n}",
        "    } else if (it.kind == IT_EXTCC)\n        v3bank.extcc[it.col] = (uint8_t)x;\n"
        "    if (it.kind == IT_EXTCC)\n"
        "        v3_bank_touch_cc(&v3bank);\n"
        "    else if (it.kind != IT_NONE && it.kind != IT_DIAG)\n"
        "        v3_bank_touch_group(&v3bank, (uint32_t)(pr_ui.slot >> 4));\n}",
    )
    a = replace_once(a, "        *got = (int)bank.version;", "        *got = v3bank.manifest_gen ? 0x50525303 : 0x50525302;")
    a = replace_once(a, "sizeof(Patch)) == 0 &&", "sizeof(PatchV3)) == 0 &&")
    a = replace_once(a, "    v3bank.extcc[i - 1] = (uint8_t)v;\n    pr_ui.dirty = 1;",
                     "    v3bank.extcc[i - 1] = (uint8_t)v;\n    v3_bank_touch_cc(&v3bank);\n    pr_ui.dirty = 1;")

    # Insert v3_probe_do_cmd definition before app_frame
    probe_body = PROBE_HOOK_C.replace("static void v3_probe_do_cmd(uint32_t cc, uint32_t val)\n{",
                                     "static void v3_probe_do_cmd(uint32_t cc, uint32_t val)\n{", 1)
    a = replace_once(a, "void app_frame(void)\n{", probe_body + "\nvoid app_frame(void)\n{")
    (app / "app.c").write_text(a)

    # display.h
    d = (app / "display.h").read_text()
    d = d.replace("bank.extcc", "v3bank.extcc")
    d = replace_once(d, "        s[0] = '0';\n        s[1] = (char)('1' + pr_ui.slot);\n        s[2] = 0;",
                     "        s[0] = (char)('0' + ((pr_ui.slot + 1) / 100) % 10);\n"
                     "        s[1] = (char)('0' + ((pr_ui.slot + 1) / 10) % 10);\n"
                     "        s[2] = (char)('0' + (pr_ui.slot + 1) % 10);\n        s[3] = 0;")
    d = replace_once(d, "patches[pr_ui.slot]", "cur_name_buf()", count=2)
    # cur_name_buf helper must return a string literal-safe buffer: use static buffer helper in app.c
    a = (app / "app.c").read_text()
    a = replace_once(a, "static void cur_name(char out[9]) { memcpy(out, CURRENT.name, 8); out[8] = 0; }",
                     "static const char *cur_name_buf(void) { static char nb[9]; memcpy(nb, CURRENT.name, 8); nb[8] = 0; return nb; }")
    (app / "app.c").write_text(a)
    d = d.replace("preview(&CURRENT", "preview_v3(&CURRENT")
    (app / "display.h").write_text(d)

    # web_probe.c extra exports (only built in --web builds)
    w = (app / "web_probe.c").read_text() + r'''
#include <stdint.h>
extern void app_v3_probe_cc(uint32_t cc, uint32_t val);
extern void *app_v3_ram_ptr(void);
extern uint32_t app_v3_ram_size(void);
extern volatile int v3_save_rc, v3_load_kind;
__attribute__((used, visibility("default"))) void web_v3_probe_cc(uint32_t cc, uint32_t val)
{
    app_v3_probe_cc(cc, val);
}
__attribute__((used, visibility("default"))) uint8_t *web_v3_ram_ptr(void)
{
    return (uint8_t *)app_v3_ram_ptr();
}
__attribute__((used, visibility("default"))) uint32_t web_v3_ram_len(void)
{
    return app_v3_ram_size();
}
__attribute__((used, visibility("default"))) int web_v3_save_rc(void) { return v3_save_rc; }
__attribute__((used, visibility("default"))) int web_v3_load_kind(void) { return v3_load_kind; }
'''
    (app / "web_probe.c").write_text(w)

    if stack_instrument:
        toml = (app / "fm1.toml").read_text()
        (app / "fm1.toml").write_text(toml + "\ncrash_history = true\n")


def build_target(app: Path, label: str, log_dir: Path, web=False):
    env = {**os.environ, "FM1B_OPEN_TC": str(LLVM)}
    args = [PY, BASE / "tools/build.py", app] + (["--web"] if web else [])
    t0 = time.time()
    r = run(args, cwd=app.parent, env=env, timeout=600)
    dt = time.time() - t0
    (log_dir / f"build_{label}{'_web' if web else ''}.log").write_text(r.stdout + "\n" + r.stderr)
    return dt, r.stdout


def static_sizes(app: Path):
    b = app / "build"
    sizes = json.loads((b / "sizes.json").read_text())
    syms = elf_syms(b / "prisme.elf", size=True)
    want = ["syn", "work", "aux", "aux_r", "st_buf", "mailbox", "v3bank", "bank",
            "ch_buf", "pl_buf", "ch_st", "pl_st", "fm1_cpu1_ustack", "cosine", "bend",
            "filter_g_table", "pr_ui"]
    obj_sizes = {k: syms[k][1] for k in want if k in syms}
    nsyms = elf_syms(b / "prisme.elf")
    bounds = {}
    for k in ("_rt_start", "_rt_end", "_ar_start", "_ar_end", "_data_start", "_bss_end",
              "_pool_start", "_pool_end", "_guard0", "_ustack_lo", "_ustack_top",
              "_guard1", "_sstack_lo", "_sstack_top", "_spare_start", "_spare_end"):
        if k in nsyms:
            bounds[k] = nsyms[k]
    noinit_end = 0x01C7C000 + 0x3D50
    extra = {
        "ramtext_used": sizes["ramtext"],
        "ramtext_max": 32768,
        "ram_used": sizes["ram"],
        "ram_max": 98304,
        "ram_free_to_pool_start": 98304 - sizes["ram"],
        "pool_used": sizes["pool"],
        "pool_max": 344064,
        "pool_free_to_guard0": 344064 - sizes["pool"],
        "pool_spare_required_by_build": 8192,
        "pool_usable_above_spare": 344064 - sizes["pool"] - 8192,
        "spare_platusp_avail": noinit_end - bounds["_spare_end"],
        "noinit_used_before_spare": bounds["_spare_start"] - 0x01C7C000,
        "main_stack_bytes": bounds["_ustack_top"] - bounds["_ustack_lo"],
        "irq_stack_bytes": bounds["_sstack_top"] - bounds["_sstack_lo"],
        "app_slot": sizes["app_slot"],
        "app_slot_free": sizes["app_slot"] - sizes["flash"],
        "object_sizes": obj_sizes,
        "bounds": bounds,
    }
    assert extra["ram_free_to_pool_start"] == bounds["_pool_start"] - bounds["_bss_end"], (extra, bounds)
    assert extra["pool_free_to_guard0"] == bounds["_guard0"] - bounds["_pool_end"], (extra, bounds)
    extra["object_sizes"]["cpu1_ustack_region_bytes"] = nsyms["fm1_cpu1_ustack_top"] - nsyms["fm1_cpu1_ustack"]
    return {"sizes": sizes, "extra": extra}


# ---------------------------------------------------------------------------
# fm1-live runner and RAM readers
# ---------------------------------------------------------------------------

def run_live(app: Path, run_root: Path, tag: str, flash_file: Path, bench_ms: int,
             keys=None, strict=False, cut=None, extra_env=None):
    work = run_root / tag
    work.mkdir(parents=True, exist_ok=True)
    env = {k: v for k, v in os.environ.items()
           if k not in ("FM1_STRICT", "FM1_FLASH_CUT", "FM1_BENCH_NOKEYS", "FM1_BENCH_KEYS",
                        "FM1_DUMPRAM", "FM1_BENCH_JSON")}
    if keys is None:
        env["FM1_BENCH_NOKEYS"] = "1"
    else:
        env["FM1_BENCH_KEYS"] = keys
    if strict:
        env["FM1_STRICT"] = "1"
    if cut is not None:
        env["FM1_FLASH_CUT"] = str(cut)
    ram_path = work / "ram.bin"
    json_path = work / "bench.json"
    env["FM1_DUMPRAM"] = str(ram_path)
    env["FM1_BENCH_JSON"] = str(json_path)
    if extra_env:
        env.update({k: str(v) for k, v in extra_env.items()})
    cmd = [str(LIVE), "--fwsc", str(app / "build/prisme.fwsc"),
           "--flash", str(flash_file), "--bench", str(bench_ms)]
    t0 = time.time()
    r = subprocess.run(cmd, cwd=str(work), env=env, capture_output=True, text=True, timeout=120)
    wall = time.time() - t0
    if r.returncode != 0:
        raise RuntimeError(f"fm1-live failed ({r.returncode}) tag={tag} cut={cut} strict={strict}:\n"
                           f"{r.stdout[-2000:]}\n{r.stderr[-2000:]}")
    (work / "stdout.txt").write_text(r.stdout)
    (work / "stderr.txt").write_text(r.stderr)
    m = re.search(r"flash:\s+(\d+) erases / programs", r.stdout)
    flash_ops = int(m.group(1)) if m else 0
    ram = ram_path.read_bytes()
    bench = json.loads(json_path.read_text()) if json_path.is_file() else {}
    return {"ram": ram, "stdout": r.stdout, "stderr": r.stderr, "flash_ops": flash_ops,
            "wall_s": round(wall, 3), "bench": bench, "work": work, "ram_path": ram_path}


def read_ram_u32(ram: bytes, syms: dict, name: str, byte_off: int = 0):
    return struct.unpack_from("<I", ram, syms[name] - 0x1C00000 + byte_off)[0]


def read_ram_i32(ram: bytes, syms: dict, name: str, byte_off: int = 0):
    return struct.unpack_from("<i", ram, syms[name] - 0x1C00000 + byte_off)[0]


def extract_bank(ram: bytes, syms: dict, which="v3bank"):
    """Return dict with group objects bytes, per-group preset bytes (8 x 2192 B), extcc and header fields."""
    base = syms[which] - 0x1C00000
    raw = ram[base:base + 17780]
    groups_raw = raw[:17664]
    presets = b"".join(groups_raw[g * 2208 + 16:g * 2208 + 2208] for g in range(8))
    hdrs = [list(struct.unpack_from("<IHHII", groups_raw, g * 2208)) for g in range(8)]
    extcc = raw[17768:17772]
    return {
        "presets": presets, "raw": raw, "hdrs": hdrs, "extcc": bytes(extcc),
        "manifest_gen": struct.unpack_from("<I", raw, 17664)[0],
        "gen_alloc": struct.unpack_from("<I", raw, 17668)[0],
        "active_set": raw[17772], "dirty": raw[17773], "migrated": raw[17774],
        "degraded": raw[17775], "group_dirty": struct.unpack_from("<I", raw, 17776)[0],
    }


def count_leading_marks(ram: bytes, lo_addr: int, span_bytes: int, mark: int):
    off = lo_addr - 0x1C00000
    n = span_bytes // 4
    vals = struct.unpack_from(f"<{n}I", ram, off)
    i = 0
    while i < n and vals[i] == mark:
        i += 1
    return i * 4


def stack_metrics(ram: bytes, nsyms: dict):
    main_lo, main_top = nsyms["_ustack_lo"], nsyms["_ustack_top"]
    irq_lo, irq_top = nsyms["_sstack_lo"], nsyms["_sstack_top"]
    c1_lo, c1_top = nsyms["fm1_cpu1_ustack"], nsyms["fm1_cpu1_ustack_top"]
    main_span, irq_span, c1_span = main_top - main_lo, irq_top - irq_lo, c1_top - c1_lo
    m_unused = count_leading_marks(ram, main_lo, main_span, 0x4B545350)  # PST_MARK
    i_unused = count_leading_marks(ram, irq_lo, irq_span, 0x4B545350)
    c1_mark = count_leading_marks(ram, c1_lo, c1_span, 0x43314D4B)      # C1MK
    c1_used_bsp = 2816 - c1_mark
    out = {
        "main_used_bytes": main_span - m_unused if m_unused else None,
        "main_left_mark_bytes": m_unused if m_unused else None,
        "irq_used_bytes": irq_span - i_unused if i_unused else None,
        "irq_left_mark_bytes": i_unused if i_unused else None,
        "cpu1_used_mark_bytes": c1_used_bsp,
        "cpu1_usable_above_guard": 2560,
        "cpu1_margin_above_guard_bytes": 2560 - c1_used_bsp,
    }
    if "v3_stack_left" in nsyms:
        arr_off = nsyms["v3_stack_left"] - 0x1C00000
        vals = struct.unpack_from("<4i", ram, arr_off)
        out["bsp_plat_stack_left"] = list(vals[:3])
        if vals[0] >= 0 and m_unused:
            out["main_bsp_minus_mark_left_delta"] = vals[0] - m_unused
        if vals[1] >= 0 and i_unused:
            out["irq_bsp_minus_mark_left_delta"] = vals[1] - i_unused
    return out


# Static stack analysis via BSP tools/stack_depth.py (disassembly + ELF, no IR pass)
def static_stack_depth(app: Path, out_json: Path):
    script = BASE / "tools/stack_depth.py"
    b = app / "build"
    r = run([PY, script, b / "prisme.dis", b / "prisme.elf", "--json", out_json],
            check=False, timeout=120)
    if out_json.is_file():
        d = json.loads(out_json.read_text())
        main_entry = d.get("main")  # [bytes, [path]]
        irq_total = d.get("irq_total")
        return {
            "returncode": r.returncode,
            "main_static_bytes": main_entry[0] if isinstance(main_entry, list) else main_entry,
            "main_path_tail": main_entry[1][-6:] if isinstance(main_entry, list) and len(main_entry) > 1 else [],
            "irq_total_nested_bytes": irq_total,
            "notes_nonempty": {k: len(v) for k, v in d.get("notes", {}).items() if v},
            "cycles_count": len(d.get("cycles", {})) if isinstance(d.get("cycles"), dict) else None,
            "stdout_head": r.stdout.strip().splitlines()[:8],
        }
    return {"returncode": r.returncode, "stderr": r.stderr[-1500:]}


def crc32_zlib(data: bytes) -> int:
    import zlib
    return zlib.crc32(data) & 0xFFFFFFFF


def make_store_sector(obj: int, seq: int, payload: bytes, slot: int = 0) -> bytes:
    """32-byte storage.c commit header + payload at offset 256 inside a 4 KiB sector."""
    assert len(payload) <= 3840
    magic = 0x30583058  # "X0X0"
    h = bytearray(struct.pack("<IHHIIIII", magic, obj & 0xFFFF, slot & 0xFFFF,
                              seq, len(payload), crc32_zlib(payload), 0xFFFFFFFF, 0xFFFFFFFF) + b"\x00\x00\x00\x00")
    assert len(h) == 32
    struct.pack_into("<I", h, 28, crc32_zlib(bytes(h[:28])))
    sec = bytearray(b"\xFF" * 4096)
    sec[0:32] = h
    sec[256:256 + len(payload)] = payload
    assert len(sec) == 4096
    return bytes(sec)


# ---------------------------------------------------------------------------
# Stages: builds, stack runs, flash runs
# ---------------------------------------------------------------------------

def host_neutral_render_check(base_app: Path, v3_app: Path, work: Path):
    """Compile host binaries of baseline prisme/engine.c and probe engine.c and compare
    FNV-1a PCM hashes across all 4 factory patches (filter on/off, K35/Ladder, VEL PM Mod,
    cutoff routes, bend & CC active) when v3 routes are OFF and FX mixes are 0."""
    work.mkdir(parents=True, exist_ok=True)
    tmpl = r"""
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "engine.c"
int main(void) {
    for (int slot = 0; slot < 4; slot++) {
        Patch p;
        factory(&p, slot);
#ifdef USE_V3_WRAP
        PatchV3 pv;
        v3_patch_from_v2(&pv, &p, "TEST");
        engine_init_v3(&pv);
#else
        engine_init(&p);
#endif
        engine_note(1, 60, 100); engine_note(2, 64, 90); engine_note(3, 67, 112); engine_note(4, 70, 72);
        engine_cc(1, 127); engine_bend(12000);
        int32_t lr[2 * 128];
        uint64_t h = 1469598103934665603ull;
        for (int b = 0; b < 300; b++) {
            if (b == 180) engine_note(1, 60, 0);
            if (b == 60) engine_set(&p); /* exercise engine_set path mid-note too */
            engine_render(lr, 128, 4096);
            for (int i = 0; i < 256; i++) { h ^= (uint32_t)lr[i]; h *= 1099511628211ull; }
        }
        engine_stop();
        printf("%d %016llx\n", slot, (unsigned long long)h);
    }
    return 0;
}
"""
    # For v3 build also verify engine_set_v3 mid-note via macro switch
    src_base = work / "neutral_base.c"
    src_v3 = work / "neutral_v3.c"
    src_base.write_text(tmpl)
    src_v3.write_text(tmpl.replace("if (b == 60) engine_set(&p); /* exercise engine_set path mid-note too */",
                                   "if (b == 60) { PatchV3 pv2; v3_patch_from_v2(&pv2, &p, \"TEST\"); engine_set_v3(&pv2); }"))
    bin_b = work / "neutral_base"
    bin_v = work / "neutral_v3"
    common = ["-std=c99", "-DPLAT_HOST", "-O2", "-ffp-contract=off", "-Wall", "-Wextra",
              "-Wno-unused-function", "-I" + str(BASE / "include")]
    run(["cc"] + common + ["-I" + str(base_app), src_base, "-lm", "-o", bin_b], cwd=work)
    run(["cc"] + common + ["-DUSE_V3_WRAP=1", "-I" + str(v3_app), src_v3, "-lm", "-o", bin_v], cwd=work)
    out_b = run([bin_b], cwd=work).stdout.strip().splitlines()
    out_v = run([bin_v], cwd=work).stdout.strip().splitlines()
    hb = [ln.split()[-1] for ln in out_b]
    hv = [ln.split()[-1] for ln in out_v]
    assert hb == hv, f"neutral render hashes differ: base={hb} v3={hv}"
    return {"slots_0_to_3_pcm_fnv1a_match": True, "hashes": hb,
            "note": "host engine.c comparison with v3 routes OFF, FX mixes 0, active filter/PM Mod/cutoff/CC/bend"}


def stage_builds(work: Path):
    work.mkdir(parents=True, exist_ok=True)
    res = {}
    # 1. base production unmodified v2
    b_base = copy_prisme(work / "base_prod")
    build_target(b_base, "base", work)
    base_sizes = static_sizes(b_base)
    res["base"] = base_sizes
    res["base_matches_1119be6_reference"] = (base_sizes["sizes"] == REF_BASE_SIZES)
    assert res["base_matches_1119be6_reference"], f"reference base sizes mismatch: {base_sizes['sizes']} != {REF_BASE_SIZES}"
    print(f"[target base v2] sizes={base_sizes['sizes']} matches_1119be6={res['base_matches_1119be6_reference']}", flush=True)

    # 2. v3 production probe
    b_v3 = copy_prisme(work / "v3_prod")
    patch_probe_app(b_v3, stack_instrument=False)
    build_target(b_v3, "v3", work)
    v3_sizes = static_sizes(b_v3)
    res["v3"] = v3_sizes
    res["neutral_render_host"] = host_neutral_render_check(b_base, b_v3, work / "neutral_check")
    print(f"[target v3 probe] sizes={v3_sizes['sizes']}", flush=True)
    assert v3_sizes["extra"]["pool_usable_above_spare"] > 0, "pool below BSP 8192 B spare rule"

    # static stack_depth.py on both ELFs (BSP tool, no source change)
    res["base_static_stack"] = static_stack_depth(b_base, work / "stack_base.json")
    res["v3_static_stack"] = static_stack_depth(b_v3, work / "stack_v3.json")
    print(f"[static stack] v2 main={res['base_static_stack'].get('main_static_bytes')} "
          f"v3 main={res['v3_static_stack'].get('main_static_bytes')}", flush=True)

    # 3. stack instrumented builds (crash_history=true in temp copies only)
    b_bs = copy_prisme(work / "base_stk")
    (b_bs / "fm1.toml").write_text((b_bs / "fm1.toml").read_text() + "\ncrash_history = true\n")
    build_target(b_bs, "base_stk", work)
    b_vs = copy_prisme(work / "v3_stk")
    patch_probe_app(b_vs, stack_instrument=True)
    build_target(b_vs, "v3_stk", work)
    res["base_stk_sizes"] = static_sizes(b_bs)["sizes"]
    res["v3_stk_sizes"] = static_sizes(b_vs)["sizes"]
    res["crash_history_overhead_bytes"] = {
        "ram": res["base_stk_sizes"]["ram"] - res["base"]["sizes"]["ram"],
        "flash": res["base_stk_sizes"]["flash"] - res["base"]["sizes"]["flash"],
        "ramtext": res["base_stk_sizes"]["ramtext"] - res["base"]["sizes"]["ramtext"],
    }
    print(f"[crash_history overhead] {res['crash_history_overhead_bytes']}", flush=True)

    res["_paths"] = {k: str(p) for k, p in
                     (("base", b_base), ("v3", b_v3), ("base_stk", b_bs), ("v3_stk", b_vs))}
    return res


# ---------------------------------------------------------------------------
# Stage 4a: stack high-water runs in fm1-live (strict mode)
# ---------------------------------------------------------------------------

CHORD_ON = "903c64904054904370904748"
CHORD_OFF = "803c00804000804300804700"


def stage_stack_runs(base_stk: Path, v3_stk: Path, v3_prod: Path, run_root: Path):
    run_root.mkdir(parents=True, exist_ok=True)
    # v2 heavy baseline: 4-voice chord, filter screens, knob turns, preset changes, CC1/bend.
    keys_base = ",".join([
        "1100:m" + CHORD_ON, "1150:e0:+5", "1200:FX", "1250:FX^", "1300:e0:+1",
        "1350:e2:+7", "1400:e3:-6", "1450:e4:+4", "1500:e5:+3", "1550:HOME", "1600:HOME^",
        "1700:e6:+1", "1750:mB0017F", "1800:mE07F7F", "1900:EDIT", "2000:e2:+8",
        "2200:ENV", "2300:LFO", "2400:GLO", "2500:e0:+1", "2600:e0:+1", "2700:HOME",
        "2800:SAVE", "2920:SAVE^",
        "3200:m" + CHORD_OFF, "3300:m" + CHORD_ON,
    ])
    # v3 heavy: load 128 patterns, stress preset with 12 routes + filter + FX forced on,
    # switch slots across groups, play chord, run concurrent multi-object SAVE, redraw screens.
    keys_v3 = ",".join([
        "1100:m" + CHORD_ON,
        "1120:mB0640B",          # CC 100 val 11: fill all 128 presets (marks all groups dirty)
        "1140:mB06701",          # CC 103 val 1: Ladder stress + 12 routes + FX forced on
        "1200:e2:+9", "1250:e3:-7", "1300:e4:+6", "1350:e5:+4",
        "1400:mB06914",          # CC 105 val 20: jump to slot 20 (group 1)
        "1420:mB06700",          # CC 103 val 0: K35 stress on slot 20 (touches group 1 too)
        "1500:mB06601",          # CC 102 (0x66): explicit multi-group SAVE while chord sounds + FX runs
        "1700:EDIT", "1750:FX", "1800:FX^", "1850:GLO", "1900:e0:+2", "1950:e0:+1",
        "2000:ENV", "2050:LFO", "2100:HOME", "2150:HOME^",
        "2300:mB0693C",          # CC 105 val 60: jump to slot 60 (group 3)
        "2320:mB06701",          # CC 103 on slot 60 (group 3 dirty)
        "2400:mB06607",          # CC 102: SAVE dirty groups while voices + FX active
        "2600:HOME", "2700:m" + CHORD_OFF, "2750:m" + CHORD_ON,
        "2900:mB06500",          # CC 101? CC 101 is group fill (val & 7) -> fill group 0
        "2950:mB06601",          # CC 102: another SAVE
        "3100:mE07F7F", "3150:mB0017F", "3200:SEL", "3220:SEL^",
    ])

    def one(which, app, keys):
        flash = run_root / f"flash_{which}.bin"
        flash.unlink(missing_ok=True)
        r = run_live(app, run_root, f"live_{which}", flash, 4500, keys=keys, strict=True)
        syms = elf_syms(app / "build/prisme.elf")
        nsyms = elf_syms(app / "build/prisme.elf")
        ram = r["ram"]
        st = stack_metrics(ram, nsyms)
        fm1_ms = read_ram_u32(ram, syms, "fm1_ms")
        maxisr = read_ram_u32(ram, syms, "fm1b_dbg", 8)
        xruns = read_ram_u32(ram, syms, "audio_xruns")
        info = {
            "strict": True, "emulated_ms_target": 4500, "fm1_ms_final": fm1_ms,
            "audioFrames": r["bench"].get("audioFrames"),
            "starvedHalves": r["bench"].get("starvedHalves"), "xruns": xruns,
            "maxISR_us": maxisr, "maxISR_pct": round(maxisr * 0.0441 / 128 * 100, 2),
            "flash_ops_reported": r["flash_ops"],
            "stack": st,
            "wall_s": r["wall_s"],
        }
        if which == "v3_stk":
            info["v3_save_calls"] = read_ram_i32(ram, syms, "v3_save_calls")
            info["v3_save_ok"] = read_ram_i32(ram, syms, "v3_save_ok")
            info["v3_save_err"] = read_ram_i32(ram, syms, "v3_save_err")
            info["v3_fx_calls"] = read_ram_u32(ram, syms, "v3_fx_calls")
            info["probe_bad_patch"] = read_ram_i32(ram, syms, "v3_probe_bad_patch")
            b = extract_bank(ram, syms)
            info["bank_dirty_after_save"] = b["dirty"]
        return info

    with ThreadPoolExecutor(max_workers=2) as ex:
        fb = ex.submit(one, "base_stk", base_stk, keys_base)
        fv = ex.submit(one, "v3_stk", v3_stk, keys_v3)
        out = {"base_stk": fb.result(), "v3_stk": fv.result()}

    v = out["v3_stk"]
    # Assertions: no faults (strict run completed to end of bench_ms), no missed blocks,
    # SAVEs executed and succeeded, stacks below BSP ceilings with margin.
    assert v["starvedHalves"] == 0 and v["xruns"] == 0, f"v3 stack run audio xruns: {v}"
    assert v["v3_save_calls"] >= 3 and v["v3_save_ok"] >= 3 and v["v3_save_err"] == 0, f"v3 SAVEs failed: {v}"
    assert v["v3_fx_calls"] > 1000 and v["probe_bad_patch"] == 0, f"FX/mod probe issue: {v}"
    assert v["stack"]["main_used_bytes"] is not None and v["stack"]["irq_used_bytes"] is not None
    main_budget = 24320
    irq_budget = 7936
    assert v["stack"]["main_used_bytes"] < main_budget * 0.8, f"main stack tight: {v['stack']}"
    assert v["stack"]["irq_used_bytes"] < irq_budget * 0.8, f"irq stack tight: {v['stack']}"
    assert v["stack"]["cpu1_margin_above_guard_bytes"] > 200, f"CPU1 stack tight: {v['stack']}"
    out["summary_note"] = (
        "Stack peaks measured on v3_stk probe (includes placeholder chorus+plate DSP forced ON and 12 routes; "
        "not a lot-13/14 final CPU certification). crash_history adds RAM/flash measured separately."
    )
    print(f"[stack v3_stk] main={v['stack']['main_used_bytes']}/{main_budget} B, "
          f"irq={v['stack']['irq_used_bytes']}/{irq_budget} B, "
          f"cpu1_margin_above_guard={v['stack']['cpu1_margin_above_guard_bytes']} B, "
          f"maxISR_us={v['maxISR_us']} ({v['maxISR_pct']}%)", flush=True)
    print(f"[stack base_stk] main={out['base_stk']['stack']['main_used_bytes']}/{main_budget} B, "
          f"irq={out['base_stk']['stack']['irq_used_bytes']}/{irq_budget} B, "
          f"cpu1_margin_above_guard={out['base_stk']['stack']['cpu1_margin_above_guard_bytes']} B", flush=True)
    return out


# ---------------------------------------------------------------------------
# Host reference tool for byte-exact migration cross-checks
# ---------------------------------------------------------------------------

HOST_FIXTURE_C = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.c"
#include "budget_v3.h"

static uint8_t bank_raw[4096];
static int bank_len;
static int save_calls;

static int m_load(uint32_t obj, void *dst, uint32_t max)
{
    if (obj != V3_OBJ_BANK || bank_len <= 0) return -1;
    uint32_t n = (uint32_t)bank_len < max ? (uint32_t)bank_len : max;
    memcpy(dst, bank_raw, n);
    return (int)n;
}
static int m_size(uint32_t obj)
{
    if (obj != V3_OBJ_BANK || bank_len <= 0) return -1;
    return bank_len;
}
static int m_head(uint32_t obj, void *dst, uint32_t n)
{
    if (obj != V3_OBJ_BANK || bank_len <= 0 || bank_len < (int)n) return -1;
    memcpy(dst, bank_raw, n);
    return (int)n;
}
static int m_save(uint32_t obj, const void *src, uint32_t len)
{
    (void)obj; (void)src; (void)len;
    save_calls++;
    return -9;
}

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 3;
    bank_len = (int)fread(bank_raw, 1, sizeof bank_raw, f);
    fclose(f);
    V3Bank b;
    static const V3StoreIO io = {m_load, m_size, m_head, m_save};
    int kind = v3_bank_load(&b, &io);
    if (!v3_bank_ram_valid(&b)) { fprintf(stderr, "invalid RAM after load\n"); return 4; }
    if (save_calls != 0) { fprintf(stderr, "implicit write during load!\n"); return 5; }
    uint8_t out[17536 + 4];
    for (int g = 0; g < 8; g++)
        memcpy(out + g * 16 * 137, b.group[g].p, 16 * 137);
    memcpy(out + 17536, b.extcc, 4);
    FILE *o = fopen(argv[2], "wb");
    if (!o) return 6;
    fwrite(out, 1, sizeof out, o);
    fclose(o);
    printf("%d %d %d %d %d %d %d\n", kind, b.migrated, b.dirty, b.degraded,
           b.group_dirty, b.extcc[0], b.extcc[3]);
    return 0;
}
'''


def build_host_fixture(work: Path) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    ref_app = copy_prisme(work / "ref")  # reference 1119be6 engine.c/engine.h + budget_v3.h
    src = ref_app / "host_fixture.c"     # inside ref_app: quote-includes resolve to reference only
    src.write_text(HOST_FIXTURE_C)
    binp = work / "host_fixture"
    run(["cc", "-std=c99", "-DPLAT_HOST", "-O2", "-ffp-contract=off", "-Wall", "-Wextra", "-Werror",
         "-I" + str(ref_app), "-I" + str(BASE / "include"),
         src, "-lm", "-o", binp], cwd=work)
    return binp


def make_v1_payload() -> bytes:
    lo17 = [-100, 0, 0, -100, 0, 0, 0, 0, 0, -99, 0, 0, 0, 0, 0, 0, 0]
    hi17 = [100, 12, 100, 100, 12, 4, 5, 100, 18, 99, 100, 100, 100, 100, 100, 3, 1]
    b = bytearray(struct.pack("<I", 0x50525301))
    for k in range(4):
        for j in range(17):
            span = hi17[j] - lo17[j] + 1
            for i in range(4):
                v = lo17[j] + ((k * 71 + j * 37 + i * 13 + 5) % span)
                b += struct.pack("<b", v)
    assert len(b) == 276
    return bytes(b)


def patch3_valid_bytes(p: bytes) -> bool:
    assert len(p) == 137
    minimum = [-100, 0, 0, -100, 0, 0, 0, 0, 0, -99, 0, 0, 0, 0, 0, 0, 0, 0, -100]
    maximum = [100, 12, 100, 100, 12, 4, 5, 100, 18, 99, 100, 100, 100, 100, 100, 3, 1, 18, 100]
    gmin = [0, 0, 0, 0, 0, 0, 0, 0, 0, -100, -100, -100, -100, 0, 0, 0, 0, 0, 0, 0, 0]
    gmax = [1, 1, 100, 100, 100, 18, 18, 18, 18, 100, 100, 100, 100, 2, 1, 1, 1, 100, 100, 48, 15]
    v = struct.unpack_from("<76b", p, 0)
    g = struct.unpack_from("<21b", p, 76)
    for j in range(19):
        for i in range(4):
            x = v[j * 4 + i]
            if not (minimum[j] <= x <= maximum[j]):
                return False
            if j == 17 and not (x == 0 or 5 <= x <= 18):
                return False
    for j in range(21):
        if not (gmin[j] <= g[j] <= gmax[j]):
            return False
        if 5 <= j <= 8 and not (g[j] == 0 or 5 <= g[j] <= 18):
            return False
    msrc = struct.unpack_from("<12b", p, 97)
    mdepth = struct.unpack_from("<12b", p, 109)
    for r in range(3):
        lim = 24 if r == 0 else 100
        for i in range(4):
            s = msrc[r * 4 + i]
            d = mdepth[r * 4 + i]
            if not (s == 0 or 5 <= s <= 18):
                return False
            if not (-lim <= d <= lim):
                return False
    fx = p[121:129]
    if any(c < 0 or c > 100 for c in fx):
        return False
    name = p[129:137]
    return all(0x20 <= c <= 0x7E for c in name)


def boundary_cuts_for(total_ops: int):
    """Critical cut points: first erase/first pages, each 11-op group commit header (11*k)
    and following op (11*k + 1: next group erase or manifest erase), and the manifest's own
    last 3 ops (erase at total_ops-2, payload page at total_ops-1, commit header at total_ops)."""
    b = {1, 2, 3, total_ops - 2, total_ops - 1, total_ops}
    k = 11
    while k <= total_ops:
        b.add(k)
        b.add(k + 1)
        k += 11
    return sorted(x for x in b if 1 <= x <= total_ops)


def stage_flash_runs(v3_app: Path, base_app: Path, run_root: Path, quick=False):
    run_root.mkdir(parents=True, exist_ok=True)
    syms = elf_syms(v3_app / "build/prisme.elf")
    fixture = build_host_fixture(run_root / "host_fixture_build")
    out = {}

    # 0. Obtain genuine 1 MiB chip flash image from v3 build without store writes.
    seed_base_flash = run_root / "seed_base_flash.bin"
    seed_base_flash.unlink(missing_ok=True)
    r0 = run_live(v3_app, run_root, "seed_empty_boot", seed_base_flash, 2200, keys=None)
    assert r0["flash_ops"] == 0, f"empty flash boot wrote flash: {r0['flash_ops']}"
    b0 = extract_bank(r0["ram"], syms)
    assert read_ram_i32(r0["ram"], syms, "v3_load_kind") == 0 and b0["degraded"] == 0
    assert b0["extcc"] == bytes([1, 2, 11, 64])
    for s in range(128):
        assert patch3_valid_bytes(b0["presets"][s * 137:(s + 1) * 137]), f"slot {s} invalid default"
    # All group sectors and OBJ_BANK pair still 0xFF in raw chip flash file.
    fb0 = seed_base_flash.read_bytes()
    assert all(x == 0xFF for x in fb0[0x97000:0xB7000]) and all(x == 0xFF for x in fb0[0xFC000:0xFE000])
    out["empty_boot"] = {"flash_ops": r0["flash_ops"], "load_kind": 0, "all_128_valid": True,
                         "extcc_default": list(b0["extcc"])}

    # 1. Legacy v1 and v2 banks at OBJ_BANK 0xFC000: migration without implicit writes, byte-exact vs host.
    cal_payload = bytes([0x50, 0x4E, 0x41, 0x35] + [i % 14 for i in range(14)] + [i % 7 for i in range(7)] + [1] * 7)
    cal_payload = cal_payload[:32]
    assert len(cal_payload) == 32
    legacy_cases = {}
    for tag, payload, exp_kind in (("v1", make_v1_payload(), 2),):
        flash_in = run_root / f"{tag}_in.bin"
        img = bytearray(seed_base_flash.read_bytes())
        # Seed calibration at OBJ_PANEL 0xDC000 and sentinel in OBJ_BLE 0xDE000
        img[0xDC000:0xDD000] = make_store_sector(1, 1, cal_payload, slot=0)
        img[0xDE000:0xE0000] = bytes((i * 13 + 7) & 0xFF for i in range(8192))
        # OBJ_BANK copy A at 0xFC000 seq 1
        img[0xFC000:0xFD000] = make_store_sector(0, 1, payload, slot=0)
        # Also v1 bad-domain variant tested separately below
        assert len(img) == 0x100000, len(img)
        flash_in.write_bytes(img)
        raw_fixture = run_root / f"{tag}_raw.bin"
        raw_fixture.write_bytes(payload)
        exp_bin = run_root / f"{tag}_expected.bin"
        hr = run([fixture, raw_fixture, exp_bin], cwd=run_root)
        expected_17540 = exp_bin.read_bytes()
        assert len(expected_17540) == 17540
        r = run_live(v3_app, run_root, f"{tag}_boot_migrate", flash_in, 2200, keys=None)
        b = extract_bank(r["ram"], syms)
        assert r["flash_ops"] == 0 and read_ram_i32(r["ram"], syms, "v3_load_kind") == exp_kind
        assert (b["presets"] + b["extcc"]) == expected_17540, "target migrated bank differs from host reference"
        assert b["migrated"] == 1 and b["degraded"] == 0 and b["dirty"] == 0
        after_img = flash_in.read_bytes()
        sha_before, sha_after = hashlib.sha256(img).hexdigest(), hashlib.sha256(after_img).hexdigest()
        assert sha_before == sha_after, "flash image modified during migration load!"
        legacy_cases[tag] = {
            "flash_ops_on_boot": r["flash_ops"], "load_kind": exp_kind, "migrated_flag": b["migrated"],
            "flash_sha256_unchanged": sha_before == sha_after,
            "presets_extcc_match_host_reference_bytes": len(expected_17540),
            "sha256": sha_after,
        }
        # Explicit SAVE via real SAVE button on v1 migration; verify A/B sectors and legacy copy A
        r_save = run_live(v3_app, run_root, f"{tag}_save_button", flash_in, 6000,
                          keys="1500:SAVE,1620:SAVE^")
        ram_s = r_save["ram"]
        assert read_ram_i32(ram_s, syms, "v3_save_ok") >= 1, f"SAVE button failed: {ram_s and r_save['stdout'][-500:]}"
        b_saved = extract_bank(ram_s, syms)
        post_img = flash_in.read_bytes()
        changed_sectors = []
        for s in range(0x100000 // 0x1000):
            a0, a1 = s * 0x1000, (s + 1) * 0x1000
            if post_img[a0:a1] != img[a0:a1]:
                changed_sectors.append(a0)
        allowed_sectors = {0xA7000 + 0x2000 * g for g in range(8)} | {0xFD000}
        assert set(changed_sectors) == allowed_sectors, f"unexpected sectors changed on SAVE: {[hex(x) for x in changed_sectors]}"
        assert post_img[0xFC000:0xFD000] == img[0xFC000:0xFD000], "legacy OBJ_BANK sector A overwritten!"
        assert post_img[0xDC000:0xDE000] == img[0xDC000:0xDE000], "OBJ_PANEL calibration sector touched!"
        assert post_img[0xDE000:0xE0000] == img[0xDE000:0xE0000], "OBJ_BLE sector touched!"
        # Validate storage.c commit headers (type, len, seq, hcrc, payload crc) in Python
        parsed_hdrs = []
        for sec_base in sorted(changed_sectors):
            sec = post_img[sec_base:sec_base + 4096]
            magic, typ, slot, seq, ln, crc, r0_, r1_, hcrc = struct.unpack("<IHHIIIIII", sec[:32])
            assert magic == 0x30583058 and crc32_zlib(sec[:28]) == hcrc and crc32_zlib(sec[256:256 + ln]) == crc
            parsed_hdrs.append({"sector": hex(sec_base), "type": typ, "slot": slot, "seq": seq, "len": ln})
            if sec_base != 0xFD000:
                assert typ in range(11, 19) and ln == 2208
            else:
                assert typ == 0 and ln == 52 and seq >= 2
        # Clean reboot from saved flash: all 128 presets and CCs load byte-exact, zero flash writes
        r_re = run_live(v3_app, run_root, f"{tag}_reboot_after_save", flash_in, 2200, keys=None)
        b_re = extract_bank(r_re["ram"], syms)
        assert r_re["flash_ops"] == 0 and read_ram_i32(r_re["ram"], syms, "v3_load_kind") == 3
        assert b_re["presets"] + b_re["extcc"] == b_saved["presets"] + b_saved["extcc"]
        assert not b_re["degraded"]
        legacy_cases[tag]["explicit_save"] = {
            "flash_ops_reported": r_save["flash_ops"], "changed_sector_count": len(changed_sectors),
            "changed_sectors": [hex(x) for x in changed_sectors],
            "legacy_sector_A_preserved": True, "panel_and_ble_untouched": True,
            "headers": parsed_hdrs,
            "reboot_flash_ops": r_re["flash_ops"], "reboot_128_presets_and_cc_byte_exact": True,
        }
    out["legacy_migration"] = legacy_cases

    # Also v2 legacy bank (396 B) via fixture-generated v2 from migrated v1? Build v2 raw via small host C call:
    # Use host_fixture variant not needed: v2 bank = build with C helper? Add quick C one-off through cc in run_root.
    v2_ref_app = copy_prisme(run_root / "v2_ref")
    v2gen_c = v2_ref_app / "v2gen.c"
    v2gen_c.write_text('#include <stdio.h>\n#include "engine.c"\nint main(void){Bank b;bank_defaults(&b);'
                       'b.slot[1].v[INDEX][0]=41;b.extcc[0]=14;b.extcc[3]=119;'
                       'fwrite(&b,1,sizeof b,stdout);return 0;}\n')
    v2gen_bin = run_root / "v2gen"
    run(["cc", "-std=c99", "-DPLAT_HOST", "-O2", "-I" + str(v2_ref_app),
         "-I" + str(BASE / "include"), v2gen_c, "-lm", "-o", v2gen_bin], cwd=run_root)
    v2_payload = subprocess.check_output([str(v2gen_bin)])
    assert len(v2_payload) == 396
    flash_v2 = run_root / "v2_in.bin"
    img2 = bytearray(seed_base_flash.read_bytes())
    img2[0xFC000:0xFD000] = make_store_sector(0, 1, v2_payload, slot=0)
    assert len(img2) == 0x100000
    flash_v2.write_bytes(img2)
    (run_root / "v2_raw.bin").write_bytes(v2_payload)
    run([fixture, run_root / "v2_raw.bin", run_root / "v2_expected.bin"], cwd=run_root)
    exp_v2 = (run_root / "v2_expected.bin").read_bytes()
    r_v2 = run_live(v3_app, run_root, "v2_boot_migrate", flash_v2, 2200, keys=None)
    bv2 = extract_bank(r_v2["ram"], syms)
    assert r_v2["flash_ops"] == 0 and read_ram_i32(r_v2["ram"], syms, "v3_load_kind") == 1
    assert (bv2["presets"] + bv2["extcc"]) == exp_v2 and bv2["extcc"] == bytes([14, 2, 11, 119])
    assert flash_v2.read_bytes() == bytes(img2), "v2 flash modified on migration!"
    out["v2_migration"] = {"flash_ops_on_boot": r_v2["flash_ops"], "load_kind": 1,
                           "extcc_preserved": [14, 2, 11, 119], "flash_unchanged": True}

    # 2. Power-cut sweep on pi32v2 with FM1_FLASH_CUT at every flash erase/program op of SAVE.
    # Prepare warm S0: from current flash_in (now holds committed v1 SAVE in set 1), run a second SAVE
    # of new pattern so set 0 is also populated and OBJ_BANK A/B both hold v3 manifests.
    s0_flash = run_root / "warm_s0.bin"
    shutil.copy2(flash_in, s0_flash)
    edit_keys_s0 = "1200:mB06413,1260:mB06601"  # CC100 val 19 (fill all groups), CC102 val 1 (SAVE)
    r_setup = run_live(v3_app, run_root, "warm_s0_setup", s0_flash, 6000, keys=edit_keys_s0)
    assert read_ram_i32(r_setup["ram"], syms, "v3_save_ok") >= 1
    # Clean boot from s0_flash to get canonical S0 loaded state and verify 0 flash ops on boot
    r_s0boot = run_live(v3_app, run_root, "warm_s0_clean_boot", s0_flash, 2200, keys=None)
    assert r_s0boot["flash_ops"] == 0
    s0_user = (lambda b: b["presets"] + b["extcc"])(extract_bank(r_s0boot["ram"], syms))
    s0_bytes = s0_flash.read_bytes()

    scenarios = {
        "full_8_groups": {
            # Edit all groups with seed 29 + change CC -> SAVE (CC 102 at t=1260 ms)
            "keys": "1200:mB0641D,1260:mB06601",
        },
        "two_groups_0_7": {
            "keys": "1200:mB06500,1215:mB06507,1235:mB06601",  # CC101 group 0, CC101 group 7, SAVE
        },
    }
    cut_results = {}
    cuts_by_scenario = {}
    for sc_name, sc in scenarios.items():
        # Uncut reference run on a copy of s0_flash to count total flash ops and get S1 canonical loaded user bytes
        uncut_flash = run_root / f"{sc_name}_uncut_flash.bin"
        shutil.copy2(s0_flash, uncut_flash)
        r_unc = run_live(v3_app, run_root, f"{sc_name}_uncut", uncut_flash, 6000, keys=sc["keys"])
        total_ops = r_unc["flash_ops"]
        # Clean boot from uncut flash -> canonical S1 user bytes (in case session headers differ)
        r_s1boot = run_live(v3_app, run_root, f"{sc_name}_uncut_reboot_check", uncut_flash, 2200, keys=None)
        assert r_s1boot["flash_ops"] == 0 and r_s1boot["flash_ops"] == 0
        s1_user = (lambda b: b["presets"] + b["extcc"])(extract_bank(r_s1boot["ram"], syms))
        assert s1_user != s0_user

        # Choose cut points: full sweep, or stride-4 PLUS all critical boundaries in quick mode.
        boundaries = boundary_cuts_for(total_ops)
        if quick:
            cuts = sorted(set(range(1, total_ops + 1, 4)) | set(boundaries))
        else:
            cuts = list(range(1, total_ops + 1))
        cuts = sorted(set(cuts))
        assert all(1 <= c <= total_ops for c in cuts)
        assert set(boundaries).issubset(set(cuts))
        cuts_by_scenario[sc_name] = list(cuts)

        cut_dir = run_root / f"{sc_name}_cuts"
        cut_dir.mkdir(exist_ok=True)

        def one_cut(c):
            cf = cut_dir / f"cut_{c}_flash.bin"
            shutil.copy2(s0_flash, cf)
            rc = run_live(v3_app, run_root, f"{sc_name}_cut_{c}_run1", cf, 6000,
                          keys=sc["keys"], cut=c)
            # Reboot from post-cut flash without keys (no SAVE) -> must load S0 exactly, zero writes
            rr = run_live(v3_app, run_root, f"{sc_name}_cut_{c}_reboot", cf, 2200, keys=None)
            ok_nowrite = (rr["flash_ops"] == 0)
            rb_user = (lambda b: b["presets"] + b["extcc"])(extract_bank(rr["ram"], syms))
            ok_s0 = (rb_user == s0_user)
            # Strictness: bank not degraded, kind != 0 (never fell back to factory on committed bank)
            kind_re = read_ram_i32(rr["ram"], syms, "v3_load_kind")
            deg = extract_bank(rr["ram"], syms)["degraded"]
            return {"cut": c, "ok_nowrite": ok_nowrite, "ok_s0": ok_s0, "kind": kind_re,
                    "degraded": deg, "run1_rc_returned_error": (read_ram_i32(rc["ram"], syms, "v3_save_rc") < 0),
                    "post_cut_flash_file": str(cf)}

        with ThreadPoolExecutor(max_workers=6) as ex:
            cut_list = list(ex.map(one_cut, cuts))

        generated_cut_files = {x["cut"]: x["post_cut_flash_file"] for x in cut_list}
        assert set(generated_cut_files.keys()) == set(cuts)
        assert all(Path(generated_cut_files[c]).is_file() for c in cuts), "missing generated post-cut flash file"

        n_ok_s0 = sum(1 for x in cut_list if x["ok_s0"])
        n_nowrite = sum(1 for x in cut_list if x["ok_nowrite"])
        n_err = sum(1 for x in cut_list if x["run1_rc_returned_error"])
        bad = [x for x in cut_list if not (x["ok_s0"] and x["ok_nowrite"] and x["degraded"] == 0 and x["kind"] != 0)]
        assert not bad, f"{sc_name}: {len(bad)} power cuts failed recovery, first: {bad[:3]}"

        # Recovery SAVE + reboot only on cuts that were ACTUALLY generated above.
        rec_candidates = list(cuts) if len(cuts) <= 16 else sorted(set(
            boundaries + cuts[::max(1, len(cuts) // 20)]
        ))
        rec_cuts = sorted(set(rec_candidates) & set(generated_cut_files.keys()))
        assert set(rec_cuts).issubset(set(cuts))
        assert all(Path(generated_cut_files[c]).is_file() for c in rec_cuts)

        def one_recovery(c):
            # Copy only a verified-generated post-cut flash from one_cut above.
            assert c in generated_cut_files
            cf_post = Path(generated_cut_files[c])
            assert cf_post.is_file(), f"recovery input flash missing: {cf_post}"
            rec_flash = cut_dir / f"rec_{c}_flash.bin"
            shutil.copy2(cf_post, rec_flash)
            r_rec_save = run_live(v3_app, run_root, f"{sc_name}_cut_{c}_recsave", rec_flash, 6000,
                                  keys=sc["keys"])
            r_rec_boot = run_live(v3_app, run_root, f"{sc_name}_cut_{c}_recboot", rec_flash, 2200, keys=None)
            rb = (lambda b: b["presets"] + b["extcc"])(extract_bank(r_rec_boot["ram"], syms))
            return {"cut": c, "rec_save_ops": r_rec_save["flash_ops"],
                    "reboot_loads_S1": (rb == s1_user), "boot_flash_ops": r_rec_boot["flash_ops"]}

        with ThreadPoolExecutor(max_workers=6) as ex:
            rec_list = list(ex.map(one_recovery, rec_cuts))
        bad_rec = [x for x in rec_list if not (x["reboot_loads_S1"] and x["boot_flash_ops"] == 0)]
        assert not bad_rec, f"{sc_name}: recovery after cut failed: {bad_rec[:3]}"

        cut_results[sc_name] = {
            "quick_mode": bool(quick),
            "clean_total_flash_ops": total_ops,
            "cuts_tested": len(cuts),
            "cut_indices": cuts,
            "boundary_cut_indices": boundaries,
            "cuts_loading_exact_S0_on_reboot": n_ok_s0,
            "cuts_with_zero_recovery_boot_writes": n_nowrite,
            "run1_save_reported_error_after_cut": n_err,
            "recovery_cut_indices": rec_cuts,
            "recovery_indices_subset_of_generated_cuts": set(rec_cuts).issubset(set(cuts)),
            "recovery_resave_and_reboot_checked": len(rec_list),
            "recovery_all_loaded_exact_S1": len(bad_rec) == 0,
            "uncut_loads_S1": (extract_bank(r_s1boot["ram"], syms)["presets"] + extract_bank(r_s1boot["ram"], syms)["extcc"]) == s1_user,
        }
        print(f"[target flash cut {sc_name}] ops={total_ops}, {len(cuts)} cuts all -> S0 exact & 0 boot writes; "
              f"{len(rec_list)} recovery re-SAVEs -> S1 exact", flush=True)

    # Strict-mode subset on full_8_groups: drawn from the SAME generated cut indices
    # (FM1_STRICT timing/alignment model active); each run copies fresh s0_flash itself.
    full_cuts_set = set(cuts_by_scenario["full_8_groups"])
    full_total = cut_results["full_8_groups"]["clean_total_flash_ops"]
    strict_priority = [1, 2, 3, 11, 12, 22, 44, 77, 88, full_total - 2, full_total - 1, full_total]
    strict_cuts = sorted(set(c for c in strict_priority if 1 <= c <= full_total) & full_cuts_set)
    assert len(strict_cuts) >= 6 and set(strict_cuts).issubset(full_cuts_set)

    def one_strict(c):
        assert c in full_cuts_set
        sc_dir = run_root / "full_8_groups_cuts"
        sc_dir.mkdir(exist_ok=True)
        cf = sc_dir / f"strict_cut_{c}_flash.bin"
        shutil.copy2(s0_flash, cf)
        sc = scenarios["full_8_groups"]
        run_live(v3_app, run_root, f"strict_cut_{c}_run1", cf, 6000, keys=sc["keys"], strict=True, cut=c)
        rr = run_live(v3_app, run_root, f"strict_cut_{c}_reboot", cf, 2200, keys=None, strict=True)
        b_re = extract_bank(rr["ram"], syms)
        rb = b_re["presets"] + b_re["extcc"]
        return {"cut": c, "loaded_s0": (rb == s0_user), "zero_boot_writes": (rr["flash_ops"] == 0),
                "degraded": b_re["degraded"], "kind": read_ram_i32(rr["ram"], syms, "v3_load_kind")}
    with ThreadPoolExecutor(max_workers=6) as ex:
        strict_list = list(ex.map(one_strict, strict_cuts))
    strict_all_ok = all(x["loaded_s0"] and x["zero_boot_writes"] and x["degraded"] == 0 and x["kind"] != 0
                        for x in strict_list)
    assert strict_all_ok, f"strict cut subset failed: {[x for x in strict_list if not x['loaded_s0']]}"
    cut_results["strict_mode_cut_subset"] = {
        "cuts": strict_cuts,
        "subset_of_generated_full_cuts": set(strict_cuts).issubset(full_cuts_set),
        "results": strict_list,
        "all_passed": strict_all_ok,
    }
    out["power_cut_sweeps"] = cut_results
    return out


# ---------------------------------------------------------------------------
# Stage 5: Web (Node WASM harness + real Chrome CDP) via tools/budget_v3_web.mjs
# ---------------------------------------------------------------------------

def stage_web(work: Path, v3_prod_app: Path, skip_chrome=False):
    web_work = work / "web"
    web_work.mkdir(parents=True, exist_ok=True)
    # 1. Build WASM for v3 probe in an isolated copy WITH app_worklet.js/app.js probe parts.
    app_probe = copy_prisme(web_work / "v3_web_probe")
    patch_probe_app(app_probe, stack_instrument=False)
    build_target(app_probe, "v3_web_probe", web_work, web=True)

    # 2. Build a clean isolated copy (no probe worklet/page parts) for the unmodified
    #    standalone packager path (real tools/standalone.py producing standalone HTML).
    app_plain = copy_prisme(web_work / "v3_web_plain")
    patch_probe_app(app_plain, stack_instrument=False)
    build_target(app_plain, "v3_web_plain", web_work, web=True)

    # Pack standalone HTML into temp dir using unmodified tools/standalone.py via symlinked cwd:
    # standalone.py reads .upstream/fm1-base, prisme/build/emu, prisme/web/words and writes PRISME.html in cwd.
    pack_root = web_work / "pack"
    if pack_root.exists():
        raise RuntimeError(f"refusing pre-existing pack directory (no rmtree): {pack_root}")
    (pack_root / "prisme" / "build").mkdir(parents=True, exist_ok=False)
    (pack_root / "prisme" / "web").mkdir(parents=True, exist_ok=True)
    (pack_root / ".upstream").symlink_to(ROOT / ".upstream", target_is_directory=True)
    (pack_root / "prisme" / "build" / "emu").symlink_to(app_plain / "build" / "emu", target_is_directory=True)
    (pack_root / "prisme" / "web" / "words").symlink_to(app_plain / "web" / "words", target_is_directory=True)
    (pack_root / "prisme" / "build" / "gen").symlink_to(app_plain / "build" / "gen", target_is_directory=True)
    # Use reference 1119be6 tools/standalone.py so historical probe checks stock page behavior
    # on reference (isolated from Lot 11's v3 loadStore filter in working-tree standalone.py).
    ref_packager = work / "standalone_ref_1119.py"
    ref_packager.write_bytes(git_show_bytes("tools/standalone.py"))
    run([PY, ref_packager], cwd=pack_root, timeout=120)
    standalone_html = pack_root / "PRISME.html"
    assert standalone_html.is_file() and sha256(standalone_html) != sha256(ROOT / "PRISME.html")

    v2_ref_app = copy_prisme(web_work / "v2_ref")
    v2gen_c = v2_ref_app / "v2gen.c"
    v2gen_c.write_text('#include <stdio.h>\n#include "engine.c"\nint main(void){Bank b;bank_defaults(&b);'
                       'b.slot[1].v[INDEX][0]=41;b.extcc[0]=7;b.extcc[1]=22;b.extcc[2]=64;b.extcc[3]=119;'
                       'fwrite(&b,1,sizeof b,stdout);return 0;}\n')
    v2gen_bin = web_work / "v2gen"
    run(["cc", "-std=c99", "-DPLAT_HOST", "-O2", "-I" + str(v2_ref_app),
         "-I" + str(BASE / "include"), v2gen_c, "-lm", "-o", v2gen_bin], cwd=web_work)
    import base64
    v1_bytes = make_v1_payload()
    v2_bytes = subprocess.check_output([str(v2gen_bin)])
    inputs = {"v1_b64": base64.b64encode(v1_bytes).decode(), "v2_b64": base64.b64encode(v2_bytes).decode(),
              "v2_extcc": [7, 22, 64, 119]}
    inputs_path = web_work / "web_inputs.json"
    inputs_path.write_text(json.dumps(inputs))

    env = {**os.environ, "BUDGET_V3_WORK": str(web_work), "SKIP_CHROME": "1" if skip_chrome else "0",
           "BUDGET_V3_WEB_INPUTS": str(inputs_path)}
    r = run(["node", ROOT / "tools/budget_v3_web.mjs", str(app_probe / "build/emu"),
             str(standalone_html)], cwd=web_work, env=env, timeout=300)
    print("[web] " + r.stdout.strip(), flush=True)
    # Parse last JSON line printed by budget_v3_web.mjs
    jline = [ln for ln in r.stdout.splitlines() if ln.startswith("BUDGET_V3_WEB_JSON:")]
    assert jline, f"missing JSON result from budget_v3_web.mjs: {r.stdout[-2000:]}"
    return json.loads(jline[-1][len("BUDGET_V3_WEB_JSON:"):])


REPO_ROOT_RESOLVED = ROOT.resolve()


def _assert_work_outside_forbidden(resolved: Path):
    if resolved == REPO_ROOT_RESOLVED or resolved.is_relative_to(REPO_ROOT_RESOLVED):
        raise SystemExit(f"refusing --work inside repository (repo root and descendants refused): {resolved}")
    if resolved == Path(resolved.anchor):
        raise SystemExit(f"refusing --work at filesystem root: {resolved}")
    if resolved == Path.home().resolve():
        raise SystemExit(f"refusing --work at user home directory: {resolved}")


def prepare_work_dir(raw: str):
    """Validate --work BEFORE any mkdir or rmtree; returns (resolved_work, created_by_run).

    - raw argument itself must not be a symlink;
    - resolved path must be outside repo (repo root and all descendants refused), not '/' or $HOME;
    - if pre-existing, must be an empty, writable, non-symlink directory (non-empty -> refused
      before any mkdir/rmtree or write anywhere);
    - if non-existent, created with parents=True, exist_ok=False.
    """
    p = Path(raw).expanduser()
    if p.is_symlink():
        raise SystemExit(f"refusing --work symlink argument: {p}")
    resolved = p.resolve()
    _assert_work_outside_forbidden(resolved)
    if resolved.exists():
        if not resolved.is_dir():
            raise SystemExit(f"refusing --work: existing path is not a directory: {resolved}")
        if any(resolved.iterdir()):
            raise SystemExit(f"refusing --work: pre-existing directory is non-empty (nothing deleted or written): {resolved}")
        if not os.access(resolved, os.W_OK | os.X_OK):
            raise SystemExit(f"refusing --work: pre-existing empty directory is not writable: {resolved}")
        return resolved, False
    resolved.mkdir(parents=True, exist_ok=False)
    return resolved, True


def selftest_work_safety():
    """Pure temporary-directory tests of --work refusal rules (creates nothing in the repo)."""
    base = Path(tempfile.mkdtemp(prefix="prisme-v3-work-safety-")).resolve()
    _assert_work_outside_forbidden(base)
    results = []

    def expect_refusal(label, raw):
        raised = False
        try:
            prepare_work_dir(str(raw))
        except SystemExit:
            raised = True
        results.append({"case": label, "refused": raised})
        assert raised, f"expected refusal for {label}: {raw}"

    try:
        # 1. Repository root and repository descendants (non-existent path must NOT be created).
        expect_refusal("repo_root", ROOT)
        dummy_inside = ROOT / "prisme" / "build" / "budget_v3_forbidden_selftest_path"
        assert not dummy_inside.exists()
        expect_refusal("repo_descendant", dummy_inside)
        expect_refusal("repo_dotdot_resolved", ROOT / "prisme" / ".." / "tools")
        assert not dummy_inside.exists()

        # 2. Symlink to repo as ancestor (must resolve into repo and be refused).
        link_to_repo = base / "link_to_repo"
        link_to_repo.symlink_to(ROOT, target_is_directory=True)
        expect_refusal("ancestor_symlink_into_repo_resolved", link_to_repo / "prisme" / "build" / "nope")

        # 3. --work argument itself is a symlink -> refused even if target is outside repo.
        real_out = base / "real_out"
        real_out.mkdir()
        link_out = base / "link_out"
        link_out.symlink_to(real_out, target_is_directory=True)
        expect_refusal("direct_symlink_work", link_out)
        assert list(real_out.iterdir()) == []

        # 4. Pre-existing non-empty external directory -> refused BEFORE any rmtree/write.
        nonempty = base / "nonempty"
        nonempty.mkdir()
        sentinel = nonempty / "KEEP_ME.txt"
        sentinel.write_bytes(b"DO NOT DELETE LOT 10 SAFETY")
        before_entries = sorted(x.name for x in nonempty.iterdir())
        expect_refusal("preexisting_nonempty_external", nonempty)
        assert sorted(x.name for x in nonempty.iterdir()) == before_entries
        assert sentinel.read_bytes() == b"DO NOT DELETE LOT 10 SAFETY"

        # 5. Existing regular file, filesystem root and home -> refused.
        afile = base / "plain_file"
        afile.write_bytes(b"file")
        expect_refusal("existing_regular_file", afile)
        assert afile.read_bytes() == b"file"
        expect_refusal("filesystem_root", Path("/"))
        expect_refusal("home_dir", Path.home())

        # 6. Accepted paths: new nested external dir, and pre-existing EMPTY external dir.
        w_new, created_new = prepare_work_dir(str(base / "nested" / "fresh_work"))
        assert created_new and w_new.is_dir() and not w_new.is_symlink()
        empty_dir = base / "already_empty"
        empty_dir.mkdir()
        w_emp, created_emp = prepare_work_dir(str(empty_dir / ".." / "already_empty"))
        assert not created_emp and w_emp == empty_dir.resolve() and list(w_emp.iterdir()) == []

        # 7. Critical boundary set properties (1, 2, total_ops-1, total_ops always present).
        for tot in (3, 14, 25, 36, 91):
            b = boundary_cuts_for(tot)
            for must in (1, 2, max(1, tot - 1), tot):
                assert must in b, (tot, must, b)
            assert all(1 <= x <= tot for x in b)

        print(f"WORK_SAFETY_SELFTEST PASS ({len(results)} refusal cases + accepted/empty/boundary checks)")
        return results
    finally:
        # Remove only our own known temp dir outside repo (never a symlink).
        rb = base.resolve()
        if not rb.is_relative_to(REPO_ROOT_RESOLVED) and base.is_dir() and not base.is_symlink():
            shutil.rmtree(rb)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", help="new or empty directory OUTSIDE the repository (symlinks and non-empty dirs refused)")
    ap.add_argument("--keep", action="store_true", help="deprecated: work dir is kept by default unless --clean")
    ap.add_argument("--clean", action="store_true",
                    help="remove work dir at successful end ONLY if this run created it (never on failure)")
    ap.add_argument("--skip-chrome", action="store_true")
    ap.add_argument("--quick-flash", action="store_true")
    ap.add_argument("--stages", default="host,build,stack,flash,web")
    ap.add_argument("--selftest-work-safety", action="store_true",
                    help="run --work refusal/boundary self-tests in a temp dir outside repo and exit")
    a = ap.parse_args()

    if a.selftest_work_safety:
        selftest_work_safety()
        return

    # Validate and (if needed) create --work FIRST, before protected_hashes() and before any
    # rmtree or write inside work.
    if a.work:
        work, work_created_by_run = prepare_work_dir(a.work)
    else:
        work = Path(tempfile.mkdtemp(prefix="prisme-budget-v3-")).resolve()
        work_created_by_run = True
    before = protected_hashes()
    want = set(a.stages.split(","))
    summary = {}
    completed_ok = False
    print(f"[work] {work}", flush=True)

    summary = {"work_dir": str(work), "head": run(["git", "rev-parse", "HEAD"], cwd=ROOT).stdout.strip(),
               "stages_run": sorted(want), "quick_flash": bool(a.quick_flash)}
    try:
        if "host" in want:
            summary["host"] = stage_host(work / "host")
        if {"build", "stack", "flash", "web"} & want:
            summary["builds"] = stage_builds(work)
            # Strip non-JSON keys later
            (work / "summary_partial.json").write_text(json.dumps({k: v for k, v in summary.items() if not k.startswith("_")}, indent=2))
        if "stack" in want:
            summary["stack"] = stage_stack_runs(Path(summary["builds"]["_paths"]["base_stk"]),
                                                Path(summary["builds"]["_paths"]["v3_stk"]),
                                                Path(summary["builds"]["_paths"]["v3"]),
                                                work / "stack_runs")
        if "flash" in want:
            summary["flash"] = stage_flash_runs(Path(summary["builds"]["_paths"]["v3"]),
                                                Path(summary["builds"]["_paths"]["base"]),
                                                work / "flash_runs", quick=a.quick_flash)
        if "web" in want:
            summary["web"] = stage_web(work, summary["builds"]["_paths"]["v3"], skip_chrome=a.skip_chrome)

        after = protected_hashes()
        diffs = [k for k in before if before[k] != after.get(k)]
        summary["protected_files_unchanged"] = (len(diffs) == 0)
        summary["protected_diffs"] = diffs
        # Drop helper path dict if nested
        clean = json.loads(json.dumps(summary, default=lambda o: None))
        if isinstance(clean.get("builds"), dict):
            clean["builds"].pop("_paths", None)
        (work / "budget_v3_results.json").write_text(json.dumps(clean, indent=2))
        summary["results_json"] = str(work / "budget_v3_results.json")
        ok = summary["protected_files_unchanged"]
        print(f"\n[lot10 probe] protected files unchanged: {summary['protected_files_unchanged']} diffs={diffs}")
        print(f"[lot10 probe] results: {summary['results_json']}")
        if not ok:
            raise SystemExit(2)
        completed_ok = True
    finally:
        # Remove work only on full success, only if this run created it, never repo/descendants/symlink/root.
        if a.clean and completed_ok and work_created_by_run:
            rw = work.resolve()
            safe_to_remove = (
                not work.is_symlink() and work.is_dir()
                and not rw.is_relative_to(REPO_ROOT_RESOLVED) and rw != REPO_ROOT_RESOLVED
                and rw != Path(rw.anchor) and rw != Path.home().resolve()
            )
            if safe_to_remove:
                shutil.rmtree(work)
            else:
                print(f"[work] --clean skipped: unsafe or pre-existing work path {work}")


if __name__ == "__main__":
    main()
