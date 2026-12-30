#!/usr/bin/env python3
"""P3.1 SEL role marker pixel checks on native 240x240 RGB565 captures.

Inputs come from `prisme_host tests/p31_sel.txt <dir>`:
  p31_<page>_<state>.png + .bin for Ratio/Fine/Level, PM, cutoff routes, LFO Rate,
  SEL+K borrow and the unchanged ADSR/Response and GLO Play pages.

Only the 58x2 top stroke of each cell (LCD x = col*60+1..col*60+58, y = 176..177)
changes colour: value stays amber (GOLD focus / GRID unfocused), source is TRACE
#5DE8D0 on focus and SEL_SOURCE_DIM elsewhere, depth is SEL_DEPTH #C49AFF on
focus and SEL_DEPTH_DIM elsewhere. No colour change on wide Response/Amp cells.
When run against the review directory that also holds `head-before/` (HEAD
captures from the same script), every capture must differ from HEAD only in
those top strokes, and value-state / ADSR / Response / Play screens must be
pixel-identical to HEAD.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
d = Path(sys.argv[1])


def palette():
    text = (ROOT / "prisme" / "display.h").read_text()
    out = {}
    names = ("INK", "PAPER", "MUTE", "TRACE", "GOLD", "GRID", "DISABLED",
             "SEL_DEPTH", "SEL_SOURCE_DIM", "SEL_DEPTH_DIM")
    for name in names:
        m = re.search(r"#define\s+" + name + r"\s+RGB\((\d+),\s*(\d+),\s*(\d+)\)", text)
        assert m, f"missing palette color {name}"
        r, g, b = map(int, m.groups())
        out[name] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return out


C = palette()


def load_bytes(name):
    raw = (d / name).read_bytes()
    assert len(raw) == 240 * 240 * 2, f"unexpected fbdump size for {name}: {len(raw)}"
    return raw


def load_fb(name):
    raw = load_bytes(name)
    px = [(raw[i] << 8) | raw[i + 1] for i in range(0, len(raw), 2)]
    assert sum(v != C["INK"] for v in px) > 15000, f"{name}: screen mostly empty"
    return px


def diff_count(a, b, box=(0, 0, 240, 240)):
    x0, y0, x1, y1 = box
    return sum(1 for y in range(y0, y1) for x in range(x0, x1) if a[y * 240 + x] != b[y * 240 + x])


def top_expected(role, focus, col):
    if role == "source":
        return C["TRACE"] if col == focus else C["SEL_SOURCE_DIM"]
    if role == "depth":
        return C["SEL_DEPTH"] if col == focus else C["SEL_DEPTH_DIM"]
    return C["GOLD"] if col == focus else C["GRID"]


def check_top_line(px, col, expected, name):
    got = [px[y * 240 + x] for y in (176, 177) for x in range(col * 60 + 1, col * 60 + 59)]
    bad = sum(v != expected for v in got)
    assert bad == 0, f"{name}: K{col+1} top stroke has {bad}/116 wrong pixels (expected {expected:#06x})"


def check_roles(name, role, focus):
    px = load_fb(name)
    for col in range(4):
        check_top_line(px, col, top_expected(role, focus, col), name)
    return px


def check_wide(name, focus, width=120):
    px = load_fb(name)
    xoff = 0
    for col in range(240 // width):
        expect = C["GOLD"] if col == focus else C["GRID"]
        got = [px[y * 240 + x] for y in (176, 177)
               for x in range(xoff + 1, xoff + width - 1)]
        bad = sum(v != expect for v in got)
        assert bad == 0, f"{name}: wide cell {col+1} top stroke has {bad} wrong pixels"
        xoff += width
    return px


value_names = []
role_cases = []


def value_case(name, focus=0):
    value_names.append(name)
    role_cases.append((name, "value", focus))


def role_case(name, role, focus=0):
    role_cases.append((name, role, focus))


# Value stays amber; source turquoise; depth light violet; focus bright, others dim.
for row in ("ratio", "fine", "level"):
    value_case(f"p31_{row}_value.bin")
    role_case(f"p31_{row}_source.bin", "source")
    role_case(f"p31_{row}_depth.bin", "depth")
    value_case(f"p31_{row}_value_return.bin")

value_case("p31_pm_value.bin")
role_case("p31_pm_source.bin", "source")
role_case("p31_pm_index_control.bin", "source")
role_case("p31_pm_control_depth.bin", "depth")
value_case("p31_pm_value_return.bin")

value_case("p31_borrow_before.bin")
role_case("p31_borrow_held.bin", "source")
value_case("p31_borrow_released.bin")

value_case("p31_cutoff_base.bin", 1)
role_case("p31_cutoff_source.bin", "source", 1)
role_case("p31_cutoff_depth.bin", "depth", 1)
value_case("p31_cutoff_base_return.bin", 1)

value_case("p31_lfo_value.bin")
role_case("p31_lfo_source.bin", "source")
role_case("p31_lfo_depth.bin", "depth")
value_case("p31_lfo_value_return.bin")

value_case("p31_env_adsr.bin")
value_case("p31_env_adsr_return.bin")
value_case("p31_glo_play.bin")
value_case("p31_glo_play_return.bin")

frames = {}
for name, role, focus in role_cases:
    frames[name] = check_roles(name, role, focus)

# No role colouring on ENV Response / GLO Amp Velocity wide cells.
frames["p31_env_response.bin"] = check_wide("p31_env_response.bin", 0, 120)
frames["p31_glo_ampvel.bin"] = check_wide("p31_glo_ampvel.bin", 0, 240)

# GLO Play disabled cells keep their DISABLED labels and values in poly mode.
glo = frames["p31_glo_play.bin"]
for col in (2, 3):
    x0 = col * 60
    label = sum(1 for y in range(180, 196) for x in range(x0 + 2, x0 + 58)
                if glo[y * 240 + x] == C["DISABLED"])
    value = sum(1 for y in range(196, 222) for x in range(x0 + 2, x0 + 58)
                if glo[y * 240 + x] == C["DISABLED"])
    assert label > 10 and value > 10, f"p31_glo_play: K{col+1} disabled state lost ({label}, {value})"

# Navigation returns and borrow release restore the value markers immediately.
for before, after in (("p31_borrow_before.bin", "p31_borrow_released.bin"),
                      ("p31_cutoff_base.bin", "p31_cutoff_base_return.bin"),
                      ("p31_env_adsr.bin", "p31_env_adsr_return.bin"),
                      ("p31_glo_play.bin", "p31_glo_play_return.bin")):
    assert diff_count(frames[before], frames[after]) == 0, f"{after}: screen changed after return"
for row in ("ratio", "fine", "level"):
    a = frames[f"p31_{row}_value.bin"]
    b = frames[f"p31_{row}_value_return.bin"]
    assert diff_count(a, b, (0, 176, 240, 240)) == 0, f"{row}: value cells did not return"
assert diff_count(frames["p31_pm_value.bin"], frames["p31_pm_value_return.bin"]) == 0, \
    "PM value screen changed after return"
assert diff_count(frames["p31_lfo_value.bin"], frames["p31_lfo_value_return.bin"]) == 0, \
    "LFO Rate value screen changed after return"

# Every PNG is a real 240x240 capture matching its RGB565 fbdump.
expected = list(frames) + ["p31_pm_index_control.bin", "p31_glo_ampvel.bin"]
expected = sorted(set(expected))
for bin_name in expected:
    png = d / (bin_name[:-4] + ".png")
    assert png.is_file(), f"missing screenshot {png.name}"
    raw = load_bytes(bin_name)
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
                raise AssertionError(f"{png.name}: pixel {i} differs from {bin_name}")
    else:
        assert png.stat().st_size > 1000, f"{png.name}: empty PNG"

# Review-only HEAD comparison: only the four top strokes may differ from HEAD.
base = d / "head-before"
if base.is_dir():
    top_rows = (0, 176, 240, 178)
    for name in expected:
        old_path = base / name
        if not old_path.is_file():
            continue
        old = [(old_path.read_bytes()[i] << 8) | old_path.read_bytes()[i + 1]
               for i in range(0, 240 * 240 * 2, 2)]
        cur = load_fb(name)
        assert diff_count(old, cur, (0, 0, 240, 176)) == 0, f"{name}: pixels above cells changed vs HEAD"
        assert diff_count(old, cur, (0, 178, 240, 240)) == 0, f"{name}: pixels below top stroke changed vs HEAD"
        if name in value_names or name in ("p31_env_response.bin", "p31_glo_ampvel.bin"):
            assert diff_count(old, cur, top_rows) == 0, f"{name}: unchanged screen differs from HEAD"
        else:
            assert diff_count(old, cur, top_rows) > 0, f"{name}: role marker did not change top stroke vs HEAD"

print("P3.1 SEL marker LCD checks OK (amber/turquoise/violet top strokes, focus bright/dim, "
      "borrow/return, cutoff/LFO routes, unchanged ADSR/Response/Play, 240x240 PNGs)")
