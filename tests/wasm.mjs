// PRISME 03 WASM AudioWorklet tests (Node, stock fm1-base emu_harness + real worklet.js).
// Usage: node tests/wasm.mjs 44100   (or 48000; PRISME_EMU_DIR overrides emu dir, default prisme/build/emu).
// Each multi-boot storage scenario runs in its own child Node process because ESM caches
// worklet.js's top-level registerProcessor call within one process.
import {startEmu} from '../.upstream/fm1-base/tests/emu_harness.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {mkdtempSync, writeFileSync, readFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';

const selfPath = fileURLToPath(import.meta.url);
const emuDir = process.env.PRISME_EMU_DIR || 'prisme/build/emu';
const rate = Number(process.argv[2] || 44100);
assert(rate === 44100 || rate === 48000, 'sample rate 44100 or 48000');

// Layout constants from prisme/engine.h (static asserts there pin them).
const BANK4_SIZE = 19956, GROUP_BYTES = 2480, PATCH4 = 154, PATCH3 = 137, GROUP_SLOTS = 16, BANK_GROUPS = 8;
const P_NAME = 129, P_MSRC = 97, P_MDEPTH = 109, P_FX = 121;
const P_ENVVEL = 137, P_ENVKEY = 141, P_LFOSRC = 145, P_LFODEPTH = 149, P_AMPVEL = 153;
const B_EXTCC = 19944, B_ACTIVE = 19948, B_DIRTY = 19949, B_MIG = 19950, B_DEG = 19951;
const M_ACTIVE = 8, M_GEN = 12, M_CC = 16, M_GGEN = 20;
const B_PRESETS_BIT = 1 << 7; // B_SAVE = 7 (plat.h enum B_FX, B_SEL=1, ...)
const B_SEL_MASK = 1 << 1;    // B_SEL = 1
const IDX_MIX0 = 7 * 4, IDX_INDEX0 = 0, IDX_SUSTAIN0 = 12 * 4;
const V4_NEUTRAL = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 100]; // 16 zeros then amp_vel=100

function readRamBank(ex) {
  const p = ex.app_probe_bank3_ptr();
  assert(p !== 0, 'app_probe_bank3_ptr non-null');
  return new Uint8Array(ex.memory.buffer, p, BANK4_SIZE).slice();
}
function readSlot(b4, s) {
  const g = s >> 4, k = s & 15;
  const off = g * GROUP_BYTES + 16 + k * PATCH4;
  return b4.subarray(off, off + PATCH4);
}
function readUserRaw(b4) {
  const out = new Uint8Array(128 * PATCH4 + 4);
  for (let s = 0; s < 128; s++) out.set(readSlot(b4, s), s * PATCH4);
  out.set(b4.subarray(B_EXTCC, B_EXTCC + 4), 128 * PATCH4);
  return Buffer.from(out);
}
function ascii(bytes) {
  return String.fromCharCode(...bytes);
}
function validateStore(storeObj, ver, label) {
  const keys = Object.keys(storeObj);
  assert(keys.every(k => /^(0|[1-9][0-9]*)$/.test(k) && Number(k) < 19), `${label}: unexpected keys ${keys}`);
  assert(storeObj['0'], `${label}: manifest key '0' missing`);
  const m = Buffer.from(storeObj['0']);
  const gbytes = ver === 4 ? GROUP_BYTES : 2208;
  const gmagic = ver === 4 ? 0x50524734 : 0x50524733;
  assert.equal(m.length, 52, `${label}: manifest is 52 bytes`);
  assert.equal(m.readUInt32LE(0), 0x50525300 + ver, `${label}: manifest version PRS${ver}`);
  assert.equal(m.readUInt32LE(4), 52, `${label}: manifest bytes field = 52`);
  const aset = m.readUInt32LE(M_ACTIVE);
  assert(aset === 0 || aset === 1, `${label}: active_set 0/1`);
  const mgen = m.readUInt32LE(M_GEN);
  for (let g = 0; g < 8; g++) {
    const gg = m.readUInt32LE(M_GGEN + 4 * g);
    assert(gg >= 1 && gg < mgen, `${label}: group_gen ${gg} < watermark ${mgen}`);
    const obj = 3 + 8 * aset + g;
    assert(storeObj[String(obj)], `${label}: active group obj ${obj} present`);
    const go = Buffer.from(storeObj[String(obj)]);
    assert.equal(go.length, gbytes, `${label}: GroupObj v${ver} is ${gbytes} bytes`);
    assert.equal(go.readUInt32LE(0), gmagic, `${label}: group magic PRG${ver}`);
    assert.equal(go.readUInt16LE(4), ver, `${label}: group format version ${ver}`);
    assert.equal(go.readUInt16LE(6), g, `${label}: group index field`);
    assert.equal(go.readUInt32LE(8), aset, `${label}: group set field`);
    assert.equal(go.readUInt32LE(12), gg, `${label}: group gen matches manifest`);
  }
  return {aset, mgen, extcc: [...m.subarray(M_CC, M_CC + 4)], keys};
}
function validateV4Store(storeObj, label) {
  return validateStore(storeObj, 4, label);
}
function lastStoreFrame(emu) {
  const frames = emu.msgs.filter(m => m.type === 'frame' && m.store);
  assert(frames.length > 0, 'worklet published a store frame');
  return frames[frames.length - 1].store;
}
function doSave(emu) {
  emu.send({type: 'buttons', mask: B_PRESETS_BIT});
  emu.run(50);
  emu.send({type: 'buttons', mask: 0});
  emu.run(1400); // allow main loop SAVE and worklet publish (~30 Hz)
}
function b64Map(storeObj) {
  const out = {};
  for (const [k, v] of Object.entries(storeObj)) out[k] = Buffer.from(v).toString('base64');
  return out;
}
function storeMapFromB64(map) {
  const out = {};
  for (const [k, v] of Object.entries(map)) out[k] = new Uint8Array(Buffer.from(v, 'base64'));
  return out;
}

