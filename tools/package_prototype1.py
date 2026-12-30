#!/usr/bin/env python3
"""Build and verify the isolated PRISME 03 Prototype 1 standalone HTML.

No bench flags are used. The output and store key default to distinct prerelease
values; production PRISME.html, ZIP and fx-listening are hash-checked unchanged.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PY = str(ROOT / ".venv/bin/python") if (ROOT / ".venv/bin/python").is_file() else sys.executable


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else None


def protected():
    fx = ROOT / "prisme/build/fx-listening"
    files = {p.name: sha(p) for p in sorted(fx.iterdir()) if p.is_file()} if fx.is_dir() else {}
    return {"PRISME.html": sha(ROOT / "PRISME.html"),
            "PRISME-sources.zip": sha(ROOT / "PRISME-sources.zip"), "fx-listening": files}


def run(cmd, cwd, env=None, timeout=300):
    print("+", " ".join(map(str, cmd)), flush=True)
    r = subprocess.run([str(x) for x in cmd], cwd=cwd, env=env, text=True,
                       capture_output=True, timeout=timeout)
    if r.returncode:
        raise SystemExit(f"command failed ({r.returncode})\nstdout:\n{r.stdout[-4000:]}\nstderr:\n{r.stderr[-4000:]}")
    if r.stdout.strip():
        print(r.stdout.strip()[-2000:], flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", type=Path, help="new or empty external work directory")
    ap.add_argument("--output", type=Path, default=ROOT / "PRISME-03-Prototype-1.html")
    ap.add_argument("--store-key", default="prisme-03-prototype-1-store")
    ap.add_argument("--skip-chrome", action="store_true")
    args = ap.parse_args()
    output = args.output.resolve()
    assert output != ROOT / "PRISME.html" and output.name != "PRISME.html"
    assert args.store_key != "prisme-emu-store"
    if args.work:
        work = args.work.resolve()
        assert work != ROOT and ROOT not in work.parents
        if work.exists():
            assert work.is_dir() and not list(work.iterdir()), "--work must be new or empty"
        work.mkdir(parents=True, exist_ok=True)
    else:
        work = Path(tempfile.mkdtemp(prefix="prisme-prototype-1-web-",
                                    dir=os.environ.get("PRISME_TEMP_DIR"))).resolve()
    before = protected()
    print("prototype web work:", work, flush=True)
    app = work / "prisme"
    app.mkdir()
    for f in (ROOT / "prisme").iterdir():
        if f.name not in ("build", "web") and f.is_file():
            shutil.copy2(f, app / f.name)
    env = dict(os.environ, FM1B_OPEN_TC=str(ROOT / ".upstream/llvm/bin"))
    env.pop("FM1B_OPEN_CFLAGS", None)
    run([PY, str(ROOT / ".upstream/fm1-base/tools/build.py"), str(app), "--web"], work, env)

    pack = work / "pack"
    (pack / "prisme/build").mkdir(parents=True)
    (pack / "prisme/web").mkdir(parents=True)
    (pack / ".upstream").symlink_to(ROOT / ".upstream", target_is_directory=True)
    (pack / "prisme/build/emu").symlink_to(app / "build/emu", target_is_directory=True)
    (pack / "prisme/build/gen").symlink_to(app / "build/gen", target_is_directory=True)
    (pack / "prisme/web/words").symlink_to(app / "web/words", target_is_directory=True)
    pack_env = dict(os.environ, PRISME_STORE_KEY=args.store_key, PRISME_OUTPUT=str(output))
    run([PY, str(ROOT / "tools/standalone.py")], pack, pack_env, timeout=120)
    text = output.read_text()
    assert f"const STORE_KEY = {json.dumps(args.store_key)}," in text
    assert 'const STORE_KEY = "prisme-emu-store",' not in text
    assert "function loadStoreV3Safe()" in text and "store: loadStoreV3Safe()" in text
    assert sha(output) != sha(ROOT / "PRISME.html")
    print("standalone output:", output, flush=True)

    emu = app / "build/emu"
    for rate in ("44100", "48000"):
        run(["node", str(ROOT / "tests/wasm.mjs"), rate], ROOT,
            dict(os.environ, PRISME_EMU_DIR=str(emu)), timeout=300)
    if not args.skip_chrome:
        shots = work / "shots"
        shots.mkdir()
        chrome_env = dict(os.environ, PRISME_HTML=str(output), PRISME_STORE_KEY=args.store_key,
                          PRISME_SHOT_DIR=str(shots))
        if chrome_env.get("PLAYWRIGHT_NODE_PATH"):
            chrome_env["NODE_PATH"] = chrome_env["PLAYWRIGHT_NODE_PATH"]
        run(["node", str(ROOT / "tests/browser.cjs")], ROOT, chrome_env, timeout=300)
    assert before == protected(), "protected public artifacts changed"
    print("PROTOTYPE 1 HTML PASS: offline WASM 44100/48000 and Chrome SAVE/reload/MIDI/key isolation")
    print("HTML:", output)
    print("work:", work)


if __name__ == "__main__":
    main()
