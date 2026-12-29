"""Pack fm1-base's generated emulator for file://, without a local server."""
from pathlib import Path
import base64, json

base=Path('.upstream/fm1-base')
emu=Path('prisme/build/emu')
page=(emu/'index.html').read_text()
def replace(a,b):
    global page
    assert a in page,a
    page=page.replace(a,b)
def data(path,mime):
    return 'data:'+mime+';base64,'+base64.b64encode(path.read_bytes()).decode()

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
replace('<h1>PRISME</h1>', '<h1>PRISME</h1><p>Phase modulation and distortion</p><small>FM-1 &nbsp; / &nbsp; 02</small>')
replace('<details class="speak"', '''<section class="help" aria-label="Quick guide">
<div><h2>Play and save</h2>Hold <kbd>P</kbd> or play the panel keys. <b>PRESETS</b> selects GLASS, FLINT, MIST and SINE. FLINT is a mono Ladder bass with legato and short glide; MIST is a stereo Analog pad; SINE is a neutral A4 = 440 Hz reference. <b>SAVE</b> stores the four sounds and the external CC numbers in this browser. <b>OCT−</b> and <b>OCT+</b> shift the panel keyboard.</div>
<div><h2>Sculpt</h2>Drag <b>K1–K4</b> vertically; each knob keeps its column. <b>SELECT</b> moves through the rows and pages, <b>ALGORITHM</b> moves the focus without changing the sound, and <b>HOME</b> returns to PM Amount. Turn a knob slowly for one step; faster turns accelerate continuous values, while discrete choices stay one per detent. Signed values stop at zero. On a modulation row, tap <b>SEL</b> to lock source or controller selection with K1–K4; hold <b>SEL</b> while turning for a temporary selection or fine adjustment.</div>
<div><h2>PM and PD</h2><b>HOME</b>: PM Amount, Color, Level, Ratio. <b>EDIT</b>: Ratio, Fine, Level, PM Source, PM Amount, PM Mod. PM Source accepts OSC1–OSC4 and the control sources; PM Mod scales the index with one controller (for example VEL, KEY or X1). <b>FX</b> opens PD first and toggles between PD and FILTER once inside. PD keeps Color, PD Amount, PD Source, Shape A and Shape B.</div>
<div><h2>Filter</h2><b>FX · FILTER</b>: the Filter row edits Cutoff, Resonance, Drive and On/Off with K1–K4. SELECT moves to <b>Cutoff Mod</b>, where four signed links are shown together (source and depth per column), then to <b>Mod Source</b>. Choose <b>K35</b> or <b>Ladder</b> in <b>GLO · Sound</b>; bypass is shown explicitly. KEY tracks the played octave (one octave per octave at +100 %).</div>
<div><h2>Envelopes, LFO and play</h2><b>ENV</b>: Attack, Decay, Sustain, Release for E1–E4. <b>LFO</b>: Rate, Shape, Start for L1–L4. <b>GLO · Play</b> sets Mode (Poly/Mono), Steal (Oldest/Quietest), Legato and Glide; <b>GLO · Sound</b> sets Filter, Env Mode (Snappy/Normal/Analog), Spread and Bend Range; <b>GLO · Bend</b> enables bend targets per oscillator.</div>
<div><h2>MIDI and diagnostics</h2><b>GLO · MIDI</b> maps the bank-wide external controllers X1–X4 (defaults CC 1, 2, 11, 64). <b>GLO · DSP</b> is a read-only block, peak, xrun and master view. USB MIDI notes, CC and 14-bit pitch bend work in omni mode; CC120/123 stop notes. <b>Enable MIDI input</b> asks the browser for an optional Web MIDI input only when you press it, without SysEx; refusing it leaves the panel and sound working.</div>
</section>
<details class="speak"''')
for a,b in {
    'PRISME in the browser':'PRISME · FM-1',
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
  },
  message(m) {
    if (m && m.part === "webmidi" && m.probe) {
      const done = midiWaiters.shift();
      if (done) done(m.probe);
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
    } else if (m && m.bytes) {
      prismeFeed(fm1, m.bytes);
    }
  },
});
'''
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
Path('PRISME.html').write_text(page)
