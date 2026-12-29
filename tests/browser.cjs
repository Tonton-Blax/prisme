const { chromium } = require('playwright');
const assert = require('node:assert/strict');
const { pathToFileURL } = require('node:url');
const fs = require('node:fs');

const PAGE_URL = pathToFileURL(process.cwd() + '/PRISME.html').href;
const STORE_KEY = 'prisme-emu-store';

function watch(page, errors, requests, failed) {
  page.on('console', m => { if (m.type() === 'error') console.log('page console error:', m.text()); });
  page.on('requestfailed', r => failed.push(r.url()));
  page.on('request', r => requests.push(r.url()));
  page.on('pageerror', e => { console.error(e); errors.push(e); });
}

async function open(browser, init) {
  const context = await browser.newContext({ viewport: { width: 1180, height: 940 } });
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

function v1BankBase64(index0) {
  const b = Buffer.alloc(276);
  b.writeUInt32LE(0x50525301, 0);
  b[4] = index0; // slot 0, INDEX, OSC1
  return b.toString('base64');
}

(async () => {
  const browser = await chromium.launch({ channel: 'chrome', headless: true, args: ['--mute-audio'] });
  try {
    // ---- 1. Offline file:// start, play, edit, SAVE and reload ----
    {
      const { context, page, errors, requests, failed } = await open(browser);
      assert.equal(await page.evaluate(() => document.documentElement.lang), 'en');
      const guide = await page.locator('.help').innerText();
      for (const word of ['GLASS, FLINT, MIST and SINE', 'FX · FILTER', 'Cutoff Mod', 'GLO · MIDI', 'Enable MIDI input'])
        assert(guide.includes(word), 'help missing: ' + word);
      assert((await page.locator('text=Credits and licences').count()) === 1);
      const boot = await lcd(page);
      await page.keyboard.down('p');
      await page.waitForTimeout(200);
      assert.notEqual(await lcd(page), boot);
      await page.keyboard.up('p');
      await page.waitForTimeout(650);
      await page.screenshot({ path: 'prisme/build/browser.png' });
      const prior = await lcd(page);
      await page.locator('.hit.knob').nth(4).hover();
      await page.mouse.wheel(0, -110);
      await page.waitForTimeout(300);
      assert.notEqual(await lcd(page), prior);
      const save = page.getByRole('button', { name: /^SAVE/i });
      await save.click();
      await page.waitForTimeout(1500);
      assert(await page.evaluate(() => !!localStorage.getItem('prisme-emu-store')));
      await page.reload();
      await page.click('#go');
      await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page.waitForTimeout(700);
      assert(await page.evaluate(() => !!localStorage.getItem('prisme-emu-store')));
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

    // ---- 4. Old v1 web bank in localStorage migrates on SAVE and reloads ----
    {
      const context = await browser.newContext({ viewport: { width: 1180, height: 940 } });
      const page = await context.newPage();
      const errors = [], requests = [], failed = [];
      watch(page, errors, requests, failed);
      await context.setOffline(true).catch(() => {});
      await page.goto(PAGE_URL);
      const old = v1BankBase64(41);
      await page.evaluate(([key, b64]) => localStorage.setItem(key, JSON.stringify({ 0: b64 })), [STORE_KEY, old]);
      await page.reload();
      await page.click('#go');
      await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page.waitForTimeout(500);
      // Reading a v1 bank must not overwrite it until SAVE.
      let stored = await page.evaluate(key => JSON.parse(localStorage.getItem(key))['0'], STORE_KEY);
      assert.equal(Buffer.from(stored, 'base64').length, 276);
      await page.getByRole('button', { name: /^SAVE/i }).click();
      await page.waitForTimeout(1500);
      stored = await page.evaluate(key => JSON.parse(localStorage.getItem(key))['0'], STORE_KEY);
      let bank = Buffer.from(stored, 'base64');
      assert.equal(bank.length, 396);
      assert.equal(bank.readUInt32LE(0), 0x50525302);
      assert.equal(bank[4], 41, 'v1 sound value not preserved');
      assert.deepEqual([...bank.subarray(392, 396)], [1, 2, 11, 64]);
      await page.reload();
      await page.click('#go');
      await page.waitForSelector('#start[hidden]', { state: 'attached', timeout: 5000 });
      await page.waitForTimeout(500);
      bank = Buffer.from(await page.evaluate(key => JSON.parse(localStorage.getItem(key))['0'], STORE_KEY), 'base64');
      assert.equal(bank.length, 396);
      assert.equal(bank.readUInt32LE(0), 0x50525302);
      assert.equal(bank[4], 41);
      assert.deepEqual(errors, []);
      console.log('Chrome old v1 web bank migration/reload OK');
      await context.close();
    }
  } finally {
    await browser.close();
  }
})().catch(err => { console.error(err); process.exitCode = 1; });
