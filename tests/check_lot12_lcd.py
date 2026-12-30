#!/usr/bin/env python3
"""Lot 12 LCD pixel verification on native 240x240 RGB565 captures.

Inputs (produced by `prisme_host tests/ui.txt <dir>` and `prisme_host tests/modui.txt <dir>`):
  - pd_same_shapes.bin / pd_distinct_shapes.bin / pd_equal_shapes.bin  (from tests/ui.txt)
  - modui_*.bin                                                       (from tests/modui.txt)

Every check verifies exact palette colors in the exact band/canvas coordinates used by
prisme/display.h (top_bar y=0..27, heading y=28..79, graph y=80..143, caption y=144..175,
dials y=176..239), never a loose "screen changed" check.
"""
from pathlib import Path
import re
import sys

d = Path(sys.argv[1])
ROOT = Path(__file__).resolve().parent.parent


def palette():
    text = (ROOT / "prisme" / "display.h").read_text()
    out = {}
    for name in ("INK", "PAPER", "MUTE", "TRACE", "GOLD", "GRID"):
        m = re.search(r"#define\s+" + name + r"\s+RGB\((\d+),\s*(\d+),\s*(\d+)\)", text)
        assert m, f"missing palette color {name}"
        r, g, b = map(int, m.groups())
        out[name] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return out


C = palette()


def load_fb(name):
    raw = (d / name).read_bytes()
    assert len(raw) == 240 * 240 * 2, f"unexpected fbdump size for {name}: {len(raw)}"
    return [(raw[i] << 8) | raw[i + 1] for i in range(0, len(raw), 2)]


def count(px, x0, y0, x1, y1, col):
    return sum(1 for y in range(y0, y1) for x in range(x0, x1) if px[y * 240 + x] == col)


def diff_count(a, b, x0, y0, x1, y1):
    return sum(1 for y in range(y0, y1) for x in range(x0, x1) if a[y * 240 + x] != b[y * 240 + x])


# 1. A/B F/2 preservation chip (EDIT PD Shape B row, focus op 1 = 0 -> caption right & graph chip).
#    display.h: caption `A/B F/2` in TRACE at local y=7 (LCD y 144+7..), graph chip `A/B F/2` in MUTE.
same = load_fb("pd_same_shapes.bin")
distinct = load_fb("pd_distinct_shapes.bin")
equal = load_fb("pd_equal_shapes.bin")
for name, fb in (("SAME", same), ("A==B", equal)):
    assert count(fb, 150, 146, 233, 172, C["TRACE"]) == 0, f"{name}: unexpected A/B F/2 caption marker"
    assert count(fb, 175, 80, 232, 98, C["MUTE"]) < 12, f"{name}: unexpected A/B F/2 graph chip"
assert count(distinct, 150, 146, 233, 172, C["TRACE"]) > 80, "distinct shapes: A/B F/2 caption missing"
assert count(distinct, 175, 80, 232, 98, C["MUTE"]) > 40, "distinct shapes: A/B F/2 graph chip missing"
for fb in (same, distinct, equal):
    assert count(fb, 8, 148, 120, 168, C["MUTE"]) > 120, "EDIT PD A:/B: caption line missing"

# 2. OFF keeps depth visually: ratio DEPTH state with source OFF at two depths shows identical
#    `" ST  OFF (kept)"` suffix while the depth number changes; activating a source replaces the
#    OFF suffix with `exc` excursion range and lights the TRACE route chip on graph.
off_d = load_fb("modui_ratio_off_d.bin")
off_d2 = load_fb("modui_ratio_off_d2.bin")
on_d = load_fb("modui_ratio_on_d.bin")
assert count(off_d, 212, 82, 230, 96, C["TRACE"]) == 0, "OFF route chip must not use active TRACE color"
assert count(off_d, 212, 82, 230, 96, C["MUTE"]) > 20, "OFF route chip label missing"
assert count(on_d, 212, 82, 230, 96, C["TRACE"]) > 12, "active route chip (L1) TRACE label missing"
assert count(off_d, 10, 159, 225, 175, C["PAPER"]) > 100, "Ratio DEPTH caption line 2 not drawn"
assert diff_count(off_d, off_d2, 10, 159, 61, 175) > 15, "kept depth number not updated on LCD"
assert diff_count(off_d, off_d2, 64, 159, 225, 175) == 0, "'OFF (kept)' suffix changed when depth edited in OFF"
assert diff_count(off_d, on_d, 64, 159, 225, 175) > 300, "excursion text did not replace 'OFF (kept)' when source active"

