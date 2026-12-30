# PRISME 03 — Lot 11: native 128-preset bank, v3 format and verified storage

**Status.** The 128-preset bank and v3 storage are implemented in the production firmware (`prisme/`) and packed Web runtime (`tools/standalone.py`), tested on host (`prisme_host` scripts, standalone C suites against unmodified `fm1-base/device/storage.c`, UBSan), in Node WASM, in real offline headless Chrome and on the emulated pi32v2 target (`fm1-live` driving the production `make strict` binary with zero test CC hooks in target code). PRISME 03 Prototype 1 also includes modulation routing, the Double chorus and Plate 22 reverb and standalone packaging; ARP/SEQ and a stable public release remain out of scope. No physical FM-1 was accessed, no hardware flash or MIDI was used, and no commit or push was made during this work.

**Protected artifacts unchanged.** Root `PRISME.html` and `PRISME-sources.zip` were verified byte-identical before and after this work. Isolated Web/HTML builds were used rather than overwriting the published PRISME 02 page; in the current tree, `make web` and `make wasm` default to `prisme/build/PRISME.html` and preserve the root `PRISME.html` unless `PRISME_OUTPUT=PRISME.html` is passed explicitly. `.upstream` sources were never edited.

---

## 1. Where the production code lives (single model, no duplicated protocol)

- **`prisme/engine.h` / `prisme/engine.c`** own the native v3 model and store state machine:
  - Types `PatchV3`, `GroupHdr`, `GroupObj`, `ManifestV3`, `BankV3` and `BankStoreIO` (`load`, `size`, `head`, `save` function pointers matching `plat_store_*` signatures).
  - Pure RAM / IO-vtable functions `patch_v3_defaults`, `patch_v3_from_v2`, `factory_v3`, `patch_v3_valid`, `bank_v3_ram_valid`, `bank_v3_touch_group`, `bank_v3_touch_cc`, `bank_v3_load_io`, `bank_v3_save_io`, `bank_v3_group_object` and audio wrappers `engine_init_v3` / `engine_set_v3`.
  - `engine.c` contains **no direct `plat_store_*` symbol references** (link-checked by `tests/dsp.c`, `tests/bank.c` and `tests/play.c`, which link `engine.c` with `-lm` only). `app.c` supplies the `BankStoreIO` table bound to `plat_store_load/size/head/save` (`host_store_save` wrapper under `#ifdef PLAT_HOST` only, defaulting straight to `plat_store_save`).
  - v1 (276 B) and v2 (396 B) migration reuses the existing pure-RAM `bank_decode` — no second v1/v2 migration table. Legacy `Patch` (97 B), `Bank` (396 B), `BankV1` (276 B), `bank_valid`, `bank_decode`, `bank_defaults` and `Engine` (2 816 B) layouts are unchanged. `BANK_VERSION_V1 = 0x50525301u`, `BANK_VERSION_V2 = 0x50525302u`, `BANK_VERSION_V3 = 0x50525303u`; `BANK_VERSION` remains `BANK_VERSION_V2` so legacy helpers do not mis-decode v2 (`budget-v3.md` version trap avoided).
- **`prisme/app.h`** extends `OBJ_*` with `OBJ_GRP0..OBJ_GRP15` (IDs 3..18) and `OBJ_NOBJ = 19`, with the 19-entry `APP_STORE_MAP` from `docs/budget-v3.md` §2.1. Historical IDs `0` (`OBJ_BANK`), `1` (`OBJ_PANEL` calibration) and `2` (`OBJ_BLE`) and their addresses (`0xFC000`, `0xDC000`, `0xDE000`) are unchanged.
- **`prisme/app.c` / `prisme/display.h`** integrate `BankV3`, the v3 mailbox, 128-slot navigation, SEL+PRESETS, explicit SAVE with error reporting/retry, LCD/English announcements, and host read-only `app_expect` hooks (`PLAT_HOST` only). Audio playback and modulation DSP outside `bank_v3_*` are untouched.

## 2. Data model and layout invariants (`_Static_assert` checked)

| Type | Size | Alignment | Key offsets / layout |
|---|---:|---:|---|
| `PatchV3` | **137 B** | 1 | `v[19][4]` at 0 (76 B), `g[21]` at 76 (21 B) — exact v2 97-byte `Patch` prefix; `msrc[3][4]` at 97, `mdepth[3][4]` at 109, `fx[8]` at 121, `name[8]` at 129 |
| `GroupHdr` | 16 B | 4 | `magic = 0x50524733u` (`"PRG3"`), `version = 3` (`uint16_t` at 4), `group` (`uint16_t` at 6, `0..7`), `set` (8, `0/1`), `gen` (12, `1..0xFFFFFFFE`) |
| `GroupObj` | **2 208 B** | 4 | `GroupHdr h` at 0 + `PatchV3 p[16]` at 16 (`16 × 137 = 2 192 B`). Fits `PLAT_STORE_MAX` (3 840 B) with 1 632 B margin |
| `ManifestV3` | **52 B** | 4 | `version = 0x50525303u` (0), `bytes = 52` (4), `active_set` (8), `gen` watermark (12), `extcc[4]` (16), `group_gen[8]` (20, each `< gen`) — stored in `OBJ_BANK` (ID 0) |
| `Snapshot` (mailbox) | **141 B** | 1 | `PatchV3 patch` + `uint8_t extcc[4]`; `mailbox[2]` = **282 B** (`nm` size in target build) |
| `BankV3` (RAM bank) | **17 780 B** | 4 | `group[8]` (`GroupObj`) at 0..17 663, `manifest_gen` (17 664), `gen_alloc` (17 668), `group_gen[8]` (17 672), `flash_gen[2][8]` (17 704), `extcc[4]` (17 768), flags `active_set, dirty, migrated, degraded` (17 772–17 775), `uint32_t group_dirty` (17 776) |

Domains (`patch_v3_valid`, exhaustive 256-value byte sweeps in `tests/bank3.c`):

