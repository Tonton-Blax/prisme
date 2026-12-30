#!/usr/bin/env python3
"""Vérifie les captures hôte du splash « Signal » (lot 8B) — autonome depuis les sources.

Les empreintes SHA-256 ci-dessous figent le rendu PIXEL du prototype 8A validé (cartes
de 57 600 indices de palette 0..4), sans figer les fichiers sources C/H. Aucun fichier de
build préexistant n'est requis : le test fonctionne même après un nettoyage de prisme/build/.

Vérifications :
1. Captures écran hôte du splash (statique app_splash avant app_init, 10 phases tracées dont
   le signe intégral à 558 ms (> 520 ms), réinit d'écran à 100 ms) : uniquement les 5 aplats
   RGB565 et carte de pixels identique au prototype à la même milliseconde (empreinte exacte).
2. Après chaque interruption (15 scénarios bouton/touche/encodeur/MIDI), l'écran est
   strictement identique (RGB888) au même scénario exécuté après fin naturelle.
3. Note MIDI reçue avant app_ui_init : pas d'animation, voix jouée puis relâchée, HOME propre
   identique au HOME de référence, même après ui_reinit.
4. Image flash avant/après tous les scénarios identique octet pour octet.

Usage : python3 tests/check_splash.py OUTDIR
"""
import hashlib
import json
import sys
from pathlib import Path

from PIL import Image, ImageDraw

PAL565 = [0x2166, 0x10C4, 0xF759, 0xE508, 0xBA86]  # slate, ink, ivory, ochre, brick
PAL_TO_IDX = {c: i for i, c in enumerate(PAL565)}

# SHA-256 des 57 600 indices 0..4 produits par le splash SPREE pour chaque ms.
# 558 ms est dans la tenue (>= 520 ms) : empreinte identique à celle du prototype à 520 et 650 ms.
PROTO_IDX_SHA256 = {
    0: "aac007ed764094da2398834eedb1e35fda81bab1545fc86a93ff633690d0e0a5",
    62: "962ff1bf0c4aca903c135a5c1bed8fc5bd01d47da25150c90267c9767359d378",
    100: "c4429db6adceda9ddb33f33f9426d95d3ae5edfe3078394a0752fcf21ede9c84",
    124: "b071912c5eae9b112100cd666cca7535f4000ae0a1c80c76882ad45792321052",
    186: "285c2409835b882804ef1b41d5642e3e6b669534a237520a7675a860f3a1330b",
    248: "a558d4b4a7040dc47c699683c164f33ae3c96724aa72b715c1bfefb90b2e4290",
    310: "432f21a6186aed28b65156b90614b501e9fb28bf817f6d2289f50faf1d70a742",
    372: "c39a30e5e2d8053e0069c5fd192017a8b1342a0963373cafe0268579cc121c67",
    434: "c2b50aef26806f43f64e006669006a3c007f5e20e1468cc7d92c860f509f81d2",
    496: "2fb3be858f915ca3d759014cde1cd13c9729e048b540bb0e5d1338064e479b34",
    558: "d9308e27d7ca0b35aa04555b8053be0a33980ca08979ed6de60a09372e0d5320",
}


def rgb888_from_565(c: int) -> tuple[int, int, int]:
    # Convention exacte de png_write (fm1-base/host/plat_host.c) : *255/31 et *255/63.
    return ((c >> 11 & 31) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31)