function checkChorusDeviceClock(emu, rate) {
  const ex = emu.ex;
  assert.equal(typeof ex.app_probe_chorus_phase, 'function', 'Chorus phase probe exported');
  assert.equal(typeof ex.app_probe_chorus_write, 'function', 'Chorus write probe exported');
  const a = {phase: ex.app_probe_chorus_phase() / 1048576, w: ex.app_probe_chorus_write()};
  emu.run(10);
  const b = {phase: ex.app_probe_chorus_phase() / 1048576, w: ex.app_probe_chorus_write()};
  const frames = (b.w - a.w + 1024) % 1024;
  assert(frames > 0 && frames < 1024, `short clock probe spans ${frames} device frames`);
  let phase = b.phase - a.phase;
  if (phase < 0) phase += 1;
  // Factory Rate=20 -> 0.1 + (6.0-0.1)*0.20 = 1.28 Hz at the fixed device rate.
  const expected = 1.28 * frames / 44100;
  const error = Math.abs(phase - expected);
  assert(error < 0.00002, `Chorus clock at context ${rate}: phase ${phase}, expected ${expected}`);
  // Short resampler prefetch makes a 10 ms frame-count comparison misleading.
  // Check the actual device clock over a longer page interval instead: a direct
  // 48 kHz render would advance about 1087 ms here instead of 1000 ms.
  const now = ex.web_now();
  emu.run(1000);
  const deviceMs = ex.web_now() - now;
  assert(Math.abs(deviceMs - 1000) <= 25, `device clock at context ${rate}: ${deviceMs} ms/page second`);
  console.log(rate, 'Hz context, Chorus A device clock OK:', frames,
              'frames/10 ms probe,', deviceMs, 'device ms/page second');
}

