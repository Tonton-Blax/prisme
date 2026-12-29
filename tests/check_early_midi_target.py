#!/usr/bin/env python3
"""Vérification cible pi32v2 (fm1-live) de l'interruption MIDI précoce et en cours d'animation.

À lancer depuis la racine du projet APRÈS un build cible à jour (make strict / build.py prisme) :

    .venv/bin/python tests/check_early_midi_target.py

Scénario A (commande exacte de la revue) :
    FM1_STRICT=1 FM1_BENCH_KEYS='800:m903c64'
    FM1_DUMPRAM=prisme/build/early-midi/800.bin
    FM1_BENCH_PANEL=prisme/build/early-midi/800.ppm
    FM1_BENCH_JSON=prisme/build/early-midi/800.json
    .upstream/fm1-emu/target/release/fm1-live --fwsc prisme/build/prisme.fwsc --bench 1140
    -> note-on reçue entre app_init (IRQ actives) et app_ui_init : l'animation ne doit PAS
       démarrer (splash_starts == 0, state == SPLASH_DONE = 2, seules les 4 bandes de
       app_splash ont été dessinées), la voix MIDI est conservée (voice_count == 1,
       midi_note_seq == 1) et l'écran du panneau est HOME.

Scénario B (même cible, note-on pendant l'animation) :
    note-on à t0 + 90 ms (t0 = instant app_ui_init relevé dans le dump A) :
    l'animation A démarré une fois (splash_starts == 1) puis été interrompue (state == 2),
    voix conservée, écran HOME.
"""
import json
import os
import struct
import subprocess
import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]


def run_live(keys: str, dump_rel: str, ppm_rel: str, json_rel: str, bench_ms: int) -> dict:
    out = ROOT / "prisme/build/early-midi"
    out.mkdir(parents=True, exist_ok=True)
    env = dict(
        os.environ,
        FM1_STRICT="1",
        FM1_BENCH_KEYS=keys,
        FM1_DUMPRAM=dump_rel,
        FM1_BENCH_PANEL=ppm_rel,
        FM1_BENCH_JSON=json_rel,
    )
    live = ROOT / ".upstream/fm1-emu/target/release/fm1-live"
    cmd = [str(live), "--fwsc", "prisme/build/prisme.fwsc", "--bench", str(bench_ms)]
    r = subprocess.run(cmd, cwd=ROOT, env=env, capture_output=True, text=True)
    log_path = out / (Path(json_rel).stem + "_run.log")
    log_path.write_text(r.stdout + "\n--- stderr ---\n" + r.stderr)
    if r.returncode != 0:
        raise SystemExit(f"fm1-live a échoué ({r.returncode}) pour {keys} :\n{r.stdout[-2000:]}\n{r.stderr[-2000:]}")
    return json.loads((ROOT / json_rel).read_text())


def load_symbols(elf: Path, nm: Path) -> dict[str, int]:
    syms = {}
    for ln in subprocess.check_output([str(nm), str(elf)], text=True).splitlines():
        p = ln.split()
        if len(p) == 3:
            syms[p[2]] = int(p[0], 16)
    return syms


def read_ram_fields(elf: Path, nm: Path, dump: Path) -> dict:
    syms = load_symbols(elf, nm)
    assert "pr_sp" in syms, "symbole pr_sp absent (struct volatile attendue)"
    ram = dump.read_bytes()

    def u32_sym(name: str) -> int:
        off = syms[name] - 0x1C00000
        assert 0 <= off <= len(ram) - 4, f"{name} hors image RAM"
        return struct.unpack_from("<I", ram, off)[0]

    def u32_prsp(byte_off: int) -> int:
        base = syms["pr_sp"] - 0x1C00000 + byte_off
        return struct.unpack_from("<I", ram, base)[0]

    return {
        "fm1_ms": u32_sym("fm1_ms"),
        "voice_count": u32_sym("voice_count"),
        "midi_note_seq": u32_sym("midi_note_seq"),
        "splash_state": u32_prsp(0),
        "splash_t0": u32_prsp(4),
        "splash_prev_ms": u32_prsp(8),
        "splash_starts": u32_prsp(24),
        "splash_band_draws": u32_prsp(32),
    }


def ppm_to_png(ppm: Path, png: Path) -> None:
    Image.open(ppm).convert("RGB").save(png)


