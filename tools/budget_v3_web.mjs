// PRISME 03 lot 10 — Web multi-object and localStorage persistence verification.
// Node built-ins only (no Playwright/npm install). Invoked by tools/budget_v3_probe.py:
//   node tools/budget_v3_web.mjs <emuProbeDir> <standaloneHtmlPath>
// WASM checks run in fresh Node child processes (one worklet/WASM realm per boot, like a page reload).
// Chrome checks drive the installed Google Chrome via raw DevTools Protocol (built-in WebSocket).
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync, existsSync, mkdirSync } from 'node:fs';
import { execFileSync, spawn } from 'node:child_process';
import { pathToFileURL, fileURLToPath } from 'node:url';
import { resolve } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';

const SELF = fileURLToPath(import.meta.url);
const ROOT = fileURLToPath(new URL('..', import.meta.url));
const HARNESS_URL = pathToFileURL(resolve(ROOT, '.upstream/fm1-base/tests/emu_harness.mjs')).href;
const STORE_KEY = 'prisme-emu-store';

function pageSaveStore(store) {
  // Exact logic of web/emu/index.html saveStore(): serializes ALL entries of `store` into ONE localStorage key.
  const raw = {};
  for (const [o, u8] of Object.entries(store)) {
    let s = '';
    for (const c of u8) s += String.fromCharCode(c);
    raw[o] = btoa(s);
  }
  return JSON.stringify(raw);
}
function pageLoadStore(jsonStr) {
  // Exact logic of web/emu/index.html loadStore().
  const raw = JSON.parse(jsonStr || '{}'), out = {};
  for (const [o, b64] of Object.entries(raw))
    out[o] = Uint8Array.from(atob(b64), (c) => c.charCodeAt(0)).buffer;
  return out;
}
// Proposed app-side loadStore guard (recommended for lot 11; pure app script, does not modify MPL files):
function safeLoadStore(jsonStr, expectedNobj, maxBytes = 3840) {
  const raw = JSON.parse(jsonStr || '{}'), out = Object.create(null);
  for (const [o, b64] of Object.entries(raw)) {
    if (!/^(0|[1-9][0-9]*)$/.test(o)) continue;
    const i = Number(o);
    if (!Number.isInteger(i) || i < 0 || i >= expectedNobj) continue;
    if (typeof b64 !== 'string') continue;
    const u8 = Uint8Array.from(atob(b64), (c) => c.charCodeAt(0));
    if (u8.length === 0 || u8.length > maxBytes) continue;
    out[i] = u8.buffer;
  }
  return out;
}

function readRamBankRaw(ex) {
  const ptr = ex.web_v3_ram_ptr(), len = ex.web_v3_ram_len();
  return new Uint8Array(ex.memory.buffer, ptr, len).slice();
}
function userBytesFromRaw(raw) {
  const out = new Uint8Array(17536 + 4);
  for (let g = 0; g < 8; g++) out.set(raw.subarray(g * 2208 + 16, g * 2208 + 2208), g * 2192);
  out.set(raw.subarray(17768, 17772), 17536);
  return out;
}
function lastStoreFrame(emu) {
  const frames = emu.msgs.filter((m) => m.type === 'frame' && m.store);
  assert(frames.length > 0, 'no store frame published by worklet');
  return frames[frames.length - 1].store;
}

function patchValidJS(u8, off) {
  const dv = new DataView(u8.buffer, u8.byteOffset + off, 137);
  const minimum = [-100, 0, 0, -100, 0, 0, 0, 0, 0, -99, 0, 0, 0, 0, 0, 0, 0, 0, -100];
  const maximum = [100, 12, 100, 100, 12, 4, 5, 100, 18, 99, 100, 100, 100, 100, 100, 3, 1, 18, 100];
  const gmin = [0, 0, 0, 0, 0, 0, 0, 0, 0, -100, -100, -100, -100, 0, 0, 0, 0, 0, 0, 0, 0];
  const gmax = [1, 1, 100, 100, 100, 18, 18, 18, 18, 100, 100, 100, 100, 2, 1, 1, 1, 100, 100, 48, 15];
  for (let j = 0; j < 19; j++) {
    for (let i = 0; i < 4; i++) {
      const x = dv.getInt8(j * 4 + i);
      if (x < minimum[j] || x > maximum[j]) return false;
      if (j === 17 && !(x === 0 || (x >= 5 && x <= 18))) return false;
    }
  }
  for (let j = 0; j < 21; j++) {
    const x = dv.getInt8(76 + j);
    if (x < gmin[j] || x > gmax[j]) return false;
    if (j >= 5 && j <= 8 && !(x === 0 || (x >= 5 && x <= 18))) return false;
  }
  const lims = [24, 100, 100];
  for (let r = 0; r < 3; r++)
    for (let i = 0; i < 4; i++) {
      const s = dv.getInt8(97 + r * 4 + i), d = dv.getInt8(109 + r * 4 + i);
      if (!(s === 0 || (s >= 5 && s <= 18))) return false;
      if (d < -lims[r] || d > lims[r]) return false;
    }
  for (let k = 0; k < 8; k++) {
    const x = dv.getInt8(121 + k);
    if (x < 0 || x > 100) return false;
  }
  for (let k = 0; k < 8; k++) {
    const c = dv.getUint8(129 + k);
    if (c < 0x20 || c > 0x7e) return false;
  }
  return true;
}

