# PRISME 03 — Lot 10: v3 data model, storage and budget

**Verdict.** **128 full presets (8 groups of 16) fit comfortably without compression, without bypassing the BSP store and without degrading the audio engine**, provided FX delay lines live in the BSP pool section (`.pool`, via `PLAT_POOL`) and modulation/FX arithmetic outside the sample kernel stays in XIP `engine.c` (or uses part of the 27 KB free RAM-code budget). The recommended capacity is **128 presets** (`001–004` factory, `005–128` INIT per lot 11). No ARP or sequencer memory, pages or state bytes are reserved.

**What is measured vs projected.** Everything labelled *measured* below comes from compiling the real BSP/platform code (unmodified `fm1-base` / `felucca-bsp` / `fm1-emu`) and reading linker maps, ELF symbols, `sizes.json`, emulated pi32v2 RAM dumps, emulated SPI NOR flash images or Chrome/WASM state. Everything labelled *projection* is derived from those measurements plus formulas documented here. No physical FM-1 was touched, no hardware was flashed, no hardware MIDI was accessed, and nothing was committed or pushed. All target and Web probe builds ran in isolated temporary directories outside the repository's `prisme/build`.

**Reproducibility anchor.** Verified on commit `1119be68d92818e69816ecb273db4bc419b40997` with a single full run of `.venv/bin/python tools/budget_v3_probe.py` (exit 0; JSON report written to `<work>/budget_v3_results.json`; probe script verified `protected_files_unchanged: true` over its protected source/doc/HTML/ZIP/Makefile paths plus the pre-existing `prisme/build/sizes.json`).

---

## 1. Proposed v3 data model (measured layout and domains)

### 1.1 `PatchV3` — 137 bytes, alignment 1, no padding

| Offset | Size | Field | Type | Domain and default |
|---:|---:|---|---|---|
| 0 | 76 | `v[19][4]` | `int8_t` | Exact v2 `v` (`PARAMS=19`); `minimum[j]…maximum[j]`, `PM_MOD_SRC` control-only (`NONE` or `E1..X4`) |
| 76 | 21 | `g[21]` | `int8_t` | Exact v2 `g` (`GLOBALS=21`); `gminimum…gmaximum`; four cutoff routes `CUT1..4_SRC` (`NONE` or `E1..X4`) and `CUT1..4_DEPTH` (`-100..100`) **unchanged** |
| 97 | 12 | `msrc[3][4]` | `int8_t` | Modulation source for operator `i` (`0..3`) parameter `r` (`0` Ratio, `1` Fine, `2` Level): `NONE` (0) or control source `E1..X4` (`5..18`, i.e. E1–4, L1–4, VEL=13, KEY=14, X1–4=15–18). `O1..O4` (`1..4`) rejected. Default `0` (OFF) |
| 109 | 12 | `mdepth[3][4]` | `int8_t` | Signed depth: Ratio `-24..+24` semitones, Fine `-100..+100` cents, Level `-100..+100` percent. Default `0` |
| 121 | 8 | `fx[8]` | `int8_t` | Chorus `Rate, Depth, Width, Mix` (`0..3`), plate `Size, Decay, Tone, Mix` (`4..7`), all `0..100`, no modulation routes. Defaults `{20,25,50,0, 50,40,50,0}` (both `Mix = 0`) |
| 129 | 8 | `name[8]` | `char` | Fixed 8 bytes, each in `0x20..0x7E` (printable ASCII), **space-padded, no NUL required**. Never pass to `%s`; UI copies 8 bytes to a `char[9]` with `out[8]=0`. Default `"INIT    "`, factory `"GLASS   "`, `"FLINT   "`, `"MIST    "`, `"SINE    "` |

Conventions verified in C on both host and pi32v2 via `_Static_assert` (`tests/budget_v3.h`):

- `sizeof(PatchV3) == 137`, `offsetof(v)=0`, `g=76`, `msrc=97`, `mdepth=109`, `fx=121`, `name=129`. Keeping the 97-byte v2 `Patch` as an exact byte prefix makes v2 migration a byte copy (`memcpy` of `v` and `g`) and preserves `v[RATIO]` in `0..18` (Ratio *modulation* depth in semitones is separate; stored base Ratio stays `0..18`).
- `src == NONE` with non-zero in-range `mdepth` is accepted by the validator and contributes 0 in the engine, matching existing v2 `CUT*_SRC/CUT*_DEPTH` and `PM_MOD_SRC/PM_MOD` rules (`engine.c` ignores depth when source is `NONE`). Migration always writes `src = 0, depth = 0`.
- Source enum identities (`NONE=0, O1..O4=1..4, E1..X4=5..18`) are **not renumbered**. `PM_SRC` still accepts `O1..O4`; `PM_MOD_SRC`, cutoff sources and new `msrc` are control-only.
- Global CCs `extcc[4]` are bank-wide, each `0..119` (CC 120/123 and CC 0 bank-select/mode policy unchanged; defaults `{1, 2, 11, 64}` from `BANK_CC_DEFAULT`). CC 64 remains only a modulation source. `extcc` lives in the `OBJ_BANK` manifest, not per preset or per group.
- **Neutral render measured:** host FNV-1a PCM hashes over 300 × 128-frame blocks for all four factory sounds (SINE filter-off, FLINT Ladder mono, MIST K35 + routes, GLASS K35 + KEY + VEL PM Mod, with CC1 and bend active) are **bit-identical** between baseline `engine.c` and the v3 probe `engine.c` with v3 routes OFF and FX mixes 0 (`hashes`: `69035ec9ed86c921`, `f133c4c31e9c110f`, `9b2c4dd197c2309b`, `c81f71fa0f5a51d3`). Migrated v1/v2 `PatchV3` first 97 bytes also match v2 `Patch` byte-for-byte and render identical PCM hashes in `tests/budget_v3.c`.
- **Version constants trap for lot 11:** v1 is `0x50525301`, v2 is `0x50525302`, v3 is `0x50525303` (`"PRS"` + format byte). `engine.c` currently tests `version == BANK_VERSION` (`bank_valid` and `bank_decode`). Lot 11 must introduce explicit `BANK_VERSION_V2 = 0x50525302u` and `BANK_VERSION_V3 = 0x50525303u` and decode v2 by comparing against `0x50525302`, not by bumping `BANK_VERSION` and leaving `bank_decode`'s v2 branch comparing against the new constant. Preserve historical `bank_decode` meanings (`1` = v2 migrated, `2` = v1 migrated) and add a separate return/loader path for native v3 (the reference `v3_bank_load` in `tests/budget_v3.h` returns `0` factory defaults, `1` v2 migrated, `2` v1 migrated, `3` native v3; `degraded`/`migrated`/`dirty` flags carry detail).

### 1.2 Store container headers and RAM bank (measured `sizeof`)

| Struct | Size | Alignment | Contents / `_Static_assert` offsets |
|---|---:|---:|---|
| `GroupHdr` | 16 B | 4 | `uint32_t magic = 0x50524733u` (`"PRG3"`), `uint16_t version = 3`, `uint16_t group` (`0..7`), `uint32_t set` (`0/1`, offset 8), `uint32_t gen` (`1..0xFFFFFFFE`, offset 12) |
| `GroupObj` | **2 208 B** | 4 | `GroupHdr h` at 0 + `PatchV3 p[16]` at 16 (`16 × 137 = 2 192 B` presets). `2 208 ≤ PLAT_STORE_MAX (3 840)` — **1 632 B (42.5 %) margin per object**; 57.5 % of max object size used |
| `ManifestV3` (`OBJ_BANK` payload in v3) | **52 B** | 4 | `uint32_t version = 0x50525303u` (0), `uint32_t bytes = 52` (4), `uint32_t active_set` (8), `uint32_t gen` watermark (12), `uint8_t extcc[4]` (16), `uint32_t group_gen[8]` (20, each `< m.gen`, `1..0xFFFFFFFE`) |
| `SnapshotV3` | **141 B** | 1 | `PatchV3 patch` + `uint8_t extcc[4]`; `mailbox[2]` = **282 B** measured by `nm` (was 202 B) |
| `V3Bank` (RAM bank state) | **17 780 B** | 4 | `GroupObj group[8]` at 0 (17 664 B), `uint32_t manifest_gen` (17664), `gen_alloc` (17668), `group_gen[8]` (17672), `flash_gen[2][8]` (17704), `extcc[4]` (17768), 4 `uint8_t` flags `active_set, dirty, migrated, degraded` (17772–17775), `uint32_t group_dirty` (17776) — zero internal padding |

