"""Pack fm1-base's generated emulator for file://, without a local server."""
from pathlib import Path
import base64, json, os, re

base=Path('.upstream/fm1-base')
emu=Path('prisme/build/emu')
page=(emu/'index.html').read_text()
def replace(a,b):
    global page
    assert a in page,a
    page=page.replace(a,b)
def data(path,mime):
    return 'data:'+mime+';base64,'+base64.b64encode(path.read_bytes()).decode()

# Production defaults are unchanged. A prerelease must explicitly choose both a
# distinct key and a distinct output, so packaging cannot overwrite an older page
# or make the new page write an older store. PRISME_VERSION_LABEL defaults to the
# historical label; Prototype 2 and Prototype 3 pass their label explicitly.
store_key = os.environ.get('PRISME_STORE_KEY')
output = Path(os.environ.get('PRISME_OUTPUT', 'PRISME.html'))
version_label = os.environ.get('PRISME_VERSION_LABEL', '03 prototype')
if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9 .+-]{0,31}', version_label):
    raise SystemExit('invalid PRISME_VERSION_LABEL')
if store_key:
    if not os.environ.get('PRISME_OUTPUT'):
        raise SystemExit('PRISME_OUTPUT is required with PRISME_STORE_KEY')
    if output.name in {'PRISME.html', 'PRISME-03-Prototype-1.html', 'Synthe-Spree-Prototype-2.html',
                       'PRISME-sources.zip'}:
        raise SystemExit('refusing to overwrite a published page or archive with a distinct store key')
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]{0,127}', store_key):
        raise SystemExit('invalid PRISME_STORE_KEY')
    replace('const STORE_KEY = "prisme-emu-store",',
            'const STORE_KEY = ' + json.dumps(store_key) + ',')

