#!/usr/bin/env python3
"""P3.2 INITIALIZE modal LCD checks on native 240x240 RGB565 captures.

Inputs come from `prisme_host tests/p32_init.txt <dir>`:
  p32_underlying_34, p32_init_glass, p32_init_wait_sel, p32_after_cancel,
  p32_confirmed_001, p32_init_004, p32_init_dirty_001, p32_init_saved_001.

The modal window is the 220x64 box at LCD x=10..229, y=88..151: GOLD border,
INK fill, GOLD title INITIALIZE, separator, current -> target line, question,
and SEL Confirm / SAVE Cancel. It covers only that box; release leaves it
identical; cancel removes it without residue; confirm returns to the screen
with 001 INIT and a 4x4 dirty dot; a saved reboot copy differs only by that dot.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
d = Path(sys.argv[1])


def palette():
    text = (ROOT / "prisme" / "display.h").read_text()
    out = {}
    for name in ("INK", "PAPER", "MUTE", "TRACE", "GOLD", "GRID", "DISABLED"):
        m = re.search(r"#define\s+" + name + r"\s+RGB\((\d+),\s*(\d+),\s*(\d+)\)", text)
        assert m, f"missing palette color {name}"
        r, g, b = map(int, m.groups())
        out[name] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return out


C = palette()
WIN = (10, 88, 230, 152)


def load_bytes(name):
    raw = (d / name).read_bytes()
    assert len(raw) == 240 * 240 * 2, f"unexpected fbdump size for {name}: {len(raw)}"
    return raw


def load_fb(name):
    raw = load_bytes(name)
    px = [(raw[i] << 8) | raw[i + 1] for i in range(0, len(raw), 2)]
    assert sum(v != C["INK"] for v in px) > 15000, f"{name}: screen mostly empty"
    return px


def count(px, box, color):
    x0, y0, x1, y1 = box
    return sum(1 for y in range(y0, y1) for x in range(x0, x1) if px[y * 240 + x] == color)


def diff_count(a, b, box=(0, 0, 240, 240)):
    x0, y0, x1, y1 = box
    return sum(1 for y in range(y0, y1) for x in range(x0, x1) if a[y * 240 + x] != b[y * 240 + x])


def check_dialog(name):
    px = load_fb(name)
    # GOLD 1px border around the 220x64 window, INK inside.
    assert all(px[88 * 240 + x] == C["GOLD"] for x in range(10, 230)), f"{name}: top border"
    assert all(px[151 * 240 + x] == C["GOLD"] for x in range(10, 230)), f"{name}: bottom border"
    assert all(px[y * 240 + 10] == C["GOLD"] for y in range(88, 152)), f"{name}: left border"
    assert all(px[y * 240 + 229] == C["GOLD"] for y in range(88, 152)), f"{name}: right border"
    for x, y in ((11, 89), (228, 89), (11, 150), (228, 150)):
        assert px[y * 240 + x] == C["INK"], f"{name}: window fill not INK at {x},{y}"
    # Separator (LCD y=105, x=18..221) is 204 GRID pixels.
    assert count(px, (18, 105, 222, 106), C["GRID"]) == 204, f"{name}: separator line"
    # Four text lines: INITIALIZE, current -> target, Reset current preset?, SEL Confirm / SAVE Cancel.
    assert count(px, (11, 89, 229, 105), C["GOLD"]) > 150, f"{name}: INITIALIZE title missing"
    assert count(px, (11, 106, 229, 121), C["PAPER"]) > 80, f"{name}: current/target line missing"
    assert count(px, (11, 121, 229, 136), C["PAPER"]) > 120, f"{name}: reset question missing"
    assert count(px, (11, 136, 229, 151), C["GOLD"]) > 60, f"{name}: SEL Confirm missing"
    assert count(px, (11, 136, 229, 151), C["MUTE"]) > 60, f"{name}: SAVE Cancel missing"
    gold_x = [x for y in range(136, 151) for x in range(11, 229) if px[y * 240 + x] == C["GOLD"]]
    mute_x = [x for y in range(136, 151) for x in range(11, 229) if px[y * 240 + x] == C["MUTE"]]
    assert max(gold_x) < min(mute_x), f"{name}: confirm/cancel order or overlap"
    return px


under = load_fb("p32_underlying_34.bin")
glass = check_dialog("p32_init_glass.bin")
wait_sel = check_dialog("p32_init_wait_sel.bin")
four = check_dialog("p32_init_004.bin")
cancel = load_fb("p32_after_cancel.bin")

# The window overlays only its box; release leaves it pixel-identical.
assert diff_count(glass, wait_sel) == 0, "releasing SAVE changed the open modal"
x0, y0, x1, y1 = WIN
assert diff_count(under, glass, (0, 0, 240, y0)) == 0, "modal changed pixels above its box"
assert diff_count(under, glass, (0, y1, 240, 240)) == 0, "modal changed pixels below its box"
assert diff_count(under, glass, (0, y0, x0, y1)) == 0, "modal changed pixels left of its box"
assert diff_count(under, glass, (x1, y0, 240, y1)) == 0, "modal changed pixels right of its box"
assert diff_count(under, glass, WIN) > 3000, "modal did not draw inside its box"
# Cancel leaves the underlying screen exactly as before.
assert diff_count(under, cancel) == 0, "cancel left pixels or a parasitic command"
# Slot identity line follows 001 GLASS -> 001 INIT vs 004 SINE -> 004 INIT.
assert diff_count(glass, four, (11, 106, 229, 121)) > 300, "current/target labels did not change"

# Confirm: 001 INIT with dirty LED; clean saved copy differs only by the 4x4 dirty dot.
confirmed = load_fb("p32_confirmed_001.bin")
dirty = load_fb("p32_init_dirty_001.bin")
saved = load_fb("p32_init_saved_001.bin")
assert diff_count(confirmed, dirty) == 0, "confirmed screen not stable before/after SAVE"
assert diff_count(confirmed, under, (0, 0, 240, 88)) > 300, "confirmed header did not change to INIT"
assert diff_count(dirty, saved, (0, 28, 240, 240)) == 0, "saved reboot changed the INIT screen body"
assert diff_count(dirty, saved, (0, 0, 240, 28)) == 16, "dirty dot must be exactly 16 header pixels"
diff_px = [(x, y) for y in range(0, 28) for x in range(240)
           if dirty[y * 240 + x] != saved[y * 240 + x]]
assert all(dirty[y * 240 + x] == C["GOLD"] for x, y in diff_px), "dirty dot is not GOLD"

# Every PNG is a real 240x240 capture matching its RGB565 fbdump.
names = ("p32_underlying_34", "p32_init_glass", "p32_init_wait_sel", "p32_after_cancel",
         "p32_confirmed_001", "p32_init_004", "p32_init_dirty_001", "p32_init_saved_001")
for stem in names:
    png = d / (stem + ".png")
    assert png.is_file(), f"missing screenshot {png.name}"
    raw = load_bytes(stem + ".bin")
    px = [(raw[i] << 8) | raw[i + 1] for i in range(0, len(raw), 2)]
    try:
        from PIL import Image
    except ImportError:
        Image = None
    if Image is not None:
        im = Image.open(png).convert("RGB")
        assert im.size == (240, 240), f"{png.name}: size {im.size} != 240x240"
        buf = im.tobytes()
        for i, c in enumerate(px):
            rgb = ((c >> 11 & 31) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31)
            if tuple(buf[3 * i:3 * i + 3]) != rgb:
                raise AssertionError(f"{png.name}: pixel {i} differs from {stem}.bin")
    else:
        assert png.stat().st_size > 1000, f"{png.name}: empty PNG"

print("P3.2 INITIALIZE LCD checks OK (modal box/text/border, release, cancel, 001/004 labels, "
      "confirmed INIT dirty dot, clean reload, 240x240 PNGs)")