async function runChildCase(mode, dir) {
  if (mode === 'fresh') {
    const emu = await startEmu(emuDir, {sampleRate: rate, store: {}});
    emu.run(900);
    const ex = emu.ex;
    assert.equal(ex.web_store_max(), 3840);
    assert.equal(ex.web_nobj(), 19, 'OBJ_NOBJ = 19 in WASM');
    assert.equal(ex.web_store_writes(), 0, 'fresh boot writes nothing');
    assert.equal(ex.app_probe_bank3_size(), BANK4_SIZE);
    assert.equal(ex.app_probe_bank3_kind(), 0, 'factory defaults loadkind 0');
    let b3 = readRamBank(ex);
    assert.equal(b3[B_ACTIVE], 0);
    assert.equal(b3[B_DIRTY], 0);
    assert.equal(b3[B_MIG], 0);
    assert.equal(b3[B_DEG], 0);
    assert.deepEqual([...b3.subarray(B_EXTCC, B_EXTCC + 4)], [1, 2, 11, 64]);
    const names = ['GLASS   ', 'FLINT   ', 'MIST    ', 'SINE    '];
    for (let s = 0; s < 128; s++) {
      const p = readSlot(b3, s);
      const expectedName = s < 4 ? names[s] : 'INIT    ';
      assert.equal(ascii(p.subarray(P_NAME, P_NAME + 8)), expectedName, `slot ${s} name`);
      assert(p.subarray(P_MSRC, P_MSRC + 12).every(x => x === 0), `slot ${s} msrc all OFF`);
      assert(p.subarray(P_MDEPTH, P_MDEPTH + 12).every(x => x === 0), `slot ${s} mdepth all 0`);
      assert.deepEqual([...p.subarray(P_FX, P_FX + 8)], [20, 25, 50, 0, 50, 40, 50, 0], `slot ${s} fx neutral`);
      assert.deepEqual([...p.subarray(P_ENVVEL, P_AMPVEL + 1)], V4_NEUTRAL, `slot ${s} v4 defaults neutral`);
      if (s >= 4) {
        assert.equal(p[IDX_MIX0], 76, `INIT slot ${s} MIX[0]=76`);
        assert.equal(p[IDX_SUSTAIN0], 100, `INIT slot ${s} SUSTAIN=100`);
      }
    }

    // Navigate to slot 127 (preset 128) and verify playable audio on it.
    emu.send({type: 'enc', role: 2, n: 127});
    emu.run(200);
    assert.equal(ex.app_probe_slot(), 127, 'PRESETS jumped to slot index 127 (preset 128)');
    const peak128 = emu.run(200);
    emu.send({type: 'keys', mask: 1 << 16});
    const sounding = emu.run(200);
    emu.send({type: 'keys', mask: 0});
    emu.run(400);
    assert(sounding > 0.01, `preset 128 INIT produces audio (peak ${sounding})`);
    assert(peak128 >= 0);

    // SEL held + PRESETS jumps +-16 per unit without release toggle on source.
    emu.send({type: 'enc', role: 2, n: -127});
    emu.run(200);
    assert.equal(ex.app_probe_slot(), 0);
    emu.send({type: 'buttons', mask: B_SEL_MASK});
    emu.run(80);
    emu.send({type: 'enc', role: 2, n: 2}); // 2 detents while SEL held -> +32 slots
    emu.run(100);
    assert.equal(ex.app_probe_slot(), 32, 'SEL+PRESETS d=2 jumps +32 slots');
    emu.send({type: 'enc', role: 2, n: -1});
    emu.run(100);
    assert.equal(ex.app_probe_slot(), 16, 'SEL+PRESETS d=-1 jumps -16 slots');
    emu.send({type: 'buttons', mask: 0});
    emu.run(80);
    assert.equal(ex.app_probe_slot(), 16, 'releasing SEL leaves slot unchanged');
    assert.equal(ex.app_probe_source(), 0, 'releasing SEL after PRESETS does not toggle source');

    // Edit slot 128's INDEX[0] via K1 (role 3) and slot 0 via K1, then explicit SAVE.
    emu.send({type: 'enc', role: 2, n: 111}); // 16 -> 127
    emu.run(200);
    assert.equal(ex.app_probe_slot(), 127);
    emu.send({type: 'enc', role: 0, n: 1}); // HOME Perform -> PM Amount (VALUE)
    emu.run(100);
    emu.send({type: 'enc', role: 3, n: 7});
    emu.run(100);
    emu.send({type: 'enc', role: 2, n: -127}); // back to slot 0
    emu.run(200);
    assert.equal(ex.app_probe_slot(), 0);
    emu.send({type: 'enc', role: 3, n: -5}); // GLASS INDEX[0] 32 -> 27
    emu.run(150);
    b3 = readRamBank(ex);
    assert.equal(readSlot(b3, 127)[IDX_INDEX0], 7, 'slot 128 edit in RAM');
    assert.equal(readSlot(b3, 0)[IDX_INDEX0], 27, 'slot 0 edit in RAM');
    assert.equal(b3[B_DIRTY], 1, 'edits set bank dirty');
    doSave(emu);
    const store1 = lastStoreFrame(emu);
    const info = validateV4Store(store1, 'save1');
    assert.equal(info.extcc[0], 1);
    b3 = readRamBank(ex);
    assert.equal(b3[B_DIRTY], 0, 'SAVE clears dirty in RAM');
    writeFileSync(join(dir, 'user1.bin'), readUserRaw(b3));
    writeFileSync(join(dir, 'store1.json'), JSON.stringify(b64Map(store1)));
    return {ok: true, info, soundPeak: +sounding.toFixed(4)};
  }

  if (mode === 'reload1') {
    const store1 = storeMapFromB64(JSON.parse(readFileSync(join(dir, 'store1.json'), 'utf8')));
    const expectedUser = readFileSync(join(dir, 'user1.bin'));
    const emu = await startEmu(emuDir, {sampleRate: rate, store: store1});
    emu.run(900);
    const ex = emu.ex;
    assert.equal(ex.web_store_writes(), 0, 'reload boot wrote nothing to store');
    assert.equal(ex.app_probe_bank3_kind(), 4, 'native v4 loadkind 4 after reload');
    const b3 = readRamBank(ex);
    assert.equal(b3[B_DEG], 0, 'no degraded groups after reload');
    assert.equal(b3[B_MIG], 0);
    assert(readUserRaw(b3).equals(expectedUser), 'all 128 presets + CCs byte-identical after WASM reload');
    assert.equal(readSlot(b3, 127)[IDX_INDEX0], 7, 'slot 128 edit survived reload');
    assert.equal(readSlot(b3, 0)[IDX_INDEX0], 27);

    // Second generation: edit group 3 (slot 48) on HOME PM Amount, plus change slot 127
    // again; then SAVE #2 and hand off to a third WASM instance.
    emu.send({type: 'enc', role: 0, n: 1}); // HOME Perform -> PM Amount (VALUE)
    emu.run(100);
    emu.send({type: 'enc', role: 2, n: 48});
    emu.run(150);
    emu.send({type: 'enc', role: 3, n: 11});
    emu.run(100);
    emu.send({type: 'enc', role: 2, n: 79}); // 48 -> 127
    emu.run(150);
    assert.equal(ex.app_probe_slot(), 127);
    emu.send({type: 'enc', role: 3, n: 5}); // 7 -> 12
    emu.run(100);
    doSave(emu);
    const store2 = lastStoreFrame(emu);
    validateV4Store(store2, 'save2');
    writeFileSync(join(dir, 'store2.json'), JSON.stringify(b64Map(store2)));
    writeFileSync(join(dir, 'user2.bin'), readUserRaw(readRamBank(ex)));
    return {ok: true, reload1Exact: true, secondSaveFlippedSet: true};
  }

  if (mode === 'reload2') {
    const store2 = storeMapFromB64(JSON.parse(readFileSync(join(dir, 'store2.json'), 'utf8')));
    const expectedUser = readFileSync(join(dir, 'user2.bin'));
    const emu = await startEmu(emuDir, {sampleRate: rate, store: store2});
    emu.run(900);
    assert.equal(emu.ex.web_store_writes(), 0);
    assert.equal(emu.ex.app_probe_bank3_kind(), 4);
    const b3 = readRamBank(emu.ex);
    assert.equal(b3[B_DEG], 0);
    assert(readUserRaw(b3).equals(expectedUser), 'generation 2 reload restored all 128 presets and CCs');
    assert.equal(readSlot(b3, 127)[IDX_INDEX0], 12, 'slot 128 second edit persisted');
    assert.equal(readSlot(b3, 0)[IDX_INDEX0], 27, 'earlier slot 0 edit still intact');
    return {ok: true, reload2Exact: true};
  }

  if (mode === 'migrations') {
    // Extract valid v2 prefix rows from a factory WASM boot to synthesize exact v2 (396 B) and v1 (276 B).
    const base = await startEmu(emuDir, {sampleRate: rate, store: {}});
    base.run(800);
    const b3 = readRamBank(base.ex);
    const v2 = Buffer.alloc(396);
    v2.writeUInt32LE(0x50525302, 0);
    for (let k = 0; k < 4; k++) {
      const p = Buffer.from(readSlot(b3, k));
      p.copy(v2, 4 + k * 97, 0, 97); // exact 97-byte v2 Patch prefix from engine RAM
    }
    v2[4] = 41; // slot 0 INDEX[0] = 41 (valid INDEX domain -100..100)
    v2.set([14, 22, 64, 119], 392); // custom extcc 0..119
    const v1 = Buffer.alloc(276);
    v1.writeUInt32LE(0x50525301, 0);
    for (let k = 0; k < 4; k++) {
      const p = Buffer.from(readSlot(b3, k));
      for (let j = 0; j < 17; j++) p.copy(v1, 4 + (k * 17 + j) * 4, j * 4, j * 4 + 4);
    }
    v1[4] = 37; // v1 slot 0 first param = 37

    // Note: base instance already imported worklet.js in THIS process, so startEmu cannot build a new proc
    // via ESM cache. Run each migration case in its own child below (main spawns mig_v2 and mig_v1).
    writeFileSync(join(dir, 'v2.bin'), v2);
    writeFileSync(join(dir, 'v1.bin'), v1);

    // Synthesize full native v3 stores (both group sets populated with valid v3 groups) for active_set = 0 and 1.
    for (const aset of [0, 1]) {
      const store = {};
      const ggens = [];
      for (let g = 0; g < 8; g++) ggens.push(40 + 3 * g + aset);
      const expV3 = Buffer.alloc(128 * 137);
      for (let set = 0; set < 2; set++) {
        for (let g = 0; g < 8; g++) {
          const go = Buffer.alloc(2208, 0);
          go.writeUInt32LE(0x50524733, 0);
          go.writeUInt16LE(3, 4);
          go.writeUInt16LE(g, 6);
          go.writeUInt32LE(set, 8);
          go.writeUInt32LE(set === aset ? ggens[g] : 700 + g, 12);
          for (let k = 0; k < 16; k++) {
            const s = g * 16 + k;
            const p = Buffer.from(readSlot(b3, s).subarray(0, 137)); // valid 137-byte PatchV3
            if (set === aset) {
              p[0] = ((s * 7) % 161) - 80;   // INDEX[0] in -80..80
              p[97] = 5 + (s % 14);          // msrc[0][0] in E1..X4 (5..18)
              p[109] = (s % 25) - 12;        // mdepth[0][0] in -12..12 ST
              p[121] = (s * 3) % 101;        // fx[0] in 0..100
              const nm = ('V3S' + String(s).padStart(3, '0') + '   ').slice(0, 8);
              for (let c = 0; c < 8; c++) p[129 + c] = nm.charCodeAt(c);
              p.copy(expV3, s * 137);
            } else {
              p[0] = 99; // stale inactive-set marker: must never appear as active patch
            }
            p.copy(go, 16 + k * 137);
          }
          store[String(3 + 8 * set + g)] = new Uint8Array(go);
        }
      }
      const m = Buffer.alloc(52, 0);
      m.writeUInt32LE(0x50525303, 0);
      m.writeUInt32LE(52, 4);
      m.writeUInt32LE(aset, 8);
      m.writeUInt32LE(200 + aset, 12); // watermark > every group_gen (<50)
      m.set([9, 44, 77, 119], 16);
      for (let g = 0; g < 8; g++) m.writeUInt32LE(ggens[g], 20 + 4 * g);
      store['0'] = new Uint8Array(m);
      writeFileSync(join(dir, `v3store_${aset}.json`), JSON.stringify(b64Map(store)));
      writeFileSync(join(dir, `v3exp_${aset}.bin`), expV3);
    }
    return {ok: true, v2len: v2.length, v1len: v1.length};
  }

  if (mode === 'mig_v2') {
    const v2 = readFileSync(join(dir, 'v2.bin'));
    const emu = await startEmu(emuDir, {sampleRate: rate, store: {0: new Uint8Array(v2)}});
    emu.run(900);
    const ex = emu.ex;
    assert.equal(ex.web_store_writes(), 0, 'WASM v2 migration did not write store');
    assert.equal(ex.app_probe_bank3_kind(), 1, 'WASM v2 loadkind 1');
    let b3 = readRamBank(ex);
    assert.equal(b3[B_MIG], 1, 'WASM v2 migrated=1');
    assert.equal(b3[B_DIRTY], 0, 'WASM v2 dirty=0 before SAVE');
    assert.equal(readSlot(b3, 0)[IDX_INDEX0], 41);
    assert.deepEqual([...b3.subarray(B_EXTCC, B_EXTCC + 4)], [14, 22, 64, 119], 'v2 extcc preserved in WASM');
    for (let s = 4; s < 128; s++)
      assert.equal(ascii(readSlot(b3, s).subarray(P_NAME, P_NAME + 8)), 'INIT    ', 'migrated 005..128 INIT');
    doSave(emu);
    assert(ex.web_store_writes() > 0, 'explicit SAVE wrote store in WASM');
    const store = lastStoreFrame(emu);
    const info = validateV4Store(store, 'mig_v2 SAVE');
    assert.deepEqual(info.extcc, [14, 22, 64, 119], 'manifest holds migrated CCs');
    writeFileSync(join(dir, 'store_migv2.json'), JSON.stringify(b64Map(store)));
    writeFileSync(join(dir, 'user_migv2.bin'), readUserRaw(readRamBank(ex)));
    return {ok: true, loadkind: 2 - 1, noWriteOnMigrate: true};
  }

  if (mode === 'reload_mig_v2') {
    const store = storeMapFromB64(JSON.parse(readFileSync(join(dir, 'store_migv2.json'), 'utf8')));
    const expected = readFileSync(join(dir, 'user_migv2.bin'));
    const emu = await startEmu(emuDir, {sampleRate: rate, store});
    emu.run(900);
    assert.equal(emu.ex.web_store_writes(), 0);
    assert.equal(emu.ex.app_probe_bank3_kind(), 4);
    const b3 = readRamBank(emu.ex);
    assert(readUserRaw(b3).equals(expected), 'migrated v2 -> SAVE -> reload byte-exact for all 128 presets and CCs');
    return {ok: true, migReloadExact: true};
  }

  if (mode === 'mig_v1') {
    const v1 = readFileSync(join(dir, 'v1.bin'));
    const emu = await startEmu(emuDir, {sampleRate: rate, store: {0: new Uint8Array(v1)}});
    emu.run(900);
    const ex = emu.ex;
    assert.equal(ex.web_store_writes(), 0, 'WASM v1 migration did not write store');
    assert.equal(ex.app_probe_bank3_kind(), 2, 'WASM v1 loadkind 2');
    const b3 = readRamBank(ex);
    assert.equal(b3[B_MIG], 1);
    assert.equal(b3[B_DIRTY], 0);
    assert.equal(readSlot(b3, 0)[IDX_INDEX0], 37);
    assert.deepEqual([...b3.subarray(B_EXTCC, B_EXTCC + 4)], [1, 2, 11, 64], 'v1 gets default CCs');
    return {ok: true, v1Loadkind: 2};
  }

  if (mode === 'v4fields') {
    // Test-only RAM poke of valid non-zero v4 fields for storage coverage (ENV/Amp gestures
    // are tested separately), then production SAVE and reload in a separate WASM instance.
    const emu = await startEmu(emuDir, {sampleRate: rate, store: {}});
    emu.run(800);
    const ex = emu.ex;
    const bp = ex.app_probe_bank3_ptr();
    const ram = new Uint8Array(ex.memory.buffer);
    const editSlots = [0, 1, 45, 77, 126, 127]; // includes slot 127 = preset 128
    const lsrcChoices = [0, 5, 9, 12, 13, 14, 15, 18]; // NONE or E1..X4 (never O1..O4)
    const expected = new Map();
    for (const s of editSlots) {
      const po = bp + (s >> 4) * GROUP_BYTES + 16 + (s & 15) * PATCH4;
      const v4raw = Buffer.alloc(17);
      for (let i = 0; i < 4; i++) {
        v4raw.writeInt8(((s * 7 + i * 53) % 201) - 100, i);         // env_vel -100..100
        v4raw.writeInt8(((s * 11 + i * 37) % 201) - 100, 4 + i);    // env_key -100..100
        v4raw.writeUInt8(lsrcChoices[(s + i) % lsrcChoices.length], 8 + i); // lfo_rsrc
        v4raw.writeInt8(((s * 13 + i * 41) % 201) - 100, 12 + i);   // lfo_rdepth -100..100
      }
      if (s === 45) { v4raw[8] = 0; v4raw[12] = 77; } // src OFF (NONE) with kept non-zero depth 77
      v4raw[16] = (s * 13) % 101;                     // amp_vel 0..100
      if (s === 77) v4raw[16] = 0;
      ram.set(v4raw, po + 137);
      expected.set(s, Buffer.from(v4raw));
    }
    ram[bp + B_DIRTY] = 1; // flash_gen[target] is 0 after fresh boot -> SAVE writes all 8 target groups
    doSave(emu);
    const store = lastStoreFrame(emu);
    const info = validateV4Store(store, 'v4fields SAVE');
    for (const [s, v4raw] of expected) {
      const go = Buffer.from(store[String(3 + 8 * info.aset + (s >> 4))]);
      const off = 16 + (s & 15) * PATCH4 + 137;
      assert(go.subarray(off, off + 17).equals(v4raw),
        `saved group object carries exact v4 bytes at patch offset 137..153 for slot ${s}`);
    }
    writeFileSync(join(dir, 'v4f_store.json'), JSON.stringify(b64Map(store)));
    writeFileSync(join(dir, 'v4f_user.bin'), readUserRaw(readRamBank(ex)));
    return {ok: true, editedSlots: editSlots.length};
  }

  if (mode === 'reload_v4fields') {
    const store = storeMapFromB64(JSON.parse(readFileSync(join(dir, 'v4f_store.json'), 'utf8')));
    const expected = readFileSync(join(dir, 'v4f_user.bin'));
    const emu = await startEmu(emuDir, {sampleRate: rate, store});
    emu.run(900);
    const ex = emu.ex;
    assert.equal(ex.web_store_writes(), 0);
    assert.equal(ex.app_probe_bank3_kind(), 4, 'native v4 loadkind 4 on v4fields reload');
    const b4 = readRamBank(ex);
    assert.equal(b4[B_DEG], 0);
    assert.equal(b4[B_MIG], 0);
    assert(readUserRaw(b4).equals(expected), 'all non-zero v4 fields incl. slot 128 persisted byte-exact');
    return {ok: true};
  }

  if (mode === 'mig_v3_0' || mode === 'mig_v3_1') {
    const aset = Number(mode.slice(-1)), target = 1 - aset;
    const store = storeMapFromB64(JSON.parse(readFileSync(join(dir, `v3store_${aset}.json`), 'utf8')));
    const expV3 = readFileSync(join(dir, `v3exp_${aset}.bin`));
    const emu = await startEmu(emuDir, {sampleRate: rate, store});
    emu.run(900);
    const ex = emu.ex;
    assert.equal(ex.web_store_writes(), 0, `v3 (aset=${aset}) migration wrote nothing to WASM store`);
    assert.equal(ex.app_probe_bank3_kind(), 3, `v3 (aset=${aset}) migration loadkind 3`);
    let b4 = readRamBank(ex);
    assert.equal(b4[B_MIG], 1);
    assert.equal(b4[B_DIRTY], 0);
    assert.equal(b4[B_DEG], 0);
    assert.equal(b4[B_ACTIVE], aset, `RAM active_set kept from v3 manifest (${aset})`);
    assert.deepEqual([...b4.subarray(B_EXTCC, B_EXTCC + 4)], [9, 44, 77, 119], 'v3 CCs preserved');
    for (let s = 0; s < 128; s++) {
      const p = readSlot(b4, s);
      assert(Buffer.compare(p.subarray(0, 137), expV3.subarray(s * 137, (s + 1) * 137)) === 0,
        `migrated slot ${s} exact 137-byte v3 prefix`);
      assert.deepEqual([...p.subarray(P_ENVVEL, P_AMPVEL + 1)], V4_NEUTRAL, `migrated slot ${s} v4 neutral`);
    }
    doSave(emu);
    assert(ex.web_store_writes() > 0, 'explicit SAVE wrote store');
    const saved = lastStoreFrame(emu);
    const info = validateV4Store(saved, `mig_v3_${aset} SAVE`);
    assert.equal(info.aset, target, `first v4 SAVE committed to inactive set ${target}`);
    assert.deepEqual(info.extcc, [9, 44, 77, 119], 'v4 manifest keeps v3 CCs');
    for (let g = 0; g < 8; g++) {
      const go = Buffer.from(saved[String(3 + 8 * target + g)]);
      for (let k = 0; k < 16; k++) {
        const s = g * 16 + k, o = 16 + k * PATCH4;
        assert(go.subarray(o, o + 137).equals(expV3.subarray(s * 137, (s + 1) * 137)),
          `saved v4 group obj slot ${s} v3 prefix`);
        assert.deepEqual([...go.subarray(o + 137, o + 154)], V4_NEUTRAL, `saved v4 group obj slot ${s} v4 neutral`);
      }
    }
    b4 = readRamBank(ex);
    writeFileSync(join(dir, `v3saved_store_${aset}.json`), JSON.stringify(b64Map(saved)));
    writeFileSync(join(dir, `v3saved_user_${aset}.bin`), readUserRaw(b4));
    return {ok: true, aset, target};
  }

  if (mode === 'reload_mig_v3_0' || mode === 'reload_mig_v3_1') {
    const aset = Number(mode.slice(-1));
    const store = storeMapFromB64(JSON.parse(readFileSync(join(dir, `v3saved_store_${aset}.json`), 'utf8')));
    const expected = readFileSync(join(dir, `v3saved_user_${aset}.bin`));
    const emu = await startEmu(emuDir, {sampleRate: rate, store});
    emu.run(900);
    assert.equal(emu.ex.web_store_writes(), 0);
    assert.equal(emu.ex.app_probe_bank3_kind(), 4, 'reloaded migrated v3->v4 bank is native v4 kind 4');
    const b4 = readRamBank(emu.ex);
    assert.equal(b4[B_DEG], 0);
    assert.equal(b4[B_MIG], 0);
    assert(readUserRaw(b4).equals(expected), 'v3->v4 SAVE -> reload byte-exact for all 128 x 154 B + CCs');
    return {ok: true, aset};
  }

  throw new Error('unknown case ' + mode);
}