def sha256(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def splash_idx_bytes(path: Path) -> tuple[bytes, int]:
    """Retourne (57 600 indices de palette, nombre de pixels hors palette)."""
    im = Image.open(path).convert("RGB")
    assert im.size == (240, 240), f"{path}: taille {im.size} != 240x240"
    b = im.tobytes()
    out = bytearray(len(b) // 3)
    bad = 0
    for i in range(len(out)):
        c565 = ((b[3 * i] >> 3) << 11) | ((b[3 * i + 1] >> 2) << 5) | (b[3 * i + 2] >> 3)
        k = PAL_TO_IDX.get(c565)
        if k is None:
            bad += 1
            k = 0
        out[i] = k
    return bytes(out), bad


def load_rgb(path: Path) -> bytes:
    im = Image.open(path).convert("RGB")
    assert im.size == (240, 240), f"{path}: taille {im.size}"
    return im.tobytes()


def main() -> None:
    outdir = Path(sys.argv[1])

    pairs = [("host_boot_static.png", 0)]
    for ms in (0, 62, 124, 186, 248, 310, 372, 434, 496, 558):
        pairs.append((f"host_phase_{ms:03d}.png", ms))
    pairs.append(("host_reinit_100.png", 100))

    report = {"prototype_phase_sha256_match": {}, "interruption_control_pairs": 0, "flash_identical": False}
    for name, ms in pairs:
        idx, bad = splash_idx_bytes(outdir / name)
        assert bad == 0, f"{name}: {bad} pixels hors des 5 aplats RGB565 du splash"
        ok = sha256(idx) == PROTO_IDX_SHA256[ms]
        report["prototype_phase_sha256_match"][name] = ok
        assert ok, f"{name}: pixels différents du splash SPREE à {ms} ms"

    home_idle = load_rgb(outdir / "host_home_natural.png")
    assert load_rgb(outdir / "host_home_after_resets.png") == home_idle, (
        "HOME après HOME/preset/ui_reinit diffère de HOME après fin naturelle"
    )
    # Le label transitoire VOL/OCT en haut à droite dépend de l'instant absolu (>700 ms) où
    # app_frame/ui_present a initialement constaté le volume ; on masque uniquement cette
    # boîte d'état (x 132..185, y 4..21) pour comparer tout le reste de l'écran au pixel près.
    def without_vol_box(rgb: bytes) -> bytes:
        b = bytearray(rgb)
        for y in range(4, 22):
            for x in range(132, 186):
                i = (y * 240 + x) * 3
                b[i:i + 3] = b"\x00\x00\x00"
        return bytes(b)

    assert without_vol_box(load_rgb(outdir / "host_home_after_cc.png")) == without_vol_box(home_idle), (
        "HOME après CC/bend pendant splash n'est pas propre (hors indicateur transitoire VOL)"
    )
    assert load_rgb(outdir / "host_early_note_home.png") == home_idle, (
        "après note MIDI précoce (avant app_ui_init) et sa libération, HOME n'est pas propre"
    )
    assert load_rgb(outdir / "host_early_note_after_reinit.png") == home_idle, (
        "HOME après note précoce + ui_reinit black n'est pas propre ou splash rejoué"
    )

    names = [
        "btn_edit", "btn_env", "btn_fx", "btn_glo", "btn_home", "btn_sel",
        "key_note", "enc_first", "enc_turn3", "enc_k1_ram", "enc_k1_turn",
        "enc_preset", "enc_algo", "btn_save_clean", "midi_note",
    ]
    for name in names:
        a = load_rgb(outdir / f"host_int_{name}.png")
        b = load_rgb(outdir / f"host_ctrl_{name}.png")
        assert a == b, f"écran après interruption ({name}) != contrôle post-splash : résidu ou geste modifié"
        report["interruption_control_pairs"] += 1

    before = (outdir / "splash_flash_before.bin").read_bytes()
    after = (outdir / "splash_flash_after.bin").read_bytes()
    assert before == after, "image flash modifiée pendant les scénarios splash"
    report["flash_identical"] = True

    # Planche de contrôle visuel hors firmware (que les références PNG facultatives existent ou non).
    def pal_image(idx: bytes) -> Image.Image:
        raw = bytearray(len(idx) * 3)
        for i, k in enumerate(idx):
            r, g, bl = rgb888_from_565(PAL565[k])
            raw[3 * i:3 * i + 3] = bytes((r, g, bl))
        return Image.frombytes("RGB", (240, 240), bytes(raw))

    def proto_im_for(ms: int) -> Image.Image:
        # Reconstruit l'image attendue en vérifiant son empreinte depuis la capture hôte
        # (déjà prouvée identique au prototype ci-dessus).
        idx, _ = splash_idx_bytes(outdir / f"host_phase_{ms:03d}.png")
        assert sha256(idx) == PROTO_IDX_SHA256[ms]
        return pal_image(idx)

    cells = [
        ("HOTE init 0 ms", Image.open(outdir / "host_boot_static.png").convert("RGB")),
        ("PROTO 0 ms (verifie)", pal_image(splash_idx_bytes(outdir / "host_phase_000.png")[0])),
        ("HOTE 124 ms", Image.open(outdir / "host_phase_124.png").convert("RGB")),
        ("PROTO 124 ms (verifie)", proto_im_for(124)),
        ("HOTE 248 ms", Image.open(outdir / "host_phase_248.png").convert("RGB")),
        ("PROTO 248 ms (verifie)", proto_im_for(248)),
        ("HOTE 372 ms", Image.open(outdir / "host_phase_372.png").convert("RGB")),
        ("PROTO 372 ms (verifie)", proto_im_for(372)),
        ("HOTE 558 ms (signe integral)", Image.open(outdir / "host_phase_558.png").convert("RGB")),
        ("PROTO 558 ms (signe integral)", proto_im_for(558)),
        ("HOME apres interruption MIDI", Image.open(outdir / "host_int_midi_note.png").convert("RGB")),
        ("HOME apres ui_reinit (non-rejeu)", Image.open(outdir / "host_home_after_resets.png").convert("RGB")),
    ]
    # Pour afficher réellement deux images indépendantes en regard (sans utiliser deux fois la même capture),
    # charger les références PNG de prototype si présentes (artefact conservé dans signal-preview/ref/).
    refdir = Path(__file__).resolve().parents[1] / "prisme/build/signal-preview/ref"
    for slot, ms in ((1, 0), (3, 124), (5, 248), (7, 372), (9, 558)):
        png_ref = refdir / f"proto_ms_{ms:03d}.png"
        if png_ref.exists():
            cells[slot] = (f"PROTO 8A {ms} ms", Image.open(png_ref).convert("RGB"))

    sheet = Image.new("RGB", (4 * 240 + 5 * 18, 3 * (240 + 28) + 16), (14, 20, 26))
    draw = ImageDraw.Draw(sheet)
    for i, (text, im) in enumerate(cells):
        r, c = divmod(i, 4)
        x = 18 + c * (240 + 18)
        y = 16 + r * (240 + 28)
        sheet.paste(im, (x, y))
        draw.text((x + 2, y + 244), text, fill=(228, 218, 192))
    sheet.save(outdir / "splash_8B_vs_8A_planche.png", optimize=True)

    (outdir / "splash_check_results.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"splash check OK : {len(pairs)} captures == prototype 8A (SHA-256 pixels, 5 aplats), "
          f"{len(names)} paires interruption/contrôle identiques, HOME propre, flash identique")


if __name__ == "__main__":
    main()
