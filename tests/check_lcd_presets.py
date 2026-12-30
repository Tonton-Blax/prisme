#!/usr/bin/env python3
"""Lot 11 LCD header pixel check on captures produced by tests/presets.txt (fbdump raw RGB565)."""
from pathlib import Path
import sys

d = Path(sys.argv[1])


def load_fb(name):
    raw = (d / name).read_bytes()
    assert len(raw) == 240 * 240 * 2, f"unexpected fbdump size for {name}: {len(raw)}"
    px = []
    for i in range(0, len(raw), 2):
        px.append((raw[i] << 8) | raw[i + 1])
    return px


def band(px, x0, y0, x1, y1):
    return tuple(px[y * 240 + x] for y in range(y0, y1) for x in range(x0, x1))


fb1 = load_fb("lcd_001.bin")
fb5 = load_fb("lcd_005.bin")
fb128d = load_fb("lcd_128_dirty.bin")
fb128c = load_fb("lcd_128_clean.bin")
fb128r = load_fb("lcd_128_after_reboot.bin")

# Number area (x 9..32, y 6..21) and name area (x 36..118, y 6..21) contain lit text pixels.
BG = fb1[0]  # header background at corner (0,0)


def lit_count(px, x0, y0, x1, y1):
    b = band(px, x0, y0, x1, y1)
    bg = px[y0 * 240 + x0]
    return sum(1 for v in b if v != bg)


assert lit_count(fb1, 9, 6, 33, 21) > 30, "001 digits not drawn on LCD header"
assert lit_count(fb1, 36, 6, 120, 21) > 40, "GLASS name not drawn on LCD header"
assert lit_count(fb128c, 9, 6, 33, 21) > 30, "128 digits not drawn on LCD header"
assert lit_count(fb128c, 36, 6, 120, 21) > 20, "INIT name not drawn on LCD header"

# Number+name band differs between 001 GLASS, 005 INIT and 128 INIT.
b1 = band(fb1, 8, 4, 125, 23)
b5 = band(fb5, 8, 4, 125, 23)
b128 = band(fb128c, 8, 4, 125, 23)
assert b1 != b5 and b1 != b128 and b5 != b128, "preset number/name header did not change across presets"

# Dirty dot renders in name area when dirty and clears after SAVE; preset number unchanged by dirty flag,
# and content below top bar (y >= 28) untouched.
assert band(fb128d, 0, 28, 240, 240) == band(fb128c, 0, 28, 240, 240), "dirty state changed pixels below top bar"
assert band(fb128d, 34, 4, 125, 23) != band(fb128c, 34, 4, 125, 23), "dirty dot not shown in name area when dirty"
assert band(fb128d, 8, 4, 34, 23) == band(fb128c, 8, 4, 34, 23), "128 digits changed by dirty indicator"
# Clean slot 128 number + name header before SAVE matches clean slot 128 number + name after reboot pixel-exact
# (x 135..175 is the separate OCT/volume readout which may show +/- format; excluded intentionally).
assert band(fb128c, 8, 4, 125, 23) == band(fb128r, 8, 4, 125, 23), "clean 128 INIT number/name not stable after reload"

print("LCD preset header checks OK (001/005/128 names+numbers, dirty dot clear/set, reload stable)")