- `v[]`/`g[]` follow `minimum/maximum` and `gminimum/gmaximum` plus control-only sources for `PM_MOD_SRC` and `CUT1..4_SRC` (`NONE` or `E1..X4` = `5..18`; `O1..O4` rejected).
- `msrc[r][i]`: `NONE` (0) or control source `E1..X4` (`5..18`) for `r = 0` Ratio, `1` Fine, `2` Level. `mdepth` limits: Ratio `-24..+24` ST, Fine and Level `-100..+100`. As in v2 `CUT*_DEPTH`, `src == NONE` with non-zero in-range `mdepth` is valid and contributes 0.
- `fx[0..7]` (`Rate, Depth, Width, Mix` chorus, `Size, Decay, Tone, Mix` plate): `0..100`. Default `{20, 25, 50, 0, 50, 40, 50, 0}` (both mixes 0).
- `name[8]`: every byte in `0x20..0x7E` (printable ASCII), space-padded, **not NUL-terminated on flash**. Never passed to `%s`. UI copies into `char[9]` and trims trailing spaces for display. Default/factory names are exactly `"GLASS   "`, `"FLINT   "`, `"MIST    "`, `"SINE    "`, `"INIT    "`.
- `extcc[4]`: each `0..119`, stored **only** in `ManifestV3` (manifest `extcc` at offset 16), default `{1, 2, 11, 64}` (`BANK_CC_DEFAULT`). Editing CCs (`GLO · MIDI` K1–K4) sets `dirty` via `bank_v3_touch_cc` without touching group data.

Default content (`factory_v3` / empty-flash boot):

- `001` = GLASS, `002` = FLINT, `003` = MIST, `004` = SINE (exact factory `v`/`g` 97-byte prefixes and those names).
- `005`–`128` = playable INIT: `patch_defaults` plus `MIX[0] = 76`, `RATIO[i] = 3` (ratio table index 3 = 1.00×), `SUSTAIN[0] = 100`, filter off (`FILTER_ON = 0`), `CUT*_SRC = NONE`, all new `msrc = 0` / `mdepth = 0`, FX defaults with mixes 0, name `"INIT    "`. `INDEX[0]` is `0` (inherited from `patch_defaults`); all four slots are independent (`PatchV3` array elements in RAM — editing one never touches another). Voicing follows the Lot-10 budget default; see §9.

## 3. Flash map and store windows

`APP_STORE_MAP` (19 entries, `OBJ_NOBJ = 19`):

```c
enum { OBJ_BANK, OBJ_PANEL, OBJ_BLE,
       OBJ_GRP0, /* ... */ OBJ_GRP15,
       OBJ_NOBJ };
#define APP_STORE_MAP {0xFC000u, 0xDC000u, 0xDE000u, \
    0x97000u, 0x99000u, 0x9B000u, 0x9D000u, 0x9F000u, 0xA1000u, 0xA3000u, 0xA5000u, \
    0xA7000u, 0xA9000u, 0xAB000u, 0xAD000u, 0xAF000u, 0xB1000u, 0xB3000u, 0xB5000u}
```

