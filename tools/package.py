"""Build the integration ZIP from an allowlist. Never archive the build tree."""
from pathlib import Path
import pdfium_runtime as pdfium
import argparse, hashlib, json, os, re, zipfile
os.chdir(Path(__file__).resolve().parents[1])
parser = argparse.ArgumentParser()
parser.add_argument("--runtime", type=Path, help="Prevalidated SDK root with bin/ and lib/")
root = Path("sdk")
runtime = parser.parse_args().runtime or root
version = Path("VERSION").read_text().strip()
assert re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:-[a-z0-9.]+)?", version)
title = f"doc2frame-{version}-windows-x64-integration"
dest = Path("dist", title + ".zip")
dest.parent.mkdir(exist_ok=True)
files = {}
for k in ["README.md", "README.en.md", "CHANGELOG.md", "ROADMAP.md", "ACCEPTANCE.md", "LICENSE", "THIRD-PARTY.md", "VERSION"]:
    files[k] = Path(k).read_bytes()
for k in ["bin/decksdk.dll","bin/"+pdfium.NAME,"bin/DeckPreview.exe","bin/deck-font.exe","lib/decksdk.lib",
          "Cargo.lock","dependencies.json"]:
    files[k] = ((runtime if k.startswith(("bin/","lib/")) else root)/k).read_bytes()
for folder in ["include","lib/cmake","examples/consumer","notices","bin/fonts"]:
    for f in (root/folder).rglob("*"):
        if f.is_file():
            assert not f.is_symlink()
            files[f.relative_to(root).as_posix()] = f.read_bytes()
if hashlib.sha256(files["bin/"+pdfium.NAME]).hexdigest() != pdfium.DLL:
    raise ValueError("unapproved PDFium build")
notices = runtime/"bin/pdfium-notices"
for f in notices.rglob("*"):
    if f.is_file() and not f.is_symlink():
        files[f.relative_to(runtime).as_posix()] = f.read_bytes()
assert "bin/pdfium-notices/BUILD_LICENSES/pdfium.txt" in files
assert all(("d2f_"+name).encode() in files["bin/decksdk.dll"]
           for name in ("open","close","render_page","aspect","goto","next","prev","info","release_pdfium","set_pdf_sampling","version"))
inventory = json.loads(files["dependencies.json"])
for item in inventory:
    if item["package"] == "deckcore":
        item["texts"] = ["LICENSE"]
    assert item["texts"] and all(any(k==p or k.startswith(p+'/') for k in files) for p in item["texts"]), item
inventory.append(dict(package="PDFium",version="161.0.8216.0", sha256=pdfium.DLL, license="BSD-3-Clause AND LicenseRef-PDFium-ThirdParty",
                      repository="https://pdfium.googlesource.com/pdfium/",
                      source=pdfium.URL, texts=["bin/pdfium-notices"]))
abi = json.loads(files["notices/rc2b-abi.json"])
abi["additional"] += ["d2f_"+s for s in ("aspect","close","goto","info","next","open","prev","release_pdfium","render_page","set_pdf_sampling","version")]
frozen = json.loads(files["notices/rc3-abi.json"])["ordinals"]
exports = json.loads(files["notices/abi-v1.json"])["exports"] + abi["additional"]
if sorted(exports) != sorted(frozen):
    raise ValueError("C ABI inventory differs from RC3")
abi["ordinals"] = frozen
abi["dll"] = hashlib.sha256(files["bin/decksdk.dll"]).hexdigest()
files["notices/current-abi.json"] = json.dumps(abi,indent=2).encode()
files["dependencies.json"] = json.dumps(inventory,indent=2).encode()
allowed = {"bin/decksdk.dll","bin/"+pdfium.NAME,"bin/DeckPreview.exe","bin/deck-font.exe","lib/decksdk.lib"}
for k,b in files.items():
    if b.startswith((b"MZ",b"!<arch>")) or k.lower().endswith((".exe",".lib",".dll",".exp",".pdb",".obj",".a",".so",".zip",".tar",".gz",".pptx",".mp4")):
        if k not in allowed:
            raise ValueError(f"unapproved binary: {k}")
assert files["bin/decksdk.dll"].startswith(b"MZ")
assert all(name.encode() in files["bin/decksdk.dll"] for name in json.loads(files["notices/media-runtime.json"])["shared"])
sha = lambda b: hashlib.sha256(b).hexdigest()
files["SHA256.json"] = json.dumps({k:sha(v) for k,v in sorted(files.items())},indent=2).encode()
with zipfile.ZipFile(dest,"w") as archive:
    for k,b in sorted(files.items()):
        archive.writestr(zipfile.ZipInfo(title+"/"+k),b,zipfile.ZIP_DEFLATED,compresslevel=5)
with zipfile.ZipFile(dest) as archive:
    assert len(archive.namelist()) == len(files)
    for k,h in json.loads(archive.read(title+"/SHA256.json")).items():
        assert sha(archive.read(title+"/"+k)) == h
print(sha(dest.read_bytes()), dest.name)

