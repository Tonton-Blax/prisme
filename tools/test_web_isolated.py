#!/usr/bin/env python3
"""Isolated PRISME Web + Chrome verification without touching root PRISME.html or PRISME-sources.zip.

Builds a copy of prisme/ with `build.py --web` in an external temporary directory, packs
standalone HTML with the working-tree `tools/standalone.py` from an external symlinked
cwd (so PRISME.html lands in that temp directory), then runs:
  - `tests/wasm.mjs` at 44100 Hz and 48000 Hz (`PRISME_EMU_DIR` pointing at the temp emu dir),
  - `tests/browser.cjs` in real headless Chrome offline on `file://` (`PRISME_HTML` pointing
    at the temp HTML; Playwright is resolved through `NODE_PATH`, with `PLAYWRIGHT_NODE_PATH`
    taking precedence when set, or from a local `node_modules` directory).

Also verifies that repository `PRISME.html`, `PRISME-sources.zip` and `prisme/build/fx-listening/`
remain byte-identical before and after the run. Never accesses hardware, never commits.

Usage:
  .venv/bin/python tools/test_web_isolated.py [--work NEW_OR_EMPTY_EXTERNAL_DIR] [--skip-chrome]
"""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PY = str(ROOT / ".venv/bin/python") if (ROOT / ".venv/bin/python").is_file() else sys.executable


def sha(p: Path):
    return hashlib.sha256(p.read_bytes()).hexdigest() if p.is_file() else None


def protected_state():
    fx = ROOT / "prisme/build/fx-listening"
    fx_files = {p.name: sha(p) for p in sorted(fx.iterdir()) if p.is_file()} if fx.is_dir() else {}
    pages = ("PRISME.html", "PRISME-03-Prototype-1.html",
             "Synthe-Spree-Prototype-2.html", "Synthe-Spree-Prototype-3.html")
    out = {name: sha(ROOT / name) for name in pages}
    out.update({"PRISME-sources.zip": sha(ROOT / "PRISME-sources.zip"),
                "fx-listening": fx_files})
    return out


def run(cmd, cwd=None, env=None, timeout=600):
    r = subprocess.run([str(c) for c in cmd], cwd=str(cwd) if cwd else None, env=env,
                       capture_output=True, text=True, timeout=timeout)
    if r.returncode != 0:
        raise SystemExit(f"command failed ({r.returncode}): {' '.join(map(str, cmd))}\n"
                         f"stdout:\n{r.stdout[-3000:]}\nstderr:\n{r.stderr[-3000:]}")
    print(r.stdout.strip()[-2000:], flush=True)
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", help="new or empty external directory (outside repository)")
    ap.add_argument("--skip-chrome", action="store_true")
    args = ap.parse_args()

    repo = ROOT.resolve()
    if args.work:
        w = Path(args.work)
        assert not w.is_symlink(), "--work symlink refused"
        rw = w.resolve()
        assert rw != repo and repo not in rw.parents, "--work inside repository refused"
        if w.exists():
            assert w.is_dir() and not list(w.iterdir()), "--work non-empty existing directory refused"
            w.rmdir()
        w.mkdir(parents=True, exist_ok=False)
        work = w.resolve()
    else:
        work = Path(tempfile.mkdtemp(prefix="prisme-web-isolated-")).resolve()

    before = protected_state()
    print(f"[web-isolated] work dir: {work}", flush=True)

    app = work / "prisme"
    app.mkdir(parents=True)
    for f in (ROOT / "prisme").iterdir():
        if f.name in ("build", "web"):
            continue
        if f.is_file():
            shutil.copy2(f, app / f.name)

    env = dict(os.environ, FM1B_OPEN_TC=str(ROOT / ".upstream/llvm/bin"))
    run([PY, str(ROOT / ".upstream/fm1-base/tools/build.py"), str(app), "--web"], cwd=work, env=env, timeout=300)

    pack = work / "pack"
    (pack / "prisme/build").mkdir(parents=True)
    (pack / "prisme/web").mkdir(parents=True)
    (pack / ".upstream").symlink_to(ROOT / ".upstream", target_is_directory=True)
    (pack / "prisme/build/emu").symlink_to(app / "build/emu", target_is_directory=True)
    (pack / "prisme/build/gen").symlink_to(app / "build/gen", target_is_directory=True)
    (pack / "prisme/web/words").symlink_to(app / "web/words", target_is_directory=True)
    run([PY, str(ROOT / "tools/standalone.py")], cwd=pack, timeout=120)
    html = pack / "PRISME.html"
    assert html.is_file() and sha(html) != sha(ROOT / "PRISME.html")
    txt = html.read_text()
    assert "prisme-emu-store" in txt and "function loadStoreV3Safe()" in txt and "store: loadStoreV3Safe()" in txt

    emu_dir = app / "build/emu"
    for rate in ("44100", "48000"):
        e = dict(os.environ, PRISME_EMU_DIR=str(emu_dir))
        run(["node", str(ROOT / "tests/wasm.mjs"), rate], cwd=ROOT, env=e, timeout=300)

    if not args.skip_chrome:
        shots = work / "shots"
        shots.mkdir()
        e = dict(os.environ, PRISME_HTML=str(html), PRISME_SHOT_DIR=str(shots))
        if e.get("PLAYWRIGHT_NODE_PATH"):
            e["NODE_PATH"] = e["PLAYWRIGHT_NODE_PATH"]
        run(["node", str(ROOT / "tests/browser.cjs")], cwd=ROOT, env=e, timeout=300)

    after = protected_state()
    assert before == after, f"protected repo artifacts changed: before={before} after={after}"
    print("[web-isolated] PASS: WASM 44100/48000 OK, Chrome offline OK, root pages/ZIP/fx-listening unchanged", flush=True)
    print(f"[web-isolated] isolated HTML kept at: {html}")


if __name__ == "__main__":
    main()