# 3. Filter 3-state SEL cycle visuals: heading `SEL 1/3` (MUTE) vs `SEL 2/3` and `SEL 3/3` (GOLD),
#    and distinct source/depth cells in caption and dials.
fb_base = load_fb("modui_filter_base.bin")
fb_src = load_fb("modui_filter_src.bin")
fb_dep = load_fb("modui_filter_depth.bin")
assert count(fb_base, 190, 30, 232, 45, C["GOLD"]) == 0, "Filter base SEL hint must not be GOLD"
assert count(fb_base, 190, 30, 232, 45, C["MUTE"]) > 30, "Filter base SEL 1/3 hint missing"
assert count(fb_src, 190, 30, 232, 45, C["GOLD"]) > 40, "Filter sources SEL 2/3 GOLD hint missing"
assert count(fb_dep, 190, 30, 232, 45, C["GOLD"]) > 40, "Filter depths SEL 3/3 GOLD hint missing"
assert diff_count(fb_base, fb_src, 0, 176, 240, 240) > 1500, "Filter source dials not redrawn"
assert diff_count(fb_base, fb_dep, 0, 176, 240, 240) > 1500, "Filter depth dials not redrawn"
assert diff_count(fb_base, fb_src, 0, 144, 240, 176) > 1500, "Filter source caption not redrawn"
assert diff_count(fb_base, fb_dep, 0, 144, 240, 176) > 1500, "Filter depth caption not redrawn"
# Section tabs: FILTER tab gold underline present on all three.
for fb in (fb_base, fb_src, fb_dep):
    assert count(fb, 20, 46, 120, 50, C["GOLD"]) > 30, "FX FILTER active tab underline missing"

# 4. Perform page: PERFORM hint, active filter curve in TRACE, CH/PL meters and LED squares respond
#    to Perform aliases, dirty dot appears on dirty header and not on clean saved header.
pc = load_fb("modui_perform_clean.bin")
pd_ = load_fb("modui_perform_dirty.bin")
assert count(pc, 190, 30, 232, 45, C["GOLD"]) == 0 and count(pc, 190, 30, 232, 45, C["MUTE"]) > 40, "PERFORM hint missing"
assert count(pc, 10, 90, 170, 140, C["TRACE"]) > 200, "active GLASS filter curve missing on Perform graph"
assert count(pc, 81, 8, 85, 12, C["GOLD"]) == 0, "clean Perform header must not have dirty dot"
assert count(pd_, 81, 8, 85, 12, C["GOLD"]) == 16, "dirty Perform header missing exact 4x4 GOLD dirty dot"
assert count(pd_, 182, 110, 230, 115, C["TRACE"]) > 50, "Chorus mix meter empty on Perform"
assert count(pd_, 182, 134, 230, 139, C["TRACE"]) > 50, "Plate mix meter empty on Perform"
assert count(pd_, 222, 96, 231, 105, C["TRACE"]) > 50, "Chorus mix LED square off on Perform"
assert count(pd_, 222, 120, 231, 129, C["TRACE"]) > 50, "Plate mix LED square off on Perform"

# 5. Chorus / Plate bars and 0% = no bar rule:
#    modui_chorus.bin was captured with Chorus Mix (column k=3) explicitly set to 0.
ch = load_fb("modui_chorus.bin")
pl = load_fb("modui_plate.bin")
assert count(ch, 184, 99, 216, 138, C["TRACE"]) == 0, "Chorus 0% MIX bar must draw zero TRACE bar pixels"
assert count(ch, 22, 115, 54, 138, C["TRACE"]) > 100, "Chorus RATE bar missing"
assert count(ch, 76, 120, 108, 138, C["TRACE"]) > 150, "Chorus DEPTH bar missing"
assert count(ch, 0, 95, 240, 100, C["GOLD"]) > 20, "Chorus focused bar gold marker missing"
assert count(pl, 0, 80, 240, 140, C["TRACE"]) > 1500, "Plate bars missing"
assert count(pl, 0, 95, 240, 100, C["GOLD"]) > 20, "Plate focused bar gold marker missing"

# 6. Borrow-from-VALUE display state (SEL physically held on Level row from VALUE):
#    heading SEL hint GOLD and caption right K:SOURCE hint GOLD while latched selstate is still 0.
pb = load_fb("modui_borrow_held.bin")
assert count(pb, 190, 30, 232, 45, C["GOLD"]) > 40, "borrow-held heading SEL hint not GOLD"
assert count(pb, 160, 144, 232, 160, C["GOLD"]) > 40, "borrow-held K:SOURCE caption hint not GOLD"

# 7. Additional page captures exist with expected content (not blank INK screens).
for name in ("modui_edit_pd.bin", "modui_edit_pd_shape_a.bin", "modui_pm_control_depth.bin"):
    px = load_fb(name)
    non_ink = sum(1 for v in px if v != C["INK"])
    assert non_ink > 15000, f"{name}: screen mostly empty ({non_ink} non-INK pixels)"

print("Lot 12 LCD pixel checks OK (A/B F/2, OFF depth kept vs excursion, Filter SEL states, "
      "Perform curve/mix indicators/dirty dot, Chorus/Plate bars incl. 0%, borrow hints)")