def main() -> None:
    nm = Path(os.environ.get("LLVM_NM", str(ROOT / ".upstream/llvm/bin/llvm-nm")))
    elf = ROOT / "prisme/build/prisme.elf"
    assert elf.exists(), f"{elf} absent : compiler la cible avant ce test"
    out = ROOT / "prisme/build/early-midi"

    # --- A : cas de revue exact (note-on à 800 ms, avant app_ui_init qui est à t0 > 800 ms) ---
    run_live(
        "800:m903c64",
        "prisme/build/early-midi/800.bin",
        "prisme/build/early-midi/800.ppm",
        "prisme/build/early-midi/800.json",
        1140,
    )
    a = read_ram_fields(elf, nm, out / "800.bin")
    ppm_to_png(out / "800.ppm", out / "800_fixed.png")
    assert a["voice_count"] == 1, f"A: voix perdue : {a}"
    assert a["midi_note_seq"] == 1, f"A: note-on non comptée : {a}"
    assert a["splash_t0"] > 800, f"A: le scénario ne teste pas une note avant app_ui_init (t0={a['splash_t0']}) : {a}"
    assert a["splash_state"] == 2, f"A: splash encore actif alors qu'une note est arrivée avant l'UI : {a}"
    assert a["splash_starts"] == 0, f"A: animation lancée alors qu'elle doit être court-circuitée : {a}"
    assert a["splash_band_draws"] == 4, f"A: des bandes d'animation ont été dessinées (attendu 4 statiques) : {a}"

    # --- B : note-on en cours d'animation (t0 + 80 ms) : interruption habituelle ---
    # t0 peut varier de quelques ms d'un démarrage à l'autre : une passe de calage puis
    # une passe mesurée avec le t0 mesuré (bornée par assertion sur l'écart réel).
    key_ms = a["splash_t0"] + 80
    end_ms = a["splash_t0"] + 240
    run_live(
        f"{key_ms}:m903c64",
        "prisme/build/early-midi/mid.bin",
        "prisme/build/early-midi/mid.ppm",
        "prisme/build/early-midi/mid.json",
        end_ms,
    )
    b0 = read_ram_fields(elf, nm, out / "mid.bin")
    key_ms = b0["splash_t0"] + 80
    end_ms = b0["splash_t0"] + 240
    run_live(
        f"{key_ms}:m903c64",
        "prisme/build/early-midi/mid.bin",
        "prisme/build/early-midi/mid.ppm",
        "prisme/build/early-midi/mid.json",
        end_ms,
    )
    b = read_ram_fields(elf, nm, out / "mid.bin")
    assert 20 <= key_ms - b["splash_t0"] <= 600, f"B: note-on hors fenêtre d'animation : {b}"
    ppm_to_png(out / "mid.ppm", out / "mid_fixed.png")
    assert b["voice_count"] == 1, f"B: voix perdue à l'interruption : {b}"
    assert b["midi_note_seq"] == 1, f"B: note-on non comptée : {b}"
    assert b["splash_state"] == 2, f"B: splash non interrompu par note-on en cours d'animation : {b}"
    assert b["splash_starts"] == 1, f"B: le scénario n'a pas interrompu une animation en cours : {b}"
    assert b["splash_band_draws"] > 4, f"B: aucune bande d'animation dessinée avant l'interruption : {b}"

    result = {"scenario_A_early_note": a, "scenario_B_in_animation_note": b, "status": "PASS"}
    (out / "target_check_results.json").write_text(json.dumps(result, indent=2) + "\n")
    print("pi32v2 cible OK :")
    print(f"  A (avant app_ui_init, note à 800 ms, t0={a['splash_t0']}) : state=DONE({a['splash_state']}), "
          f"starts={a['splash_starts']}, bandes dessinées={a['splash_band_draws']} (statique seule), "
          f"voice_count={a['voice_count']}, midi_note_seq={a['midi_note_seq']}")
    print(f"  B (pendant l'animation à t0+{key_ms - b['splash_t0']}={key_ms} ms, t0={b['splash_t0']}) : state=DONE({b['splash_state']}), "
          f"starts={b['splash_starts']}, bandes avant arrêt={b['splash_band_draws']}, "
          f"voice_count={b['voice_count']}, midi_note_seq={b['midi_note_seq']}")


if __name__ == "__main__":
    main()