`V3Bank` holds all 128 presets contiguously by group in RAM so preset recall never reads flash (and never writes flash). Formula for `G` groups of 16 with the same layout (placing `uint32_t` fields before `extcc`/flag bytes): `sizeof = 20 + 2220 × G` (`2 220 = 2 208` per `GroupObj` + 12 B of per-group gen arrays). At `G = 8` this is `20 + 17 760 = 17 780 B`, matching measurement. Raw preset data for 128 sounds is `128 × 137 = 17 536 B` (matching the plan's estimate); group headers add `8 × 16 = 128 B` and bank bookkeeping `116 B`.

---

## 2. Flash map, object identifiers and native BSP storage

### 2.1 Historical identifiers and calibration/system areas preserved

`OBJ_*` numbers are persisted inside `storage.c` `st_hdr_t.type` on flash and as decimal string keys in Web `localStorage`. Therefore `OBJ_BANK = 0`, `OBJ_PANEL = 1`, `OBJ_BLE = 2` keep both their enum positions and their `APP_STORE_MAP` addresses. New group objects are appended after `OBJ_BLE` (IDs `3..18`, `OBJ_NOBJ = 19`). Four 4 KiB-aligned A/B pair rules apply: `map[i]` sector A at `map[i]`, sector B at `map[i] + 0x1000`, pair span `[map[i], map[i] + 0x2000)`.

| Physical flash range | Size | Use and protection rule |
|---|---:|---|
| `0x00000–0x03FFF` | 16 KiB | Boot head (SPL, `isd_config`, JLFS entries; `key_mac` entry at `0xFF000`). Never touched |
| `0x04000–0x92FFF` | ~572 KiB | App area `[0x4000, 0x93000)` (`app_end` default `0x93000`; app.bin slot **581 564 B**). Keep `app_end` unchanged so code never grows over data |
| `0x93000–0x96FFF` | 16 KiB | `PLAT_XDATA0` (unused by PRISME). No store objects (`store_errors` refuses below `0x97000`) |
| **`0x97000–0xA6FFF`** | **64 KiB** | **Proposed set 0 group pairs**, object IDs `3..10` (`g = 0..7`): `map[3+g] = 0x97000 + 0x2000*g` → bases `0x97000, 0x99000, 0x9B000, 0x9D000, 0x9F000, 0xA1000, 0xA3000, 0xA5000` |
| **`0xA7000–0xB6FFF`** | **64 KiB** | **Proposed set 1 group pairs**, object IDs `11..18` (`g = 0..7`): bases `0xA7000, 0xA9000, 0xAB000, 0xAD000, 0xAF000, 0xB1000, 0xB3000, 0xB5000` |
| `0xB7000–0xDBFFF` | **148 KiB** (37 sectors) | Still free data area below `OBJ_PANEL`. Left untouched by this proposal |
| `0xDC000–0xDDFFF` | 8 KiB | `OBJ_PANEL` id 1 (`0xDC000` A / `0xDD000` B): `PAN5` 32-byte calibration. Never moved, never written by PRISME bank SAVE |
| `0xDE000–0xDFFFF` | 8 KiB | `OBJ_BLE` id 2 (`0xDE000` A / `0xDF000` B): reserved pair even though BLE is off. Never moved or written by bank SAVE |
| `0xE0000–0xE4FFF` | 20 KiB | OTA loader staging: `0xE0000` loader head, `0xE1000` backup journal (if `backup`), `0xE2000–0xE3FFF` crashlog (if `crash_history`), `0xE4000` debug stats, `0xE4F00` update record. Refused by `FL_STORE_OK` — never store here |
| `0xE5000–0xE6FFF` | 8 KiB | Felucca `FL_AUTO` pair: `store_errors` and `FL_STORE_OK` allow it, but `plat.h` `PLAT_XDATA1_LO` starts at `0xE5000` while `fm1_flash_policy.h` `FL_XDATA1_LO` is `0xE7000`, and `ldr_finish` scans it. **Deliberately not used** |
| `0xE7000–0xFBFFF` | 84 KiB | XDATA1 remainder; `BTIF` at `0xE9000` and SDK `USR` at `0xEA000–0xFBFFF` (`fm1pkg_make.py:175-176`); `ldr_finish` record scan covers `0xE7000–0xFB000` (`ldr_core.c:494-505`). Never store here |
| `0xFC000–0xFDFFF` | 8 KiB | `OBJ_BANK` id 0 (`0xFC000` A / `0xFD000` B) inside `FL_GLOB` (`0xFC000–0xFF000`), Felucca's settings pair. Allowed by `FL_STORE_OK` and `store_errors`; **above** `LDR_REC_HI = 0xFC000` so `ldr_finish` never scans it |
| `0xFE000–0xFEFFF` | 4 KiB | Remaining `FL_GLOB` sector, unused, untouched |
| `0xFF000–0xFFFFF` | 4 KiB | `key_mac`, never written |

`APP_STORE_MAP` for `OBJ_NOBJ = 19` (used in the verified target build and passing `build.py`'s target-compiled `store_probe.ll` + `store_errors` check with **0 errors**):

```c
enum { OBJ_BANK, OBJ_PANEL, OBJ_BLE, /* 0,1,2 */
       OBJ_GRP0, OBJ_GRP1, OBJ_GRP2, OBJ_GRP3, OBJ_GRP4, OBJ_GRP5, OBJ_GRP6, OBJ_GRP7,
       OBJ_GRP8, OBJ_GRP9, OBJ_GRP10, OBJ_GRP11, OBJ_GRP12, OBJ_GRP13, OBJ_GRP14, OBJ_GRP15,
       OBJ_NOBJ }; /* 19 */
#define APP_STORE_MAP {0xFC000u, 0xDC000u, 0xDE000u, \
    0x97000u, 0x99000u, 0x9B000u, 0x9D000u, 0x9F000u, 0xA1000u, 0xA3000u, 0xA5000u, \
    0xA7000u, 0xA9000u, 0xAB000u, 0xAD000u, 0xAF000u, 0xB1000u, 0xB3000u, 0xB5000u}
```

**Build-check blind spot reproduced (measured).** `tools/build.py:903-928` `store_errors()` verifies that each pair fits in an allowed window (`PLAT_DATA` `[0x97000, 0xE0000)`, `FL_GLOB` `[0xFC000, 0xFF000)`, or `FL_AUTO` `[0xE5000, 0xE7000)`) and `FL_STORE_OK` (`unity.c:431,442`, `fm1_flash_policy.h:59-60`) re-checks erase/program ranges at runtime, **but neither checks pairwise overlap between `APP_STORE_MAP` entries**. Measured with Python `build.store_errors`: placing an object at `0xDB000` (pair `0xDB000–0xDCFFF`, overlapping `OBJ_PANEL` at `0xDC000`) returns `[]` (no error). `v3_store_map_valid()` in `tests/budget_v3.h` adds historical offset equality, 4 KiB alignment, `FL_STORE_OK` window fit, packed-group placement below `0xDC000`, and full pairwise non-overlap; `tests/budget_v3.c` tests it against 12 bad-map mutations (all rejected). Lot 11 must keep this pairwise check in bank tests.

### 2.2 Update-loader safety of the chosen sectors

Checked against `felucca-bsp/loader/ldr_core.c`:

- Normal app writes are limited to `[0x4000, FL_APP_END)` = `[0x4000, 0x93000)` (`ldr_core.c:20-22`, `LDR_APP_HI`).
- `ldr_finish` (`ldr_core.c:494-505`) scans `4 KiB − 0x100` offsets from `LDR_REC_LO` up to below `LDR_REC_HI = 0xFC000`, **explicitly skipping `[LDR_DATA_LO = 0x97000, LDR_DATA_HI = 0xE0000)`** (`if (s - 0x1000 >= LDR_DATA_LO && s - 0x1000 < LDR_DATA_HI) continue;`). So group sectors `0x97000–0xB6FFF` are never scanned or zeroed by record-killing, and `0xFC000` is above the scan entirely.
- `res.bin` writes happen only when the package contains a resource entry (`resources` is not set in `prisme/fm1.toml` and lot 11 must not define `APP_RES_BASE` inside store sectors). `extra` regions are not used; even if used, `ldr_xres` refuses store sectors containing `"X0X0"` headers and only writes `[0x93000, 0x97000)` or `[0xE5000, 0xFC000)` (`ldr_core.c:437-443`).
- Slot-switch erases (`ldr_slot_switch`) only run when `app_end` differs from the installed slot end. Keep `fm1.toml` `app_end` and `app_steps` unset (as in v1/v2 and this probe).

### 2.3 Why native A/B pairs and ping-pong sets (no pool, no `st_revert`, no BSP changes)

- **Native API limit found:** public `plat.h` exposes only `plat_store_load`, `plat_store_head`, `plat_store_size`, `plat_store_save`, `plat_store_room`. `st_revert` and `st_load_prev` exist in `device/storage.c` as `static` functions (`storage.c:462,481`), are not declared in `plat.h`, and do not exist in `host/plat_host.c` (`store[obj]` single-copy array). Calling them from `app.c` would link on target (same `unity.c` TU) but **fail to link on host and Web**, or require patching `fm1-base`. The ping-pong + manifest-last protocol below uses **only public `plat_store_*`** (`load`, `size`, `head`, `save`) on target and works identically on host `storage.c` and Web `plat_host.c`.
- **Per-object atomicity (`storage.c`, non-pooled):** a save writes the non-current sector of the pair — payload from offset 256 in ≤256 B chunks, then the 32-byte commit header (`ST_MAGIC "X0X0"`, `type`, `slot`, `seq+1`, `len`, payload CRC-32, `hcrc`) **last** (`storage.c:408-445`), then **reads back and checks header and payload CRC** (`storage.c:446-451`, returning `-7` on mismatch). On load `st_current` picks the valid header with highest `seq` (`A` on tie) and checks payload CRC, falling back to the older valid copy if the newer payload fails CRC (`storage.c:172-196`). So one object is all-or-nothing across power cuts; a multi-object batch is not atomic without a manifest.
- **`APP_STORE_POOL` rejected for v3:**
  1. `main_fm1.c:1667-1669` calls `st_pool_boot()` at boot, which **writes and erases flash at boot** to migrate old A/B sectors into the pool (and with `APP_STORE_POOL_EMPTY`, erases placeholder copies at boot). That conflicts with *no implicit write during migration/load*.
  2. Pool lookup adds static RAM (`st_ps[max(OLD, N)]` of 12-byte entries, ~384 B for 32 sectors) and keeps `st_pool_saved` limited to the first 32 pooled object offsets (`storage.c:453`).
  3. Host/Web `plat_store_*` does **not** implement pools: `plat_host.c:1743` `plat_store_room()` returns `-1` ("the simulator's store has no pool") and `plat_host.c` stores one buffer per object regardless of `APP_STORE_POOL`. Testing pool exhaustion on host/browser with native `plat_store_*` would not model target behavior.
- **`APP_STORE_BOUNCE = 1` unnecessary:** it would shrink `st_buf` from 3 840 B to 256 B (−3 584 B `.bss`), but `storage.c:57-59` raises `#error` if combined with `backup = true`, and the default 3 840 B `st_buf` is already included in our measured 63 100 B `.data + .bss` with 35 204 B still free. Keep default `st_buf` (and keep `backup`/`companion` off unless re-budgeted).
- **Why two sets of 8 group objects (16 new objects = 128 KiB A/B flash) instead of 8 (64 KiB):** a failed multi-group SAVE must never leave half of the 128 presets from generation N+1 and half from N. Without `st_revert`/`st_load_prev`, a single-set layout that overwrites old copies before all groups succeed can mix generations after reboot. Writing to the **inactive** set and committing `OBJ_BANK` (`active_set`, `extcc`, `group_gen`) **last** keeps the active set's sectors completely untouched until commit. Flash is plentiful: 128 KiB of the 276 KiB free data window, leaving 148 KiB below `OBJ_PANEL` still free. Zero extra RAM is needed (inactive set is written from RAM one group at a time, never loaded unless committed).

### 2.4 Boot/load/migration and SAVE protocol (verified in `tests/budget_v3.h`)

**Boot / `v3_bank_load` — never calls `plat_store_save` or any flash write:**

1. `size = plat_store_size(OBJ_BANK)` (`st_size` verifies header and full payload CRC on target and returns `-1` when invalid/none). Exact size gate **before** `plat_store_load` prevents `st_load`'s length truncation (`storage.c:235-236` clamps `h.len` to `max` and returns `max`!) from accepting an oversized object.
2. **`size == 52` and valid `ManifestV3` (`v3_manifest_valid`):** load `active_set`'s 8 group objects from IDs `3+8*active_set+g` into RAM (`plat_store_size == 2208` and `plat_store_load == 2208` exact), requiring `GroupHdr` magic/version/`group == g`/`set == active_set`/valid `gen`, `h.gen == m.group_gen[g]`, and all 16 `PatchV3` domain checks. Each group's `extcc` is **not** in groups; global `extcc[4]` comes only from the manifest (`0..119` checked). Any single group failing load (CRC, size, header tag, gen mismatch or domain) is replaced **in RAM only** with INIT defaults for that group, sets `degraded = 1` and `dirty = 1` (so user is informed and next SAVE repairs it) without touching the other 7 groups. Return `3`.
3. **`size == 396` (v2) or `276` (v1):** load into `raw[396]` stack buffer (exact `load` return check) and call existing pure-RAM `bank_decode` (validates size, version and every field before touching output). Fill slots `0..3` from `bank_decode`'s four `Patch` slots via byte copy of the 97 v2 bytes + neutral v3 fields + slot names, and slots `4..127` with playable INIT defaults (1 operator sine start, Ratio index 3 = 1.00, `MIX[0] = 76`, filter off, all new routes OFF, FX mixes 0 — independent and playable; lot 11 finalises INIT voicing). `extcc` = v2 `extcc` (or `{1,2,11,64}` from v1 `bank_decode`). Set `migrated = 1`, `dirty = 0` (matching v2's `bank_migrated` behaviour: SAVE LED not forced, but explicit SAVE writes because condition is `dirty || migrated`), and internal `group_dirty = 0xFF`. Return `2` for v1, `1` for v2. Zero flash writes.
4. **Empty / wrong size / corrupt domain / unknown version:** fill 128 factory/INIT defaults (`001–004` GLASS/FLINT/MIST/SINE, `005–128` INIT) and default CCs in RAM, `dirty = 0, migrated = 0` (no nagging, never auto-repairs flash — matches v2 `load_bank` fallback). Return `0`.

**SAVE (`v3_bank_save`) — main loop only, never audio IRQ:**

- Entry guard: if `!dirty && !migrated` return `0` (**zero flash ops**). Validate RAM (`v3_bank_ram_valid` and `extcc`).
- Content tags (`gen`) are **content-version tags per logical group**, allocated from monotonically increasing `gen_alloc` on every group edit (`v3_bank_touch_group`), never reused for changed content. Initial fill on migration/factory uses tags `1..8` with `gen_alloc = 9`. `ManifestV3.gen` is committed as the `gen_alloc` watermark so every `group_gen[g] < manifest.gen` (cross-checked by `v3_manifest_valid`). `flash_gen[2][8]` caches what generation tag is known on flash per `(set, logical group)`; entries are trusted for skipping only if learned from a validated load of that set, from `plat_store_head` (optional scan; target `st_current` verifies full payload CRC) or from a `plat_store_save` of ours that returned `0`. After a boot load of v3, inactive-set `flash_gen` entries start at `0` (unknown → conservatively written on first SAVE after boot). A group is skipped on SAVE to `target` only when it is **not** marked dirty (`group_dirty` bit clear), `!migrated`, and `flash_gen[target][g]` is non-zero and equals RAM `group_gen[g]`. Because `group_dirty` is cleared only at commit, groups whose flash `target` copy lags RAM are always written to `target` before commit (our measured ping-pong sync rule: after a previous SAVE edited groups not yet in `target`, the next SAVE writes both the current dirty groups and those lagging groups — e.g. 3 groups in the `warm-dirty-groups` case = 36 ops; once both sets are synced, pure CC-only SAVE writes **0 group objects** — only the `OBJ_BANK` manifest, 1 erase and 3 flash ops).
- Writes each needed `GroupObj` (2 208 B) to `obj = 3 + 8*target + g` via `plat_store_save`. **On any nonzero return:** stop immediately (no further group saves, **no manifest write**), restore RAM header mirrors to committed view, keep `dirty`/`migrated`/`group_dirty` set, return `-1`. Flash `OBJ_BANK` still points to the old `active_set`, whose 8 group objects were never erased. On target `plat_store_save` returning nonzero means the object was not verified committed; on a rare `-7` after the commit header physically landed, RAM still points to the old set (or on retry rewrites the same target set) — never a partial bank.
- Only after **all** needed group saves return `0`, build and validate `ManifestV3` (`active_set = target`, `gen = gen_alloc` watermark, current `extcc`, `group_gen` tags) and call `plat_store_save(OBJ_BANK, &m, 52)`. `OBJ_BANK` itself is A/B atomic (writes non-current sector of `0xFC000/0xFD000`, commits header last). If that fails, return `-2` with RAM `active_set` unchanged (on next boot old manifest loads old set; even if the `-7` edge committed the manifest header in flash, all 8 groups of `target` were already verified saved before `OBJ_BANK` was touched, so next boot loads a complete S1, never a mix).
- Only after manifest `plat_store_save` returns `0`: flip RAM `active_set = target`, update `manifest_gen` and headers to committed state, clear `dirty`, `migrated`, `degraded`, `group_dirty`. Return `1`.

**SAVE cost and flash wear measured (host `storage.c` and pi32v2 `fm1-live` both give the same op counts):**

| Explicit SAVE case (when user pressed SAVE with changes) | Objects saved | Sectors erased (1 per object save) | Page programs (256 B chunks + 32 B header) | Total flash erase/program ops |
|---|---:|---:|---:|---:|
| First SAVE after boot from non-v3 / migration (inactive set unwritten) | 8 groups + `OBJ_BANK` = 9 | **9** | **82** (8×10 + 2) | **91** |
| Synchronising 3 changed/lagging groups | 3 groups + `OBJ_BANK` = 4 | 4 (measured 36 ops = 4 erases + 32 programs) | 32 | **36** |
| One dirty group (already-synced inactive set) | 1 group + `OBJ_BANK` = 2 | **2** | **12** (10 + 2) | **14** |
| CC-only SAVE (both sets already synced) | `OBJ_BANK` only | **1** | **2** | **3** |
| Clean SAVE (`dirty == 0 && migrated == 0`) | none | **0** | **0** | **0** |

Per group object (2 208 B): `ceil(2 208 / 256) = 9` payload pages + 1 header program = 10 programs + 1 erase = **11 flash ops**. Manifest (52 B): 1 payload page + 1 header = 2 programs + 1 erase = **3 ops**. Note `st_save` also reads back and CRC-checks the payload (read SPI ops, not counted in `flash_ops`); `plat_store_size` / `plat_store_head` at load also read flash.

---

## 3. Measured pi32v2 memory, stack, CPU2 and flash-image budget

### 3.1 Linker/build measurements (production flags, `cpu2 = true`, `toolchain = "open"`, `-O2` on `engine.c`, `-Os` unity)

All figures below are *measured* from `sizes.json` and ELF symbol tables produced by unmodified `build.py` (open LLVM toolchain in `.upstream/llvm/bin`, which runs all BSP checks: `ramcode`, `store_errors`, `mmio_check`, soft-double check, linker region bounds, and `pool_spare` check). Baseline unmodified v2 isolated build matched the repository's `prisme/build/sizes.json` **byte-for-byte** (`flash 104 840`, `ram 45 180`, `pool 30 984`, `ramtext 5 416`, `app_slot 581 564`).

`v3 probe` below is the full v3 budget probe built with production flags: 128 `PatchV3` in `V3Bank` RAM, `SnapshotV3` mailbox, 16-object `APP_STORE_MAP` (`store_probe.ll` and `store_errors` passed inside the target build), full v1/v2→v3 migration and ping-pong SAVE/load code linked and called, 12 modulation routes in `Engine`/`prepare`, 3 per-voice smoothing floats in `Voice`, and a runnable stereo interpolated chorus plus 15-line damped diffused plate (with delay arrays in `PLAT_POOL`) wired into `engine_render` (probe test CC handlers also linked).

| Budget region (BSP `app.ld` fixed layout) | Ceiling (BSP) | v2 baseline measured | v3 probe measured | Delta | Free headroom in v3 probe | Free % |
|---|---:|---:|---:|---:|---:|---:|
| App image in XIP (`flash`) vs app slot | 581 564 B | 104 840 B | **115 180 B** | +10 340 B | **466 384 B** | 80.2 % |
| RAM code `.ram_text` (incl. `.app_ram`) | 32 768 B | 5 416 B | **5 416 B** | **0 B** | **27 352 B** | 83.5 % |
| Static `.data + .bss` (`.pool` starts fixed at `0x01C20000`) | 98 304 B | 45 180 B | **63 100 B** | +17 920 B | **35 204 B** | 35.8 % |
| Pool `.pool` (`0x01C20000`…`0x01C74000` `_guard0`) | 344 064 B | 30 984 B | **243 364 B** | +212 380 B | **100 700 B** physical free; **92 508 B** above build.py's required 8 192 B `pool_spare` | 26.9 % above spare |

Additional measured SRAM/NOINIT facts:

- `PLAT_SPARE` (`.spare` section inside NOINIT, `0x01C7C000`–`0x01C7FD50` = 15 696 B total): ELF `_spare_start == _spare_end = 0x01C7C1F0` → **15 200 B free**, unused by the v3 probe (`sizes.json` does not count it because it is outside `RAM` and `POOL` regions; linker enforces NOINIT's 15 696 B size and `main_fm1.c:2005` zeroes it at boot, so it does **not** survive warm resets). `plat.h` comment says "about 13.8 KB"; measured from ELF symbols it is 15 200 B. Keep it as unallocated reserve — no need to spend it.
- Fixed stacks and guard bands (`app.ld`): main stack `0x01C74100`–`0x01C7A000` = **24 320 B** above 256 B guard `0x01C74000`; IRQ stack `0x01C7A100`–`0x01C7C000` = **7 936 B** above 256 B guard `0x01C7A000`. Do **not** shrink `main_stack`/`irq_stack`/`cpu2_stack` in `fm1.toml` (all are defaults with large margins below).
- CPU1 (second core) job stack in `.bss`: `fm1_cpu1_ustack` = **2 816 B** (`FM1_CPU1_USTACK_BYTES` default) plus 256 B `sstack` (`fm1_cpu1_ustack_top`…`fm1_cpu1_sstack_top`) = **3 072 B** total in `.bss` — **already included** in baseline 45 180 B and v3 63 100 B. Usable depth above its bottom 256 B guard is **2 560 B**.
- `.bss` large items already counted: `st_buf` **3 840 B** (BSP store payload buffer), `uo_ring` 8 192 B, `cosine` 4 100 B + `bend` 5 140 B (9 240 B), `filter_g_table` 2 052 B, `abuf`/`ua_ring` etc. None were removed or shrunk; `V3Bank` replaced `bank` (396 B) in the v3 probe.

Exact reconciliation of the **+17 920 B `.data + .bss` delta** (from `nm -S` symbol sizes):

| Symbol / component | v2 | v3 probe | Delta |
|---|---:|---:|---:|
| `bank` (396 B `Bank`) → `v3bank` (`V3Bank` 17 780 B) | 396 | 17 780 | **+17 384 B** |
| `mailbox` (`2 × Snapshot`): 202 B → 282 B (`2 × 141 B`) | 202 | 282 | **+80 B** |
| `syn` (`Engine`): 2 816 B → 3 168 B = +304 B route/FX arrays (`rt_tsrc` 48 + `rt_src` 48 + `rt_tdepth` 48 + `rt_depth` 48 + `rt_end` 48 = 240 B, plus `fx_t` 32 + `fx_cur` 32 = 64 B) + 48 B from `4 × 12 B` `Voice` growth inside `syn.v[4]` | 2 816 | 3 168 | **+352 B** |
| `work` (CPU2 private `Voice[2]`): 824 B → 848 B (`Voice` 412 → 424 B from `+3` floats `mod_rsemi, mod_cents, mod_lfac`) | 824 | 848 | **+24 B** |
| Subtotal of itemised symbol deltas | 45 180 (all v2 rows) | 63 020 | **+17 840 B** |
| Probe-only instrumentation globals (`v3_load_kind`, `v3_save_*` counters, `v3_probe_bad_patch`, `v3_test_cmd/arg`, `v3_stack_left[4]`, `cur_name_buf` static 9 B and alignment) | — | ~80 B | **+80 B** |
| **Total `.data + .bss` delta** | 45 180 | **63 100** | **+17 920 B** |

Removing the ~80 B probe-only instrumentation globals leaves `V3Bank` 17 780 B + mailbox 282 B + engine/CPU2 deltas fully budgeted at ~63.0 KB. Even with an additional **8 KiB contingency reserve** for lot 11/12 UI and lot 13 state additions in `.bss`, static `.data + .bss` stays around **71.1 KB of 98.3 KB** (~27.2 KB free). Rule for lot 13: **all FX delay lines go in `PLAT_POOL`, never `.bss`**.

### 3.2 Modulation, voices, CPU2 and snapshot accounting

- `Patch` (v2) = 97 B, `PatchV3` = **137 B** (+40 B per preset). Storing all 128 presets in RAM costs 17 536 B of raw preset data; `V3Bank` total is 17 780 B (group headers + gen/flag bookkeeping). Replacing v2's 396 B 4-slot `Bank` adds **17 384 B** net bank RAM.
- `Voice`: **412 B** in v2 → **424 B** in probe (+3 floats per voice for per-voice smoothed Ratio/Fine/Level route values). `Filter` inside `Voice` is **96 B** (`z[4]` 16 + `c[7]` 28 + `dc[7]` 28 + 4 floats 16 + 5 `uint8_t` padded = 96) — unchanged. `Osc` = **52 B** (`4 × 52 = 208 B` inside `Voice`), `Settings` = **80 B**, `Lane` (stack-local per-operator interpolation struct in `render_range`) = **92 B** → 4 lanes = **368 B stack** (unchanged). Ratio/Fine/Level routes update existing `Lane` `inc`/`di` and `mix` step endpoints in `prepare` (32-sample tick), so `kernel` did not grow.
- `Engine` (`syn`): 2 816 → **3 168 B** = +304 B `rt_*`/`fx_*` arrays + 48 B (`4 × 12 B` per-voice fields in `v[4]`). Route target/current/smoothed/tick-end arrays are global per current patch (in `syn`), **shared read-only during render** by CPU0 and CPU1 — so route *target* arrays are not duplicated per voice. Only `Voice.mod_*` (3 floats) is per voice.
- **CPU2 private memory and copies (measured):** `work[2]` = 848 B (`2 × 424 B`) + `aux[32]` 128 B + `aux_r[32]` 128 B = **1 104 B static `.bss`** (was 824 + 256 = 1 080 B, +24 B). Every active 2-core tick (`TICK = 32` samples, 1 378.125 Hz at 44.1 kHz) `engine_render` copies voices 2–3 into `work` and back (`4 × 424 = 1 696 B` copied per tick ≈ **2.34 MB/s** of SRAM traffic, up from `1 648 B`/tick ≈ 2.27 MB/s — negligible on this bus) and sums `aux`/`aux_r` (256 B of floats read per tick). CPU2 runs `worker` → `render_range` on `work` and `aux`/`aux_r` only. CPU1 job stack (`fm1_cpu1_ustack` 2 816 B in `.bss` above) measured below.
- **FX execution placement:** per lot 13 ("after summation of voices… before output protection"), chorus and plate process the stereo buses **once after CPU0/CPU1 voice buses are summed**, on **CPU0 only** (before DC blockers, MASTER and soft knee so DC/saturation still protect FX tails). Therefore FX state needs **zero CPU2 duplication** and zero extra 128-sample audio block buffers when applied in place on `bus`/`bus_r` (32-float buses already on stack: 2 × 32 × 4 = 256 B per `engine_render` frame, already in baseline).
- **Snapshots and SAVE buffers:**
  - `mailbox[2]` = **282 B** (`SnapshotV3` 141 B × 2, +80 B over v2). Atomic double-buffer publish (`revision` counter) unchanged; `app_render` applies one complete snapshot (`engine_set_v3` + `engine_cc_map`).
  - Bank RAM load/save uses `V3Bank` itself; `plat_store_save` on target copies payload into BSP's single existing `st_buf` (3 840 B, already in baseline `.bss`) — **the app adds no `PLAT_STORE_MAX` (3 840 B) heap or static buffer**. App-side SAVE temporaries are `tmp_gen`/manifest (~100 B stack) plus `GroupObj` header fields set in place; boot load uses `raw[396]` + `Bank` (~792 B stack) for legacy v1/v2 or a `GroupObj tmp` (2 208 B stack in prototype — lot 11 can load straight into `b->group[g]` after `plat_store_size == 2208` check to save ~2.2 KB stack, though measured main stack already fits comfortably with `tmp`).
  - There is **no `malloc`/heap** anywhere in firmware (freestanding `-fno-builtin`, no heap in `app.ld`).

### 3.3 FX memory reserve — interpolated stereo chorus + diffused modulated plate

Sized from first principles (published delay/filter equations, no third-party code copied). Delay lines are `float` (4 B) with **exact (non-power-of-two) ring lengths and counter wrap** (`w+1 >= L ? 0 : w+1`) and fractional linear-interpolation reads — avoids wasting ring capacity on power-of-two rounding:

| Reserve item | Sizing rule | Samples / floats | Bytes (measured arrays) | Budgeted reserve (incl. state slack) |
|---|---|---:|---:|---:|
| Chorus stereo lines L/R (`ch_buf[2][2048]`) | 2 × 2 048 samples = 46.4 ms max delay per channel at 44.1 kHz (far above chorus needs; covers wide modulation depth with interpolation slack) | 4 096 | **16 384 B** | 16 384 B + 1 024 B state reserve |
| Plate lines (`pl_buf[48 975]`), 15 lines | Dattorro reference lengths scaled `44 100 / 29 700`, each `+15 %` Size margin and `+4` interpolation guard, plus 100 ms pre-delay (`4 414` samples): lengths `247, 187, 652, 477, 1152, 7608, 3079, 6357, 1555, 7206, 4540, 5406, 1555, 4540, 4414` (offsets `0, 247, 434, 1086, 1563, 2715, 10323, 13402, 19759, 21314, 28520, 33060, 38466, 40021, 44561`) | 48 975 | **195 900 B** | 195 900 B + 1 024 B state reserve |
| FX state structs (`ch_st`, `pl_st`) | Measured `ch_st` 12 B (`ph[2]` + `w`), `pl_st` 84 B (`lp[4]`, `lfo`, `dampc`, `w[15]`) — both in `.pool` (`nm` size 84 for `pl_st`) | — | **96 B** | Covered by 2 × 1 024 B above |
| **Simultaneous chorus + plate total** | All in `PLAT_POOL` (`.pool`) | — | **212 380 B** linked into pool delta | **214 332 B (209.3 KiB)** reserved budget |

- Pool accounting: `30 984` (existing `cv_px` 30 720 + `ann` 264) + `212 380` = **243 364 B** measured `pool` — matches calculation **to the byte**. `build.py` default `pool_spare = 8 192 B` (no Wi-Fi) passes with **92 508 B** of pool still usable above that spare. If lot 13 adds more diffusers (say 2 extra allpass lines of ~4 096 B each), ~90 KB of pool headroom above spare remains available.
- **Why not power-of-two rounded lines:** rounding the 15 `+15 %` plate lines up to powers of two for `& (N-1)` masking gives 278 528 B for plate lines instead of 195 900 B (`+82 628 B` waste). With chorus (16 384 B) that is 294 912 B of FX lines, leaving only **9 976 B** above the required 8 192 B pool spare (versus **92 508 B** with exact counter-wrap lengths). Counter wrap costs one integer compare per line per sample — tiny compared with saved RAM.
- **Mix = 0 bypass:** probe FX returns before touching any state when effective mixes are 0 → exact dry pass-through (part of why the neutral-render PCM hashes above are bit-identical to v2). Lot 13 must still validate tail behaviour, mono fold-down, modulated depth range and tuned `Size/Decay/Tone` curves on this reserve.

### 3.4 Stack measurements on emulated pi32v2 (`fm1-live`, `FM1_STRICT=1`)

Measured on dedicated isolated builds identical to `base`/`v3` except `crash_history = true` in temp `fm1.toml` (enables BSP `stacks.c` painting of main/IRQ stacks with `PST_MARK` `0x4B545350` at boot). Cross-checked two independent ways: (a) leading unpainted-mark scan in `FM1_DUMPRAM` over `_ustack_lo.._ustack_top` and `_sstack_lo.._sstack_top`, and (b) calling BSP `plat_stack_left(PLAT_STK_MAIN/IRQ)` and storing results in a global array (`v3_stack_left`): **both agree to 0 bytes difference** on both main and IRQ stacks (`main_bsp_minus_mark_left_delta = 0`, `irq_bsp_minus_mark_left_delta = 0`). CPU1 stack measured via `plat_cpu2_stack()` and `C1MK` mark scan (`0x43314D4B`) — identical values.

`crash_history` instrumentation overhead measured: **+0 B `.data+.bss`, +0 B `.pool`, +0 B `.ram_text`**, and **+2 308 B flash** on v2 (`base_stk` vs `base`) / **+2 264 B flash** on v3 probe (`v3_stk` 117 444 B vs `v3` 115 180 B). Stack numbers below come from `v3_stk` (which contains all production `v3` code plus stack painting). Both runs completed full `4 500 ms` emulated time under `FM1_STRICT=1` with `starvedHalves = 0` and `audio_xruns = 0`.

Scenarios (differ — see note, not an A/B CPU attribution):
- `base_stk`: 4-note MIDI chord, filter screen and knob turns, preset changes, CC1 and bend, one `SAVE` button press.
- `v3_stk`: 4-note chord held while filling all 128 presets (CC 100), applying stress presets with filter on (Ladder and K35 passes), resonance/drive, all 4 cutoff routes, PM Mod on all operators and all 12 new Ratio/Fine/Level routes active, **probe chorus+plate FX forced ON continuously** (`v3_fx_force = 1`), screen changes/redraws, jumping across slots 20, 60, and **3 explicit multi-group SAVEs to real emulated SPI NOR while voices and FX are sounding** (`v3_save_calls = 3`, `v3_save_ok = 3`, `v3_save_err = 0`; `v3_fx_calls = 5 445`).

| Stack (BSP limits) | v2 `base_stk` used / free | v3 heavy probe `v3_stk` used / free | v3 used % | Free margin |
|---|---:|---:|---:|---:|
| Main stack (`_ustack_*`, 24 320 B above guard) | 1 080 B / 23 240 B | **3 748 B** / 20 572 B | 15.4 % | **20 572 B** (84.6 %) |
| IRQ stack (`_sstack_*`, 7 936 B above guard — includes `app_render` audio ISR, engine, filter and probe FX on CPU0, plus nested timer/fault levels) | 1 360 B / 6 576 B | **1 612 B** / 6 324 B | 20.3 % | **6 324 B** (79.7 %) |
| CPU1 job stack (2 560 B usable above its 256 B guard inside 2 816 B `fm1_cpu1_ustack`) | 732 B (`plat_cpu2_stack`) | **760 B** used | 29.7 % of 2 560 B | **1 800 B** above guard limit |

Notes on stack completeness and CPU headroom:

- **Why `stack_depth.py` IR-less output is not a proven bound:** running `fm1-base/tools/stack_depth.py` without LLVM `.opt.ll` IR (PRISME `fm1.toml` has neither `stack_check` nor `ir_pass`; `stack_check` also requires `ir_pass` set so `build.py` emits `*.opt.ll`) reported `main` 1 492 B (v2) / 4 084 B (v3) and nested IRQ 2 828 B / 3 136 B, but its own notes flag `recursion: 2` and `indirect, all taken: 10` and its paths merge CPU1 `worker`/`fm1_cpu1_main` into CPU0 `main`/`irq` call chains through unresolved indirect calls (`… st_read > worker > render_range > fm1_cpu1_main > kernel`). Use the painted-mark high-water measurements above as real measurements, and run `stack_check = true` with a pass-through `ir_pass` script in an isolated build at lot 13/14 for the IR-assisted static bound.
- **CPU2 fallback on CPU0 stack:** `engine.c:1485-1488` runs `worker(0)` locally on CPU0 if `plat_cpu2_wait()` fails after dispatch. That nests a `render_range` frame for 2 voices inside `app_render` on the **IRQ stack** (`ssp`). With 6 324 B IRQ stack still free above high-water, adding one local `render_range` (~1 KB estimated from worker path frames; `Lane[4]` is 368 B plus frames) fits comfortably, but the failure path itself was **not** fault-injected on `fm1-live` here (host `tests/play.c` covers CPU2 fallback on host). Re-run fallback and `--flaky-core1` scenarios on `fm1-live` at lot 13/14 and confirm IRQ stack peak.
- **Unexercised stack paths:** hardware calibration `panel_setup()` (OCT− + OCT+ at boot), USB SysEx/mirror/companion/backup handlers (disabled in `fm1.toml`), crash/fault handler beyond static estimate, and irregular human contact bounce. Keep default stack sizes (ample margin).
- **Preliminary CPU observation (not a lot-14 result):** the v3 heavy probe scenario peaked at `maxISR_us = 1 899 µs` (`maxDSP` peak counter consistent; **65.43 %** of 2 902.5 µs budget) in that single 4.5 s strict run with placeholder FX forced on; `base_stk` in its (lighter, non-FX-forced) scenario peaked at 1 168 µs (40.24 %). This shows the 128-preset memory/storage design runs inside the two-core architecture in strict emulation, **but does not certify lot 13 effects CPU**: lot 13 must implement/tune the final chorus and plate and lot 14 must run ≥ 30 s per filter model with all modulations, final effects, steals, CC/bend and screen activity and verify `< 70 %` with zero missed blocks. Also note `.ram_text` stayed 5 416 B only because FX and route math were in XIP `engine.c`; if lot 13 moves FX inner loops into `PLAT_RAM_CODE` (`.app_ram`), there are 27 352 B free (reserve up to 16 KiB without touching BSP ceilings).

---

## 4. Migration, partial SAVE and power-cut verification (measured)

### 4.1 Host tests on real unmodified BSP `device/storage.c`

`tests/budget_v3.c` `#include`s the **unmodified** `.upstream/fm1-base/device/storage.c` (default non-pooled, non-bounced configuration — `st_buf` = 3 840 B) with `APP_STORE_MAP` = `V3_STORE_MAP` and `OBJ_NOBJ = 19`, backed by a simulated 1 MiB NOR flash enforcing sector erase → `0xFF`, program `AND` bit semantics, ≤256 B page-boundary refusal (page wrap aborts test), and `FL_STORE_OK` store windows (`tests/storage_test.c` pattern). Fault injection reproduces both failure classes:

- **I/O error (`fail_at = N`):** `N`th erase/program changes no bytes and returns `-9` to `storage.c` (power stays on).
- **Power cut (`cut_at = N`):** `N`th op is half-applied (`2 048` of 4 096 B erased, or `n/2` payload bytes programmed — matching `fm1-emu`'s `spiflash.rs` `op()` model) and **every subsequent erase/program command is ignored**, while reads still work. After the run, `cut_at` is cleared, `st_buf` is poisoned with `0xA5`, and a fresh `v3_bank_load` runs from the surviving `nor` bytes (simulating power-on reset into surviving NOR).

Results (identical at `-O2 -Wall -Wextra -Werror` and with `-fsanitize=undefined -fno-sanitize-recover=all`):

- **Total: 16 923 checks, 0 failures.**
- **332 power-cut cases** and **326 write-error cases** swept at **every flash erase and page-program operation** of a clean reference SAVE, across 6 scenarios: `legacy-v1-first-save` (91 ops), `legacy-v2-first-save` (91 ops), `cold-v3-all-groups` (91 ops), `warm-dirty-groups` (36 ops = 3 groups + manifest), `warm-cc-or-sync` (14 ops = 1 group + manifest), `warm-pure-cc` (3 ops = manifest only). Also one extra uncut run (`total_ops + 1` cut index) per scenario confirms S1 commits cleanly.
- Every power cut at `cut <= total_ops` (all **332** of them):
  - made `v3_bank_save` return an error (`< 0`), kept RAM user edits and `dirty`/`migrated` flag intact;
  - on fresh boot from post-cut flash loaded **exactly S0** (`user_bank_equal` byte-compares all 128 × 137-byte presets and 4 CC bytes — **never a mix of S0 and S1 groups, never partial presets, never an INIT substitution**);
  - performed **zero flash writes on recovery boot** and left `degraded == 0` (`kind` back to v3 or legacy migration matching S0);
  - never modified any sector outside `OBJ_BANK` and the 16 group pairs (pre-seeded `OBJ_PANEL` calibration object, `OBJ_BLE` sentinels, XDATA0, OTA staging, AUTO/XDATA1, `key_mac` and free data sectors all byte-identical).
  - An explicit re-applied edit + SAVE after that reboot **succeeded in 332/332 cases** and reloaded exact S1 after another boot.
- Every write-error injection at `fail_at <= total_ops` (all **326** of them):
  - made `v3_bank_save` return `< 0` and **stopped at exactly `flash_ops == fail_at`** (zero further flash erase/program attempts after the failed op);
  - left RAM user presets and CCs byte-identical to pre-SAVE edits with `dirty` set, and left **exact S0** on flash after reboot;
  - **both** an in-session SAVE retry without reboot **and** a fresh boot followed by re-edit + SAVE reached and reloaded exact **S1** (652 retry paths verified).
- Total recovery saves verified across both fault classes: `332 + 2 × 326 = 984`.
- Domain/header/map tests (all passed): all 256 byte values for every `msrc`, `mdepth`, `fx` and `name` position; `extcc` 0–119 vs 120/255 exhaustive over all 4 slots; manifest `active_set` and `group_gen`/watermark limits; forged `GroupObj` saved with **valid BSP CRC** but wrong `GroupHdr.group` rejected by app header check with zero flash writes; oversized `OBJ_BANK` (397 B) rejected before load via exact `size` check; v1 (276 B) and v2 (396 B) migration preserves all 4 sounds' 68/97 payload bytes and CC rules, leaves output buffer untouched on decode failure, and produces bit-identical PCM render hashes to v2.

### 4.2 Target pi32v2 tests in `fm1-live` (real compiled `storage.c`, real SPI NOR model, `FM1_FLASH_CUT`)

These run the actual pi32v2 binary built with `build.py` (`v3` production flags, `cpu2 = true`) inside `.upstream/fm1-emu/target/release/fm1-live` against its emulated 1 MiB Puya P25Q80 flash (`--flash FILE` loads/saves the full 1 MiB chip image; `FM1_DUMPRAM` dumps 1 MiB SRAM read via `llvm-nm` symbol addresses).

- **Empty store boot:** `fm1-live` reports `flash: 0 erases / programs` (`0` flash ops). All 128 RAM slots pass domain checks, `extcc` = `{1,2,11,64}`, and all group sectors (`0x97000–0xB6FFF`) and `OBJ_BANK` sectors (`0xFC000–0xFDFFF`) remain `0xFF` in the saved flash image (no auto-format on first boot).
- **Legacy v1 (276 B) and v2 (396 B, custom CCs `[14,2,11,119]`) pre-seeded in `OBJ_BANK` at `0xFC000`** (with valid `"X0X0"` headers written by Python `zlib.crc32`, plus seeded `OBJ_PANEL` calibration and `OBJ_BLE` sentinel bytes):
  - Boot/migration: `fm1-live` reports **0** flash ops; the **entire 1 MiB flash file SHA-256 is byte-identical** before and after boot (proving zero implicit flash writes on target `storage.c`); `load_kind` = 2 (v1) / 1 (v2), `migrated` flag = 1, `dirty` = 0; RAM's 17 536 preset bytes + 4 CC bytes (`17 540 B`) are **byte-identical to a host binary running the same `v3_bank_load` reference code** (compiled fixture helper also asserts `save_calls == 0` and `v3_bank_ram_valid`).
  - **Physical SAVE button on target after v1 migration** (`FM1_BENCH_KEYS='1500:SAVE,1620:SAVE^'`): `v3_save_ok >= 1`. Byte comparison of pre/post 1 MiB flash images shows **exactly 9 sectors changed**: `0xA7000, 0xA9000, 0xAB000, 0xAD000, 0xAF000, 0xB1000, 0xB3000, 0xB5000` (set 1 copy-A sectors) and `0xFD000` (`OBJ_BANK` copy B). All 9 carry valid `"X0X0"` commit headers verified in Python (`hcrc` over bytes 0–27 and payload `crc` match `zlib.crc32`): group headers have `type` = 11…18, `len` = 2 208, `slot` = 0, `seq` = 1; manifest header has `type` = 0, `len` = 52, `slot` = 1, `seq` = 2. **Legacy v1 copy A at `0xFC000` is byte-identical** (still recoverable in flash), and `0xDC000–0xDFFF` (`OBJ_PANEL` + `OBJ_BLE`) are byte-identical. Clean reboot from saved flash: **0** flash ops on boot, `load_kind` = 3, `degraded` = 0, all 128 presets and CCs byte-identical to pre-reboot RAM.
- **Power cuts on emulated pi32v2 with `FM1_FLASH_CUT=N`** (Run 1 executes edit CCs then SAVE CC 102 with `FM1_FLASH_CUT=N`; `--flash` saves partial chip contents to disk; Run 2 is a separate fresh `fm1-live` process booting from that flash file with no keys and `FM1_DUMPRAM`):

| Target scenario | Clean SAVE flash ops | Cuts `N = 1..total_ops` tested | Run-1 SAVE reported error | Run-2 clean boot loads exact S0 (all 128 presets + CCs) | Run-2 boot flash writes | Recovery re-edit + SAVE + reboot loading exact S1 (subset checked) | `FM1_STRICT=1` cut subset |
|---|---:|---:|---:|---:|---:|---:|---:|
| Full bank (`full_8_groups`: all 8 groups + CC changed) | 91 | **91 / 91** | 91 / 91 | **91 / 91** | **0 in 91 / 91** (`degraded = 0`, `kind = 3`) | **26 / 26** | 10 cut indices `[1,2,10,11,12,22,44,89,90,91]`, **10 / 10** exact S0 & 0 boot writes |
| Two groups edited from fresh boot (`two_groups_0_7`, inactive set cold) | 91 | **91 / 91** | 91 / 91 | **91 / 91** | **0 in 91 / 91** | **26 / 26** | (same strict subset above on full-bank scenario) |

Both un-cut reference runs loaded exact S1 after reboot (`uncut_loads_S1: true`). Since `fm1-emu` models flash erase/program as instantaneous (see §7), these prove logical commit/CRC/A/B/power-cut correctness of real target `storage.c` and our protocol on the pi32v2 binary — **not** real hardware erase duration or audio-dropout behaviour during SAVE.

**`--quick-flash` selection and subset consistency (lot 10 correction 1).** Full mode tests every `N = 1..total_ops`. Quick mode (`--quick-flash`) tests stride-4 indices **unioned with all critical boundaries**: `1` (first erase), `2` (first page program), `3`, every 11-op group save's commit header (`11k`) and following op (`11k + 1`: next group erase or manifest erase), and the manifest's own last three ops (`total_ops - 2` manifest erase, `total_ops - 1` manifest payload page program, `total_ops` manifest commit header). For `total_ops = 91` this guarantees `1, 2, 3, 11, 12, 22, 23, …, 88, 89, 90, 91` are all generated, including `2` and `total_ops - 1`. Recovery SAVE runs are restricted to cut indices **actually generated** (`recovery_cut_indices ⊆ cut_indices`, asserted in code, and each post-cut flash input file's existence is checked before `copy2`), and the JSON report lists `cut_indices`, `boundary_cut_indices` and `recovery_cut_indices` so subset inclusion can be audited directly. The `FM1_STRICT=1` cut subset is likewise drawn from the **same generated** `full_8_groups` cut indices (`subset_of_generated_full_cuts: true`), copies fresh `s0_flash` per index (never reusing a mutated flash file), and records per-cut `loaded_s0`, `zero_boot_writes`, `degraded` and `kind` results (all asserted).

Measured full `--quick-flash` run from a brand-new external directory (`.venv/bin/python tools/budget_v3_probe.py --work <new external path> --quick-flash`): **exit 0**, all default stages green (host C/UBSan, pi32v2 builds, strict stack runs, quick flash, strict cut subset, Node WASM and offline Chrome), `protected_files_unchanged: true`. Each flash scenario (`full_8_groups` and `two_groups_0_7`) ran **39 cuts** (`39` selected = stride 4 union boundaries, `1, 2, 3, 11, 12, 22, 23, …, 88, 89, 90, 91` all present, including `2` and `total_ops - 1 = 90`), **39 / 39** loaded exact S0 with 0 boot writes, and recovery ran on all **39 / 39** generated cuts (`recovery_indices_subset_of_generated_cuts: true`) with **39 / 39** loading exact S1. Strict subset: **12 cuts** `[1, 2, 3, 11, 12, 22, 44, 77, 88, 89, 90, 91]`, `subset_of_generated_full_cuts: true`, `all_passed: true` (every per-cut result had `loaded_s0`, `zero_boot_writes`, `degraded = 0` and `kind = 3`).

---

## 5. Web multi-object storage, key persistence and limits (measured)

### 5.1 How `fm1-base` Web persistence actually works (source-verified)

Files: `host/plat_host.c` (compiled into `app.wasm` via `web/emu/emu_web.c:13`), `web/emu/worklet.js`, `web/emu/index.html` (packed standalone by unmodified `tools/standalone.py`).

- **Key name and map shape:** `index.html:139` sets `STORE_KEY = "{{ID}}-emu-store"`, where `build.py:2476` replaces `{{ID}}` with `NAME = CONF["name"].lower()` = `"prisme"`. So the `localStorage` key is **`prisme-emu-store`**, and its JSON value is an object mapping **decimal object-ID strings** (`"0"`, `"3"`, …) to **base64 payloads**. Keep `fm1.toml` `name = "PRISME"` unchanged or the key changes and users' saved banks are orphaned. Group objects use keys `"3".."18"`, disjoint from legacy bank `"0"` and platform `"1"`/`"2"`.
- **Load path:** `index.html:593-599` `loadStore()` reads and base64-decodes the JSON object map; `worklet.js:55-60` on `{type:"load"}` copies each entry into WASM memory at `web_store(+obj)` (clamping length to `web_store_max()` = 3 840 via `.subarray(0, max)`) and calls `web_store_set_len`, which sets `store_len` directly **without** incrementing `store_writes` (`emu_web.c:217-222`, `plat_host.c:1703-1712`). `web_boot()` is called afterwards (`worklet.js:63`), so preloaded objects are in WASM store memory before `app_init` loads the bank. Measured `web_store_writes() == 0` after boot load.
- **Save/publish path:** `plat_host.c` `plat_store_save` writes `store[obj]` in WASM linear memory and increments `store_writes` (`plat_host.c:1744-1753`), rejecting `len > PLAT_STORE_MAX` (3 840) or `obj >= OBJ_NOBJ` and honouring `store_fail` (`flash_fail 1` host script hook, `plat_host.c:1748,4205` — useful for lot 11 browser failure tests). `worklet.js:118-126` `publish()` — when `web_store_writes()` changed, at ~30 Hz (`worklet.js:141` `currentTime - lastFrame >= 1/30`) — builds `msg.store` containing **all objects `0..web_nobj()-1` with `store_len >= 0`**. `index.html:600-605` `saveStore` serializes **all** of `msg.store` into one JSON string and issues **one synchronous `localStorage.setItem(STORE_KEY, ...)`** (atomic per key in HTML storage spec). On the single AudioWorklet thread, C `web_render` runs synchronously and `publish()` only runs in JS between `process()` quanta, so `msg.store` never snapshots in the middle of a synchronous C `v3_bank_save` call — a failed C SAVE leaves the old manifest `"0"` in `store[]`, which is then published atomically alongside any partially written inactive-set group objects, and the next boot still loads the old `active_set` (same transaction rule as target, plus single-key localStorage atomicity).
- **Multi-object RAM cost outside pi32v2:** `plat_host.c:1699` `store[OBJ_NOBJ][PLAT_STORE_MAX]` grows from `3 × 3 840 = 11 520 B` to `19 × 3 840 = 72 960 B` (**+61 440 B**) in host process `.bss` / WASM linear memory **only** — not pi32v2 SRAM. WASM initial memory is fixed at **32 MiB (33 554 432 B)** with 1 MiB stack (`build.py:2459-2460`), so +61 KB is ~0.18 % of WASM memory — no constraint. On pi32v2, `storage.c` uses the single shared `st_buf` (3 840 B) regardless of `OBJ_NOBJ`, and `map[OBJ_NOBJ]` is a `const` table in XIP `.rodata` flash (+64 B flash for 16 extra entries, **0 B extra RAM**).

### 5.2 Measured multi-object and key persistence results

**Node WASM AudioWorklet harness** (unmodified `fm1-base` `tests/emu_harness.mjs` `startEmu` on isolated `build.py --web` output; one fresh Node child process per boot so each reload is a fresh WASM/worklet realm):

| Step | Measured result |
|---|---|
| Fresh WASM boot | `web_nobj() = 19`, `web_store_max() = 3 840`, `load_kind = 0`, `web_store_writes() = 0` |
| Fill 128 presets + play note + explicit SAVE #1 | Note audible (peak `0.119`); `web_v3_save_rc() = 1`; `m.store` has **9 keys**: `"0"` (52 B manifest) and `"11".."18"` (2 208 B groups each); all headers/domains/`gen` cross-checks pass; simulated page `saveStore` JSON = **23 696 B** under `'prisme-emu-store'` |
| Fresh WASM boot from parsed `localStorage` JSON (`loadStore`) | `web_store_writes() = 0` on boot, `load_kind = 3` (native v3), `degraded = 0`; **all 128 presets + 4 CC bytes (`17 540 B`) byte-identical** to pre-reload RAM |
| Edit group 4 + SAVE #2 → third fresh boot | `m.store` now has **17 keys** (`"0"` + all 16 group objects `"3".."18"`, both ping-pong sets non-empty in WASM store); JSON = **47 305 B**; all `"0".."18"` keys present (none dropped); third boot `web_store_writes() = 0`, `load_kind = 3`, loads updated bank |

**Real Chrome via DevTools Protocol** (installed Google Chrome, `--headless=new`, fresh temp `--user-data-dir`, raw CDP over Node 26 built-in `WebSocket` — **no Playwright or npm install**; unmodified `tools/standalone.py` standalone HTML produced in an isolated temp directory; `Network.emulateNetworkConditions({offline: true, ...})` and `file://` URL):

- HTML contains `const STORE_KEY = "prisme-emu-store"` (verified string check).
- **v3 multi-group roundtrip:** fresh boot leaves `localStorage.getItem('prisme-emu-store')` `null` (no boot write). Edits via real page keydown handlers on knobs and PRESETS at slots **0 (group 0), 20 (group 1), 55 (group 3)** then real `.click()` on the `SAVE` button produce a `prisme-emu-store` JSON of **23 696 B** with exactly **9 keys** (`"0"` 52 B + 8 group keys of 2 208 B, here IDs `"11".."18"` with `active_set = 1`); `"1"`/`"2"` absent; manifest `version`, `bytes`, `active_set`, `group_gen` and all 128 group patches pass full domain checks in JS; group 0 slot 0 keeps name `"GLASS   "` and shows edited `INDEX[0]` byte (≠ factory 32). `Page.reload` + switch on: `localStorage` string is **byte-identical** to pre-reload post-SAVE string, and LCD canvas (`toDataURL()`) is **pixel-identical** at slots 0, 20 and 55 to pre-reload LCDs captured at the same UI focus column; subsequent preset navigation leaves `localStorage` byte-identical (preset recall writes nothing).
- **Legacy v1 in Web:** pre-seeding `'prisme-emu-store'` with `{"0": <276 B v1 base64>}` and reloading/switching on leaves `localStorage` **byte-identical to that exact string** (still 1 key, 276 B — zero implicit migration write). Auditioning via `'p'` (`Input.dispatchKeyEvent` like Playwright) changes LCD (sound plays) and still leaves `localStorage` unchanged. Explicit SAVE replaces it with v3: **9 keys**, `"0"` = 52 B manifest with `extcc` = `[1, 2, 11, 64]`, and group 0 slots 0–3 first 68 bytes equal the four v1 68-byte payloads **byte-for-byte**. Reload after SAVE leaves `localStorage` unchanged and still plays.
- **Legacy v2 in Web:** pre-seeding `"0"` with 396 B v2 bank and custom CCs `[7, 22, 64, 119]` leaves `localStorage` byte-identical on migration boot; explicit SAVE writes 52 B manifest with `extcc` = **`[7, 22, 64, 119]`** and all four **97-byte** v2 patches byte-identical inside group 0.
- **Offline & errors:** **10** network requests total, **all** `file:` or `data:` (`0` non-local requests), **0** uncaught page exceptions, **0** console errors.

### 5.3 Critical stock `worklet.js` hazard found and proven (and verified app-side fix)

`worklet.js:56-60` load loop iterates `Object.entries(m.store)` and does **not** check `+obj` bounds before constructing `new Uint8Array(this.mem.buffer, this.ex.web_store(+obj), b.length)` and calling `web_store_set_len(+obj, ...)`:

- For keys `"99"` or `"-1"`: `web_store(+obj)` returns **`0` (NULL)** (`emu_web.c:215` checks `obj < OBJ_NOBJ` on `uint32_t obj`; `"-1"` converts to `0xFFFFFFFF`). `worklet.js` therefore writes `b.length` bytes **at WASM linear address `0`**, and `web_store_set_len` silently ignores the index (`obj < OBJ_NOBJ` false).
  - *Measured proof:* in Node WASM, pausing `web_boot` via a wrapper on `WebAssembly.instantiate` (returning a plain-object `instance.exports` copy with `web_boot` replaced by a no-op so nothing rewrites address 0 after the load loop) with store keys `"99"` (32 `0x5A` bytes) and `"-1"` (32 `0x7D` bytes) gave address 0 bytes `7d7d7d…7d` (16 bytes hex `7d7d7d7d7d7d7d7d7d7d7d7d7d7d7d`) versus all `00` in a clean no-store boot. `web_store(99)` and `web_store(-1)` both measured `0`.
- For non-numeric own keys such as `"__proto__"` (created as an own enumerable data property by `JSON.parse` of a JSON string containing `"__proto__"`, or `Object.defineProperty`; note plain JS object literal `{ "__proto__": x }` sets prototype instead — verified subtlety in our tests): `+("__proto__")` = `NaN` → C `uint32_t obj` receives `0` → `web_store(0)` returns the **valid `store[0]` (`OBJ_BANK`) pointer** and `web_store_set_len(0, len)` **overwrites `store_len[0]`** to the injected byte length. So `"__proto__"` corrupts object 0's buffer and length in RAM rather than address 0.
- **Compatibility impact for PRISME:** `'prisme-emu-store'` is shared across builds that read that localStorage key on the same origin/browser profile. v2 builds used `OBJ_NOBJ = 3` (only key `"0"` in practice). After a v3 build saves keys `"3".."18"` into `'prisme-emu-store'`, opening an **already-built unmodified v2 `PRISME.html`** on that same localStorage would cause v2's stock `worklet.js` to write those 2 208-byte group objects at **WASM address 0** on switch-on — potentially crashing or corrupting the old page's WASM runtime before `web_boot`. Lot 11 cannot retroactively patch already-distributed v2 HTML files, so:
  1. Every **v3** build must guard `loadStore` (below).
  2. Document in the guide/release notes (lot 14) that users keeping old v2 HTML copies should export/save their v2 bank or use a separate browser profile before opening an old v2 HTML alongside v3-saved browser storage on the same origin.

**Verified fix (`safeLoadStore` filter):** accept only canonical non-negative integer string keys matching `^(0|[1-9][0-9]*)$` with numeric value `0 <= i < OBJ_NOBJ` (`19`), string values decoding to `1..3 840` bytes (`PLAT_STORE_MAX`), into a null-prototype result `Object.create(null)`. Tested in Node WASM on a valid saved v3 `localStorage` JSON **plus** poison keys `"99"`, `"-1"`, own enumerable `"__proto__"` (via `Object.defineProperty`) and oversized `"18"` (5 000 B): all four rejected (`Object.hasOwn` false for each), `web_store_len(99) = -1`, `web_store_len(18) = -1`, `web_store_len(0) = 52`, valid v3 bank still loads cleanly (`load_kind = 3`), and `Object.prototype` own-property count unchanged.

**How to install it in lot 11/12 without modifying MPL-2.0 `worklet.js` or `index.html`:** `tools/standalone.py` already injects an app-owned script block into `PRISME.html`. Append a tiny app-owned classic `<script>` (runs at page parse time, before the user clicks `#go` and `switchOn()` calls `loadStore()` at `index.html:652`):
`const _origLoadStore = loadStore; loadStore = function() { return filterStoreMap(_origLoadStore(), OBJ_NOBJ_EXPECTED, 3840); };`
where `filterStoreMap` checks `Object.keys(map)` against `/^(0|[1-9][0-9]*)$/` and `Number(k) < OBJ_NOBJ_EXPECTED` (`19`) and `map[k] instanceof ArrayBuffer && map[k].byteLength >= 1 && map[k].byteLength <= 3840`, copying accepted entries into `Object.create(null)`. Reassigning the declared global `loadStore` function binding is legal even in strict mode and leaves `worklet.js` and `index.html` byte-unmodified (MPL-2.0 clean and no BSP fork changes). Lot 11 should verify this wrapper in `tests/browser`-style Chrome reload tests.

### 5.4 Other Web persistence limits to document (not blockers for v3 model)

1. **Up to ~33 ms publish window before `localStorage` write:** `plat_store_save` updates WASM `store[]` immediately, but `worklet.js` only posts `msg.store` on its ~30 Hz `publish()` tick. If a user closes the tab within ~33 ms after SAVE, `localStorage` may miss the last SAVE (real FM-1 flash commits synchronously). Optional lot 12/14 hardening (app-side page/worklet bridge): flush on `pagehide`/`visibilitychange` — untested here.
2. **`saveStore` swallows storage exceptions silently:** `index.html:605` `catch {}` hides quota/private-mode `localStorage.setItem` failures from the C app, so `plat_store_save` returns `0` (`BANK SAVED`) even when only session RAM was updated. Measured JSON sizes are small (**23 696 B** one set, **47 305 B** both sets — well under typical ~5 MiB browser `localStorage` quotas, though exact quotas vary by browser and mode). Physical FM-1 `plat_store_save` reads back and verifies flash, so this limitation is Web-emulator-only.
3. **Browser scope tested:** Chrome (`file://`) only, per project target. Firefox/Safari `file://` `localStorage` persistence and private-window behaviour were not tested.

---

## 6. Fallback capacity in groups of 16 and revalidation gates

### 6.1 Capacity formula and steps below 128

Because **128 presets fit with 35 204 B free `.data+.bss` and 92 508 B pool free above `pool_spare`**, reducing capacity below 128 is **not justified by any measurement in lot 10**. Preset count also does **not** drive audio CPU cost (only FX/modulation DSP per active voice does; reducing stored presets would never fix a CPU overrun — keep that distinction clear at lot 13).

If later lots add unbudgeted `.bss` data, safe capacity adjusts in whole groups of 16. With the same layout (`G` groups, `N = 16G` presets, `V3_GROUPS = G` parameterised, `group_gen[G]` and `flash_gen[2][G]`, `ManifestV3.group_gen[G]` making manifest size `20 + 4G` bytes, and `2G` ping-pong group object IDs so `OBJ_NOBJ = 3 + 2G`):

- `sizeof(GroupObj)` = 2 208 B (`16 × 137 + 16`), independent of `G`.
- `sizeof(V3Bank)` = **`2 220 G + 20`** B exact (no padding; equals `17 780 B` at `G = 8`). `group_dirty` as `uint32_t` supports `G ≤ 32` (up to 512 presets; `ManifestV3` stays far below 3 840 B).
- Estimated `.data + .bss` with the same non-bank v3 state, FX pool reserve unchanged and probe instrumentation retained: `static_ram(G) ≈ 45 340 + 2 220 G` (exact at `G = 8`: `45 340 + 17 760 = 63 100`). Flash for two ping-pong sets of A/B group pairs is `16 G` KiB (`2G` pairs × 8 KiB).

| `G` groups | Presets | Est. static `.data+.bss` | Free `.data+.bss` (of 98 304 B) | Two-set ping-pong group flash | Note |
|---:|---:|---:|---:|---:|---|
| 4 | 64 | 54 220 B | 44 084 B | 64 KiB (8 pairs) | Deep fallback |
| 6 | 96 | 58 660 B | 39 644 B | 96 KiB (12 pairs) | Safe fallback |
| 7 | 112 | 60 880 B | 37 424 B | 112 KiB (14 pairs) | First fallback step |
| **8 (recommended)** | **128** | **63 100 B (measured)** | **35 204 B (measured)** | **128 KiB (16 pairs)** | **Recommended v3 capacity** |
| 10 (illustration only) | 160 | 67 540 B | 30 764 B | 160 KiB (20 pairs) | RAM fits, outside plan scope — not proposed |

Fallback steps save `2 220 B` `.data + .bss` and `16 KiB` flash per group removed. Never reduce capacity by compression, by streaming unplayed presets from flash mid-performance (flash reads turn off XIP), by shrinking stack reserves below measured peaks, or by sacrificing DSP filter models/polyphony. If only `.pool` were tight, `PLAT_SPARE` still holds **15 200 B** free and `pool_spare` rules must keep at least 8 192 B unused.

### 6.2 Revalidation gates at lots 11–14

- **Lot 11 (bank & migration):**
  - Keep `OBJ_BANK=0` (`0xFC000`), `OBJ_PANEL=1` (`0xDC000`), `OBJ_BLE=2` (`0xDE000`) and their enum order unchanged; append group IDs ≥ 3. Use `V3_STORE_MAP` (or re-run `store_errors` **and** pairwise `v3_store_map_valid` on any change).
  - Keep exact `sizeof` static asserts (`PatchV3` 137, `GroupObj` 2 208, `ManifestV3` 52). Always check `plat_store_size` exact length **before** `plat_store_load` (`st_load` truncates silently to `max`).
  - Bump `BANK_VERSION` handling via explicit `BANK_VERSION_V2` and `BANK_VERSION_V3` (avoid the `bank_decode`/`bank_valid` constant trap in §1.1). Keep v1/v2 decode semantics and 68/97-byte payload preservation; migration never calls `plat_store_save` (test flash byte-identical on empty/v1/v2/corrupt boot, including browser `localStorage`).
  - Install the `safeLoadStore` wrapper in the standalone page and verify `'prisme-emu-store'` string, multi-group reload, v1/v2 migration on SAVE, poison-key rejection and `flash_fail 1` SAVE error retry.
  - Keep `BANK`/`group` model params separate from UI transient state (`slot`, `focus`, `row` — UI state is not persisted, verified by our LCD focus test).
- **Lot 12 (modulations & UI):**
  - Do not change `PatchV3` byte layout or domain bounds. Keep `v[RATIO]` in `0..18` (Ratio modulation is engine-side interval offset from `mdepth[0][i]`).
  - Re-run neutral-render PCM hash comparisons with new routes OFF and FX mixes 0. If touching `PLAT_RAM_CODE kernel` in `engine.c`, measure `.ram_text` (`ramcode.check` must still pass; 27 352 B currently free).
- **Lot 13 (effects):**
  - Keep FX delay lines in `PLAT_POOL`, within the 214 332 B simultaneous reserve (or re-measure `pool` keeping `pool_max - pool ≥ 8 192 B` BSP spare **and** a practical ≥ 32 KiB project margin; currently 92 508 B above spare remains). Keep FX on CPU0 after voice sum, before DC blocker/MASTER/soft clip; `Mix = 0` bit-transparent.
  - Tune chorus/plate from first principles or verified MIT code only (see §8 licensing — do not copy Tessera/Matryoshka GPL DSP or `zita_reverb.cmajor`). **Measure final CPU** here — lot 10's 65.43 % peak used placeholder probe DSP and is not lot-13 acceptance.
- **Lot 14 (validation):**
  - Final `sizes.json` checks against all four BSP ceilings (`app_slot` 581 564, `ramtext` 32 768, `ram` 98 304, `pool` 344 064 minus 8 192 spare) plus stack peaks via `plat_stack_left`/`plat_cpu2_stack` on `FM1_STRICT=1` (and IR-assisted `stack_check` with a proper `ir_pass`).
  - Stress ≥ 30 s **per filter model** (K35 and Ladder) with four voices, active filter drive, four cutoff routes, PM Mod, all 12 new routes, chorus and plate on, CC/bend/steals, screen redraws and periodic SAVE attempts: verify `maxISR_us < 70 %` of 2 902.5 µs (**< 2 031.75 µs**), `audio_xruns = 0` and `starvedHalves = 0` (`FM1B_CPU2=1` retained dual-core and explicit `FM1B_CPU2=0` comparison; also CPU2 local fallback IRQ stack with fault injection).
  - Browser offline Chrome tests and, if enabled at that point, `tests/check_early_midi_target.py` after target build; update guide/HTML/ZIP only at lot 14 per plan. Physical FM-1 testing is separate.

---

## 7. Limits and points not demonstrated

1. **No physical FM-1 measurements:** everything here is host compilation, pi32v2 cross-compilation/linker inspection, and emulation (`fm1-live`, Node WASM, Chrome on macOS). No audio was captured from hardware, no flash chip timing was measured on hardware, no human listening test was performed.
2. **`fm1-emu` flash erase/program is instantaneous:** `fm1-soc/src/spiflash.rs:14-15` states "Erase/program are instantaneous; status never reports busy." So `fm1-live` power-cut tests exercise real `storage.c` and `fl_write`/`fl_erase4k` logic, CRCs, A/B `seq` selection, header-last commit and half-op power cuts — **but do not exercise real erase/program busy delays, IRQ-off windows or audio DMA starvation**. The timing figures below are **projections** from BSP header documentation, not measurements:
   - Non-sliced sector erase (current PRISME default, `FM1B_ERASE_SLICED` unset): `fm1_flash.h:17-18` documents **8 ms typical, 17 ms measured** per 4 KiB sector erase with interrupts off; `st_erase` calls `audio_silence()` (`unity.c:436`, `main_fm1.c:236-241`) which zeroes `abuf` first, so the DMA outputs silence during the whole erase window. *Projection:* a 9-sector first SAVE implies **9 separate 8–17 ms silenced windows** (**72–153 ms** cumulative silenced time spread over the SAVE, not one continuous window), and a 2-erase dirty-group SAVE implies 2 such windows (16–34 ms). Generic NOR timeout bounds (`fm1_flash_wait.h:20`) are 400 ms erase / 3 ms program max — timeout limits, not typical timings.
   - Page program (`fl_write`): `fm1_flash_api.h:131-132` documents **~1.5–2 ms per 256-byte page with interrupts off** (`FL_PROG_CHUNK`); audio `abuf` is not zeroed for programs (`st_prog` calls `fl_write` directly), so the DMA repeats its buffered audio during each ~1.5–2 ms IRQ-off window (budget 2 902.5 µs per 128-frame block). *Projection:* 82 page programs in a first SAVE imply **82 such windows** (~123–164 ms cumulative IRQ-off time, spread across SAVE).
   - **Consequence for lot 11/14:** non-sliced multi-group SAVE will produce audible dropouts on physical flash by design of `st_erase` silencing `abuf` for 8–17 ms per sector. Consider `FM1B_ERASE_SLICED` (`app.h` `#define FM1B_ERASE_SLICED 1` — `plat.h:633-635`, `main_fm1.c:243-249`: ~1 ms slices with interrupts and sound on between slices, or `fl_write_sliced` note at `fm1_flash_api.h:166-168`) and **measure `plat_flash_held()`** on real flash parts (parts that do not suspend erase still hold the full window — `plat.h:635-636`), or schedule SAVE only on user confirmation knowing it interrupts sound. Also do not define `APP_STORE_BOUNCE` together with `backup` (compile-time `#error`).
3. **FX CPU and 30 s stress not certified:** lot-10 `maxISR_us` 1 899 µs (65.43 %) was one 4.5 s strict scenario with placeholder probe FX forced on and different script events from `base_stk` — informative headroom indicator only. Lot 13 tunes FX DSP and lot 14 runs the ≥ 30 s acceptance matrix.
4. **Unexercised stack/CPU2 failure paths:** CPU2 local fallback (`worker(0)` on CPU0 inside IRQ), `--flaky-core1` behaviour, `panel_setup()` hardware calibration flow, USB SysEx/companion/mirror/backup paths (disabled in `fm1.toml`), and human contact bounce were not run on `fm1-live` here. Static IR-less `stack_depth.py` numbers over-merged indirect targets and are not proof bounds.
5. **`-7` readback edge case:** `storage.c` writes commit header last and then read-verifies (`-7` on mismatch). A failing readback after a physically valid commit can make `st_save` return `-7` although flash now holds a valid new copy. In our protocol this can only expose either old S0 (manifest not valid) or complete S1 (all groups already verified before manifest write) — never a mixed bank — which the exhaustive sweeps confirmed. In-session RAM `active_set` stays at last confirmed commit until SAVE returns 0.
6. **NOR endurance not specified in local docs:** local BSP headers give timing/timeout bounds, not guaranteed erase-cycle endurance. Two-set ping-pong halves the write frequency to each sector pair relative to overwriting one pair per SAVE (and writing only dirty groups/manifest further cuts sector erases), but long-term wear guarantees are not claimed.
7. **Web limitations:** `saveStore` silent `catch {}` on quota/private mode, ~33 ms publish window before `localStorage.setItem`, unpatched already-built v2 HTML sharing `'prisme-emu-store'` (cannot be retroactively fixed), and Chrome-only `file://` testing (§5.4). ASan was blocked at startup on the development machine (pre-existing environment issue); UBSan was run and passed.

---

## 8. Licenses of components consulted or reused

Checked from local reference copies available during the study (`.upstream/` and a separate `cmajor` reference directory; no network fetches):

| Component | Verified license | Consequence for lots 10–14 |
|---|---|---|
| `fm1-base` native platform/storage/web files: `device/storage.c`, `include/plat.h`, `host/plat_host.c`, `web/emu/emu_web.c`, `web/emu/worklet.js`, `web/emu/index.html` | **MPL-2.0** (file SPDX headers: `worklet.js:1`, `index.html:2`, `emu_web.c:1`, `storage.c:1`; `fm1-base/LICENSE` and `LICENSING.md:3-8`). `LICENSING.md:28-29,32` records author's permission for Felucca-origin code (Leo Kuroshita) and Melodee-derived pool code (Kerem Kilic) to be MPL-2.0. | Call `plat_store_*` without modifying or copying `storage.c` source — own app files may keep any license (`LICENSING.md:5-6`). **Do not modify** `storage.c`, `worklet.js` or `index.html` text (any modified MPL file distributed must be published under MPL-2.0). App-side `loadStore` wrapper is an app-owned script — no MPL file modified. `tools/standalone.py` already embeds MPL license/notice blocks (`standalone.py:296-300`); keep them when updating HTML at lot 14. |
| `felucca-bsp` (`bsp/`, flash driver, `fm1_flash_policy.h`, loader `ldr_core.c`) | **MPL-2.0** (`bsp/LICENSE`, `LICENSING.md:35`; some BSP files carry additional notices in `bsp/NOTICE`, not invoked by our code path) | Use via native `plat_store_*` and BSP `storage.c` only — no direct `fl_*` register calls from app code (also required by `build.py` `mmio_check`). |
| Pool option `APP_STORE_POOL` in `storage.c` | MPL-2.0 with permission (`LICENSING.md:32`, originally inspired by Melodee `GPL-3.0-only` pool) | Not used (§2.3), so neither pool RAM nor pool boot-write behaviour applies. |
| `fm1-emu` (`fm1-live` executable, `spiflash.rs` test model) | **MIT** (Copyright 2026 Joakim Eriksson, `.upstream/fm1-emu/LICENSE`) | External test tool only — never linked or embedded in firmware or `PRISME.html`. |
| `tests/budget_v3.c` host test including `storage.c` | Test file is new project code that `#include`s unmodified MPL-2.0 `device/storage.c` (same compile-time pattern as `fm1-base/tests/storage_test.c`) | Host verification binary only — **not** compiled into firmware or Web emulator. `tests/budget_v3.h` is original project code and uses `plat_store_*` through `V3StoreIO` pointers (contains no `storage.c` code). |
| `Tessera` and `Matryoshka` (`.upstream/tessera`, `.upstream/matryoshka`) | **GPL-3.0** (`LICENSE` GPLv3 text verified) | **Do not copy chorus/reverb/plate/DSP code** from them into PRISME unless the whole distributed firmware is relicensed/distributed as GPL-3.0 (MPL `fm1-base` can combine with GPL per `LICENSING.md:10,20`, but PRISME is not currently a GPL-licensed release). Their `LICENSES/MIT-DaisySP.txt` explicitly scopes MIT DaisySP only to **`src/phys_dsp.c`** (physical modeling + SVF/onepole/noise/dcblock/delayline) — **not** chorus or reverb. Upstream DaisySP itself is MIT (Electrosmith 2020, text in that file): only if lot 13 deliberately uses clean upstream DaisySP files with verified headers and keeps MIT notices, otherwise write original C from equations. |
| `Fune`, `CZ-PHASE` (`.upstream/`) | **MPL-2.0** (`LICENSE` files verified) | Not needed for v3 chorus/plate budget. |
| `zita_reverb.cmajor` (`PlateReverb`) and `delay.cmajor` (from the local `cmajor` reference copy) | **Unverified / GPL-derived risk — do not copy:** `zita_reverb.cmajor` header says "Based on Fons Adriaensen's original C++ implementation" (`zita-rev1` is GPL upstream); **no `LICENSE` file was present** in that reference directory and the files carry no SPDX line | **Do not copy or transcribe** `zita_reverb.cmajor` or `delay.cmajor` for lot 13. Write original chorus/plate C from published algorithm equations (as the lot-10 probe did — lot-10 FX budget code is original C). |

---

## 9. Files delivered and exact commands to reproduce

### 9.1 Lot 10 files added (nothing else modified)

- `docs/budget-v3.md` — this note.
- `tests/budget_v3.h` — proposed v3 types, `_Static_assert` sizes/offsets, domain validators, defaults, v1/v2 migration loader and ping-pong manifest-last store protocol (`V3StoreIO` over `plat_store_*`), `V3_STORE_MAP` and pairwise `v3_store_map_valid`. Pure C99, freestanding-safe byte helpers, zero writes during load/decode.
- `tests/budget_v3.c` — host verification on unmodified `device/storage.c` with simulated NOR flash, power-cut and I/O-error injection, exhaustive byte domains, migration/PCM-hash checks, and all six fault sweeps.
- `tools/budget_v3_probe.py` — orchestrates host C/UBSan tests, `store_errors` checks, isolated pi32v2 builds (`build.py` unmodified), static sizes/symbols, strict `fm1-live` stack high-water runs, `fm1-live` migration/SAVE/power-cut sweeps, isolated `--web` builds and `standalone.py` packing in temp dirs, and runs `tools/budget_v3_web.mjs`. Verifies SHA-256/content of its protected repo files plus existing `prisme/build/sizes.json` are unchanged at the end. Lot 10 correction 1 modified **only** `tools/budget_v3_probe.py` and `docs/budget-v3.md` (quick-cut subset fix and `--work` hardening).
- `tools/budget_v3_web.mjs` — Node WASM AudioWorklet multi-object roundtrip & OOB-key proof (uses unmodified `.upstream/fm1-base/tests/emu_harness.mjs`), plus real Chrome offline `file://` CDP tests using Node's built-in `WebSocket`/`fetch` (no npm/Playwright).

Temporary build/measurement outputs from these runs stay outside the repository (for example, a probe report in a temporary work directory). No commit or push was made during this work.

### 9.2 Commands (run from the repository root)

All tests and checks that **were executed and passed** here:

```sh
# 1. Existing project host suite (writes only gitignored prisme/build outputs)
make test
#    Result: exit 0; 764 scripted ok checks (panel/UI/data/splash), 0 FAIL lines;
#    dsp/filter/play/bank reference programs OK; check_splash.py OK.

# 2. Existing v2 WASM worklet audio tests (read-only on already-built prisme/build/emu)
node tests/wasm.mjs 44100
node tests/wasm.mjs 48000
#    Result: 44100 Hz measured A4 439.40 Hz, release OK; 48000 Hz measured A4 440.00 Hz, release OK.

# 3. Standalone host budget/model/store-protocol test (no Makefile change, output to temp dir)
mkdir -p "${TMPDIR:-/tmp}/prisme-v3-lot10"
cc -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror \
   -Iprisme -I.upstream/fm1-base/include -I.upstream/fm1-base/device \
   tests/budget_v3.c -lm -o "${TMPDIR:-/tmp}/prisme-v3-lot10/budget_v3"
"${TMPDIR:-/tmp}/prisme-v3-lot10/budget_v3"

# Same with UBSan (ASan was blocked at startup on the development machine)
cc -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror \
   -fsanitize=undefined -fno-sanitize-recover=all \
   -Iprisme -I.upstream/fm1-base/include -I.upstream/fm1-base/device \
   tests/budget_v3.c -lm -o "${TMPDIR:-/tmp}/prisme-v3-lot10/budget_v3_ubsan"
"${TMPDIR:-/tmp}/prisme-v3-lot10/budget_v3_ubsan"

# 4a. --work safety self-tests (creates nothing in the repo; runs in its own external temp dir)
.venv/bin/python tools/budget_v3_probe.py --selftest-work-safety
#    Result: WORK_SAFETY_SELFTEST PASS (9 refusal cases + accepted/empty/boundary checks)

# 4b. Full end-to-end isolated probe on an external fresh empty directory (outside repo).
#    --work safety contract (lot 10 correction 1):
#      - canonical resolved path (Path(raw).expanduser().resolve()); raw --work must not be a symlink;
#      - repo root AND every descendant of the repo refused (checked on resolved path via
#        Path.is_relative_to, so symlink ancestors resolving into the repo are refused too);
#        filesystem root '/' and $HOME refused as well;
#      - a pre-existing --work directory must be EMPTY and writable: a pre-existing NON-EMPTY
#        directory (or an existing non-directory file) is refused BEFORE any mkdir/rmtree/write
#        (nothing inside it is deleted or modified);
#      - non-existent --work is created with parents=True, exist_ok=False after the checks;
#      - internal copy_prisme and pack steps never call rmtree (they fail if their target exists);
#      - work dir is KEPT by default (budget_v3_results.json written inside it). --clean removes it
#        at successful end ONLY if this run created it itself, never a pre-existing --work dir,
#        never on failure, and after re-checking it is a non-symlink directory outside repo/home/root.
#    Use mktemp -d for a fresh external EMPTY directory (or pass a non-existent external path):
WORK=$(mktemp -d "${TMPDIR:-/tmp}/prisme-budget-v3-review.XXXXXX")
.venv/bin/python tools/budget_v3_probe.py --work "$WORK"

# 4c. Quick full probe (all default stages: host, build, stack, quick flash with boundaries,
#     strict cut subset, and Web WASM + real Chrome) on a brand-new external directory:
WORKQ=$(mktemp -d "${TMPDIR:-/tmp}/prisme-budget-v3-quick.XXXXXX")
.venv/bin/python tools/budget_v3_probe.py --work "$WORKQ" --quick-flash
#    Note: re-running with the SAME non-empty $WORK/$WORKQ path is refused by design; use a fresh mktemp -d.
#    Other flags: --skip-chrome (Node WASM only), --stages host,build (subset of stages).
#    An existing NON-EXISTENT path also works (e.g. "${TMPDIR:-/tmp}/prisme-budget-v3-$(date +%s)-new").
```

**`--work` safety guarantee (tested):** validation runs before `protected_hashes()` and before any `mkdir`, `rmtree` or file write. Refused cases exit non-zero with `SystemExit` and a clear reason: repo root, any repo descendant (resolved, including `..` or symlinks into the repo), symlink `--work` argument, filesystem root, home directory, existing non-directory path, and any pre-existing non-empty directory (whose contents remain byte-for-byte untouched). Only a non-existent external path or an existing **empty** writable directory is accepted.

Checks **intentionally not run on the repository root** (and why):

- `make wasm` / `make web` / `make chip` / `make strict` — would rebuild into `prisme/build` and `make wasm` would overwrite protected `PRISME.html` (and `tools/standalone.py` writes `PRISME.html` in cwd). Instead all `--web`, `standalone.py` and target `build.py` runs happened in isolated temporary directories.
- `tests/check_early_midi_target.py` — documented in `docs/architecture.md` to run **after** a fresh `make strict` into `prisme/build`, so it was skipped to avoid overwriting the pre-existing target build; its host regression `early_midi_boot` and splash suite did run and pass inside `make test`, and `app_splash`/`app_init` splash logic was not modified by lot 10.
- `node tests/browser.cjs` — `require('playwright')` is not installed and installing it would modify dependencies. Replaced by `tools/budget_v3_web.mjs` driving the installed Chrome binary directly via CDP with an offline `file://` context on an isolated standalone HTML (covering offline start, edits, SAVE, reload, audition and v1/v2 migration on SAVE, with zero network requests outside `file:`/`data:`).