- Each object owns a 4 KiB-aligned A/B sector pair (`map[obj]` and `map[obj] + 0x1000`, 8 KiB span). Set 0 groups `g = 0..7` use IDs `3..10` (`0x97000..0xA6FFF`); set 1 groups `g = 0..7` use IDs `11..18` (`0xA7000..0xB6FFF`); `bank_v3_group_object(set, g) = 3 + 8*set + g`. `OBJ_BANK` (`0xFC000/0xFD000`) holds `ManifestV3` (52 B), legacy v2 (396 B) or legacy v1 (276 B) depending on which copy won.
- All 19 pairs are inside BSP `FL_STORE_OK` / `PLAT_DATA` / `FL_GLOB` windows and **pairwise non-overlapping** (checked in `tests/bank3.c` against 14 bad-map mutations and verified at build time by `build.py`'s target-compiled `store_probe.ll` + `store_errors` and runtime `FL_STORE_OK` checks during `make strict` — 0 errors).
- `OBJ_PANEL` (calibration `PAN5` at `0xDC000` pair) and `OBJ_BLE` (`0xDE000` pair, even though BLE is off) are never written by bank load or bank SAVE. Non-store regions (app slot, XDATA0 `0x93000–0x96FFF`, free `0xB7000–0xDBFFF`, OTA staging `0xE0000–0xE4FFF`, XDATA1, `key_mac` `0xFF000–0xFFFFF`) are never touched by bank code and verified byte-identical in tests.

## 4. Load / migration and explicit transactional SAVE protocol

### Boot load (`bank_v3_load_io` — never writes flash, never called from IRQ)

Uses `io->size(obj)` exact-size gate **before** `io->load` so `storage.c`'s `st_load` length clamping cannot accept oversized objects:

1. `size(OBJ_BANK) == 52` and `ManifestV3` passes domain checks (`version`, `bytes == 52`, `active_set ∈ {0,1}`, `gen` in `1..0xFFFFFFFE`, `extcc ≤ 119`, every `group_gen[g]` in `1..0xFFFFFFFE` and `< m.gen`): load `active_set`'s 8 groups (`size == 2208`, exact `load == 2208`, `GroupHdr` magic/version/`group`/`set`/`gen` valid and `h.gen == m.group_gen[g]`, all 16 `PatchV3` domain-valid).
   - A group that fails any check is replaced **in RAM only** with INIT defaults (with a fresh allocated content tag), `degraded = 1`, `dirty = 1` and its `group_dirty` bit set. Other groups and manifest `extcc` still load intact. Returns **`3`** (native v3). Zero flash writes.
   - Inactive set's `flash_gen[1 - active_set][g]` starts at `0` (unknown → never skipped on its first SAVE after boot). Active set's `flash_gen[active_set][g]` is learned from validated loaded groups.
2. `size == 396` or `size == 276`: `io->load` into a 396 B stack buffer + 396 B `Bank` (`bank_decode` verifies full domain), `0..3` converted via 97-byte `v`/`g` copy + neutral v3 fields + `GLASS/FLINT/MIST/SINE` names, `4..127` filled with INIT, `extcc` copied from `bank_decode` (`0..119` checked, fallback defaults if bad), `migrated = 1, dirty = 0`, `group_dirty = 0xFF`, `active_set = 0`. Returns **`1`** for v2, **`2`** for v1. **Zero flash writes** (`SAVE` runs because its entry guard is `dirty || migrated`). In `app_init`, `pr_ui.dirty = bank.dirty` (SAVE LED follows `pr_ui.dirty`, matching v2 behavior of `migrated` without forcing dirty LED — same UX as v2 migration).
3. Empty, unreadable, wrong-size or invalid manifest/legacy data: fill all 128 factory/INIT defaults and default CCs in RAM, `dirty = 0, migrated = 0, degraded = 0`. Returns **`0`**. Zero flash writes, flash left untouched for inspection/recovery.

`loadkind` (`0..3`) is latched at boot load (`bank_load_kind`); explicit SAVE does not rewrite `loadkind` until next boot. `migrated` clears on a successful explicit SAVE.

### Explicit SAVE (`bank_v3_save_io` — main loop only, never IRQ)

- Guard: `if (!dirty && !migrated) return 0;` (**zero store saves, zero flash ops**). Refuses invalid RAM with `-3`.
- Two-set ping-pong over 16 group objects:
  - Target set = `1 - active_set`. Writes each needed `GroupObj` (2 208 B) to object `3 + 8*target + g`, then commits `ManifestV3` (52 B) to `OBJ_BANK` (ID 0) **last**.
  - Per-group content tags (`group_gen[g]`) are allocated monotonically from `gen_alloc` on every `bank_v3_touch_group` edit and never reused for changed content. `ManifestV3.gen` is committed as the `gen_alloc` watermark (`m.gen > all group_gen[g]`). `gen_alloc` exhaustion/wrap (`< 1` or `>= 0xFFFFFFFE`) triggers deterministic tag reseed (`group_gen = 1..8`, `gen_alloc = 9` → next edit tag 9, `flash_gen` caches cleared so all groups rewritten).
  - A group is skipped on `target` only when `group_dirty` bit is clear, `!migrated`, `flash_gen[target][g] != 0` and `flash_gen[target][g] == group_gen[g]`. Because `group_dirty` and lagging groups are not cleared until commit, groups already lagging on `target` are written before the manifest switches `active_set` to `target`.
  - On **any nonzero** group `save` return: stop immediately (no further group writes, **no manifest write**), restore RAM `GroupHdr` mirrors (`set`/`gen`) to committed `active_set`, keep RAM presets, `extcc`, `dirty`, `migrated` and `group_dirty` intact, return **`-1`**.
  - Manifest built and domain-validated, then `save(OBJ_BANK, &m, 52)`. On nonzero return: RAM `active_set` unchanged, flags kept, return **`-2`**.
  - Only after manifest save returns `0`: flip RAM `active_set = target`, update `manifest_gen` and group header mirrors, clear `group_dirty`, `dirty`, `migrated`, `degraded`. Return **`1`**.
- In `app.c` (`pr_input` on `B_SAVE` press):
  - `rc < 0`: `bank_save_err++`, `app_say("SAVE", "ERROR")` (LCD top bar in gold + English speech `"SAVE ERROR"` verified), `pr_ui.dirty` stays set (or `migrated` stays set for untouched migration), edits stay in RAM and in the audio snapshot. Pressing SAVE again retries.
  - `rc >= 0` (`1` written, `0` already clean): `pr_ui.dirty = 0`, `app_say("BANK", "SAVED")` (matching v2 behavior of announcing `BANK SAVED` even on a clean re-save).

### Measured flash wear on unmodified `storage.c` (NOR erase/program ops)

One group object = 1 erase + 10 programs (9 × 256 B pages + 1 header) = 11 ops; manifest = 1 erase + 2 programs = 3 ops:

| SAVE case | Objects saved (`plat_store_save` calls) | Erases | Page programs | Total NOR ops |
|---|---:|---:|---:|---:|
| First SAVE after migration / factory boot (inactive set unwritten) | 9 (8 groups + manifest) | 9 | 82 | **91** |
| 4 groups (dirty + lagging) + manifest | 5 | 5 | 42 | **47** |
| 3 groups (2 dirty + 1 lagging) + manifest | 4 | 4 | 32 | **36** |
| 2 dirty groups + manifest (target synced otherwise) | 3 | 3 | 22 | **25** |
| 1 dirty group (or 1 lagging group synced by CC edit) + manifest | 2 | 2 | 12 | **14** |
| Pure CC-only edit when both sets already synced with `group_gen` | 1 (`OBJ_BANK` only) | 1 | 2 | **3** |
| Clean SAVE (`!dirty && !migrated`) | 0 | 0 | 0 | **0** |

Note: because `OBJ_BANK` manifest-last commit switches `active_set` on every successful SAVE, the set that just received an edited group has its tag, while the previously active set lags that group until a subsequent SAVE writes to it. A CC-only SAVE right after a group edit to the other set therefore also writes that 1 lagging group (14 ops) before the next fully synced CC-only SAVE writes only the manifest (3 ops). This is intentional and verified byte-by-byte (exact saved object ID sequences and exact changed-sector sets in `tests/bank3.c`).

## 5. UI gestures, LCD, announcements, render and IRQ safety

- **`PRESETS` = unit step ("pas unitaire" = pas/unit step)**: each detent steps `±1` slot with wrap modulo `BANK_SLOTS = 128` (`wrap_row(pr_ui.slot + d, 128)`), covering all `001`–`128` (`pr_ui.slot` always `0..127`). Existing `tools/bench.py` (`3600:e6:+2` lands on slot index 2 = MIST) passes unchanged. Interpretation of the user phrasing « PRESETS pas unitaire » as « PRESETS : pas unitaire (unit step ±1) » is explicit and also corroborated by the contrast with « SEL maintenu + PRESETS ±16 » and by `bench.py`.
- **`SEL` held + `PRESETS` = `±16` per detent**: `wrap_row(pr_ui.slot + d * 16, 128)`. Multi-detent turns (`d` accumulated in one input poll) scale linearly (`d * 16`). While turning PRESETS with SEL held on any row, `pr_ui.sel_used = 1` is set; on SEL release the existing `pr_ui.source = pr_ui.sel_prev` branch runs instead of toggling `pr_ui.source` on shortcut rows. So releasing SEL never triggers the source-toggle gesture and never changes the preset. Normal SEL tap (`source` toggle) and SEL+K fine/source shortcuts remain intact (`panel.txt`, `ui.txt`, `presets.txt` pass). After SEL release PRESETS immediately returns to `±1`.
- Preset navigation does **not** set `dirty` and does **not** write flash; it calls `publish()` (snapshot of `PatchV3` + `extcc`) and sets `pr_ui.announce = 1`.
- Index safety: `pr_ui.slot` is wrapped to `0..127` on every preset change and zero-initialized at boot; `CURRENT` additionally masks `(pr_ui.slot & 127)` for group index (`>> 4` → `0..7`) and `p` index (`& 15` → `0..15`), so no out-of-bounds bank access is possible even for transient `pr_ui.slot` values.
- LCD top bar (`top_bar` in `prisme/display.h`): 3-digit number `001`–`128` in `GOLD` at x=9 (`FONT_B`), trimmed preset name at x=36 (`PAPER`), dirty dot (4×4 `GOLD` square) after the visible name end (`x + 5, y = 8`), unchanged right-side OCT/VOL and voice bars (`x = 135..231` — no overlap for factory/INIT names). Pixel-exact checks in `tests/check_lcd_presets.py` verify `001`, `005`, `128` number/name pixels, dirty-dot set/clear and reload stability.
- English announcements (`announce_screen`): every screen announcement now begins with `preset_label()` = `"001 GLASS"`, …, `"128 INIT"` (e.g. `"002 FLINT HOME PM Amount OSC1 50 %"` and preset-turn announcement `"128 INIT ..."`), plus existing English parameter/page labels. SAVE success speaks `"BANK SAVED"`, SAVE failure speaks `"SAVE ERROR"`. Existing `ui.txt` `said` expectations still pass (host `said` uses substring matching and the new text contains the legacy phrase after `"001 "`).
- Audio and IRQ:
  - `Engine` (`syn`) layout is **unchanged** (2 816 B; `x` at byte 500 and `bend` at 516 as used by `bench.py` and `bench_filters.py`). `engine_init_v3` / `engine_set_v3` copy only the 97-byte v2 `v`/`g` prefix into a local `Patch` and call the unchanged `engine_init`/`engine_set`. Bit-identical PCM hashes (`engine_init` vs `engine_init_v3`, `engine_set` vs `engine_set_v3`, active filters/routes/CC/bend) verified in `tests/bank3.c` and lot-10 probe neutral-render check.
  - Double-buffer mailbox `Snapshot` (141 B, 282 B total): `publish()` from main loop only; `app_render` (IRQ) applies a snapshot only when `revision` changes, copying one 97-byte local `Patch` and `extcc[4]`. It **never copies `BankV3` (17.8 KB)** and **never reads flash**. Preset recall is 100% from RAM `BankV3`.
  - No new `PLAT_STORE_MAX` (3 840 B) buffers. Boot load uses a local `GroupObj tmp` (2 208 B) on the main stack; legacy decode uses ~792 B on main stack; SAVE builds a 52 B `ManifestV3` on stack and writes `GroupObj` in place from RAM. Stack high-water measured below (§7) confirms large margins.

## 6. Web runtime and localStorage handling (`prisme-emu-store` preserved)

### Storage format on Web

Stock BSP `worklet.js` and `saveStore` (unmodified in `.upstream`) already support multi-object stores: on any `web_store_writes()` change, `worklet.js` publishes every non-empty object `0..web_nobj()-1` as `msg.store[o]` and `saveStore` serializes them all into **one** JSON value under `localStorage["prisme-emu-store"]` (`STORE_KEY` unchanged, `fm1.toml` `name = "PRISME"` unchanged). Keys are decimal strings: `"0"` = `ManifestV3` (52 B base64) in v3, `"3".."10"` or `"11..18"` = active-set `GroupObj` objects (2 208 B base64 each), and after two SAVEs both sets (`3..18`, 17 keys total) can be present — ~39 KB raw / ~52 KB JSON, tiny next to typical browser quotas. Load (`loadStoreV3Safe`) passes the store map to worklet before `web_boot()`.

### `loadStoreV3Safe` filter in `tools/standalone.py`

`tools/standalone.py` replaces only the `loadStore()` call site passed in the `load` message (`store: loadStoreV3Safe()`) and defines `loadStoreV3Safe` next to stock `loadStore`. It keeps `STORE_KEY` and `localStorage`, never modifies `.upstream` or `worklet.js`, and before worklet ever sees `m.store` filters:

- Result is `Object.create(null)` (no prototype setters on `__proto__`/`constructor`).
- Key must match canonical non-negative integer `/^(0|[1-9][0-9]*)$/` and `Number(key) < 19`. This rejects:
  - out-of-range IDs (`"99"`, `"19"`, `"-1"`, `"-0"`, `"4294967296"`): stock `worklet.js` calls `web_store(+obj)` which returns `0` (NULL) for out-of-range IDs and then writes `b` into WASM linear memory **at address 0** (demonstrated in Lot 10 `budget_v3_web.mjs`);
  - non-canonical numeric aliases (`"00"`, `" 0"`, `"+0"`, `"1e0"`, `" 3"`, `"1.0"`): in stock `worklet.js` `+obj` converts `"00"`/`" 0"`/`"constructor"` (via `NaN`→0) to object `0` and overwrites the bank manifest buffer and length! The canonical regex prevents all aliasing;
  - `"__proto__"`, `"constructor"` etc.
- Value must be a `string` matching base64 syntax (`/^[A-Za-z0-9+/]*={0,2}$/`), base64 text length `4..5120` (bounds allocation **before** `atob`), and decoded `ArrayBuffer.byteLength` in `1..3840` (rejects empty payloads, oversized payloads such as 5 000 B for a real group ID, and bad base64 caught per entry).
- Everything runs inside `try/catch`: missing/unreadable `localStorage`, `null`/array JSON or corrupt JSON boots with an empty store map and **writes nothing**. Load/migration never rewrites `localStorage`; only explicit SAVE that writes objects triggers `saveStore`, which replaces the JSON cleanly (purging any poison keys).

### Web multi-voice `getenv` / WASI `environ` trap found and fixed (important finding)

During Lot-11 Chrome testing, `tests/browser.cjs` Test 2 initially exposed a crash that baseline `1119be6` happened to survive by stack luck:

- On Web `plat_host.c`, `plat_cpu2_run` calls `host_env_n("FM1B_HOST_CPU2_BUSY", …)` → `getenv` on its first 2-core job. PRISME dispatches CPU2 when ≥2 voices are active, so first `getenv` often happens on the first two-note chord — late in boot, with deep render stack frames.
- Stock `worklet.js`'s WASI stub returns `0` for unknown WASI imports, including `environ_sizes_get` **without writing the count and buffer-size output pointers**. wasi-libc's lazy `__wasilibc_initialize_environ` reads stale stack words for those sizes, tries to allocate from garbage `buf_size` and calls `_Exit` → `__wasi_proc_exit` on a stubbed `proc_exit` that returns → **`unreachable` WASM trap**, which Chrome reports as `processorerror` and halts that `AudioWorkletProcessor` (`plat_ms()` froze while `ac.currentTime` kept running).
- Lot 11's `PatchV3`/`BankV3` stack layout changes changed the stale stack words at that call, making `malloc` fail deterministically.

Fix (app-owned only, zero `.upstream` edits, zero target/host impact):

1. In `prisme/app.c` `app_init` under `#ifdef PLAT_WEB` (only compiled for WASM, never target or host), bind a static empty environment `environ = (char **)prisme_web_empty_env` (`{NULL}`) before `plat_cpu2_set(1)` and before any `getenv` can run. `environ` is the same storage as wasi-libc `__environ` (weak alias), so `__wasilibc_ensure_environ` sees `environ != NULL` and never calls `environ_sizes_get`/`environ_get` — protecting Node `emu_harness`, `make serve` and standalone HTML alike.
2. In `tools/standalone.py`'s packed worklet string, also provide proper `environ_sizes_get` (writes `0` count and `0` size to its pointers) and `environ_get` (`return 0`) in the `wasi` stub for defense in depth.

Verified: the previously failing MIDI note sequence now produces 2 voices and redraws both voice bars on `#screen`, and full `tests/browser.cjs` (including Web MIDI) and `tests/wasm.mjs` pass repeatedly. This is documented because it also protects Lot 12/13 when FX/routes increase voice counts and CPU2 activity.

## 7. Measured budget, stack and CPU (production Lot-11 target, `make strict` flags)

All numbers below are measured on the production Lot-11 build (2-core `cpu2 = true`, open toolchain, `-O2` on `engine.c`) unless labelled `crash_history` stack build.

| Region / metric | BSP ceiling / rule | `1119be6` v2 baseline | **Lot 11 production** | Free headroom (Lot 11) |
|---|---:|---:|---:|---:|
| XIP app image `flash` vs `app_slot` | 581 564 B | 104 840 B | **109 748 B** (+4 908 B) | **471 816 B** (81.1 % free) |
| RAM code `.ram_text` | 32 768 B | 5 416 B | **5 416 B** (+0 B) | **27 352 B** |
| Static `.data + .bss` | 98 304 B (before fixed `_pool_start`) | 45 180 B | **62 652 B** (+17 472 B) | **35 652 B** |
| Pool `.pool` | 344 064 B (`pool_spare` required ≥ 8 192 B) | 30 984 B | **30 984 B** (+0 B) | 313 080 B physical; **304 888 B** above 8 192 B spare |
| `mailbox` | — | 202 B (2×101) | **282 B** (2×141) | — |
| `bank` | — | 396 B (`Bank`) | **17 780 B** (`BankV3`) | — |

`.data + .bss` delta reconciliation (`llvm-nm -S` symbol sizes plus linker padding): `bank` 396 → 17 780 (**+17 384 B**) and `mailbox` 202 → 282 (**+80 B**) = +17 464 B; `bank_save_ok` (+4 B) and `bank_save_err` (+4 B) added, `bank_migrated` (−4 B) removed (`bank_load_kind` folded into compiler merged-globals) → symbol-byte net **+17 468 B**, plus 4 B linker alignment = **+17 472 B**, matching `sizes.json` (`62 652 − 45 180 = 17 472`) to the byte.

Stack high-water measured by painted-mark scan (`PST_MARK` `0x4B545350` on main/IRQ stacks, `C1MK` on CPU1 job stack) on an isolated `crash_history = true` build running an 11 s `FM1_STRICT=1` scenario through **production UI keys and MIDI only** (4-note chords, SEL+PRESETS jumps across groups, preset 128 wrap/edit, filter screen & resonance stress, **3 real multi-group SAVEs to SPI NOR while voices sound**, GLO MIDI CC edits, bend/CC1):

| Stack | BSP size / usable | Lot-11 peak used | Free / margin above limit | Limit check |
|---|---:|---:|---:|---|
| Main stack (`_ustack_*`) | 24 320 B | **3 456 B** (14.2 %) | **20 864 B** free | `< 80 %` (pass) |
| IRQ stack (`_sstack_*`, `app_render` + engine) | 7 936 B | **1 360 B** (17.1 %) | **6 576 B** free | `< 80 %` (pass) |
| CPU1 job stack (`fm1_cpu1_ustack`) | 2 560 B usable above 256 B guard | **720 B** (28.1 %) | **1 840 B** above guard | `> 200 B` margin (pass) |

All runs had `starvedHalves = 0` and `audio_xruns = 0`. (The `crash_history` build adds ~2.3 KB flash and 0 RAM, consistent with Lot-10 measurement; its numbers include that instrumentation.)

CPU on the **unmodified production `make strict` binary** (`FM1_STRICT=1`, 20 000 ms emulated run of the heavy Lot-11 preset/SEL+SAVE/filter/CC/MIDI script with 3 real flash SAVEs while chords sound — no lot-12/13 route/FX DSP yet): `starvedHalves = 0`, `audio_xruns = 0`, `maxISR_us = 1 167 µs` (**40.21 %** of the 2 902.5 µs half-block budget), `207` flash erase/program ops executed. `tools/bench.py` (part of `make strict`) also passes with `target_met: True`, `maxISR_pct` ≈ 40.7 %, `xruns = 0`, `voices = 4`, `mist_cut2_depth = 19` read from the new `BankV3` RAM offset.

## 8. Tests and how to run them

### Host / C / Makefile

- `make test` (runs `host`, `dsp`, `filter`, `play`, `bank`, new **`bank3`**, then `prisme_host` scripts `panel.txt`, `ui.txt`, `data.txt`, new `presets.txt`, `check_lcd_presets.py`, `splash.txt` and `check_splash.py`):
  - Existing suites `tests/dsp.c`, `tests/filter.c`, `tests/play.c`, `tests/bank.c` pass **unchanged**.
  - `tests/ui.txt` and `tests/splash.txt` pass **unchanged** (splash 12 SHA-256 captures, interruption/control pairs and flash equality all unchanged).
  - `tests/panel.txt`: one expectation legitimately updated — first explicit SAVE writes `9` store objects on host (`store_writes == 9` instead of `1`); all other expectations unchanged.
  - `tests/data.txt`: adapted to v3 (137 B / 2 208 B / 17 780 B sizes, `bankver` RAM reported as `0x50525303` = 1 347 572 483 — note `expect bankver` in `app_expect` returns `BANK_VERSION_V3` for RAM model version while flash migration status is `loadkind`), v1 RAM migration without implicit write, `001–004` legacy values and `005`/`128` INIT, explicit SAVE (9 object writes), CC remap via `setcc` + manifest persistence + MIDI routing of remapped CC75 vs old CC74, `flash_fail` SAVE error (`SAVE ERROR` speech) and retry in-session/after reboot, partial SAVE failures at exact IO save indices `k = 0, 3, 7, 8` via host-only `failsave k` (verifying exact `store_tries`/`store_writes` accounting, RAM edits/dirty kept, manifest-last atomicity across reboot even on host's single-copy `store[]` because inactive-set groups were the ones partially written) and retry, plus legacy corrupt/oversized fixtures.
  - New `tests/presets.txt` + `tests/check_lcd_presets.py`: unit PRESETS across `001..005` and wrap to `128`, slot 128 independence & playability & edit/SAVE/reload, LCD pixel checks (`fbdump` captures) for 3-digit number + name and dirty dot, `said` English announcements (`002 FLINT`, `003 MIST`, `004 SINE`, `005 INIT`, `128 INIT`, `001 GLASS`, `BANK SAVED`), SEL+PRESETS `±16` and multi-detent (`spin PRESET 2` = +32) with `source` preserved on release on shortcut rows (for `source` initially 1 and initially 0), SEL+K fine/source gesture still working after, and CC remap via real `GLO · MIDI` knob turns (`K1`, `K2`, bounds `0..119` on `K3`) → SAVE → reboot → MIDI CC6 driving `X1` and CC1 not driving `X1`.
  - New `tests/bank3.c` (Makefile target `bank3`, also runnable with UBSan): runs **production `bank_v3_*` functions and `APP_STORE_MAP`** against **unmodified `fm1-base/device/storage.c`** on simulated 1 MiB NOR. **44 815 checks, 0 failures** at `-O2 -Wall -Wextra -Werror` and with `-fsanitize=undefined -fno-sanitize-recover=all`. Covers: struct offsets/map pairwise checks (14 bad maps), all 128 defaults/names/INIT independence/slot 128 audio render, exhaustive 256-value domains on all `v`, `g`, `msrc`, `mdepth`, `fx`, `name` positions and `extcc`, v1/v2 migration & PCM bit-identity & v3-field neutrality, wrong sizes (11 sizes + raw 5 000 B header) and 9 bad manifest domain cases, per-group CRC corruption/forged valid-CRC headers (12 corruption modes × all 8 groups = 96 cases), erased groups (individual and all 8) with INIT-only-in-RAM fallback and SAVE repair, exact wear/object-ID/manifest-last order via recording vtable, `gen_alloc` wraparound reseeds, and **332 power-cut cases + 326 write-error cases** across 6 scenarios (`91, 91, 91, 36, 14, 3` clean ops) with **984 recovery saves** (in-session retry and post-reboot retry) all reaching exact S1, with every cut/failure loading exact S0 on next boot, zero flash ops on recovery boot and calibration/BLE/protected sectors byte-identical.
  - Final `make test` result on Lot-11 sources: **exit 0**, 0 `FAIL` lines, **1 071** `  ok` lines across the host `.txt` scripts, plus all C suites (`dsp`, `filter`, `play`, `bank`, `bank3` 44 815 checks) and `check_lcd_presets.py` / `check_splash.py`.
  - UBSan command for `bank3` (also verified passing):
    `cc -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all -Iprisme -I.upstream/fm1-base/include -I.upstream/fm1-base/device tests/bank3.c -lm -o <tmp>/bank3_ubsan && <tmp>/bank3_ubsan`

### Filter benchmark RAM probes (`make bench-filter`)

`tools/bench_filters.py` reads MIST slot 2 from `BankV3` (`16 + 2*137 = 290` byte offset into `bank`: `GroupObj` header 16 B + two `PatchV3` of 137 B; `g` at `+76`, `CUT2_DEPTH` at `+10`). Final run result: **exit 0** — all RAM assertions (`slot == 2` after `PRESETS +2`, `mist_index`, `mist_cut2_depth`, engine `syn` offsets unchanged) passed; retained two-core configs under 70 % with 0 xruns and 0 starved halves: **K35 dual 44.34 %**, **Ladder dual 45.62 %** (single-core comparison builds `k35 mono 80.21 %`, `ladder mono 82.38 %` reported honestly as comparison-only, matching their documented design; `xruns=0, starved=0` on all four).

### Emulated pi32v2 target on production firmware (`tests/check_bank_v3_target.py`)

Run after `make strict` (uses `prisme/build/prisme.fwsc` and `prisme.elf`):

```sh
.venv/bin/python tests/check_bank_v3_target.py --jobs 8
# Optional scratch dir outside repo: --work /path/to/new/empty/dir
```

No test CC hooks are compiled into target code. A small host C fixture linked from production `prisme/engine.c` + `storage.c` computes reference loads/migrations and writes expected 17 540 B user snapshots (128 × 137 B presets + 4 CC bytes), so comparisons are cross-architecture byte-exact against the same C model. Flash chip images are initialized by `fm1-live` itself (preserving JieLi boot head and program image — feeding an all-`0xFF` image erases the boot head and prevents `fm1-live` from booting).

Verified on `fm1-live` (results from the full clean run):

- Empty boot: 0 flash ops, full 1 MiB chip image byte-identical, RAM `BankV3` user bytes byte-identical to host production model (`001–004` factory, `005–128` INIT).
- v1 (276 B) and v2 (396 B, custom CCs `[14,22,64,119]`) migration: 0 flash ops, **entire 1 MiB flash SHA byte-identical** after boot, `migrated=1, dirty=0`, target RAM `17 540` user bytes byte-identical to host `bank_v3_load_io` result. Physical `SAVE` key (`FM1_BENCH_KEYS` `1500:SAVE,1620:SAVE^`): exactly **91 flash ops**, exactly **9 sectors changed** (`0xA7000..0xB5000` set-1 group copy A sectors and `0xFD000` manifest copy B), all with verified `X0X0` headers (`type` 11..18 len 2208 seq 1, manifest `type` 0 len 52 seq 2, `zlib.crc32` payload/header CRCs match). Legacy `OBJ_BANK` copy A at `0xFC000` byte-identical; `OBJ_PANEL` + `OBJ_BLE` sectors byte-identical; all non-store sectors byte-identical. Clean reboot in a fresh `fm1-live` process: 0 flash ops, all 128 presets + CCs byte-identical to pre-reboot RAM and host model, and engine `syn.ccmap` equals manifest `extcc`.
- Single-group CRC corruption (both A and B copies of active group 3 corrupted): 0 flash writes on boot, `degraded=1, dirty=1, migrated=0`, RAM user bytes equal host model (INIT for group 3 only, groups 0 and 7 byte-identical to S0, manifest CCs `{11,44,70,99}` preserved).
- Production UI gestures via `FM1_BENCH_KEYS`: unit PRESETS (`e6:+2` → slot 2) and `Engine.target` settings verified matching selected slot; wrap `e6:-1` to slot 127 (`128 INIT`) → K1 edit → physical SAVE → reboot persisted (`INDEX[0]` byte in slot 127); MIDI 4-note chord on preset 128 produces `voices = 4` and audible PCM; SEL+PRESETS `+16`, `-16` wrap to slot 112, multi-detent `+32` and `source` preserved on release (both `source = 0` and `source` pre-locked to 1 on HOME shortcut row); `GLO · MIDI` K2 UI edit (`e3:+2`) remaps `extcc[1]` from 2 to 4, persists after SAVE+reboot in RAM `extcc` and `syn.ccmap`, and CC4 (`B0 04 7F`) then drives engine `X2` (`x[1] > 0.8`) while old CC2 (`B0 02 7F`) does not (`x[1] < 0.05`).
- Power cuts on target via `FM1_FLASH_CUT=N` (partial flash saved by `fm1-live`, fresh `fm1-live` process for recovery boot):
  - Full first SAVE after boot (91 ops): **all 91 cuts** `N = 1..91` — Run 1 `bank.dirty == 1` (SAVE failed, edits kept in RAM), protected/calibration/BLE/non-store sectors byte-identical, Run 2 recovery boot performs **0 flash ops** and loads exact S0 (`17 540` user bytes) with `degraded == 0`, `dirty == 0`. **19** post-reboot recovery re-edit+SAVE+reboot runs reached exact S1. **6** `FM1_STRICT=1` cut/recovery pairs passed (`starvedHalves = 0`).
  - Pure CC-only SAVE after session sync (last 3 ops of a 108-op two-group-save session: cuts at `N = 106, 107, 108`): all 3 loaded exact state committed by SAVE #2 (never half-updated CCs), `degraded == 0`, 0 recovery boot writes, all 3 recovery re-edits reached exact final state, all 3 `FM1_STRICT=1` pairs passed.

### Web (Node WASM and real offline Chrome on isolated HTML)

Reproducible single command (never touches root `PRISME.html` or `PRISME-sources.zip`):

```sh
.venv/bin/python tools/test_web_isolated.py
# Playwright resolution uses NODE_PATH if set; PLAYWRIGHT_NODE_PATH overrides it:
PLAYWRIGHT_NODE_PATH=/path/to/node_modules .venv/bin/python tools/test_web_isolated.py
```

Equivalent manual steps (what the script does):

```sh
# 1. Copy prisme sources (except build/) to <tmp>/prisme, then build --web there.
.venv/bin/python .upstream/fm1-base/tools/build.py <tmp>/prisme --web
# 2. From an external pack cwd with symlinks (.upstream -> repo .upstream, prisme/build/emu -> <tmp>/prisme/build/emu,
#    prisme/build/gen -> <tmp>/prisme/build/gen, prisme/web/words -> <tmp>/prisme/web/words):
python3 tools/standalone.py   # writes <pack>/PRISME.html, not repo root
# 3. Run tests with isolated paths:
PRISME_EMU_DIR=<tmp>/prisme/build/emu node tests/wasm.mjs 44100
PRISME_EMU_DIR=<tmp>/prisme/build/emu node tests/wasm.mjs 48000
NODE_PATH=<node_modules> \
PRISME_HTML=<pack>/PRISME.html PRISME_SHOT_DIR=<tmp>/shots node tests/browser.cjs
```

- `tests/wasm.mjs` (passes at **44100 Hz and 48000 Hz**): original SINE A4 = 440 Hz pitch/release test (still slot index 3, measured ~439.4 Hz at 44100 and 440.00 Hz at 48000) plus v3 checks on the production WASM module: 19 objects, 17 780 B `BankV3` RAM inspected directly via `web_probe.c` exports — all 128 names/domains/defaults, slot 128 navigation & audio playback, SEL+PRESETS `±16`/multi-detent & safe release, edit slot 0 & slot 128 + physical SAVE → store frame validated (52 B `0x50525303` manifest, `gen` watermark vs `group_gen`, 2 208 B `PRG3` group headers matching `active_set`/`group`/`gen`, `extcc` in manifest) → **separate WASM instances** reloading generation 1 and generation 2 and comparing all `17 536` preset bytes + 4 CC bytes byte-identically; v2 (custom CCs) and v1 migration in WASM with `web_store_writes() == 0` before SAVE, then SAVE → separate WASM instance reload byte-exact (v1 defaults CCs verified).
- `tests/browser.cjs` (real Playwright Chromium channel `'chrome'`, `file://`, context offline — zero network requests beyond `file:`/`data:`, zero page errors): keeps original Tests 1–3 (offline start/SAVE/reload, Web MIDI CC/bend/input-switch/unplug/disable release, permission refusal non-blocking) and adds:
  - v1 localStorage migration stays 276 B in localStorage until SAVE → explicit SAVE writes 9 keys (`52 B` manifest + 8 × 2 208 B groups with `PRG3` headers and `GLASS`/`INIT` names and migrated value 41) → offline reload restores (`loadKind 3`, `cur.index0 == 41`).
  - 128-preset navigation, real-mouse held SEL + PRESETS `±16` on shortcut row with `source` preserved on release, slot 128 edit + SAVE + offline reload persistence (verified via read-only `prismeBankProbe` over the existing `webmidi` part channel).
  - Poisoned `prisme-emu-store` with 0-aliasing keys (`"00"`, `" 0"`, `"+0"`, `"constructor"`), out-of-range/OOB keys (`"99"`, `"-1"`, `"19"`, `"-0"`, `"1e0"`), raw JSON `"__proto__"` own key, non-string value, oversized 5 000 B payload on a real inactive group ID, invalid base64 and empty value: filtered before worklet load (`window.__lastLoadStore` keys and byte lengths **identical** to clean load; WASM `web_store_len` returns `-1` for poison-targeted IDs; `loadKind == 3`, `degraded == 0`, `cur.index0` equals clean custom value, `Object.prototype` unpolluted, `localStorage` untouched until dirty SAVE which rewrites clean canonical JSON). Corrupt JSON (`"{broken json"`) boots cleanly to defaults with 0 store writes and leaves `localStorage` untouched.

### Historical Lot-10 probe reproducibility on `1119be6`

`tests/budget_v3.h` and `tests/budget_v3.c` are **frozen/untouched**. `tools/budget_v3_probe.py` was updated so all `prisme/` copies (`copy_prisme`, host stage `budget_v3.c` include dir, host fixture `HOST_FIXTURE_C`, `v2gen` helpers, neutral-render baseline `engine.c`) and its `standalone.py` packager come from **read-only `git show 1119be6:...`** instead of working-tree v3 sources (working-tree `prisme/engine.h` now defines `PatchV3`/`GroupObj`, which would collide with `budget_v3.h`'s reference types; working-tree `standalone.py` now has `loadStoreV3Safe`, whereas the Lot-10 probe deliberately demonstrates the stock `loadStore`/worklet address-0 hazard and its prototype filter). `protected_hashes()` safety checks and `--work` refusal rules are unchanged. Its reference base-size assertion now compares explicitly against `1119be6` reference sizes (`104840/45180/30984/5416/581564`) rather than `prisme/build/sizes.json` (which now holds Lot-11 v3 sizes after `make strict`).

Full run command:

```sh
.venv/bin/python tools/budget_v3_probe.py --work <external_new_or_empty_dir> --stages host,build,stack,flash,web
```

Measured result of one full default run in a temporary work directory outside the repository: **exit 0**, all five stages (`host,build,stack,flash,web`, full non-quick flash cut sweeps and Chrome included):
- Host reference `budget_v3.c`: 16 923 checks, 0 failures at `-O2 -Werror` and UBSan (332 power-cut + 326 write-error cases, 984 recoveries).
- Reference `base` v2 sizes: `flash 104840`, `ram 45180`, `pool 30984`, `ramtext 5416`, `app_slot 581564` — exact match to `1119be6` (`base_matches_1119be6_reference: true`). Reference `v3` probe sizes also exact (`115180`, `63100`, `243364`, `5416`), neutral PCM FNV-1a hashes match, `crash_history` stack/CPU results unchanged (`v3_stk` main 3 748 B, IRQ 1 612 B, CPU1 margin 1 800 B).
- Target `fm1-live` full `flash` stage: v1/v2 migration 0 writes, legacy sector placement, `full_8_groups` (91 ops) and `two_groups_0_7` (91 ops) — 91 cuts each all loaded exact S0 with 0 recovery boot writes, 39 recovery re-SAVEs each reached exact S1.
- Web stage on reference `1119be6` `standalone.py` HTML: WASM multi-object roundtrips (9 then 17 keys, 52 B / 2 208 B) and stock OOB address-0 demonstration (`poison_addr0_first16_hex = 7d7d…` on unfiltered stock page, clean `0000…`) plus prototype `safeLoadStore` check, and Chrome reference tests all passed (`offline.nonLocalRequests: []`, `pageErrors: 0`, `consoleErrors: 0`).
- `protected_files_unchanged: true`, `protected_diffs: []`. `--selftest-work-safety` also passes (`WORK_SAFETY_SELFTEST PASS`, 9 refusal cases + boundary checks).

## 9. Limits and open uncertainties

1. **New modulation routes (`msrc`/`mdepth`) and FX (`fx`) are storage/validation-only in Lot 11.** They default OFF / neutral and are stored, migrated as neutral and domain-checked, but `engine` plays the 97-byte v2 `v`/`g` prefix only — lots 12 and 13 wire their DSP and parameter pages. `tests/bank3.c` explicitly asserts that changing `msrc`/`mdepth`/`fx` currently leaves PCM render bit-identical.
2. **« PRESETS pas unitaire » interpretation**: read as « PRESETS : pas unitaire » = unit step `±1` (contrasted with « SEL maintenu + PRESETS ±16 » and consistent with `tools/bench.py` expecting `e6:+2` to land on MIST index 2). If a reviewer intended something else by « pas unitaire », the change is localized to `EN_PRESET` handling in `prisme/app.c` and `tests/presets.txt`.
3. **INIT voicing**: `005–128` use the Lot-10 budget's playable INIT (`patch_defaults` + `MIX[0]=76`, `RATIO` index 3 = 1.00, `SUSTAIN[0]` 100, filter off, name `"INIT    "`). It is a neutral single-operator-start patch rather than a tuned musical factory preset; plan Lot 11 asks only for independent playable INIT defaults. Easy to voice later without changing format size.
4. **Preset names are fixed on device in Lot 11**: there is no copy/rename/init-menu or bank slot browser beyond PRESETS / SEL+PRESETS (explicitly out of plan: « pas de copie/renommage complexe hors plan »). `PatchV3` stores and displays any valid 8-byte printable ASCII name safely (e.g. `factory_v3` / migration set names); there is simply no UI gesture that renames or copies slots yet. `INIT` slots are all named `INIT`.
5. **Degraded-group recovery policy**: a group whose `GroupObj` fails size/header/tag/CRC/domain checks is replaced with INIT **in RAM only** (`degraded=1, dirty=1`, CCs and other 7 groups preserved), never silently mixing old/new or partially loading a corrupt group. The original flash copy is left untouched until the user explicitly presses SAVE. A `degraded` boot shows the dirty indicator and lights SAVE LED, without a persistent custom banner text (a later lot could add a dedicated status line if desired).
6. **Host simulator vs target `storage.c` store model**: `prisme_host` (`plat_host.c`) keeps one RAM buffer per object (no A/B sectors) and `flash_dump` serializes current non-empty objects to copy A seq 1. Partial-SAVE failure tests on `prisme_host` (`failsave k`, `flash_fail`) verify RAM flags, `SAVE ERROR`, retry and active-set isolation, while real A/B sector fallback, commit-header-last, CRC verification and power-cut atomicity are verified against unmodified `device/storage.c` both on host (`tests/bank3.c` NOR model) and on target (`fm1-live` `storage.c` + P25Q80 SPI model). `failsave` injection is compiled only under `#ifdef PLAT_HOST` and disarms itself on firing; in Web WASM `host_save_fail_at` stays `-1` so every store save delegates directly to `plat_store_save`.
7. **`fm1-live` flash timing and physical SAVE audio impact**: `fm1-live` models NOR erase/program instantaneously in wall/emulated cycle cost (power cuts halve the cut erase/program to match `spiflash.rs`). A 91-op first SAVE erases 9 sectors and programs 82 pages through `storage.c` in the main loop (IRQ audio runs concurrently from RAM, but SPI flash bus stalls during erase/program on physical silicon could still delay XIP fetch or IRQ if code is fetched from flash). Real erase timing, SPI contention and physical SAVE button audio behavior on a real FM-1 are **unmeasured** because hardware access was out of scope. Lot 12/14 hardware verification should specifically check audio continuity during a 9-sector SAVE.
8. **Web `localStorage` quota / write errors**: stock `saveStore` wraps `localStorage.setItem` in `try { ... } catch {}` (unmodified BSP page logic in `tools/standalone.py`'s base template). If a browser blocks storage or hits quota, the instrument keeps running for the session but SAVE is not persisted to disk and no error banner is shown by stock `saveStore` — a pre-existing Web behavior, documented here. Typical v3 banks (~20–52 KB JSON) are far below the usual ~5 MB quota.
9. **Public packaging & `make web`/`make wasm`**: `Makefile` `web`/`wasm` targets now write `prisme/build/PRISME.html` by default, so they do not overwrite the root `PRISME.html`; pass `PRISME_OUTPUT=PRISME.html` explicitly to replace it. For an isolated verification that leaves the root page, ZIP and build artifacts untouched, use `tools/test_web_isolated.py` (or manual isolated temp builds). `tests/wasm.mjs` and `tests/browser.cjs` accept `PRISME_EMU_DIR`, `PRISME_HTML`, `PRISME_SHOT_DIR` overrides and otherwise default to standard paths.