replace('<link rel="stylesheet" href="../fonts/fonts.css">','')
replace('</style>', '''
:root, :root:not([data-theme=light]), :root[data-theme=dark] {
 --ground:#0c1015; --card:#141b23; --ink:#f2f5f9; --muted:#a7bacb; --rule:#344354;
 --accent:#ffb031; --panel-lit: #ffb031; --panel-lit-ink:#11161e; --panel-lit-white:#58e6ce;
 --panel-lit-black:#58e6ce; --focus:#ffb031; color-scheme:dark;
}
body {font-family: system-ui,sans-serif; padding-block: 18px 34px;}
main, body>header {max-width: min(1060px,max(740px,113vh));}
body>header {margin-bottom:14px; align-items:center}
h1 {letter-spacing:.15em;font-size:20px}
header p {font-size:14px}
header small {margin-left:auto;color:var(--accent);font-weight:bold;letter-spacing:.13em}
.start button {background:var(--accent);color:#15110c;border-radius:6px;font-size:17px}
.help {border-top:1px solid var(--rule);padding-top:18px;font-size:14px;color:var(--muted);gap:20px}
.help h2 {font:600 14px system-ui; color:var(--ink); margin-bottom:6px}
.help b {color:#58e6ce;font-weight:550}
.bar {font-size:13px;gap:7px 14px}
.bar button {border-color:var(--rule)}
.bar button:hover {border-color:var(--accent)}
.bar select {font:inherit;color:var(--ink);background:var(--card);border:1px solid var(--muted);border-radius:8px;padding:.25em .5em;min-height:2.2em}
.bar .midi {display:inline-flex;align-items:center;gap:.45rem;flex-wrap:wrap}
.bar #midi-status {color:var(--muted)}
.speak {background:transparent;padding:.65rem .8rem;border-radius:5px}
.speak summary h2 {font-size:14px}
#cpu {display:none}
</style>''')
replace('<h1>PRISME</h1>', '<h1>Synthé Spree</h1><p>Phase modulation and distortion</p><small>FM-1 &nbsp; / &nbsp; ' + version_label + '</small>')
replace('PRISME for the M-VAVE FM-1, in the browser', 'Synthé Spree for the M-VAVE FM-1, in the browser')
replace('<details class="speak"', '''<section class="help" aria-label="Synthé Spree quick guide">
<div><h2>Synthé Spree · Play and save</h2>Hold <kbd>P</kbd> or play the panel keys. <b>PRESETS</b> steps one preset at a time through 128 presets (001–004 GLASS, FLINT, MIST and SINE, 005–128 INIT), and holding <b>SEL</b> while turning <b>PRESETS</b> jumps by 16. FLINT is a mono Ladder bass with legato and short glide; MIST is a stereo Analog pad; SINE is a neutral A4 = 440 Hz reference. <b>SAVE</b> stores all 128 sounds and the external CC numbers in this browser on release (migration from older banks stays in memory until SAVE). Hold <b>SAVE</b> for 1.5 seconds to open <b>INITIALIZE</b> for the current preset (for example 001 GLASS → 001 INIT): release, then press <b>SEL</b> to confirm or press <b>SAVE</b> or navigate to cancel. Confirming resets only that slot to INIT in memory and marks the bank modified; no flash is written until a later short <b>SAVE</b>. <b>OCT−</b> and <b>OCT+</b> shift the panel keyboard.</div>
<div><h2>Sculpt</h2>Drag <b>K1–K4</b> vertically; each knob keeps its column. <b>SELECT</b> moves through the rows (and the GLO pages), <b>ALGORITHM</b> moves the focus without changing the sound, and <b>HOME</b> immediately opens Perform. Turn a knob slowly for one step; faster turns accelerate continuous values, while discrete choices stay one per detent. Signed values stop at zero. On modulation rows, <b>SEL</b> cycles Value → Source → signed Depth. PM is the four-state exception: PM Amount → PM Source → Index Control → Control Depth. The top stroke of the four cells shows the edited role: amber for value, turquoise for source, light violet for depth, brighter on the focused cell and dimmer on the others. Hold <b>SEL</b> while turning from Value to borrow Source temporarily; changing row leaves the sub-page without losing the setting (ENV Response is the exception: SELECT changes E1–E4).</div>
<div><h2>Perform and edit</h2><b>HOME · Perform</b> puts Cutoff, Resonance, Chorus Mix and Plate Mix on K1–K4; <b>SELECT</b> then walks PM Amount, Color and Level, aliasing the same values and routes as EDIT. <b>EDIT</b> alternates OSC / PD and remembers the last section. OSC has Ratio, Fine, Level and PM Amount; PD has Color, Shape A and Shape B. Color also exposes PD Source and PD Amount through SEL.</div>
<div><h2>Filter and effects</h2><b>FX</b> cycles Filter / Chorus / Plate and remembers the last section (Filter on first access). On Filter, K1–K4 edit Cutoff, Resonance, Drive and On/Off; <b>SEL</b> cycles the base row → four Cutoff Sources → four signed Cutoff Depths → base. Choose <b>K35</b> or <b>Ladder</b> in <b>GLO · Sound</b>; KEY tracks the played octave. <b>Chorus A (Double)</b> has Rate, Depth, Width and Mix and runs once in stereo after the voice sum. <b>Plate C (22.05 kHz)</b> has Size, Decay, Tone and Mix and runs after Chorus; its conversion FIR filters only the wet signal. Both effects have an exact Mix 0 bypass.</div>
<div><h2>Envelopes, LFO and play</h2><b>ENV</b>: <b>SELECT</b> chooses E1–E4 with wrap-around and recall; K1–K4 edit Attack, Decay, Sustain and Release on the chosen envelope. <b>ALGORITHM</b> moves the phase focus without changing the sound. The curve highlights that phase and shows the Snappy/Normal/Analog mode. A brief <b>SEL</b> switches ADSR/Response; Response keeps SELECT on E1–E4 and maps <b>K1 Velocity</b> and <b>K2 Key Follow</b> (−100..+100 %), with K3/K4 inactive. <b>LFO</b>: K1–K4 select L1–L4. On <b>Rate</b> only, <b>SEL</b> cycles Value → <b>Rate Source</b> → <b>Rate Depth</b> → Value; hold <b>SEL</b> while turning to borrow Source temporarily. Sources are OFF, E1–E4, L1–L4, VEL, KEY and X1–X4; Depth is ±100 % (±4 octaves) and is retained on OFF. Shape and Start are unchanged. <b>GLO · Play</b> sets Mode (Poly/Mono), Steal (Oldest/Quietest), Legato and Glide; a brief <b>SEL</b> there opens <b>K1 Amp Velocity</b> (0–100 %). <b>GLO · Sound</b> sets Filter, Env Mode (Snappy/Normal/Analog), Spread and Bend Range; <b>GLO · Bend</b> enables bend targets per oscillator.</div>
<div><h2>MIDI and diagnostics</h2><b>GLO · MIDI</b> maps the bank-wide external controllers X1–X4 (defaults CC 1, 2, 11, 64). <b>GLO · DSP</b> is a read-only block, peak, xrun and master view. USB MIDI notes, CC and 14-bit pitch bend work in omni mode; CC120/123 stop notes. <b>Enable MIDI input</b> asks the browser for an optional Web MIDI input only when you press it, without SysEx; refusing it leaves the panel and sound working.</div>
</section>
<details class="speak"''')
for a,b in {
    'PRISME in the browser':'Synthé Spree · FM-1',
    '<label><input type="radio" name="speak" value="voice"> Built-in voice</label>':'',
    '["sr", "voice", "off"]':'["sr", "off"]',
}.items(): replace(a,b)
replace('<button id="mute" type="button" aria-pressed="false">Mute</button>', '''<button id="mute" type="button" aria-pressed="false">Mute</button>
  <span class="midi" id="midi-box">
    <button id="midi" type="button" aria-pressed="false" aria-describedby="midi-why">Enable MIDI input</button>
    <select id="midi-in" aria-label="Web MIDI input device" hidden></select>
    <span id="midi-status"></span>
    <span id="midi-why" class="sr">Optional external MIDI input. Permission is requested only when you press Enable MIDI input, without SysEx. Refusing leaves the panel and sound working.</span>
  </span>''')
