"""Compare two trusted integration ZIPs from the same doc2frame source revision.

Example: python tools/compare_packages.py dist/local.zip downloads/ci.zip
Run verify.ps1 as well to exercise the actual binaries.
"""
import hashlib
import json
from pathlib import Path
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
BUILD_OUTPUTS = {"bin/decksdk.dll", "bin/deck-font.exe", "bin/DeckPreview.exe", "lib/decksdk.lib"}
BINARIES = BUILD_OUTPUTS | {"bin/doc2frame-pdfium.dll"}
ABI = "notices/current-abi.json"


def inspect(path):
    prefix = "doc2frame-" + (ROOT / "VERSION").read_text().strip() + "-windows-x64-integration/"
    hashes = {}
    with zipfile.ZipFile(path) as archive:
        seen = set()
        for entry in archive.infolist():
            name = entry.filename.removeprefix(prefix)
            if (name == entry.filename or not name or name.casefold() in seen
                    or "\\" in name or ":" in name or any(p in ("", ".", "..") for p in name.split("/"))):
                raise ValueError(f"Invalid or duplicate package path: {entry.filename}")
            seen.add(name.casefold())
            data = archive.read(entry)
            if (data.startswith((b"MZ", b"!<arch>")) or
                    name.lower().endswith((".exe", ".dll", ".lib", ".obj", ".pdb", ".zip", ".pptx", ".ppt", ".mp4"))):
                if name not in BINARIES:
                    raise ValueError(f"Unexpected package payload: {name}")
            if name != "SHA256.json":
                hashes[name] = hashlib.sha256(data).hexdigest()
        if hashes != json.loads(archive.read(prefix + "SHA256.json")):
            raise ValueError(f"Manifest does not match all members of {path}")
        if not BINARIES.issubset(hashes):
            raise ValueError(f"Missing binaries in {path}")
        if archive.read(prefix + "VERSION") != (ROOT / "VERSION").read_bytes():
            raise ValueError(f"Version mismatch in {path}")
        abi = json.loads(archive.read(prefix + ABI))
        if abi.pop("dll") != hashes["bin/decksdk.dll"]:
            raise ValueError(f"Wrong SDK hash in {path}")
    return hashes, abi


def compare(reference, candidate):
    original, old_abi = inspect(reference)
    actual, new_abi = inspect(candidate)
    if original.keys() != actual.keys() or old_abi != new_abi:
        raise ValueError("Archive inventory or ABI changed")
    changed = {name for name in original if original[name] != actual[name]}
    unexpected = changed - BUILD_OUTPUTS - {ABI}
    if unexpected:
        raise ValueError(f"Unexpected payload changes: {sorted(unexpected)}")
    print(f"{len(actual)} payloads verified. Build differences: {sorted(changed)}")
    print("ZIP SHA-256", hashlib.sha256(candidate.read_bytes()).hexdigest())
    print("SDK SHA-256", actual["bin/decksdk.dll"])


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("Usage: compare_packages.py reference.zip candidate.zip")
    compare(*map(Path, sys.argv[1:]))
