"""Direct PDFium integration parity for all three PDF sampling factors.
Run in a separate process with pypdfium2 5.16.1, numpy and Pillow.
Arguments: corpus directory, SDK PNG directory from pdf_regression.py.
"""
import ctypes as c
import math
from pathlib import Path
import sys
import numpy as np
import pypdfium2 as pdf
from PIL import Image

root, output = map(Path, sys.argv[1:3])
raw = pdf.raw


def direct(page, size, factor):
    w, h = page.get_size()
    width, height = (v * factor for v in size)
    scale = min(width/w, height/h)
    bitmap = pdf.PdfBitmap.new_native(width, height, raw.FPDFBitmap_BGRA)
    try:
        bitmap.fill_rect((255, 255, 255, 255), 0, 0, width, height)
        x = math.floor(max(0, width-w*scale)/2)
        y = max(0, height-h*scale)/2
        matrix = raw.FS_MATRIX(scale, 0, 0, scale, x, y)
        clip = raw.FS_RECTF(0, 0, width, height)
        raw.FPDF_RenderPageBitmapWithMatrix(bitmap, page, c.byref(matrix), c.byref(clip), raw.FPDF_ANNOT)
        pixels = np.asarray(bitmap.to_pil().convert('RGB'))
        if factor == 1:
            return pixels
        sums = np.zeros((size[1],size[0],3), dtype=np.uint16)
        for y in range(factor):
            for x in range(factor):
                sums += pixels[y::factor, x::factor]
        return ((sums + factor*factor//2)//(factor*factor)).astype('uint8')
    finally:
        bitmap.close()


total = 0
for path in sorted(root.glob('samples/*.pdf')) + sorted(root.glob('ref/*.pdf')):
    doc = pdf.PdfDocument(path)
    try:
        for i in range(len(doc)):
            page = doc[i]
            try:
                for factor in (1, 2, 3):
                    suffix = '' if factor==1 else str(factor)
                    with Image.open(output/f'{path.stem}-{i+1}-sdk{suffix}.png') as image:
                        actual = np.asarray(image.convert('RGB'))
                        expected = direct(page, image.size, factor)
                    assert np.array_equal(expected, actual), (path.name, i+1, factor)
                    total += 1
            finally:
                page.close()
    finally:
        doc.close()
    print(path.stem, total, flush=True)
assert total == 123
print('Direct PDFium matched all', total, 'images')