# App-owned v3 store filter (Lot 11): wrap the page's loadStore call site without touching
# .upstream or worklet.js, keeping STORE_KEY ("prisme-emu-store"). Stock worklet.js calls
# web_store(+obj) which returns NULL for out-of-range ids and then writes bytes at WASM
# address 0; filtering keys and byte lengths before the worklet sees them prevents that.
v3_filter_js = r"""
// PRISME v3: load only canonical object IDs 0..18 with 1..3840-byte payloads from STORE_KEY.
function loadStoreV3Safe() {
  const out = Object.create(null); // no __proto__ / constructor setters
  try {
    const text = localStorage.getItem(STORE_KEY);
    if (!text) return out;
    const raw = JSON.parse(text);
    if (!raw || typeof raw !== "object" || Array.isArray(raw)) return out;
    for (const [k, b64] of Object.entries(raw)) {
      if (!/^(0|[1-9][0-9]*)$/.test(k)) continue;
      const id = Number(k);
      if (id >= 19) continue; // OBJ_NOBJ = 19 (0=bank manifest, 1=panel, 2=BLE, 3..18=groups)
      if (typeof b64 !== "string" || b64.length < 4 || b64.length > 5120) continue;
      if (!/^[A-Za-z0-9+/]*={0,2}$/.test(b64)) continue;
      let buf;
      try { buf = Uint8Array.from(atob(b64), (c) => c.charCodeAt(0)).buffer; } catch { continue; }
      if (buf.byteLength < 1 || buf.byteLength > 3840) continue;
      out[String(id)] = buf;
    }
  } catch { /* unreadable or corrupt localStorage: start from RAM defaults, write nothing */ }
  return out;
}
function loadStore() {"""
replace('function loadStore() {', v3_filter_js)
replace('node.port.postMessage({ type: "load", wasm, store: loadStore(), master }, [wasm]);',
        'node.port.postMessage({ type: "load", wasm, store: loadStoreV3Safe(), master }, [wasm]);')

