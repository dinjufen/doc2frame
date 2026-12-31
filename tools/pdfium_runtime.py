"""Fetch only the locked Windows PDFium binary and notices. No wheel code runs."""
import hashlib
import io
from pathlib import Path
import sys
import urllib.request
import zipfile

URL = "https://files.pythonhosted.org/packages/27/50/73023b28115d518e2e6a5b8f55e597bc6f64302bedc0fb80abb90fbe2e1c/pypdfium2-5.16.1-py3-none-win_amd64.whl"
WHEEL = "90e3484ee3eec10daddf2d1509e7d7bd06e845437b76941e870720633df13391"
DLL = "8ce04d95762c702e1ca4ad22dc32cb3fbc196db80d77dfc9b5682059cb127eaa"
NAME = "doc2frame-pdfium.dll"

def install(folder, data):
    if hashlib.sha256(data).hexdigest() != WHEEL:
        raise ValueError("unexpected PDFium wheel")
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        dll = archive.read("pypdfium2_raw/pdfium.dll")
        if hashlib.sha256(dll).hexdigest() != DLL:
            raise ValueError("unexpected PDFium DLL")
        folder.mkdir(parents=True, exist_ok=True)
        for key in archive.namelist():
            if "/licenses/" in key and not key.endswith("/"):
                target = folder / "pdfium-notices" / key.split("/licenses/")[1]
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(archive.read(key))
        (folder / NAME).write_bytes(dll)

if __name__ == "__main__":
    data = Path(sys.argv[1]).read_bytes() if len(sys.argv)>1 else urllib.request.urlopen(URL, timeout=90).read()
    install(Path(__file__).resolve().parents[1] / "sdk/bin", data)