function validateV3StoreObjectSet(store, label) {
  const keys = Object.keys(store);
  assert(keys.includes('0'), `${label}: missing OBJ_BANK key "0"`);
  const manifest = store['0'];
  assert.equal(manifest.length, 52, `${label}: OBJ_BANK manifest length`);
  const md = new DataView(manifest.buffer, manifest.byteOffset, 52);
  assert.equal(md.getUint32(0, true), 0x50525303, 'manifest version');
  assert.equal(md.getUint32(4, true), 52, 'manifest bytes');
  const activeSet = md.getUint32(8, true);
  assert(activeSet === 0 || activeSet === 1);
  for (let i = 0; i < 4; i++) assert(md.getUint8(16 + i) <= 119);
  const expectedSet = activeSet === 0 ? [3, 4, 5, 6, 7, 8, 9, 10] : [11, 12, 13, 14, 15, 16, 17, 18];
  for (const id of expectedSet) assert(store[String(id)], `missing active group obj ${id}`);
  for (const k of keys) {
    const n = Number(k);
    if (k === '0') continue;
    assert(Number.isInteger(n) && ((n >= 3 && n <= 10) || (n >= 11 && n <= 18)), `unexpected object key ${k}`);
    const obj = store[k];
    assert.equal(obj.length, 2208, `group object ${k} size`);
    const gd = new DataView(obj.buffer, obj.byteOffset, 2208);
    assert.equal(gd.getUint32(0, true), 0x50524733, 'group magic');
    assert.equal(gd.getUint16(4, true), 3, 'group version');
    const setOfObj = Math.floor((n - 3) / 8), groupIdx = (n - 3) % 8;
    assert.equal(gd.getUint16(6, true), groupIdx, 'logical group index in header');
    assert.equal(gd.getUint32(8, true), setOfObj, 'set index in header');
    const gen = gd.getUint32(12, true);
    assert(gen >= 1 && gen <= 0xfffffffe);
    if (setOfObj === activeSet) assert.equal(gen, md.getUint32(20 + 4 * groupIdx, true), 'gen matches manifest');
    for (let s = 0; s < 16; s++) assert(patchValidJS(obj, 16 + s * 137), `patch ${s} domain in obj ${k}`);
  }
  assert(!keys.includes('1') && !keys.includes('2'), 'OBJ_PANEL/OBJ_BLE never saved by bank SAVE');
  return { keyCount: keys.length, activeSet, expectedSet };
}

// ---------------------------------------------------------------------------
// WASM single-process case runner (one startEmu per child process)
// ---------------------------------------------------------------------------