replace('import("./reader/words.js")','import("'+data(emu/'reader/words.js','text/javascript')+'")')
i=page.index('  for (const url of [`../words/')
j=page.index('\n}',i)
words_id=(emu.parent/'gen/ann_words.h').read_text().split('/words/')[-1].split('"')[0]
page=page[:i]+'  return lib.wordsOf('+(Path('prisme/web/words')/words_id).read_text()+');'+page[j:]

midi_page = r'''
// ---------------------------------------------------------------- optional Web MIDI input
// Explicit user action only: no permission request on load or switch-on, no SysEx.
let midiNode = null, midiAccess = null, midiGranted = null, midiInput = null, midiWaiters = [];
let midiHeld = new Set(); // "channel:note" notes held by the bound Web MIDI input
const midiBtn = $("midi"), midiSel = $("midi-in"), midiStatus = $("midi-status");
function midiSay(t) { if (midiStatus) midiStatus.textContent = t; }
function midiPost(bytes) {
  if (!midiNode) return;
  const copy = Uint8Array.from(bytes);
  midiNode.port.postMessage({ type: "app", part: "webmidi", bytes: copy }, [copy.buffer]);
}
function midiTrack(data) {
  let i = 0;
  while (i < data.length) {
    const s = data[i];
    if (s < 0x80) { i++; continue; }
    if (s >= 0xf8) { i++; continue; }
    if (s === 0xf0) {
      i++;
      while (i < data.length && data[i] !== 0xf7) i++;
      i++;
      continue;
    }
    if (s < 0xf0) {
      const cmd = s & 0xf0, ch = s & 0x0f;
      const len = (cmd === 0xc0 || cmd === 0xd0) ? 1 : 2;
      if (i + len >= data.length) break;
      const d1 = data[i + 1] & 127, d2 = len === 2 ? (data[i + 2] & 127) : 0;
      if (cmd === 0x90 && d2 > 0) midiHeld.add(ch + ":" + d1);
      else if (cmd === 0x90 || cmd === 0x80) midiHeld.delete(ch + ":" + d1);
      i += 1 + len;
    } else {
      const len = s === 0xf2 ? 2 : (s === 0xf1 || s === 0xf3 ? 1 : 0);
      i += 1 + len;
    }
  }
}
function midiMessage(e) {
  if (!e || !e.data) return;
  midiPost(e.data);
  midiTrack(e.data);
}
// Release only what the old Web MIDI port held (explicit note-offs and bend
// centre): never CC120/123, so the local panel keyboard keeps its notes.
function midiRelease() {
  const old = midiInput;
  if (old) {
    old.onmidimessage = null;
    for (const key of midiHeld) {
      const at = key.indexOf(":");
      const ch = Number(key.slice(0, at)), note = Number(key.slice(at + 1));
      midiPost([0x80 | ch, note, 0]);
    }
    midiHeld.clear();
    midiPost([0xE0, 0x00, 0x40]);
  } else {
    midiHeld.clear();
  }
  midiInput = null;
}
function midiPortLabels(ports) {
  const total = new Map(), seen = new Map(), labels = new Map();
  for (const p of ports) {
    const name = p.name || "MIDI input";
    total.set(name, (total.get(name) || 0) + 1);
  }
  for (const p of ports) {
    const name = p.name || "MIDI input";
    const n = (seen.get(name) || 0) + 1;
    seen.set(name, n);
    labels.set(String(p.id), total.get(name) > 1 ? name + " (" + n + ")" : name);
  }
  return labels;
}
function midiRefresh() {
  if (!midiAccess) return;
  const ports = [...midiAccess.inputs.values()].filter((p) => p.state !== "disconnected");
  const labels = midiPortLabels(ports);
  const wanted = midiSel.value;
  midiSel.replaceChildren();
  for (const p of ports) {
    const id = String(p.id);
    const o = document.createElement("option");
    o.value = id;
    o.textContent = labels.get(id) || p.name || "MIDI input";
    midiSel.append(o);
  }
  const nextId = ports.some((p) => String(p.id) === wanted) ? wanted : (ports.length ? String(ports[0].id) : "");
  midiSel.value = nextId;
  midiSel.hidden = ports.length <= 1;
  const nextInput = ports.find((p) => String(p.id) === nextId) || null;
  if (nextInput === midiInput) {
    // Simple statechange with the same port: keep held notes and bend untouched.
    if (midiInput) midiInput.onmidimessage = midiMessage;
    midiSay(midiInput ? "MIDI input on: " + (labels.get(nextId) || midiInput.name || "MIDI input")
                      : "MIDI input on, no device found.");
    return;
  }
  midiRelease();
  if (nextInput) {
    midiInput = nextInput;
    midiInput.onmidimessage = midiMessage;
    midiSay("MIDI input on: " + (labels.get(nextId) || midiInput.name || "MIDI input"));
  } else {
    midiSay("MIDI input on, no device found.");
  }
}
async function midiToggle() {
  if (midiAccess) {
    midiRelease();
    for (const p of midiAccess.inputs.values()) p.onmidimessage = null;
    midiAccess.onstatechange = null;
    midiGranted = midiAccess;
    midiAccess = null;
    midiSel.replaceChildren();
    midiSel.hidden = true;
    midiBtn.textContent = "Enable MIDI input";
    midiBtn.setAttribute("aria-pressed", "false");
    midiSay("MIDI input off.");
    return;
  }
  if (!midiNode) { midiSay("Switch the instrument on first."); return; }
  if (!midiGranted && !navigator.requestMIDIAccess) { midiSay("Web MIDI is not available in this browser."); return; }
  let access = midiGranted;
  if (!access) {
    midiBtn.disabled = true;
    midiSay("Requesting MIDI access…");
    try {
      access = await navigator.requestMIDIAccess({ sysex: false });
    } catch (err) {
      midiBtn.disabled = false;
      midiSay("MIDI not allowed: " + ((err && err.message) || err) + ". The panel and sound still work.");
      return;
    }
    midiBtn.disabled = false;
    if (!midiNode) return;
    midiGranted = access;
  }
  midiAccess = access;
  midiAccess.onstatechange = midiRefresh;
  midiBtn.textContent = "MIDI input on";
  midiBtn.setAttribute("aria-pressed", "true");
  midiRefresh();
}
midiBtn.addEventListener("click", midiToggle);
midiSel.addEventListener("change", midiRefresh);
const bank3Waiters = new Map();
let bank3Seq = 1;
const prismeAppPart = {
  attach(ctx) {
    midiNode = ctx.node;
    window.prismeMidiProbe = () => new Promise((resolve) => {
      if (!midiNode) return resolve(null);
      const done = (p) => resolve(p);
      midiWaiters.push(done);
      midiNode.port.postMessage({ type: "app", part: "webmidi", action: "probe" });
      setTimeout(() => {
        const at = midiWaiters.indexOf(done);
        if (at >= 0) { midiWaiters.splice(at, 1); resolve(null); }
      }, 500);
    });
    // Read-only v3 bank / slot probe for automated tests (standalone HTML only, never firmware).
    window.prismeBankProbe = (opts = {}) => new Promise((resolve) => {
      if (!midiNode) return resolve(null);
      const id = bank3Seq++;
      bank3Waiters.set(id, resolve);
      midiNode.port.postMessage({ type: "app", part: "webmidi", action: "bank3", id, slot: opts.slot, objs: opts.objs || [] });
      setTimeout(() => {
        if (bank3Waiters.has(id)) { bank3Waiters.delete(id); resolve(null); }
      }, 1000);
    });
  },
  message(m) {
    if (m && m.part === "webmidi" && m.probe) {
      const done = midiWaiters.shift();
      if (done) done(m.probe);
    } else if (m && m.part === "webmidi" && m.bank3) {
      const done = bank3Waiters.get(m.bank3.id);
      if (done) { bank3Waiters.delete(m.bank3.id); done(m.bank3); }
    }
  },
};
'''
replace('// ---------------------------------------------------------------- switching on', midi_page + '\n// ---------------------------------------------------------------- switching on')
replace('await import("./app.js").catch(() => null)','prismeAppPart')
worklet='\n'.join((emu/p).read_text() for p in ['parts/parts_worklet.js','parts/resample_worklet.js','worklet.js'])
worklet += r'''

// PRISME: optional Web MIDI input from the page (whole MIDI messages, no SysEx needed).
const PRISME_MIDI_PORT = 0;
const prismeDataLen = (s) => (s >= 0xf8 || s === 0xf6 ? 0 : s === 0xf1 || s === 0xf3 || (s & 0xe0) === 0xc0 ? 1 : 2);
const prismeCin = (s) => (s < 0xf0 ? s >> 4 : s >= 0xf8 ? 0xf : s === 0xf2 ? 3 : s === 0xf6 ? 5 : 2);
function prismePacket(m) {
  const s = m[0], cin = prismeCin(s);
  return (cin | s << 8 | (m[1] || 0) << 16 | (m[2] || 0) << 24) >>> 0;
}
let prismeStatus = 0, prismeCur = [], prismeSx = false;
function prismeFeed(fm1, bytes) {
  const ex = fm1.ex;
  for (const b of bytes) {
    if (b >= 0xf8) { ex.web_midi_in(PRISME_MIDI_PORT, prismePacket([b])); continue; }
    if (b === 0xf0) { prismeSx = true; prismeStatus = 0; prismeCur = []; continue; }
    if (prismeSx) { if (b === 0xf7) prismeSx = false; continue; }
    if (b === 0xf7) continue;
    if (b & 0x80) {
      prismeStatus = b < 0xf0 ? b : 0;
      prismeCur = prismeStatus ? [b] : [];
      if (!prismeStatus) continue;
    } else if (prismeCur.length) {
      prismeCur.push(b);
    } else if (prismeStatus) {
      prismeCur = [prismeStatus, b];
    } else {
      continue;
    }
    if (prismeCur.length === 1 + prismeDataLen(prismeCur[0])) {
      ex.web_midi_in(PRISME_MIDI_PORT, prismePacket(prismeCur));
      prismeCur = [];
    }
  }
}
fm1Part({
  name: "webmidi",
  message(fm1, m) {
    if (m && m.action === "probe") {
      const p = { x: [], bend: 0 };
      if (fm1.ex.app_probe_x) for (let i = 0; i < 4; i++) p.x.push(fm1.ex.app_probe_x(i) | 0);
      if (fm1.ex.app_probe_bend) p.bend = fm1.ex.app_probe_bend() | 0;
      fm1.part("webmidi", { probe: p });
    } else if (m && m.action === "bank3") {
      const ex = fm1.ex, mem = ex.memory.buffer, out = { id: m.id };
      const bp = ex.app_probe_bank3_ptr ? ex.app_probe_bank3_ptr() : 0;
      if (bp && ex.app_probe_bank3_size() === 19956) {
        out.loadKind = ex.app_probe_bank3_kind() | 0;
        out.activeSet = new Uint8Array(mem)[bp + 19948];
        out.dirty = new Uint8Array(mem)[bp + 19949];
        out.migrated = new Uint8Array(mem)[bp + 19950];
        out.degraded = new Uint8Array(mem)[bp + 19951];
        out.extcc = Array.from(new Uint8Array(mem, bp + 19944, 4));
        const slotInfo = (slotIdx) => {
          const si = ((slotIdx % 128) + 128) % 128;
          const o = bp + (si >> 4) * 2480 + 16 + (si & 15) * 154;
          const u8 = new Uint8Array(mem), i8 = new Int8Array(mem);
          let nm = "";
          for (let i = 0; i < 8; i++) nm += String.fromCharCode(u8[o + 129 + i]);
          return { name: nm, index0: i8[o], msrc0: i8[o + 97], fx0: i8[o + 121],
                   envVel: Array.from(i8.subarray(o + 137, o + 141)),
                   envKey: Array.from(i8.subarray(o + 141, o + 145)),
                   lfoRsrc: Array.from(i8.subarray(o + 145, o + 149)),
                   lfoRdepth: Array.from(i8.subarray(o + 149, o + 153)),
                   ampVel: i8[o + 153] };
        };
        out.cur = slotInfo(ex.app_probe_slot() | 0);
        out.req = (m.slot === undefined || m.slot === null) ? null : slotInfo(m.slot | 0);
        out.s128 = slotInfo(127);
      }
      out.slot = ex.app_probe_slot() | 0;
      out.source = ex.app_probe_source() | 0;
      out.voices = ex.app_probe_voices ? ex.app_probe_voices() | 0 : -1;
      out.storeWrites = ex.web_store_writes() >>> 0;
      out.storeLens = {};
      for (const o of (Array.isArray(m.objs) ? m.objs : [])) out.storeLens[String(o)] = ex.web_store_len(o | 0);
      fm1.part("webmidi", { bank3: out });
    } else if (m && m.bytes) {
      prismeFeed(fm1, m.bytes);
    }
  },
});
'''
# wasi-libc lazy getenv() hardening: worklet.js's minimal WASI stub returns 0 for environ_sizes_get
# without writing count/buffer_size outputs. Make environ_sizes_get write explicit zeroes too.
wasi_old = """        fd_prestat_get: () => 8,                      // (no folders: WASI's EBADF; 0 would be one, without end)"""
wasi_new = wasi_old + """
        environ_sizes_get: (cp, bp) => { const dv = new DataView(this.mem.buffer); dv.setUint32(cp, 0, true); dv.setUint32(bp, 0, true); return 0; },
        environ_get: () => 0,"""
