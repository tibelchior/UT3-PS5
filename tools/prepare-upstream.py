#!/usr/bin/env python3
"""Sets up a fresh clone of phys-winner/pc_decomp_ut3 for this port: points its two config files at your game and at the
Visual C++ 2005 runtime DLLs, and applies the port's one change to its host layer. Run it once, before lifting."""
import argparse, json, subprocess, sys
from pathlib import Path

here = Path(__file__).resolve().parents[1]
ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument("upstream", type=Path, help="your clone of pc_decomp_ut3")
ap.add_argument("--game", type=Path, required=True, help="the Steam game folder (holds Binaries/UT3.exe)")
ap.add_argument("--crt", type=Path, required=True, help="folder with msvcr80.dll and msvcp80.dll, version 8.0.50727.9680")
a = ap.parse_args()
for f in (a.game / "Binaries/UT3.exe", a.crt / "msvcr80.dll", a.crt / "msvcp80.dll"):
    if not f.is_file():
        sys.exit(f"not found: {f}")

inputs = a.upstream / "config/inputs.json"
data = json.loads(inputs.read_text())
data["source_root"] = str(a.game.resolve())
inputs.write_text(json.dumps(data, indent=2) + "\n")

modules = a.upstream / "config/modules.json"
data = json.loads(modules.read_text())
for m in data["modules"]:
    if m["name"] in ("msvcr80", "msvcp80"):
        m["source"] = str(a.crt.resolve() / (m["name"] + ".dll"))
modules.write_text(json.dumps(data, indent=2) + "\n")

patch = here / "patches/upstream-kernel32-formatmessagew.patch"
git = ["git", "-C", str(a.upstream), "apply"]
if subprocess.run(git + ["--reverse", "--check", str(patch)], capture_output=True).returncode == 0:
    print("host patch already applied")
else:
    subprocess.run(git + [str(patch)], check=True)
print("done: now lift the game in the upstream clone (python tools/lift_ut3.py)")
