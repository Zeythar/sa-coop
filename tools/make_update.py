"""Makes the release's update zip from dist/SA-COOP (run "python tools/build.py dist" first).

    python tools/make_update.py

dist/SA-COOP-update.zip holds what changes between our releases: the mod (coop.asi), the server, the licenses and the
updater itself. update-coop.bat installs it (package/coop/update-coop.ps1), checking dist/SA-COOP-update.zip.sha256,
which goes on the release beside it.
"""
import hashlib
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "dist" / "SA-COOP"
OUT = ROOT / "dist" / "SA-COOP-update.zip"
FILES = ["coop.asi", "update-coop.bat", "coop/coop-server.exe", "coop/update-coop.ps1"]


def main():
    if not SRC.is_dir():
        sys.exit("dist/SA-COOP is missing: run python tools/build.py dist")
    names = FILES + sorted(str(p.relative_to(SRC)).replace("\\", "/") for p in (SRC / "coop" / "licenses").glob("*"))
    with zipfile.ZipFile(OUT, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name in names:
            path = SRC / name
            if not path.is_file():
                sys.exit(f"missing {path}")
            z.write(path, name)
    digest = hashlib.sha256(OUT.read_bytes()).hexdigest()
    (OUT.parent / (OUT.name + ".sha256")).write_text(f"{digest}  {OUT.name}\n", encoding="ascii")
    print(f"{OUT.relative_to(ROOT)}: {OUT.stat().st_size} bytes, sha256 {digest}")
    for n in names:
        print("  " + n)


if __name__ == "__main__":
    main()
