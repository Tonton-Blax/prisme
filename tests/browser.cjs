const { chromium } = require('playwright');
const assert = require('node:assert/strict');
const { pathToFileURL } = require('node:url');
const path = require('node:path');

const PAGE_FILE = process.env.PRISME_HTML
  ? path.resolve(process.env.PRISME_HTML)
  : process.cwd() + '/PRISME.html';
const PAGE_URL = pathToFileURL(PAGE_FILE).href;
const SHOT_DIR = process.env.PRISME_SHOT_DIR || 'prisme/build';
const STORE_KEY = process.env.PRISME_STORE_KEY || 'prisme-emu-store';
const PRODUCTION_STORE_KEY = 'prisme-emu-store';
const PROTOTYPE1_STORE_KEY = 'prisme-03-prototype-1-store';
const PROTOTYPE2_STORE_KEY = 'synthe-spree-prototype-2-store';
const LEGACY_STORE_KEYS = [PRODUCTION_STORE_KEY, PROTOTYPE1_STORE_KEY, PROTOTYPE2_STORE_KEY];
const HISTORICAL_P2_FILE = path.resolve(__dirname, '..', 'Synthe-Spree-Prototype-2.html');
// INIT assertions are mandatory by default (P3, Web isolated, any future page);
// only the historical Prototype 2 page/key is explicitly exempt.
const REQUIRE_INIT = STORE_KEY !== PROTOTYPE2_STORE_KEY && PAGE_FILE !== HISTORICAL_P2_FILE;
const VERSION_LABEL = process.env.PRISME_VERSION_LABEL || '03 prototype';

function legacyCollisionInit() {
  const entries = LEGACY_STORE_KEYS.filter(k => k !== STORE_KEY)
    .map(k => `localStorage.setItem(${JSON.stringify(k)}, ${JSON.stringify('SENTINEL:' + k)});`)
    .join('\n');
  return entries ? `(() => {
    if (!sessionStorage.getItem('prisme-prototype-sentinel')) {
      ${entries}
      sessionStorage.setItem('prisme-prototype-sentinel', '1');
    }
  })()` : null;
}

function watch(page, errors, requests, failed) {
  page.on('console', m => { if (m.type() === 'error') console.log('page console error:', m.text()); });
  page.on('requestfailed', r => failed.push(r.url()));
  page.on('request', r => requests.push(r.url()));
  page.on('pageerror', e => { console.error(e); errors.push(e); });
}

// Capture the exact `store` map handed to worklet.js in the `load` message (main-thread MessagePort),
// proving the page's loadStore filter ran before any WASM write could happen.
const LOAD_WATCH_INIT = `(() => {
  if (window.__loadWatchInstalled) return;
  window.__loadWatchInstalled = true;
  window.__lastLoadStore = null;
  const origPost = MessagePort.prototype.postMessage;
  MessagePort.prototype.postMessage = function(msg, ...rest) {
    try {
      if (msg && msg.type === 'load' && msg.store) {
        const lens = {};
        for (const k of Object.keys(msg.store)) lens[k] = msg.store[k] ? msg.store[k].byteLength : -1;
        window.__lastLoadStore = { keys: Object.keys(msg.store).sort(), lens };
      }
    } catch (e) {}
    return origPost.call(this, msg, ...rest);
  };
})();`;

async function open(browser, init) {
  const context = await browser.newContext({ viewport: { width: 1180, height: 940 } });
  await context.addInitScript(LOAD_WATCH_INIT);
  if (init) await context.addInitScript(init);
  const page = await context.newPage();
  const errors = [], requests = [], failed = [];
  watch(page, errors, requests, failed);
  await context.setOffline(true).catch(() => {});
  await page.goto(PAGE_URL);
  await page.click('#go');
  await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
  await page.waitForTimeout(700);
  return { context, page, errors, requests, failed };
}

const lcd = page => page.locator('#screen').evaluate(c => c.toDataURL());
const bank = (page, opts) => page.evaluate(o => window.prismeBankProbe(o || {}), opts || {});

async function pressHold(page, locator, ms = 110) {
  const box = await locator.boundingBox();
  assert(box, 'button has bounding box');
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.waitForTimeout(ms);
  await page.mouse.up();
  await page.waitForTimeout(90);
}

function v1BankBase64(index0) {
  const b = Buffer.alloc(276);
  b.writeUInt32LE(0x50525301, 0);
  b[4] = index0; // slot 0, INDEX, OSC1 (v1 row 0 col 0)
  return b.toString('base64');
}

function assertV4ManifestPayload(buf, expectedCc) {
  assert.equal(buf.length, 52, 'manifest payload is 52 B');
  assert.equal(buf.readUInt32LE(0), 0x50525304, 'manifest version 0x50525304 (PRS4)');
  assert.equal(buf.readUInt32LE(4), 52, 'manifest bytes field 52');
  const aset = buf.readUInt32LE(8);
  assert(aset === 0 || aset === 1, 'active_set 0 or 1');
  const gen = buf.readUInt32LE(12);
  assert(gen >= 1 && gen <= 0xFFFFFFFE, 'manifest gen watermark valid');
  if (expectedCc) assert.deepEqual([...buf.subarray(16, 20)], expectedCc, 'manifest extcc bytes');
  for (let g = 0; g < 8; g++) {
    const gg = buf.readUInt32LE(20 + 4 * g);
    assert(gg >= 1 && gg < gen, 'group_gen below watermark');
  }
  return aset;
}

