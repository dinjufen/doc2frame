"""Two tiny pages with different orientations, no fonts or external assets."""
from pathlib import Path
import sys
doc = bytearray(b"%PDF-1.4\n")
objects = [
    b"<< /Type /Catalog /Pages 2 0 R >>",
    b"<< /Type /Pages /Kids [3 0 R 5 0 R] /Count 2 >>",
]
for i,color in enumerate([b"1 0 0",b"0 0 1"]):
    stream = color+b" rg 0 0 200 100 re f\n"
    objects += [
        b"<< /Type /Page /Parent 2 0 R /Resources << >> /MediaBox [0 0 200 100] /Rotate %d /Contents %d 0 R >>" % (90*i,4+2*i),
        b"<< /Length %d >>\nstream\n" % len(stream)+stream+b"endstream",
    ]
xref = bytearray(b"xref\n0 7\n0000000000 65535 f \n")
for i,obj in enumerate(objects,1):
    xref += b"%010d 00000 n \n" % len(doc)
    doc += b"%d 0 obj\n" % i+obj+b"\nendobj\n"
doc += xref+b"trailer\n<< /Size 7 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % len(doc)
Path(sys.argv[1]).write_bytes(doc)