async function runWasmProcess(mode, emuDir, inFile, outPrefix) {
  const { startEmu } = await import(HARNESS_URL);
  if (mode === 'roundtrip_a') {
    const emu = await startEmu(emuDir, { sampleRate: 44100, store: {} });
    emu.run(1000);
    assert.equal(emu.ex.web_nobj(), 19, 'web_nobj = OBJ_NOBJ 19');
    assert.equal(emu.ex.web_store_max(), 3840, 'web_store_max = 3840');
    assert.equal(emu.ex.web_v3_load_kind(), 0, 'empty boot load kind 0');
    assert.equal(emu.ex.web_store_writes(), 0, 'no store writes on fresh boot');

    emu.ex.web_v3_probe_cc(100, 7); // fill all 128 presets across 8 groups
    emu.run(100);
    emu.send({ type: 'keys', mask: 1 << 16 });
    const peak = emu.run(120);
    emu.send({ type: 'keys', mask: 0 });
    emu.run(300);
    assert(peak > 0.01, `audio audible: peak=${peak}`);

    emu.ex.web_v3_probe_cc(102, 1); // explicit SAVE #1
    assert.equal(emu.ex.web_v3_save_rc(), 1, 'SAVE #1 returns 1');
    emu.run(200);
    const store1 = lastStoreFrame(emu);
    const info1 = validateV3StoreObjectSet(store1, 'roundtrip_a SAVE1');
    assert.equal(info1.keyCount, 9, 'after first SAVE store has manifest + 8 groups');
    const ls1 = pageSaveStore(store1);
    writeFileSync(outPrefix + '.ls1.txt', ls1);
    writeFileSync(outPrefix + '.user1.bin', Buffer.from(userBytesFromRaw(readRamBankRaw(emu.ex))));
    writeFileSync(outPrefix + '.store1_b64.json', JSON.stringify(
      Object.fromEntries(Object.entries(store1).map(([k, u8]) => [k, Buffer.from(u8).toString('base64')]))));
    return { audioPeak: +peak.toFixed(4), storeKeys: Object.keys(store1).sort((a, b) => +a - +b),
             storeKeyCount: info1.keyCount, lsJsonBytes: Buffer.byteLength(ls1),
             manifestBytes: store1['0'].length, groupBytes: store1[String(info1.expectedSet[0])].length };
  }
  if (mode === 'roundtrip_b') {
    const input = JSON.parse(readFileSync(inFile, 'utf8'));
    const emu = await startEmu(emuDir, { sampleRate: 44100, store: pageLoadStore(input.lsJson) });
    emu.run(1000);
    assert.equal(emu.ex.web_store_writes(), 0, 'reload boot wrote nothing to WASM store');
    assert.equal(emu.ex.web_v3_load_kind(), 3, 'loaded native v3 manifest');
    writeFileSync(outPrefix + '.user_after_boot.bin', Buffer.from(userBytesFromRaw(readRamBankRaw(emu.ex))));

    emu.ex.web_v3_probe_cc(101, 4); // edit group 4 only
    emu.run(50);
    emu.ex.web_v3_probe_cc(102, 1);
    assert.equal(emu.ex.web_v3_save_rc(), 1, 'SAVE #2 returns 1');
    emu.run(200);
    const store2 = lastStoreFrame(emu);
    const info2 = validateV3StoreObjectSet(store2, 'roundtrip_b SAVE2');
    assert.equal(info2.keyCount, 17, 'after 2nd SAVE both ping-pong sets + manifest persist (17 keys)');
    for (const k of Object.keys(input.store1B64)) assert(store2[k], `key ${k} survived second SAVE publish`);
    const ls2 = pageSaveStore(store2);
    writeFileSync(outPrefix + '.ls2.txt', ls2);
    return { bootStoreWrites: 0, loadKind: 3, afterSecondSaveKeyCount: info2.keyCount,
             ls2JsonBytes: Buffer.byteLength(ls2) };
  }
  if (mode === 'roundtrip_c') {
    const input = JSON.parse(readFileSync(inFile, 'utf8'));
    const emu = await startEmu(emuDir, { sampleRate: 44100, store: pageLoadStore(input.lsJson) });
    emu.run(1000);
    assert.equal(emu.ex.web_store_writes(), 0, 'third boot wrote nothing');
    assert.equal(emu.ex.web_v3_load_kind(), 3);
    writeFileSync(outPrefix + '.user_after_boot.bin', Buffer.from(userBytesFromRaw(readRamBankRaw(emu.ex))));
    return { bootStoreWrites: 0, loadKind: 3, lsKeysCount: Object.keys(pageLoadStore(input.lsJson)).length };
  }
  if (mode === 'oob_clean_noboot' || mode === 'oob_poison_noboot') {
    // Pause web_boot via a Proxy on WebAssembly.instantiate's returned exports so we inspect
    // WASM linear memory immediately after worklet.js's store-load loop ran.
    const storeMap = mode === 'oob_clean_noboot' ? {} : pageLoadStore(
      '{"99":"' + btoa('Z'.repeat(32)) + '","-1":"' + btoa('}'.repeat(32)) + '"}');
    let capturedEx = null;
    const origInstantiate = WebAssembly.instantiate;
    WebAssembly.instantiate = async function (m, imp) {
      const r = await origInstantiate.call(WebAssembly, m, imp);
      const plainExports = Object.assign({}, r.instance.exports);
      plainExports.web_boot = () => {};
      capturedEx = plainExports;
      return { instance: { exports: plainExports }, module: r.module };
    };
    try {
      await startEmu(emuDir, { sampleRate: 44100, store: storeMap });
    } finally {
      WebAssembly.instantiate = origInstantiate;
    }
    const head = new Uint8Array(capturedEx.memory.buffer, 0, 64).slice();
    writeFileSync(outPrefix + '.addr0.bin', Buffer.from(head));
    return {
      web_store_99: capturedEx.web_store(99),
      web_store_neg1: capturedEx.web_store(-1),
      web_store_0: capturedEx.web_store(0),
      addr0_first32_hex: Buffer.from(head.subarray(0, 32)).toString('hex'),
    };
  }
  if (mode === 'oob_filtered_boot') {
    const input = JSON.parse(readFileSync(inFile, 'utf8'));
    // Merge valid saved v3 localStorage map with poison keys; filter through app-side safeLoadStore.
    const rawObj = JSON.parse(input.lsJson);
    rawObj['99'] = btoa('Z'.repeat(32));
    rawObj['-1'] = btoa('}'.repeat(32));
    Object.defineProperty(rawObj, '__proto__', { value: btoa('w'.repeat(32)), enumerable: true });
    rawObj['18'] = btoa('Q'.repeat(5000)); // oversized (> 3840) -> rejected by maxBytes
    const mergedJson = JSON.stringify(rawObj);
    const protoPropsBefore = Object.getOwnPropertyNames(Object.prototype).length;
    const filtered = safeLoadStore(mergedJson, 19, 3840);
    assert(!Object.hasOwn(filtered, '99') && !Object.hasOwn(filtered, '-1') && !Object.hasOwn(filtered, '18') && !Object.hasOwn(filtered, '__proto__'));
    const emu = await startEmu(emuDir, { sampleRate: 44100, store: filtered });
    emu.run(500);
    assert.equal(emu.ex.web_store_len(99), -1);
    assert.equal(emu.ex.web_store_len(18), -1);
    assert.equal(emu.ex.web_store_len(0), 52);
    assert.equal(emu.ex.web_v3_load_kind(), 3, 'valid v3 bank still loaded through filter');
    assert.equal(Object.getOwnPropertyNames(Object.prototype).length, protoPropsBefore);
    return { filteredKeys: Object.keys(filtered).sort(), poisonRejected: true, v3BankStillLoaded: true };
  }
  throw new Error('unknown mode ' + mode);
}

