#!/usr/bin/env python3
"""Direct-ADSR LCD checks on native 240x240 RGB565 captures.

Run tests/ui.txt, tests/env.txt, tests/response.txt and tests/lfo_rate_ui.txt
into the same output directory first. Checks use exact band coordinates in
prisme/display.h, not screen-change snapshots: ADSR/Response/Rate focus, wide
cells, curves, units, English identities and SAVE/reload persistence.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
d = Path(sys.argv[1])


def palette():
    text = (ROOT / "prisme" / "display.h").read_text()
    out = {}
    for name in ("INK", "PAPER", "MUTE", "TRACE", "GOLD", "GRID", "DISABLED",
                 "SEL_DEPTH", "SEL_SOURCE_DIM", "SEL_DEPTH_DIM"):
        m = re.search(r"#define\s+" + name + r"\s+RGB\((\d+),\s*(\d+),\s*(\d+)\)", text)
        assert m, f"missing palette color {name}"
        r, g, b = map(int, m.groups())
        out[name] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return out


C = palette()


def load_fb(name):
    raw = (d / name).read_bytes()
    assert len(raw) == 240 * 240 * 2, f"unexpected fbdump size for {name}: {len(raw)}"
    px = [(raw[i] << 8) | raw[i + 1] for i in range(0, len(raw), 2)]
    assert sum(v != C["INK"] for v in px) > 15000, f"{name}: screen mostly empty"
    return px


def count(px, box, colors):
    x0, y0, x1, y1 = box
    if isinstance(colors, int):
        colors = (colors,)
    return sum(1 for y in range(y0, y1) for x in range(x0, x1) if px[y * 240 + x] in colors)


def diff_count(a, b, box):
    x0, y0, x1, y1 = box
    return sum(1 for y in range(y0, y1) for x in range(x0, x1) if a[y * 240 + x] != b[y * 240 + x])


def gold_centroid(px):
    pts = [(x, y) for y in range(80, 144) for x in range(240) if px[y * 240 + x] == C["GOLD"]]
    assert len(pts) > 20, "highlighted ADSR segment missing from graph"
    return sum(x for x, _ in pts) / len(pts)


def check_active_tab(px, active):
    regions = ((30, 55), (55, 75), (75, 95), (95, 120))
    for k, (x0, x1) in enumerate(regions):
        n = count(px, (x0, 46, x1, 50), C["GOLD"])
        assert (n > 10) if k == active else (n == 0), f"E{k+1} tab underline wrong: {n}"


def check_phase_capture(name, phase, envelope):
    px = load_fb(name)
    check_active_tab(px, envelope)
    for col in range(4):
        top = count(px, (col * 60 + 1, 176, col * 60 + 59, 178), C["GOLD"])
        assert (top > 80) if col == phase else (top == 0), f"{name}: K{col+1} focus border wrong"
        cap = count(px, (50 + col * 23, 150, 67 + col * 23, 169), C["GOLD"])
        assert (cap > 5) if col == phase else (cap == 0), f"{name}: phase caption focus wrong"
        label = count(px, (col * 60 + 2, 180, col * 60 + 58, 196), (C["GOLD"], C["MUTE"]))
        assert label > 20, f"{name}: phase label K{col+1} missing"
        value = count(px, (col * 60 + 2, 196, col * 60 + 58, 222),
                      (C["GOLD"], C["PAPER"], C["MUTE"]))
        assert value > 20, f"{name}: phase value K{col+1} missing"
        if col != 2:
            unit = count(px, (col * 60 + 5, 222, col * 60 + 55, 238), C["MUTE"])
            assert unit >= 2, f"{name}: time unit K{col+1} missing"
    return px


# The four E1 captures prove that ALGORITHM/K focus selects the corresponding
# physical column and ADSR segment, independently of the E1 destination row.
phase_names = ("attack", "decay", "sustain", "release")
centroid_ranges = ((0, 60), (60, 120), (120, 180), (180, 240))
e1 = []
for phase, (name, limits) in enumerate(zip(phase_names, centroid_ranges)):
    px = check_phase_capture(f"env_e1_{name}.bin", phase, 0)
    centroid = gold_centroid(px)
    assert limits[0] < centroid < limits[1], f"E1 {name}: wrong highlighted segment ({centroid:.1f})"
    e1.append(px)

# E4 proves destination identity and a seconds-valued Release. Its unit-only
# bottom strip differs from E1's milliseconds strip; values stay inside dials.
e4_release = check_phase_capture("env_e4_release.bin", 3, 3)
assert gold_centroid(e4_release) > 180, "E4 Release segment not highlighted"
assert diff_count(e1[3], e4_release, (8, 150, 30, 169)) > 10, "E1/E4 caption identity did not change"
assert diff_count(e1[3], e4_release, (185, 222, 235, 238)) > 5, "seconds unit did not replace milliseconds"
check_phase_capture("env_e4_attack_fine.bin", 0, 3)

# Mode names occupy the right caption strip. Pairwise pixel differences there
# cannot come from phase focus (whose labels are much farther left).
modes = {name: load_fb(f"env_{name}.bin") for name in ("normal", "snappy", "analog")}
for name, px in modes.items():
    assert count(px, (170, 150, 232, 170), C["MUTE"]) > 20, f"{name}: mode caption missing"
mode_box = (170, 144, 240, 176)
assert diff_count(modes["normal"], modes["snappy"], mode_box) > 20, "Normal/Snappy caption identical"
assert diff_count(modes["normal"], modes["analog"], mode_box) > 20, "Normal/Analog caption identical"
assert diff_count(modes["snappy"], modes["analog"], mode_box) > 20, "Snappy/Analog caption identical"

# SAVE/reload leaves the selected E4 Release dial and caption pixel-identical;
# tests/env.txt separately checks all sixteen reloaded values directly.
reloaded = check_phase_capture("env_reload_e4_release.bin", 3, 3)
assert diff_count(e4_release, reloaded, (180, 176, 240, 240)) == 0, "reloaded Release dial changed"
assert diff_count(e4_release, reloaded, (0, 144, 240, 176)) == 0, "reloaded ENV caption changed"

# P2.2 Response: two 120 px cells, bounded focus, destination tabs and curves.
def check_response(name, envelope, focus):
    px = load_fb(name)
    check_active_tab(px, envelope)
    for col in range(2):
        x0 = col * 120
        top = count(px, (x0 + 1, 176, x0 + 119, 178), C["GOLD"])
        assert (top > 150) if col == focus else (top == 0), f"{name}: wide K{col+1} focus wrong"
        label = count(px, (x0 + 4, 180, x0 + 116, 196), (C["GOLD"], C["MUTE"]))
        assert label > 40, f"{name}: wide K{col+1} label missing"
        value = count(px, (x0 + 4, 196, x0 + 116, 222), (C["GOLD"], C["PAPER"], C["MUTE"]))
        assert value > 40, f"{name}: wide K{col+1} value missing"
    assert count(px, (35, 150, 145, 169), C["PAPER"]) > 40, f"{name}: RESPONSE caption missing"
    assert count(px, (170, 150, 232, 169), C["DISABLED"]) > 10, f"{name}: K3/K4 OFF missing"
    assert count(px, (0, 80, 240, 144), C["GOLD"]) > 20, f"{name}: response curve missing"
    assert count(px, (12, 82, 90, 98), C["MUTE"]) > 10, f"{name}: curve label missing"
    return px


zero = check_response("response_e1_zero.bin", 0, 0)
velocity = check_response("response_e1_velocity.bin", 0, 0)
key = check_response("response_e1_key.bin", 0, 1)
assert diff_count(velocity, key, (0, 80, 240, 144)) > 100, "Velocity/Key curves did not change"
assert diff_count(velocity, key, (0, 176, 240, 240)) > 100, "wide-cell focus did not change"
e2 = check_response("response_e2.bin", 1, 0)
assert diff_count(zero, e2, (8, 150, 30, 169)) > 10, "Response E1/E2 identity did not change"
reload_e2 = check_response("response_reload_e2.bin", 1, 0)
assert diff_count(e2, reload_e2, (0, 176, 240, 240)) > 100, "reloaded Response values not drawn"
check_response("response_reload_e1.bin", 0, 0)


def check_amp(name):
    px = load_fb(name)
    assert count(px, (1, 176, 239, 178), C["GOLD"]) > 300, f"{name}: full-width Amp focus missing"
    assert count(px, (4, 180, 236, 196), (C["GOLD"], C["MUTE"])) > 60, f"{name}: Amp label missing"
    assert count(px, (4, 196, 236, 222), (C["GOLD"], C["PAPER"], C["MUTE"])) > 60, f"{name}: Amp value missing"
    assert count(px, (9, 150, 155, 169), C["PAPER"]) > 40, f"{name}: AMP VELOCITY caption missing"
    assert count(px, (170, 150, 232, 169), C["DISABLED"]) > 10, f"{name}: K2-K4 OFF missing"
    assert count(px, (0, 80, 240, 144), C["GOLD"]) > 20, f"{name}: Amp curve missing"
    return px


amp100 = check_amp("response_amp_100.bin")
amp50 = check_amp("response_amp_50.bin")
assert diff_count(amp100, amp50, (0, 80, 240, 144)) > 50, "Amp curve did not follow sensitivity"
assert diff_count(amp100, amp50, (0, 176, 240, 240)) > 50, "Amp value did not change"
reload_amp = check_amp("response_reload_amp.bin")
assert diff_count(amp50, reload_amp, (0, 80, 240, 240)) == 0, "reloaded Amp screen changed below top bar"

# P2.3 LFO Rate: four physical columns, source/depth chip, OFF retention and CC.
def lfo_top_color(role, focus, col):
    if role == "source":
        return C["TRACE"] if col == focus else C["SEL_SOURCE_DIM"]
    if role == "depth":
        return C["SEL_DEPTH"] if col == focus else C["SEL_DEPTH_DIM"]
    return C["GOLD"] if col == focus else C["GRID"]


def check_lfo(name, focus, role="value", route=True, off=False, cc=False):
    px = load_fb(name)
    for col in range(4):
        top = count(px, (col * 60 + 1, 176, col * 60 + 59, 178),
                    lfo_top_color(role, focus, col))
        assert top == 116, f"{name}: L{col+1} {role} top marker wrong ({top})"
        label = count(px, (col * 60 + 2, 180, col * 60 + 58, 196), (C["GOLD"], C["MUTE"]))
        assert label > 10, f"{name}: L{col+1} label missing"
        value = count(px, (col * 60 + 2, 196, col * 60 + 58, 222),
                      (C["GOLD"], C["PAPER"], C["MUTE"]))
        assert value > 10, f"{name}: L{col+1} value missing"
    assert count(px, (8, 145, 160, 160), (C["GOLD"], C["PAPER"], C["TRACE"], C["MUTE"])) > 20, \
        f"{name}: Rate caption missing"
    if route:
        assert count(px, (150, 82, 232, 99), (C["TRACE"], C["MUTE"])) > 10, \
            f"{name}: source/depth graph chip missing"
        assert count(px, (170, 161, 232, 176), C["MUTE"]) > 5, f"{name}: K hint missing"
    if off:
        assert count(px, (10, 161, 90, 176), C["MUTE"]) > 10, f"{name}: OFF (kept) missing"
    if cc:
        assert count(px, (10, 161, 55, 176), C["TRACE"]) > 5, f"{name}: source CC missing"
    return px


lfo_value = check_lfo("lfo_rate_value.bin", 0, route=False)
lfo_source = check_lfo("lfo_rate_source.bin", 0, role="source")
lfo_depth = check_lfo("lfo_rate_depth.bin", 0, role="depth")
lfo_extreme = check_lfo("lfo_rate_extreme.bin", 0, role="depth")
lfo_off = check_lfo("lfo_rate_off_kept.bin", 0, role="source", off=True)
lfo_off_depth = check_lfo("lfo_rate_off_depth.bin", 0, role="depth", off=True)
lfo_x4 = check_lfo("lfo_rate_x4_cc64.bin", 0, role="source", cc=True)
lfo_reload = check_lfo("lfo_rate_reload_depth.bin", 3, role="depth", off=True)
assert diff_count(lfo_value, lfo_source, (0, 176, 240, 240)) > 100, "Rate Value/Source cells identical"
assert diff_count(lfo_source, lfo_depth, (0, 176, 240, 240)) > 100, "Rate Source/Depth cells identical"
assert diff_count(lfo_depth, lfo_extreme, (0, 176, 240, 240)) > 50, "signed Rate extremes not drawn"
assert diff_count(lfo_off, lfo_off_depth, (0, 176, 240, 240)) > 100, "OFF Source/Depth cells identical"
assert diff_count(lfo_off, lfo_x4, (0, 144, 240, 176)) > 20, "OFF/CC caption did not change"
assert diff_count(lfo_off_depth, lfo_reload, (0, 176, 240, 240)) > 100, "reloaded Rate values/focus wrong"

print("ADSR + Response + LFO Rate LCD checks OK (focus, signed values, source/depth chips, "
      "OFF retained depth, CC and SAVE/reload)")
