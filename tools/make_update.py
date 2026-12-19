"""Makes the release's archives from dist/SA-COOP (run "python tools/build.py dist" first).

    python tools/make_update.py

dist/SA-COOP-update.zip: what update-coop.bat installs (package/coop/update-coop.ps1, checked against
dist/SA-COOP-update.zip.sha256, which goes on the release beside it). It holds every file of this edition's package
that differs from the original mod's package this edition's players first installed (BASE_TAG): the mod, the server,
the updater and whatever the original mod changed since. A player on any earlier release of this edition gets all of
it in one run, without the hundreds of MB of skins, voices and animations that stay the same.

dist/SA-COOP-hm.zip: the whole package for a new player (no launcher: the original's installs the original mod).
"""
import hashlib
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "dist" / "SA-COOP"
OUT = ROOT / "dist" / "SA-COOP-update.zip"
FULL = ROOT / "dist" / "SA-COOP-hm.zip"
BASE_REPO = "Karimov-Akbar/sa-coop"
BASE_TAG = "v0.3.5"  # the original release this edition's players installed first
BASE = ROOT / "dist" / "base" / BASE_TAG / "SA-COOP.zip"
SKIP = {"SA-COOP.exe"}  # the original mod's launcher


def sha(data):
    return hashlib.sha256(data).hexdigest()


def base_hashes():
    if not BASE.is_file():
        BASE.parent.mkdir(parents=True, exist_ok=True)
        print(f"downloading {BASE_REPO} {BASE_TAG}'s SA-COOP.zip")
        subprocess.run(["gh", "release", "download", BASE_TAG, "--repo", BASE_REPO, "-p", "SA-COOP.zip", "-D",
                        str(BASE.parent), "--clobber"], check=True)
    with zipfile.ZipFile(BASE) as z:
        return {i.filename: sha(z.read(i)) for i in z.infolist() if not i.is_dir()}


def write_zip(path, names):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name in names:
            z.write(SRC / name, name)
    digest = sha(path.read_bytes())
    (path.parent / (path.name + ".sha256")).write_text(f"{digest}  {path.name}\n", encoding="ascii")
    print(f"{path.relative_to(ROOT)}: {len(names)} files, {path.stat().st_size} bytes, sha256 {digest}")


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    if not SRC.is_dir():
        sys.exit("dist/SA-COOP is missing: run python tools/build.py dist")
    files = sorted(str(p.relative_to(SRC)).replace("\\", "/") for p in SRC.rglob("*") if p.is_file())
    files = [n for n in files if n not in SKIP]
    for need in ("coop.asi", "update-coop.bat", "coop/update-coop.ps1", "coop/coop-server.exe"):
        if need not in files:
            sys.exit(f"missing {need} in dist/SA-COOP")
    base = base_hashes()
    delta = [n for n in files if base.get(n) != sha((SRC / n).read_bytes())]
    write_zip(OUT, delta)
    for n in delta:
        print("  " + n)
    write_zip(FULL, files)


if __name__ == "__main__":
    main()