assert worklet.count(wasi_old) == 1
worklet = worklet.replace(wasi_old, wasi_new)

i=page.index('    const [wasm] = await Promise.all')
j=page.index('    node = new AudioWorkletNode',i)
page=page[:i]+'''    const wasm = Uint8Array.from(atob("'''+base64.b64encode((emu/'app.wasm').read_bytes()).decode()+'''"),c=>c.charCodeAt(0)).buffer;
    await ac.audioWorklet.addModule("data:text/javascript;base64,'''+base64.b64encode(worklet.encode()).decode()+'''");
'''+page[j:]
notices=[base/'LICENSE',base/'NOTICE',base/'assets/fonts/Barlow-OFL.txt',base/'.toolchain/fm1-reader/LICENSE']
notices.extend(sorted((base/'.toolchain/zig/lib/libc/wasi').glob('LICENSE*')))
import html
replace('if (gain) gain.gain.value = on ? 0 : 1;', 'if (gain) gain.gain.value = on ? 0 : 1; $("mute").textContent = on ? "Unmute" : "Mute";')
replace('</main>', '<details class="speak"><summary>Credits and licences</summary>Emulator adapted from <a href="https://github.com/tidelands/fm1-base/tree/7bc43d485ee4bc3e2735f05beab88d5e897e4940">fm1-base</a> and felucca-bsp. Barlow typeface. Screen reading by fm1-reader.<pre style="white-space:pre-wrap">'+html.escape('\n'.join(p.read_text() for p in notices))+'</pre></details></main>')
output.parent.mkdir(parents=True, exist_ok=True)
output.write_text(page)
print(f'standalone: {output} (store key: {store_key or "prisme-emu-store"})')