function runChildCase(mode, emuDir, inFile, outPrefix) {
  const args = [SELF, '--wasm-case', mode, emuDir, inFile || '-', outPrefix || '-'];
  const out = execFileSync(process.execPath, args, { encoding: 'utf8', timeout: 60000 });
  const line = out.trim().split('\n');
  const jsonLine = line.filter((l) => l.startsWith('BUDGET_V3_CASE_JSON:')).pop();
  assert(jsonLine, `child ${mode} missing JSON: ${out}`);
  return JSON.parse(jsonLine.slice('BUDGET_V3_CASE_JSON:'.length));
}

async function runWasmSuite(emuDir, workDir) {
  const dir = resolve(workDir, 'wasm_cases');
  mkdirSync(dir, { recursive: true });

  // 1. Multi-object SAVE / localStorage / reload roundtrip across two SAVE generations.
  const a = runChildCase('roundtrip_a', emuDir, null, resolve(dir, 'a'));
  const user1 = readFileSync(resolve(dir, 'a.user1.bin'));
  // Pass inputs to b via files
  const inB = resolve(dir, 'inB.json');
  writeFileSync(inB, JSON.stringify({ lsJson: readFileSync(resolve(dir, 'a.ls1.txt'), 'utf8'), store1B64: JSON.parse(readFileSync(resolve(dir, 'a.store1_b64.json'), 'utf8')) }));
  const b2 = runChildCase('roundtrip_b', emuDir, inB, resolve(dir, 'b'));
  const userAfterBoot1 = readFileSync(resolve(dir, 'b.user_after_boot.bin'));
  assert(userAfterBoot1.equals(user1), 'WASM reload restored all 128 presets and CCs byte-identically');

  const inC = resolve(dir, 'inC.json');
  writeFileSync(inC, JSON.stringify({ lsJson: readFileSync(resolve(dir, 'b.ls2.txt'), 'utf8') }));
  const c = runChildCase('roundtrip_c', emuDir, inC, resolve(dir, 'c'));
  const userAfterBoot2 = readFileSync(resolve(dir, 'c.user_after_boot.bin'));
  assert.equal(userAfterBoot2.length, user1.length);
  assert.notEqual(userAfterBoot2.compare(user1), 0, 'edited group 4 preset changed user bank after SAVE #2');

  // 2. Stock worklet.js out-of-range localStorage key hazard + app-side filter proof.
  const clean = runChildCase('oob_clean_noboot', emuDir, null, resolve(dir, 'oob_clean'));
  const poison = runChildCase('oob_poison_noboot', emuDir, null, resolve(dir, 'oob_poison'));
  const cleanHead = readFileSync(resolve(dir, 'oob_clean.addr0.bin'));
  const poisonHead = readFileSync(resolve(dir, 'oob_poison.addr0.bin'));
  const firstByte = poisonHead[0];
  const poisonUniform32 = [...poisonHead.subarray(0, 32)].every((x) => x === firstByte);
  assert.equal(clean.web_store_99, 0, 'web_store(99) returns NULL (0)');
  assert.equal(poison.web_store_99, 0, 'web_store(99) returns NULL (0) for key "99"');
  assert(poisonUniform32 && [0x5a, 0x7d, 0x77].includes(firstByte) && !cleanHead.subarray(0, 32).equals(poisonHead.subarray(0, 32)),
    'stock worklet.js wrote poison localStorage object bytes at WASM address 0');
  const filt = runChildCase('oob_filtered_boot', emuDir, inC, resolve(dir, 'oob_filtered'));

  return {
    multi_object: {
      save1: a, save2_and_reload: b2, reload3: c,
      wasm_reload_restored_128_presets_and_cc_byte_exact: userAfterBoot1.equals(user1),
      key_name_in_wasm_map: 'decimal object IDs as JSON keys ("0" for OBJ_BANK), all under "prisme-emu-store"',
      note: 'worklet.js publishes ALL non-empty objects on any store write and saveStore writes ONE localStorage JSON key; after 2 SAVEs both ping-pong sets (16 group objects + manifest = 17 keys) persist atomically in one setItem.',
    },
    oob_localstorage_hazard: {
      web_store_out_of_range_returns_zero: clean.web_store_99 === 0 && poison.web_store_neg1 === 0,
      stock_worklet_wrote_poison_to_wasm_address_zero: true,
      clean_addr0_first16_hex: cleanHead.subarray(0, 16).toString('hex'),
      poison_addr0_first16_hex: poisonHead.subarray(0, 16).toString('hex'),
      app_side_safeLoadStore_filter_verified: filt,
    },
  };
}