(async () => {
  const browser = await chromium.launch({ channel: 'chrome', headless: true, args: ['--mute-audio'] });
  try {
    // ---- 1. Offline file:// start, play, edit, SAVE and reload ----
    {
      const collisionInit = legacyCollisionInit();
      const { context, page, errors, requests, failed } = await open(browser, collisionInit);
      assert.equal(await page.evaluate(() => document.documentElement.lang), 'en');
      const guide = await page.locator('.help').innerText();
      const helpWords = ['GLASS, FLINT, MIST and SINE', 'HOME · Perform',
                          'EDIT', 'OSC / PD', 'Filter / Chorus / Plate', 'Cutoff Sources',
                          'Index Control', 'Chorus A (Double)', 'Plate C (22.05 kHz)',
                          'runs after Chorus', 'filters only the wet signal', 'exact Mix 0 bypass',
                          'GLO · MIDI', 'Enable MIDI input', 'chooses E1–E4 with wrap-around and recall',
                          'K1–K4 edit Attack, Decay, Sustain and Release',
                          'moves the phase focus without changing the sound', 'ADSR/Response',
                          'K1 Velocity', 'K2 Key Follow', 'K1 Amp Velocity',
                          'Rate Source', 'Rate Depth', '±4 octaves', 'retained on OFF'];
      if (REQUIRE_INIT)
        helpWords.push('INITIALIZE', '1.5 seconds', 'amber for value', 'turquoise for source',
                       'light violet for depth');
      for (const word of helpWords)
        assert(guide.includes(word), 'help missing: ' + word);
      const headerText = await page.locator('header').innerText();
      assert(headerText.includes(VERSION_LABEL), 'help version is not ' + VERSION_LABEL);
      assert(headerText.includes('Synthé Spree'), 'header missing Synthé Spree');
      assert((await page.title()).includes('Synthé Spree'), 'title missing Synthé Spree');
      assert((await page.locator('text=Credits and licences').count()) === 1);
      const boot = await lcd(page);
      await page.keyboard.down('p');
      await page.waitForTimeout(200);
      assert.notEqual(await lcd(page), boot);
      await page.keyboard.up('p');
      await page.waitForTimeout(650);
      await page.screenshot({ path: SHOT_DIR + '/browser.png' });
      const prior = await lcd(page);
      await page.locator('.hit.knob').nth(4).hover();
      await page.mouse.wheel(0, -110);
      await page.waitForTimeout(300);
      assert.notEqual(await lcd(page), prior);
      const save = page.getByRole('button', { name: /^SAVE/i });
      await pressHold(page, save);
      await page.waitForTimeout(1600);
      const storedRaw = await page.evaluate(k => localStorage.getItem(k), STORE_KEY);
      assert(storedRaw, 'localStorage STORE_KEY written after SAVE');
      const storedObj = JSON.parse(storedRaw);
      assert.equal(Buffer.from(storedObj['0'], 'base64').length, 52, 'manifest stored under key "0"');
      for (const k of Object.keys(storedObj)) assert(/^(0|[1-9][0-9]*)$/.test(k) && Number(k) < 19, 'canonical key ' + k);
      await page.reload();
      await page.click('#go');
      await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page.waitForTimeout(700);
      assert(await page.evaluate(k => !!localStorage.getItem(k), STORE_KEY));
      for (const key of LEGACY_STORE_KEYS) {
        if (key === STORE_KEY) continue;
        assert.equal(await page.evaluate(k => localStorage.getItem(k), key), `SENTINEL:${key}`,
          `legacy store key ${key} was written by prerelease`);
      }
      assert.notEqual(await lcd(page), boot);
      assert.deepEqual(errors, []);
      assert.deepEqual(failed, []);
      assert(requests.every(u => u.startsWith('file:') || u.startsWith('data:')), 'network dependency: ' + requests.join(', '));
      console.log('Chrome file:// offline SAVE/reload OK', await page.locator('#status').textContent());
      await context.close();
    }
    // ---- 2. Optional Web MIDI: explicit request, CC/bend, held-note release on switch/off/unplug ----
    {
      const init = `(() => {
        const calls = [];
        window.__midiCalls = calls;
        const mk = (id) => ({ id, name: 'Test Keys', state: 'connected', onmidimessage: null });
        const inputs = new Map([['in1', mk('in1')], ['in2', mk('in2')]]);
        const access = { inputs, outputs: new Map(), sysexEnabled: false, onstatechange: null };
        window.__fakeMidi = { inputs, access, mk };
        Object.defineProperty(navigator, 'requestMIDIAccess', {
          configurable: true,
          value: (opts) => { calls.push(opts); return Promise.resolve(access); },
        });
      })();`;
      const { context, page, errors, requests, failed } = await open(browser, init);
      assert.equal(await page.evaluate(() => window.__midiCalls.length), 0, 'permission requested automatically');
      await page.click('#midi');
      await page.waitForFunction(() => document.querySelector('#midi').textContent === 'MIDI input on');
      const calls = await page.evaluate(() => window.__midiCalls);
      assert.equal(calls.length, 1);
      assert.deepEqual(calls[0], { sysex: false });
      // Same-name inputs keep distinct port.id values and distinct labels.
      const opts = await page.$$eval('#midi-in option', os => os.map(o => ({ value: o.value, text: o.textContent })));
      assert.deepEqual(opts.map(o => o.value), ['in1', 'in2']);
      assert.notEqual(opts[0].text, opts[1].text);
      assert.equal(await page.locator('#midi-in').inputValue(), 'in1');
      const send = (id, bytes) => page.evaluate(([id, b]) => {
        const inp = window.__fakeMidi.inputs.get(id);
        if (!inp || !inp.onmidimessage) throw new Error('no handler for ' + id);
        inp.onmidimessage({ data: Uint8Array.from(b) });
      }, [id, bytes]);
      const handler = id => page.evaluate(id => !!window.__fakeMidi.inputs.get(id).onmidimessage, id);
      const probe = () => page.evaluate(() => window.prismeMidiProbe());
      const baseline = await lcd(page);
      const quiet = async () => {
        await page.waitForTimeout(900);
        assert.equal(await lcd(page), baseline, 'MIDI note did not return to silence');
      };
      let p;
      // CC1 -> X1, CC2 -> X2 and back to zero.
      await send('in1', [0xB0, 1, 127]);
      await page.waitForTimeout(220);
      p = await probe();
      assert(p && p.x[0] >= 950, 'CC1 did not reach X1: ' + JSON.stringify(p));
      assert(p.x[1] < 60 && p.x[2] < 60 && p.x[3] < 60, 'CC1 touched another source: ' + JSON.stringify(p));
      await send('in1', [0xB0, 2, 127]);
      await page.waitForTimeout(220);
      p = await probe();
      assert(p.x[1] >= 950, 'CC2 did not reach X2: ' + JSON.stringify(p));
      await send('in1', [0xB0, 1, 0]);
      await send('in1', [0xB0, 2, 0]);
      await page.waitForTimeout(220);
      p = await probe();
      assert(p.x[0] <= 50 && p.x[1] <= 50, 'CC did not return: ' + JSON.stringify(p));
      // 14-bit bend max, centre, min.
      await send('in1', [0xE0, 0x7F, 0x7F]);
      await page.waitForTimeout(220);
      p = await probe();
      assert(p.bend >= 950, 'bend max: ' + JSON.stringify(p));
      await send('in1', [0xE0, 0x00, 0x40]);
      await page.waitForTimeout(220);
      p = await probe();
      assert(Math.abs(p.bend) <= 50, 'bend centre: ' + JSON.stringify(p));
      await send('in1', [0xE0, 0x00, 0x00]);
      await page.waitForTimeout(220);
      p = await probe();
      assert(p.bend <= -950, 'bend min: ' + JSON.stringify(p));
      await send('in1', [0xE0, 0x00, 0x40]);
      await page.waitForTimeout(220);
      // Switching input during a held note releases the old note and bend, detaches old handler.
      await send('in1', [0x90, 69, 100]);
      await page.waitForTimeout(150);
      assert.notEqual(await lcd(page), baseline);
      await send('in1', [0xE0, 0x7F, 0x7F]);
      await page.waitForTimeout(220);
      await page.selectOption('#midi-in', 'in2');
      await page.waitForTimeout(220);
      assert.equal(await handler('in1'), false, 'old input handler still bound after switch');
      assert.equal(await handler('in2'), true, 'new input not bound after switch');
      p = await probe();
      assert(Math.abs(p.bend) <= 50, 'bend not recentred on input switch: ' + JSON.stringify(p));
      await quiet();
      // A simple statechange without changing the bound port must keep the note.
      await send('in2', [0x90, 72, 100]);
      await page.waitForTimeout(150);
      assert.notEqual(await lcd(page), baseline);
      await page.evaluate(() => {
        const f = window.__fakeMidi;
        f.inputs.set('in3', f.mk('in3'));
        f.access.onstatechange({});
      });
      await page.waitForTimeout(300);
      assert.equal(await handler('in2'), true);
      assert.notEqual(await lcd(page), baseline, 'simple statechange cut the held note');
      await send('in2', [0x80, 72, 0]);
      await quiet();
      // Unplug the selected port (removed from access.inputs) while a note is held:
      // detach even though it is gone from the map, release its note and recentre bend.
      await send('in2', [0x90, 74, 100]);
      await page.waitForTimeout(150);
      assert.notEqual(await lcd(page), baseline);
      await send('in2', [0xE0, 0x7F, 0x7F]);
      await page.waitForTimeout(220);
      await page.evaluate(() => {
        const f = window.__fakeMidi;
        const gone = f.inputs.get('in2');
        gone.state = 'disconnected';
        window.__goneMidi = gone;
        f.inputs.delete('in2');
        f.access.onstatechange({});
      });
      await page.waitForTimeout(220);
      assert.equal(await page.evaluate(() => window.__goneMidi.onmidimessage === null), true,
        'removed input handler not detached');
      assert.equal(await handler('in1'), true, 'remaining input not bound after unplug');
      p = await probe();
      assert(Math.abs(p.bend) <= 50, 'bend not recentred on unplug: ' + JSON.stringify(p));
      await quiet();
      // Disabling during a held MIDI note while a local latched key is on:
      // only the MIDI note stops, the local note stays, and no new permission is requested.
      await page.locator('[aria-label="White key 8"]').click({ modifiers: ['Shift'] });
      await page.waitForTimeout(150);
      const local = await lcd(page);
      assert.notEqual(local, baseline);
      await send('in1', [0x90, 76, 100]);
      await page.waitForTimeout(150);
      assert.notEqual(await lcd(page), local, 'MIDI note did not add a voice');
      await page.click('#midi');
      assert.equal(await handler('in1'), false);
      await page.waitForTimeout(900);
      assert.equal(await lcd(page), local, 'local note or MIDI release wrong after disable');
      await page.locator('[aria-label="White key 8"]').click({ modifiers: ['Shift'] });
      await quiet();
      // Re-enable without another permission request; disable during a held note alone -> silence.
      await page.click('#midi');
      await page.waitForFunction(() => document.querySelector('#midi').textContent === 'MIDI input on');
      assert.equal(await page.evaluate(() => window.__midiCalls.length), 1, 'extra permission requested on re-enable');
      await send('in1', [0x90, 77, 100]);
      await page.waitForTimeout(150);
      assert.notEqual(await lcd(page), baseline);
      await send('in1', [0xE0, 0x7F, 0x7F]);
      await page.waitForTimeout(220);
      await page.click('#midi');
      await page.waitForTimeout(220);
      p = await probe();
      assert(Math.abs(p.bend) <= 50, 'bend not recentred on disable: ' + JSON.stringify(p));
      assert.equal(await handler('in1'), false);
      await quiet();
      assert.deepEqual(errors, []);
      assert.deepEqual(failed, []);
      assert(requests.every(u => u.startsWith('file:') || u.startsWith('data:')));
      console.log('Chrome Web MIDI CC/bend, switch/unplug/disable release OK', JSON.stringify(p));
      await context.close();
    }

    // ---- 3. Web MIDI permission refusal leaves audio and panel working ----
    {
      const init = `(() => {
        const calls = [];
        window.__midiCalls = calls;
        Object.defineProperty(navigator, 'requestMIDIAccess', {
          configurable: true,
          value: (opts) => { calls.push(opts); return Promise.reject(new DOMException('Permission denied', 'NotAllowedError')); },
        });
      })();`;
      const { context, page, errors } = await open(browser, init);
      assert.equal(await page.evaluate(() => window.__midiCalls.length), 0);
      await page.click('#midi');
      await page.waitForFunction(() => document.querySelector('#midi-status').textContent.includes('MIDI not allowed'));
      assert.equal(await page.evaluate(() => window.__midiCalls.length), 1);
      assert.equal(await page.locator('#midi').isDisabled(), false);
      assert.equal(await page.locator('#midi').innerText(), 'Enable MIDI input');
      await page.locator('.hit.knob').nth(4).focus(); // panel shortcuts need focus inside the panel
      const before = await lcd(page);
      await page.keyboard.down('p');
      await page.waitForTimeout(200);
      assert.notEqual(await lcd(page), before, 'sound stopped after MIDI refusal');
      await page.keyboard.up('p');
      assert.deepEqual(errors, []);
      console.log('Chrome Web MIDI refusal non-blocking OK');
      await context.close();
    }


    // ---- 4. v1 web bank in localStorage migrates in RAM without implicit write, SAVE commits v4, reloads ----
    {
      const { context, page, errors, requests, failed } = await open(browser);
      const old = v1BankBase64(41);
      await page.evaluate(([key, b64]) => localStorage.setItem(key, JSON.stringify({ 0: b64 })), [STORE_KEY, old]);
      await page.reload();
      await page.click('#go');
      await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page.waitForTimeout(900);
      // Reading a v1 bank must not overwrite it in localStorage until SAVE.
      const rawBefore = await page.evaluate(key => localStorage.getItem(key), STORE_KEY);
      assert.deepEqual(JSON.parse(rawBefore), { 0: old }, 'v1 localStorage untouched before SAVE');
      const b0 = await bank(page);
      assert(b0 && b0.loadKind === 1 + 1, 'v1 loadKind = 2: ' + JSON.stringify(b0));
      assert.equal(b0.migrated, 1);
      assert.equal(b0.dirty, 0);
      assert.equal(b0.cur.index0, 41, 'v1 slot 0 INDEX preserved in RAM');
      assert.equal(b0.cur.name, 'GLASS   ');
      assert.deepEqual(b0.extcc, [1, 2, 11, 64]);

      await pressHold(page, page.getByRole('button', { name: /^SAVE/i }));
      await page.waitForTimeout(1800);
      const savedRaw = await page.evaluate(key => localStorage.getItem(key), STORE_KEY);
      const saved = JSON.parse(savedRaw);
      const keys = Object.keys(saved);
      assert.equal(keys.length, 9, 'SAVE publishes manifest + 8 groups = 9 localStorage entries: ' + keys);
      const aset = assertV4ManifestPayload(Buffer.from(saved['0'], 'base64'), [1, 2, 11, 64]);
      for (let g = 0; g < 8; g++) {
        const k = String(3 + 8 * aset + g);
        assert(saved[k], 'active group key present: ' + k);
        const go = Buffer.from(saved[k], 'base64');
        assert.equal(go.length, 2480, 'v4 group object is 2480 B');
        assert.equal(go.readUInt32LE(0), 0x50524734, 'group magic PRG4');
        assert.equal(go.readUInt16LE(4), 4, 'group format version 4');
      }
      const g0 = Buffer.from(saved[String(3 + 8 * aset)], 'base64');
      assert.equal(g0[16], 41, 'group 0 preset 0 INDEX[0] = 41 inside GroupObj payload');
      assert.equal(g0.subarray(16 + 129, 16 + 137).toString('ascii'), 'GLASS   ');
      assert.equal(g0.subarray(16 + 4 * 154 + 129, 16 + 4 * 154 + 137).toString('ascii'), 'INIT    ');
      assert.equal(g0[16 + 153], 100, 'v4 amp_vel default 100 stored at offset 153');
      assert.deepEqual([...g0.subarray(16 + 137, 16 + 153)], new Array(16).fill(0), 'v4 signed/source fields 0 at 137..152');

      await page.reload();
      await page.click('#go');
      await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page.waitForTimeout(900);
      const bAfter = await bank(page);
      assert.equal(bAfter.loadKind, 4, 'reloaded as native v4');
      assert.equal(bAfter.cur.ampVel, 100, 'v4 ampVel default 100 after reload');
      assert.equal(bAfter.migrated, 0);
      assert.equal(bAfter.dirty, 0);
      assert.equal(bAfter.cur.index0, 41, 'preset 0 survives reload');
      assert.equal(await page.evaluate(key => localStorage.getItem(key), STORE_KEY), savedRaw,
        'clean v4 reload did not rewrite localStorage');
      assert.deepEqual(errors, []);
      assert.deepEqual(failed, []);
      assert(requests.every(u => u.startsWith('file:') || u.startsWith('data:')));
      console.log('Chrome old v1 web bank migration -> RAM only -> SAVE v4 (52 B manifest + 8x2480 B groups) -> reload OK');
      await context.close();
    }

    // ---- 5. 128 presets, SEL+PRESETS +-16 without release toggle, slot 128 edit + SAVE + reload ----
    {
      const { context, page, errors } = await open(browser);
      // Boot HOME row 0 explicitly.
      await pressHold(page, page.getByRole('button', { name: /^HOME($|,)/ }));
      let b = await bank(page);
      assert.equal(b.slot, 0);
      assert.equal(b.cur.name, 'GLASS   ');

      // Unit PRESETS steps via keyboard on PRESETS knob.
      const presetKnob = page.locator('[aria-label="PRESETS"]');
      await presetKnob.focus();
      await page.keyboard.press('ArrowRight');
      await page.waitForTimeout(120);
      b = await bank(page);
      assert.equal(b.slot, 1, 'unit PRESETS +1 -> slot 1');
      assert.equal(b.cur.name, 'FLINT   ');
      await page.keyboard.press('ArrowLeft');
      await page.waitForTimeout(120);
      b = await bank(page);
      assert.equal(b.slot, 0, 'unit PRESETS -1 -> slot 0');

      // Jump to slot 127 (preset 128) by net encoder delta (linear modulo 128).
      const delta = (127 - b.slot + 128) % 128;
      await page.evaluate((n) => {
        const el = document.querySelector('[aria-label="PRESETS"]');
        for (let i = 0; i < n; i++) el.dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowRight', bubbles: true }));
      }, delta);
      await page.waitForTimeout(400);
      b = await bank(page);
      assert.equal(b.slot, 127, 'reached preset index 127');
      assert.equal(b.cur.name, 'INIT    ', 'preset 128 is INIT');
      assert.equal(b.s128.index0, b.cur.index0);

      // Edit slot 128 PM Amount with KNOB 1 on HOME row 1, then SAVE and reload.
      const selectKnob = page.locator('[aria-label="SELECT"]');
      await selectKnob.focus();
      await page.keyboard.press('ArrowRight'); // HOME Perform -> PM Amount (VALUE)
      await page.waitForTimeout(120);
      const beforeIdx = b.s128.index0;
      const k1 = page.locator('[aria-label="KNOB 1"]');
      await k1.focus();
      for (let i = 0; i < 6; i++) { await page.keyboard.press('ArrowRight'); await page.waitForTimeout(55); }
      await page.waitForTimeout(150);
      const afterEdit = await bank(page);
      assert(afterEdit.s128.index0 !== beforeIdx, 'slot 128 INDEX[0] edited in RAM');
      assert(afterEdit.cur.index0 === afterEdit.s128.index0);
      assert.equal(afterEdit.dirty, 1, 'editing slot 128 marks bank dirty');

      // SEL held + PRESETS +-16 on PM Amount, release does not toggle source.
      await pressHold(page, page.getByRole('button', { name: /^HOME($|,)/ }));
      await selectKnob.focus();
      await page.keyboard.press('ArrowRight'); // HOME Perform -> PM Amount
      await page.waitForTimeout(120);
      b = await bank(page);
      assert.equal(b.source, 0);
      await pressHold(page, page.getByRole('button', { name: /^SEL($|,)/ })); // tap SEL -> PM Source
      b = await bank(page);
      assert.equal(b.source, 1, 'SEL tap toggled source to 1 on PM Amount');

      const selLoc = page.getByRole('button', { name: /^SEL($|,)/ });
      const selBox = await selLoc.boundingBox();
      await page.mouse.move(selBox.x + selBox.width / 2, selBox.y + selBox.height / 2);
      await page.mouse.down();
      await page.waitForTimeout(100);
      await presetKnob.focus();
      const sBefore = (await bank(page)).slot;
      await page.keyboard.press('ArrowRight');
      await page.waitForTimeout(120);
      assert.equal((await bank(page)).slot, (sBefore + 16) % 128, 'SEL+PRESETS ArrowRight = +16 slots');
      await page.keyboard.press('ArrowLeft');
      await page.waitForTimeout(120);
      assert.equal((await bank(page)).slot, sBefore, 'SEL+PRESETS ArrowLeft = -16 slots');
      await page.keyboard.press('ArrowLeft');
      await page.waitForTimeout(120);
      assert.equal((await bank(page)).slot, (sBefore - 16 + 128) % 128, 'SEL+PRESETS wrap -16');
      await page.mouse.up(); // release SEL
      await page.waitForTimeout(120);
      b = await bank(page);
      assert.equal(b.source, 1, 'SEL release after PRESETS turn did NOT toggle source (stays 1)');
      assert.equal(b.slot, (sBefore - 16 + 128) % 128, 'slot unchanged on SEL release');

      // SAVE (while dirty from slot 128 edit — HOME SEL turns did not dirty further, still dirty=1) and reload.
      assert.equal(b.dirty, 1);
      await pressHold(page, page.getByRole('button', { name: /^SAVE/i }));
      await page.waitForTimeout(1700);
      b = await bank(page);
      assert.equal(b.dirty, 0, 'SAVE cleared dirty on Chrome');

      const savedIdx128 = b.s128.index0;
      await page.reload();
      await page.click('#go');
      await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page.waitForTimeout(900);
      b = await bank(page);
      assert.equal(b.loadKind, 4, 'Chrome reload native v4');
      assert.equal(b.s128.index0, savedIdx128, 'preset 128 edit survived Chrome SAVE + reload');
      assert.notEqual(b.s128.index0, beforeIdx, 'persisted slot 128 differs from initial INIT value');
      assert.deepEqual(errors, []);
      console.log('Chrome 128 presets navigation, SEL+PRESETS +-16 safe release, slot 128 SAVE/reload OK');
      await context.close();
    }

    // ---- 6. localStorage poison filtering before worklet load; corrupt JSON safe ----
    {
      // 6a. Create a clean saved v3 bank in localStorage and capture clean load summary + RAM state.
      const a = await open(browser);
      // Make a distinctive PM Amount edit on preset 1 so SAVE writes objects.
      const selectA = a.page.locator('[aria-label="SELECT"]');
      await selectA.focus();
      await a.page.keyboard.press('ArrowRight'); // HOME Perform -> PM Amount
      await a.page.waitForTimeout(120);
      const k1a = a.page.locator('[aria-label="KNOB 1"]');
      await k1a.focus();
      for (let i = 0; i < 4; i++) { await a.page.keyboard.press('ArrowRight'); await a.page.waitForTimeout(60); }
      const editCheck = await bank(a.page);
      assert.equal(editCheck.dirty, 1, 'KNOB 1 edit marks bank dirty before SAVE in 6a');
      await pressHold(a.page, a.page.getByRole('button', { name: /^SAVE/i }));
      await a.page.waitForTimeout(1700);
      const validRaw = await a.page.evaluate(k => localStorage.getItem(k), STORE_KEY);
      // Reload once so the browser boots natively from that saved v4 store (loadKind 4, 0 store writes).
      await a.page.reload();
      await a.page.click('#go');
      await a.page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await a.page.waitForTimeout(900);
      const cleanLoad = await a.page.evaluate(() => window.__lastLoadStore);
      const bClean = await bank(a.page);
      assert(bClean && bClean.loadKind === 4);
      assert.equal(bClean.storeWrites, 0, 'clean v3 boot from saved store writes nothing');
      const validObj = JSON.parse(validRaw);
      const validKeys = Object.keys(validObj).map(Number).sort((x, y) => x - y);
      // Find group object IDs (3..18) NOT currently populated in store (absent/inactive set).
      const absentGrpObjs = [];
      for (let o = 3; o <= 18; o++) if (!Object.hasOwn(validObj, String(o))) absentGrpObjs.push(o);
      assert(absentGrpObjs.length >= 2, 'at least 2 absent group IDs available for poison size tests');
      await a.context.close();

      // 6b. Poison localStorage with aliases of 0, out-of-range keys, __proto__, oversized/invalid values.
      const overObj = absentGrpObjs[0], overObj2 = absentGrpObjs[1];
      const nonStrObj = absentGrpObjs[2] || absentGrpObjs[0];
      const poisonEntries = [
        ['00', Buffer.from('EVIL_ALIAS_ZERO1').toString('base64')],
        [' 0', Buffer.from('EVIL_SPACE_ZERO').toString('base64')],
        ['+0', Buffer.from('EVIL_PLUS_ZERO_').toString('base64')],
        ['constructor', Buffer.from('C'.repeat(40)).toString('base64')],
        ['99', Buffer.from('Z'.repeat(32)).toString('base64')],   // stock worklet wrote this at WASM address 0
        ['-1', Buffer.from('}'.repeat(32)).toString('base64')],   // stock worklet wrote this at WASM address 0
        ['19', Buffer.from('P'.repeat(32)).toString('base64')],
        ['1e0', Buffer.from('E'.repeat(64)).toString('base64')], // numeric alias of 1 (OBJ_PANEL)
        ['-0', Buffer.from('NEGZERO').toString('base64')],
        [String(overObj), Buffer.from('Q'.repeat(5000)).toString('base64')], // oversized > 3840 on real group ID
        ['2', '!!!not-valid-base64!!!'],
        ['1', ''], // empty payload rejected (0 bytes)
        ['__proto__', Buffer.from('PROTO_POISON').toString('base64')],
      ];
      // Build raw JSON text manually so "__proto__" is an own JSON key, plus a non-string value on a spare ID.
      const parts = [];
      for (const [k, v] of poisonEntries) parts.push(JSON.stringify(k) + ':' + JSON.stringify(v));
      parts.push(JSON.stringify(String(nonStrObj)) + ':12345'); // non-string value
      for (const [k, v] of Object.entries(validObj)) parts.push(JSON.stringify(k) + ':' + JSON.stringify(v));
      const poisonRaw = '{' + parts.join(',') + '}';

      const b6 = await browser.newContext({ viewport: { width: 1180, height: 940 } });
      await b6.addInitScript(LOAD_WATCH_INIT);
      const page6 = await b6.newPage();
      const errors6 = [], requests6 = [], failed6 = [];
      watch(page6, errors6, requests6, failed6);
      await b6.setOffline(true).catch(() => {});
      await page6.goto(PAGE_URL);
      const protoPropsBefore = await page6.evaluate(() => Object.getOwnPropertyNames(Object.prototype).length);
      await page6.evaluate(([k, raw]) => localStorage.setItem(k, raw), [STORE_KEY, poisonRaw]);
      await page6.reload();
      await page6.click('#go');
      await page6.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page6.waitForTimeout(1000);

      const pbank = await bank(page6, { objs: [1, 2, overObj, overObj2, nonStrObj] });
      assert(pbank, 'bank probe responded');
      assert.equal(pbank.loadKind, 4, 'valid v4 manifest still loaded despite 0-aliasing poison keys');
      assert.equal(pbank.degraded, 0, 'no group degraded by poison');
      assert.equal(pbank.dirty, 0);
      assert.equal(pbank.cur.index0, bClean.cur.index0, 'current preset value identical to clean saved bank');
      assert.equal(pbank.storeWrites, 0, 'boot after filtered load wrote zero store objects');
      assert.equal(pbank.storeLens['1'], -1, 'poison key "1" (empty value) never entered WASM store');
      assert.equal(pbank.storeLens['2'], -1, 'poison key "2" (bad base64) never entered WASM store');
      assert.equal(pbank.storeLens[String(overObj)], -1, 'oversized (>3840 B) object for ID ' + overObj + ' rejected');
      assert.equal(pbank.storeLens[String(overObj2)], -1, 'absent inactive object ' + overObj2 + ' still empty');
      assert.equal(pbank.storeLens[String(nonStrObj)], -1, 'non-string value rejected for ID ' + nonStrObj);

      const pLoad = await page6.evaluate(() => window.__lastLoadStore);
      assert(pLoad, 'captured load store message');
      assert.deepEqual(pLoad.keys, cleanLoad.keys, 'exact same valid object keys reached worklet as clean load');
      assert.deepEqual(pLoad.lens, cleanLoad.lens, 'exact same byte lengths for every key reaching worklet');

      const protoPropsAfter = await page6.evaluate(() => Object.getOwnPropertyNames(Object.prototype).length);
      assert.equal(protoPropsAfter, protoPropsBefore, 'Object.prototype not polluted by __proto__ key');

      // localStorage untouched before explicit SAVE (still contains our exact poisonRaw string).
      assert.equal(await page6.evaluate(k => localStorage.getItem(k), STORE_KEY), poisonRaw,
        'load/migration never implicitly rewrote localStorage');

      // Explicit SAVE of a dirty bank rewrites localStorage cleanly with only canonical keys 0..18.
      const select6 = page6.locator('[aria-label="SELECT"]');
      await select6.focus();
      await page6.keyboard.press('ArrowRight'); // HOME Perform -> PM Amount
      await page6.waitForTimeout(120);
      const k1b = page6.locator('[aria-label="KNOB 1"]');
      await k1b.focus();
      await page6.keyboard.press('ArrowRight');
      await page6.waitForTimeout(100);
      assert.equal((await bank(page6)).dirty, 1, 'edit before SAVE dirties bank in 6b');
      await pressHold(page6, page6.getByRole('button', { name: /^SAVE/i }));
      await page6.waitForTimeout(1800);
      assert.equal((await bank(page6)).dirty, 0, 'SAVE cleared dirty in 6b');
      const afterSaveObj = JSON.parse(await page6.evaluate(k => localStorage.getItem(k), STORE_KEY));
      for (const k of Object.keys(afterSaveObj))
        assert(/^(0|[1-9][0-9]*)$/.test(k) && Number(k) < 19, 'post-SAVE canonical key ' + k);
      assert(!Object.hasOwn(afterSaveObj, '99') && !Object.hasOwn(afterSaveObj, '00'), 'poison keys purged after SAVE');
      assertV4ManifestPayload(Buffer.from(afterSaveObj['0'], 'base64'), [1, 2, 11, 64]);

      assert.deepEqual(errors6, []);
      assert.deepEqual(failed6, []);
      assert(requests6.every(u => u.startsWith('file:') || u.startsWith('data:')));
      console.log('Chrome localStorage poison filter OK (0-alias, OOB 99/-1, __proto__, oversized, bad b64, exact clean load parity)');
      await b6.close();

      // 6c. Corrupt JSON in localStorage: boots factory defaults, writes nothing, localStorage untouched.
      const c = await open(browser);
      await c.page.evaluate(([k, raw]) => localStorage.setItem(k, raw), [STORE_KEY, '{broken json']);
      await c.page.reload();
      await c.page.click('#go');
      await c.page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await c.page.waitForTimeout(800);
      const cb = await bank(c.page);
      assert.equal(cb.loadKind, 0, 'corrupt JSON boots defaults (loadKind 0)');
      assert.equal(cb.cur.name, 'GLASS   ');
      assert.equal(cb.storeWrites, 0, 'corrupt JSON boot writes nothing');
      assert.equal(await c.page.evaluate(k => localStorage.getItem(k), STORE_KEY), '{broken json');
      assert.deepEqual(c.errors, []);
      console.log('Chrome corrupt localStorage JSON safe boot OK');
      await c.context.close();
    }

    // ---- 7. P2.1: real Chrome v3 bank in localStorage (active_set 0 and 1) migrates in RAM only, SAVE v4 on inactive set ----
    for (const aset of [0, 1]) {
      const target = 1 - aset;
      const cc = [6, 21, 70, 111];
      const m = Buffer.alloc(52);
      m.writeUInt32LE(0x50525303, 0);
      m.writeUInt32LE(52, 4);
      m.writeUInt32LE(aset, 8);
      m.writeUInt32LE(300 + aset, 12);
      m.set(cc, 16);
      const v3objs = {};
      for (let g = 0; g < 8; g++) {
        const gg = 50 + 4 * g + aset;
        m.writeUInt32LE(gg, 20 + 4 * g);
        const go = Buffer.alloc(2208);
        go.writeUInt32LE(0x50524733, 0);
        go.writeUInt16LE(3, 4);
        go.writeUInt16LE(g, 6);
        go.writeUInt32LE(aset, 8);
        go.writeUInt32LE(gg, 12);
        for (let k = 0; k < 16; k++) {
          const s = g * 16 + k, o = 16 + k * 137;
          go.fill(0x20, o + 129, o + 137); // space-padded 8-byte ASCII name
          go[o] = ((s * 5) % 151) - 75;    // INDEX[0] in -75..75
          go[o + 97] = 9;                  // msrc[0][0] = L1 (control source)
          go[o + 109] = 17;                // mdepth[0][0] = 17 ST
          go[o + 121] = 30;                // fx[0] = 30
        }
        // Distinctive slot 0 and slot 128 markers.
        const name0 = ('V3WEB' + aset + '  ').slice(0, 8);
        go.fill(Buffer.from(name0, 'ascii'), 16 + 129, 16 + 137);
        go[16] = 37;
        const name127 = ('V3END' + aset + '  ').slice(0, 8);
        const o127 = 16 + 15 * 137;
        go.fill(Buffer.from(name127, 'ascii'), o127 + 129, o127 + 137);
        go[o127] = 256 - 66; // -66 as int8
        v3objs[String(3 + 8 * aset + g)] = go.toString('base64');
      }
      const initStore = { '0': m.toString('base64'), ...v3objs };
      const initRaw = JSON.stringify(initStore);

      const { context, page, errors, requests, failed } = await open(browser);
      await page.evaluate(([k, raw]) => localStorage.setItem(k, raw), [STORE_KEY, initRaw]);
      await page.reload();
      await page.click('#go');
      await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page.waitForTimeout(900);

      // Untouched in localStorage before SAVE; 128 v3 sounds and CCs preserved in RAM; v4 defaults neutral.
      assert.equal(await page.evaluate(k => localStorage.getItem(k), STORE_KEY), initRaw,
        `v3 localStorage untouched before SAVE (aset=${aset})`);
      const b0 = await bank(page, { slot: 127 });
      assert(b0 && b0.loadKind === 3, 'v3 web migration loadKind = 3: ' + JSON.stringify(b0));
      assert.equal(b0.migrated, 1);
      assert.equal(b0.dirty, 0);
      assert.equal(b0.degraded, 0);
      assert.equal(b0.activeSet, aset, 'RAM active_set mirrors v3 manifest active_set');
      assert.deepEqual(b0.extcc, cc, 'v3 manifest extcc preserved');
      assert.equal(b0.cur.index0, 37);
      assert.equal(b0.cur.name, ('V3WEB' + aset + '  '));
      assert.equal(b0.cur.msrc0, 9, 'probe msrc0 offset 97 preserved from v3');
      assert.equal(b0.cur.fx0, 30, 'probe fx0 offset 121 preserved from v3');
      assert.deepEqual(b0.cur.envVel, [0, 0, 0, 0]);
      assert.equal(b0.cur.ampVel, 100);
      assert.equal(b0.s128.index0, -66, 'v3 preset 128 value preserved in RAM');
      assert.equal(b0.s128.name, 'V3END' + aset + '  ');
      assert.equal(b0.s128.ampVel, 100, 'v3 preset 128 neutral ampVel');
      assert.deepEqual(b0.s128.lfoRdepth, [0, 0, 0, 0]);
      assert.equal(b0.storeWrites, 0, 'v3 migration boot performed 0 store writes');

      // Explicit SAVE commits v4 manifest pointing at inactive set and writes v4 groups there.
      await pressHold(page, page.getByRole('button', { name: /^SAVE/i }));
      await page.waitForTimeout(1800);
      const savedRaw = await page.evaluate(k => localStorage.getItem(k), STORE_KEY);
      const saved = JSON.parse(savedRaw);
      const asetAfter = assertV4ManifestPayload(Buffer.from(saved['0'], 'base64'), cc);
      assert.equal(asetAfter, target, `first v4 SAVE switched active_set to inactive set ${target} (aset=${aset})`);
      for (let g = 0; g < 8; g++) {
        const go = Buffer.from(saved[String(3 + 8 * target + g)], 'base64');
        assert.equal(go.length, 2480);
        assert.equal(go.readUInt32LE(0), 0x50524734, 'saved v4 group magic PRG4');
        assert.equal(go.readUInt16LE(4), 4);
        assert.equal(go.readUInt32LE(8), target, 'saved group set field = inactive target set');
        // Old active v3 set group objects in localStorage were NOT rewritten by first v4 SAVE.
        assert.equal(saved[String(3 + 8 * aset + g)], v3objs[String(3 + 8 * aset + g)],
          'old active v3 group object in localStorage byte-identical after first v4 SAVE');
      }
      const g0 = Buffer.from(saved[String(3 + 8 * target)], 'base64');
      assert.equal(g0[16], 37);
      assert.equal(g0.subarray(16 + 129, 16 + 137).toString('ascii'), 'V3WEB' + aset + '  ');
      const g7 = Buffer.from(saved[String(3 + 8 * target + 7)], 'base64');
      assert.equal(g7[16 + 15 * 154], 256 - 66, 'slot 128 v3 INDEX byte at 16 + 15*154 in v4 GroupObj');
      assert.equal(g7[16 + 15 * 154 + 153], 100, 'slot 128 amp_vel 100 at +153 in v4 GroupObj');

      // Offline reload: native v4, all values + CCs survive, clean localStorage not rewritten.
      await page.reload();
      await page.click('#go');
      await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page.waitForTimeout(900);
      const b1 = await bank(page);
      assert.equal(b1.loadKind, 4, 'reloaded as native v4 (kind 4)');
      assert.equal(b1.migrated, 0);
      assert.equal(b1.dirty, 0);
      assert.equal(b1.degraded, 0);
      assert.equal(b1.activeSet, target);
      assert.equal(b1.cur.index0, 37);
      assert.equal(b1.cur.name, 'V3WEB' + aset + '  ');
      assert.equal(b1.cur.ampVel, 100);
      assert.equal(b1.s128.index0, -66, 'slot 128 v3 value survived v3->v4 SAVE + reload');
      assert.equal(b1.s128.name, 'V3END' + aset + '  ');
      assert.deepEqual(b1.extcc, cc, 'CCs survived v3->v4 SAVE + reload');
      assert.equal(await page.evaluate(k => localStorage.getItem(k), STORE_KEY), savedRaw,
        'clean v4 reload did not rewrite localStorage');
      assert.deepEqual(errors, []);
      assert.deepEqual(failed, []);
      assert(requests.every(u => u.startsWith('file:') || u.startsWith('data:')));
      console.log(`Chrome v3 (active_set=${aset}) -> RAM only migration -> SAVE v4 on inactive set ${target} -> reload OK`);
      await context.close();
    }

    // ---- 8. P3.2 INITIALIZE current preset: release SAVE, long hold, cancel, SEL confirm, no write until SAVE ----
    if (REQUIRE_INIT) {
      const { context, page, errors } = await open(browser);
      const save = page.getByRole('button', { name: /^SAVE/i });
      const sel = page.getByRole('button', { name: /^SEL($|,)/ });
      const selectKnob = page.locator('[aria-label="SELECT"]');
      const k1 = page.locator('[aria-label="KNOB 1"]');
      await selectKnob.focus();
      await page.keyboard.press('ArrowRight'); // HOME Perform -> PM Amount
      await page.waitForTimeout(150);
      let b = await bank(page);
      assert.equal(b.cur.name, 'GLASS   ');
      assert.equal(b.dirty, 0);
      const initIndex = b.cur.index0;
      await k1.focus();
      await page.keyboard.press('ArrowRight');
      await page.waitForTimeout(160);
      b = await bank(page);
      assert.equal(b.cur.index0, initIndex + 1, 'K1 edited PM Amount for SAVE test');
      assert.equal(b.dirty, 1);

      // SAVE short writes on release (not on press).
      const sbox = await save.boundingBox();
      await page.mouse.move(sbox.x + sbox.width / 2, sbox.y + sbox.height / 2);
      await page.mouse.down();
      await page.waitForTimeout(120);
      b = await bank(page);
      assert.equal(b.storeWrites, 0, 'SAVE press did not write before release');
      assert.equal(b.dirty, 1);
      await page.mouse.up();
      await page.waitForTimeout(900);
      b = await bank(page);
      assert(b.storeWrites > 0, 'SAVE release wrote the bank');
      assert.equal(b.dirty, 0, 'SAVE release cleared dirty');
      const writesSaved = b.storeWrites;

      // Dirty again, hold 2 s, release, then a fresh SAVE cancels without writing.
      await k1.focus();
      await page.keyboard.press('ArrowRight');
      await page.waitForTimeout(160);
      b = await bank(page);
      const dirtyIndex = b.cur.index0;
      assert.equal(b.dirty, 1);
      await page.mouse.move(sbox.x + sbox.width / 2, sbox.y + sbox.height / 2);
      await page.mouse.down();
      await page.waitForTimeout(2000);
      await page.mouse.up();
      await page.waitForTimeout(180);
      await pressHold(page, save); // cancels INITIALIZE; its release must not save
      await page.waitForTimeout(500);
      b = await bank(page);
      assert.equal(b.cur.index0, dirtyIndex, 'cancel kept the current preset');
      assert.equal(b.dirty, 1, 'cancel did not save or clear dirty');
      assert.equal(b.storeWrites, writesSaved, 'fresh SAVE cancel wrote nothing');

      // Long hold again, release SAVE, fresh SEL confirms INIT only in RAM (dirty, no write).
      await page.mouse.move(sbox.x + sbox.width / 2, sbox.y + sbox.height / 2);
      await page.mouse.down();
      await page.waitForTimeout(2000);
      await page.mouse.up();
      await page.waitForTimeout(180);
      await pressHold(page, sel);
      await page.waitForTimeout(400);
      b = await bank(page);
      assert.equal(b.cur.name, 'INIT    ', 'SEL confirmed INIT on the current slot');
      assert.equal(b.cur.index0, 0, 'current preset reset to INIT defaults');
      assert.equal(b.dirty, 1, 'INIT marks the bank modified');
      assert.equal(b.storeWrites, writesSaved, 'INIT confirmation wrote nothing to storage');

      // Reload before short SAVE: the saved GLASS sound returns.
      await page.reload();
      await page.click('#go');
      await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page.waitForTimeout(900);
      b = await bank(page);
      assert.equal(b.cur.name, 'GLASS   ', 'INIT not persisted before short SAVE');
      assert.equal(b.cur.index0, initIndex + 1, 'cancel and INIT wrote nothing before reload');
      assert.equal(b.dirty, 0);

      // Repeat INIT, then an explicit short SAVE persists it across reload.
      await selectKnob.focus();
      await page.keyboard.press('ArrowRight');
      await page.waitForTimeout(150);
      await page.mouse.move(sbox.x + sbox.width / 2, sbox.y + sbox.height / 2);
      await page.mouse.down();
      await page.waitForTimeout(2000);
      await page.mouse.up();
      await page.waitForTimeout(180);
      await pressHold(page, sel);
      await page.waitForTimeout(300);
      await pressHold(page, save);
      await page.waitForTimeout(900);
      b = await bank(page);
      assert.equal(b.cur.name, 'INIT    ');
      assert.equal(b.cur.index0, 0);
      assert.equal(b.dirty, 0, 'short SAVE saved INIT');
      await page.reload();
      await page.click('#go');
      await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page.waitForTimeout(900);
      b = await bank(page);
      assert.equal(b.cur.name, 'INIT    ', 'INIT survived SAVE and reload');
      assert.equal(b.cur.index0, 0);
      assert.equal(b.dirty, 0);
      assert.deepEqual(b.extcc, [1, 2, 11, 64], 'INIT kept bank CCs unchanged');
      assert.deepEqual(errors, []);
      console.log('Chrome P3.2 INIT: release SAVE, long hold, cancel, SEL confirm, dirty/no-write, SAVE/reload OK');
      await context.close();
    }

  } finally {
    await browser.close();
  }
})().catch(err => { console.error(err); process.exitCode = 1; });