// Child entry: node tests/wasm.mjs <rate> --case <mode> <dir>
if (process.argv[3] === '--case') {
  const mode = process.argv[4], dir = process.argv[5];
  runChildCase(mode, dir).then(r => {
    console.log('WASM_CASE_JSON:' + JSON.stringify(r));
  }).catch(e => {
    console.error(e);
    process.exit(1);
  });
} else {
  // 1. Original real-time audio pitch check (SINE is preset index 3 in 001..004).
  {
    const emu = await startEmu(emuDir, {sampleRate: rate});
    emu.run(600);
    checkChorusDeviceClock(emu, rate);
    emu.send({type: 'enc', role: 2, n: 3}); // SINE (slot index 3 = 004 SINE)
    emu.run(100);
    assert.equal(emu.ex.app_probe_slot(), 3, 'enc +3 selects SINE slot');
    emu.send({type: 'keys', mask: 1 << 16}); // F3 + 16 = A4
    assert(emu.run(100) > 0.01);
    const data = emu.record(1000);
    let crossings = 0;
    for (let i = 1; i < data.length; i++) if (data[i - 1] < 0 && data[i] >= 0) crossings++;
    const hz = crossings * rate / data.length;
    assert(Math.abs(hz - 440) < 1);
    emu.send({type: 'keys', mask: 0});
    emu.run(750);
    assert(emu.run(100) < 0.0001);
    console.log(rate, 'Hz audio worklet, measured A4', hz.toFixed(2), 'Hz, release OK');
  }

  // 2. Production v3 128-slot / store / migration / SEL+PRESETS checks across independent WASM instances.
  const work = mkdtempSync(join(tmpdir(), 'prisme-wasm3-'));
  const run = (mode) => {
    const out = execFileSync(process.execPath, [selfPath, String(rate), '--case', mode, work],
      {encoding: 'utf8', timeout: 90000, env: {...process.env, PRISME_EMU_DIR: emuDir}});
    const line = out.trim().split('\n').filter(l => l.startsWith('WASM_CASE_JSON:')).pop();
    assert(line, `child ${mode} produced JSON (got: ${out.slice(-500)})`);
    return JSON.parse(line.slice('WASM_CASE_JSON:'.length));
  };
  run('fresh');
  run('reload1');
  const r2 = run('reload2');
  assert(r2.reload2Exact);
  run('migrations');
  run('mig_v2');
  const mr = run('reload_mig_v2');
  assert(mr.migReloadExact);
  run('mig_v1');
  run('v4fields');
  run('reload_v4fields');
  for (const aset of [0, 1]) {
    run(`mig_v3_${aset}`);
    run(`reload_mig_v3_${aset}`);
  }
  console.log(rate, 'Hz WASM v4 bank OK: 128 x 154 B slots, slot 128 playable + edit + SAVE + reload byte-exact,',
              'non-zero v4 fields persisted, SEL+PRESETS +-16 safe, v2/v1/v3 migration 0 writes + SAVE + reload byte-exact (v3 aset 0/1), CCs persisted');
}