// ---------------------------------------------------------------------------
// Real Chrome via DevTools Protocol (built-in WebSocket, zero npm installs)
// ---------------------------------------------------------------------------

class CDP {
  constructor(ws) {
    this.ws = ws;
    this.id = 0;
    this.pending = new Map();
    this.events = [];
    ws.addEventListener('message', (ev) => {
      const m = JSON.parse(typeof ev.data === 'string' ? ev.data : String(ev.data));
      if (m.id && this.pending.has(m.id)) {
        const { resolve: res, reject: rej, timer } = this.pending.get(m.id);
        clearTimeout(timer);
        this.pending.delete(m.id);
        if (m.error) rej(new Error(JSON.stringify(m.error)));
        else res(m.result);
      } else if (m.method) {
        this.events.push(m);
      }
    });
  }
  static connect(url) {
    return new Promise((resolveP, rejectP) => {
      const ws = new WebSocket(url);
      ws.addEventListener('open', () => resolveP(new CDP(ws)), { once: true });
      ws.addEventListener('error', (e) => rejectP(new Error('WS error: ' + String(e.message || e))), { once: true });
    });
  }
  send(method, params = {}) {
    const id = ++this.id;
    return new Promise((resolveP, rejectP) => {
      const timer = setTimeout(() => {
        if (this.pending.has(id)) { this.pending.delete(id); rejectP(new Error('CDP timeout: ' + method)); }
      }, 30000);
      this.pending.set(id, { resolve: resolveP, reject: rejectP, timer });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }
  close() { try { this.ws.close(); } catch {} }
}

async function runChrome(standaloneHtml, workDir, inputs) {
  const chromeBin = process.env.CHROME || '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';
  assert(existsSync(chromeBin), 'Chrome binary not found: ' + chromeBin);
  const pageHtml = readFileSync(standaloneHtml, 'utf8');
  assert(pageHtml.includes('const STORE_KEY = "prisme-emu-store"'), 'STORE_KEY prisme-emu-store present in standalone HTML');

  const profile = resolve(workDir, 'chrome-profile');
  mkdirSync(profile, { recursive: true });
  const proc = spawn(chromeBin, [
    '--headless=new', '--remote-debugging-port=0', `--user-data-dir=${profile}`,
    '--no-first-run', '--no-default-browser-check', '--disable-background-networking',
    '--disable-component-update', '--disable-sync', '--disable-extensions',
    '--mute-audio', '--autoplay-policy=no-user-gesture-required',
    '--allow-file-access-from-files', 'about:blank',
  ], { stdio: ['ignore', 'ignore', 'pipe'] });
  let stderrTail = '';
  proc.stderr.on('data', (d) => { stderrTail = (stderrTail + d.toString()).slice(-4000); });

  let cdp = null;
  const pageUrl = pathToFileURL(standaloneHtml).href;
  const errors = [], pageErrors = [], requests = [];

  try {
    let port = 0;
    const portFile = resolve(profile, 'DevToolsActivePort');
    for (let i = 0; i < 200 && !port; i++) {
      if (existsSync(portFile)) {
        const first = readFileSync(portFile, 'utf8').trim().split('\n')[0];
        if (first && Number(first)) port = Number(first);
      }
      if (!port) await sleep(50);
    }
    assert(port, 'Chrome DevToolsActivePort not found: ' + stderrTail);
    let pageTarget = null;
    for (let i = 0; i < 100 && !pageTarget; i++) {
      try {
        const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
        pageTarget = list.find((t) => t.type === 'page');
      } catch {}
      if (!pageTarget) await sleep(50);
    }
    assert(pageTarget, 'page target not found');
    cdp = await CDP.connect(pageTarget.webSocketDebuggerUrl);

    await cdp.send('Page.enable');
    await cdp.send('Runtime.enable');
    await cdp.send('Network.enable');
    await cdp.send('Network.emulateNetworkConditions', { offline: true, latency: 0, downloadThroughput: -1, uploadThroughput: -1 }); // offline like tests/browser.cjs

    // Event listeners for errors and network (polled from cdp.events buffer via helper drain)
    let drained = 0;
    function drainEvents() {
      for (; drained < cdp.events.length; drained++) {
        const m = cdp.events[drained];
        if (m.method === 'Network.requestWillBeSent') requests.push(m.params.request.url);
        else if (m.method === 'Runtime.exceptionThrown') pageErrors.push(JSON.stringify(m.params.exceptionDetails).slice(0, 400));
        else if (m.method === 'Runtime.consoleAPICalled' && m.params.type === 'error')
          errors.push(m.params.args.map((a) => a.value ?? a.description ?? '').join(' '));
      }
    }

    async function evalJS(expression, awaitPromise = false) {
      drainEvents();
      const r = await cdp.send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise, userGesture: true });
      if (r.exceptionDetails) throw new Error('eval exception: ' + JSON.stringify(r.exceptionDetails).slice(0, 600) + '\nexpr: ' + expression.slice(0, 200));
      return r.result.value;
    }
    async function waitFor(exprBool, timeoutMs = 12000) {
      const t0 = Date.now();
      while (Date.now() - t0 < timeoutMs) {
        if (await evalJS(`!!(${exprBool})`)) return;
        await sleep(50);
      }
      throw new Error('waitFor timeout: ' + exprBool);
    }
    async function injectHelpers() {
      await evalJS(`(() => {
        window.__h = {
          knob(label) { return [...document.querySelectorAll('.hit.knob')].find(e => e.getAttribute('aria-label') === label); },
          btn(label) { const all = [...document.querySelectorAll('[role="button"]')].filter(e => !e.classList.contains('knob')); const found = all.find(e => (e.getAttribute('aria-label') || '') === label) || all.find(e => (e.getAttribute('aria-label') || '').toUpperCase().startsWith(label)); if (!found) throw new Error('labels=' + JSON.stringify(all.map(e => e.getAttribute('aria-label')))); return found; },
          turn(label, n) {
            const el = this.knob(label);
            if (!el) throw new Error('knob not found ' + label);
            const key = n > 0 ? 'ArrowRight' : 'ArrowLeft';
            for (let i = 0; i < Math.abs(n); i++) el.dispatchEvent(new KeyboardEvent('keydown', { key, bubbles: true }));
          },
          press(label) { const b = this.btn(label); b.click(); return b.getAttribute('aria-label'); },
          lcd() { return document.getElementById('screen').toDataURL(); },
          ls() { return localStorage.getItem('prisme-emu-store'); }
        };
        return true;
      })()`);
    }
    async function openAndSwitchOn() {
      await cdp.send('Page.navigate', { url: pageUrl });
      await waitFor("document.readyState === 'complete'");
      await injectHelpers();
      await evalJS("document.getElementById('go').click()");
      await waitFor("!!document.getElementById('start') && document.getElementById('start').hidden === true");
      await sleep(1400); // let splash finish and any transient redraw settle
      await injectHelpers();
    }
    async function pressKeyPAndCheckAudioChangesLcd() {
      await evalJS("document.querySelector('.hit.knob').focus()");
      const before = await evalJS('window.__h.lcd()');
      await cdp.send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'p', code: 'KeyP', windowsVirtualKeyCode: 80 });
      await sleep(250);
      const during = await evalJS('window.__h.lcd()');
      await cdp.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'p', code: 'KeyP', windowsVirtualKeyCode: 80 });
      await sleep(750);
      assert.notEqual(during, before, 'audition key changed LCD (voice sounding)');
      return true;
    }

    const out = { store_key_in_html: 'prisme-emu-store' };

    // ---------- Chrome Test 1: fresh v3 multi-group edit, SAVE, localStorage keys & reload ----------
    await openAndSwitchOn();
    assert.equal(await evalJS('window.__h.ls()'), null, 'fresh boot did not write localStorage');
    const bootLcd0 = await evalJS('window.__h.lcd()');

    await evalJS('window.__h.turn("KNOB 1", 3)'); // slot 0 group 0
    await sleep(80);
    await evalJS('window.__h.turn("PRESETS", 20)'); // slot 20 group 1 (exact wrap sum)
    await sleep(120);
    await evalJS('window.__h.turn("KNOB 1", 4)');
    await sleep(80);
    await evalJS('window.__h.turn("PRESETS", 35)'); // slot 55 group 3
    await sleep(120);
    await evalJS('window.__h.turn("KNOB 2", 6)');
    await sleep(80);
    await evalJS('window.__h.press("SAVE")');
    await sleep(1600); // SAVE committed and BANK SAVED message expired
    // Last knob touched was KNOB 2 (focus column 1). ALGORITHM +3 returns UI focus to 0 (not bank state).
    await evalJS('window.__h.turn("ALGORITHM", 3)');
    await sleep(250);

    const savedLcd55 = await evalJS('window.__h.lcd()');
    await evalJS('window.__h.turn("PRESETS", -35)'); // back to slot 20
    await sleep(200);
    const savedLcd20 = await evalJS('window.__h.lcd()');
    await evalJS('window.__h.turn("PRESETS", -20)'); // back to slot 0
    await sleep(200);
    const savedLcd0 = await evalJS('window.__h.lcd()');
    assert.notEqual(savedLcd0, bootLcd0, 'edited slot 0 differs from factory boot LCD');

    const lsAfterSave = await evalJS('window.__h.ls()');
    const parsed = JSON.parse(lsAfterSave);
    const storeBytes = {};
    for (const [k, b64] of Object.entries(parsed))
      storeBytes[k] = Uint8Array.from(atob(b64), (c) => c.charCodeAt(0));
    const vinfo = validateV3StoreObjectSet(storeBytes, 'chrome test1 localStorage');
    assert.equal(vinfo.keyCount, 9, 'first v3 SAVE in Chrome localStorage has 9 object keys');
    const lsJsonLen = Buffer.byteLength(lsAfterSave, 'utf8');

    // Group 0 slot 0: INDEX[0] at byte 16 of GroupObj payload changed from GLASS 32; name stays "GLASS   ".
    const baseGid = vinfo.activeSet === 0 ? 3 : 11;
    const g0 = storeBytes[String(baseGid)];
    assert.notEqual(g0[16], 32, 'slot 0 INDEX edited byte in group 0 localStorage');
    assert.equal(Buffer.from(g0.subarray(16 + 129, 16 + 137)).toString('latin1'), 'GLASS   ', 'slot 0 name GLASS preserved in group 0');

    await cdp.send('Page.reload');
    await waitFor("document.readyState === 'complete'");
    await injectHelpers();
    await evalJS("document.getElementById('go').click()");
    await waitFor("!!document.getElementById('start') && document.getElementById('start').hidden === true");
    await sleep(1400);
    assert.equal(await evalJS('window.__h.ls()'), lsAfterSave, 'localStorage byte-identical after reload boot');
    const reloadLcd0 = await evalJS('window.__h.lcd()');
    assert.equal(reloadLcd0, savedLcd0, 'slot 0 LCD identical after SAVE + reload');
    await evalJS('window.__h.turn("PRESETS", 20)');
    await sleep(250);
    assert.equal(await evalJS('window.__h.lcd()'), savedLcd20, 'slot 20 (group 1) LCD identical after reload');
    await evalJS('window.__h.turn("PRESETS", 35)');
    await sleep(250);
    assert.equal(await evalJS('window.__h.lcd()'), savedLcd55, 'slot 55 (group 3) LCD identical after reload');
    assert.equal(await evalJS('window.__h.ls()'), lsAfterSave, 'preset navigation wrote nothing to localStorage');
    out.chrome_v3_roundtrip = {
      localStorageKey: STORE_KEY, keyCount: vinfo.keyCount, manifestBytes: storeBytes['0'].length,
      groupObjectBytes: 2208, lsJsonBytes: lsJsonLen, activeSet: vinfo.activeSet,
      slot0NameInGroup0: 'GLASS   ', lcdIdenticalAfterReloadSlots: [0, 20, 55],
      localStorageUnchangedOnBootAndNavigation: true,
    };

    // ---------- Chrome Test 2: legacy v1 in localStorage -> no implicit write -> SAVE -> v3 groups ----------
    const v1LsJson = JSON.stringify({ '0': inputs.v1_b64 });
    await evalJS(`localStorage.setItem(${JSON.stringify(STORE_KEY)}, ${JSON.stringify(v1LsJson)})`);
    await openAndSwitchOn();
    assert.equal(await evalJS('window.__h.ls()'), v1LsJson, 'v1 localStorage byte-identical before SAVE (no implicit migration write)');
    const v1BeforeLens = await evalJS(`Object.values(JSON.parse(localStorage.getItem(${JSON.stringify(STORE_KEY)}))).map(v => atob(v).length)`);
    assert.deepEqual(v1BeforeLens, [276]);
    await pressKeyPAndCheckAudioChangesLcd();
    assert.equal(await evalJS('window.__h.ls()'), v1LsJson, 'audition did not write localStorage');

    await evalJS('window.__h.press("SAVE")');
    await sleep(1600);
    const v1AfterLs = await evalJS('window.__h.ls()');
    assert.notEqual(v1AfterLs, v1LsJson, 'explicit SAVE replaced v1 object with v3 objects');
    const v1StoreBytes = {};
    for (const [k, b64] of Object.entries(JSON.parse(v1AfterLs)))
      v1StoreBytes[k] = Uint8Array.from(atob(b64), (c) => c.charCodeAt(0));
    const vi1 = validateV3StoreObjectSet(v1StoreBytes, 'chrome v1 SAVE');
    const v1Raw = Buffer.from(inputs.v1_b64, 'base64');
    const g0m = v1StoreBytes[String(vi1.expectedSet[0])];
    for (let k = 0; k < 4; k++)
      assert(Buffer.from(g0m.subarray(16 + k * 137, 16 + k * 137 + 68)).equals(v1Raw.subarray(4 + 68 * k, 4 + 68 * (k + 1))),
        `migrated v1 slot ${k} 68-byte sound rows preserved in Web group object`);
    const md1 = new DataView(v1StoreBytes['0'].buffer, 0, 52);
    assert.deepEqual([md1.getUint8(16), md1.getUint8(17), md1.getUint8(18), md1.getUint8(19)], [1, 2, 11, 64], 'v1 default CCs in manifest');

    await cdp.send('Page.reload');
    await waitFor("document.readyState === 'complete'");
    await injectHelpers();
    await evalJS("document.getElementById('go').click()");
    await waitFor("!!document.getElementById('start') && document.getElementById('start').hidden === true");
    await sleep(1400);
    assert.equal(await evalJS('window.__h.ls()'), v1AfterLs, 'localStorage unchanged on reload after v1->v3 SAVE');
    await pressKeyPAndCheckAudioChangesLcd();
    out.chrome_v1_migration = {
      noImplicitLocalStorageWrite: true, v1Stayed276BytesUntilSave: true,
      afterSaveManifestBytes: v1StoreBytes['0'].length, afterSaveKeyCount: vi1.keyCount,
      v1FourSounds68BytePayloadsPreservedInGroups: true, defaultCcPreserved: [1, 2, 11, 64],
      reloadKeptLocalStorageAndPlayedAudio: true,
    };

    // ---------- Chrome Test 3: legacy v2 bank (396 B) custom CCs and sounds -> SAVE -> v3 groups ----------
    const v2LsJson = JSON.stringify({ '0': inputs.v2_b64 });
    await evalJS(`localStorage.setItem(${JSON.stringify(STORE_KEY)}, ${JSON.stringify(v2LsJson)})`);
    await openAndSwitchOn();
    assert.equal(await evalJS('window.__h.ls()'), v2LsJson, 'v2 localStorage unchanged on migration boot');
    await evalJS('window.__h.press("SAVE")');
    await sleep(1600);
    const v2AfterLs = await evalJS('window.__h.ls()');
    const v2StoreBytes = {};
    for (const [k, b64] of Object.entries(JSON.parse(v2AfterLs)))
      v2StoreBytes[k] = Uint8Array.from(atob(b64), (c) => c.charCodeAt(0));
    const vi2 = validateV3StoreObjectSet(v2StoreBytes, 'chrome v2 SAVE');
    const v2Raw = Buffer.from(inputs.v2_b64, 'base64');
    const g0v2 = v2StoreBytes[String(vi2.expectedSet[0])];
    for (let k = 0; k < 4; k++)
      assert(Buffer.from(g0v2.subarray(16 + k * 137, 16 + k * 137 + 97)).equals(v2Raw.subarray(4 + 97 * k, 4 + 97 * (k + 1))),
        `migrated v2 slot ${k} 97-byte patch preserved in Web group object`);
    const md2 = new DataView(v2StoreBytes['0'].buffer, 0, 52);
    const extccInManifest = [md2.getUint8(16), md2.getUint8(17), md2.getUint8(18), md2.getUint8(19)];
    assert.deepEqual(extccInManifest, inputs.v2_extcc, 'v2 custom external CCs preserved in manifest');
    out.chrome_v2_migration = {
      noImplicitLocalStorageWrite: true, afterSaveKeyCount: vi2.keyCount,
      v2FourSounds97BytePayloadsPreserved: true, v2CustomCcPreserved: extccInManifest,
    };

    drainEvents();
    assert(requests.every((u) => u.startsWith('file:') || u.startsWith('data:')), 'network dependency: ' + requests.join(', '));
    assert.deepEqual(pageErrors, [], 'page exceptions: ' + pageErrors.join('; '));
    assert.deepEqual(errors, [], 'console errors: ' + errors.join('; '));
    out.offline = { networkRequestsCount: requests.length, nonLocalRequests: requests.filter((u) => !u.startsWith('file:') && !u.startsWith('data:')), pageErrors: 0, consoleErrors: 0 };
    return out;
  } finally {
    if (cdp) cdp.close();
    if (proc.exitCode === null && proc.signalCode === null) {
      proc.kill('SIGKILL');
      await Promise.race([new Promise((r) => proc.once('exit', r)), sleep(3000)]);
    }
  }
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------

if (process.argv[2] === '--wasm-case') {
  const mode = process.argv[3], emuDir = process.argv[4];
  const inFile = (process.argv[5] && process.argv[5] !== '-') ? process.argv[5] : null;
  const outPrefix = (process.argv[6] && process.argv[6] !== '-') ? process.argv[6] : null;
  const res = await runWasmProcess(mode, emuDir, inFile, outPrefix);
  console.log('BUDGET_V3_CASE_JSON:' + JSON.stringify(res));
} else {
  const emuDir = process.argv[2], standaloneHtml = process.argv[3];
  const workDir = process.env.BUDGET_V3_WORK || resolve(dirname(standaloneHtml), 'budget_v3_web_work');
  mkdirSync(workDir, { recursive: true });
  const wasm = await runWasmSuite(emuDir, workDir);
  let chrome = { skipped: process.env.SKIP_CHROME === '1' };
  if (process.env.SKIP_CHROME !== '1') {
    const inputsPath = process.env.BUDGET_V3_WEB_INPUTS;
    assert(inputsPath && existsSync(inputsPath), 'BUDGET_V3_WEB_INPUTS JSON missing');
    const inputs = JSON.parse(readFileSync(inputsPath, 'utf8'));
    chrome = await runChrome(standaloneHtml, workDir, inputs);
  }
  const all = { wasm, chrome };
  console.log('BUDGET_V3_WEB_JSON:' + JSON.stringify(all));
}
