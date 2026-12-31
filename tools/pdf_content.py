"""Audit PDF text/objects with independent layout coordinates and Poppler references.

Local QA only. Needs PyMuPDF, Pillow, numpy, scipy, scikit-image and pdftoppm.
Run after pdf_regression.py. Arguments: corpus path, PNG directory, SDK DLL.
No text strings or absolute sample paths are written to the report.
"""
import ctypes as c
from collections import Counter
import io
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image, ImageChops, ImageFilter
import pymupdf
from scipy.ndimage import maximum_filter
from skimage.metrics import structural_similarity

root, output, dll = map(Path, sys.argv[1:4])


def score(a, b):
    return float(structural_similarity(np.asarray(a.convert('L')), np.asarray(b.convert('L')), data_range=255))


def low(im):
    return im.filter(ImageFilter.GaussianBlur(1.25))


def boxes(page):
    # Both text and path coordinates from MuPDF use the unrotated crop box.
    for block in page.get_text('rawdict', flags=0)['blocks']:
        for line in block.get('lines', []):
            yield 'line', line['bbox']
            for span in line['spans']:
                for char in span['chars']:
                    if char['c'].strip():
                        yield 'character', char['bbox']
    for entry in page.get_bboxlog():
        typ, box = entry[:2]
        if typ in ('fill-image','fill-shade','stroke-path','fill-path'):
            yield 'image' if typ == 'fill-image' else 'shape', box


def audit(page, ref, sdk):
    if ref.size != sdk.size:
        raise ValueError('canvas mismatch')
    w, h = ref.size
    mul = pymupdf.Matrix(w/page.rect.width, h/page.rect.height)
    transform = page.rotation_matrix * mul
    # Assess the visible composite, not hidden layers.
    src, dst = [np.asarray(im.convert('L'))<200 for im in (ref,sdk)]
    miss = src & ~maximum_filter(dst, 5)
    extra = dst & ~maximum_filter(src, 5)
    recall = 1 - int(miss.sum()) / max(int(src.sum()),1)
    precision = 1 - int(extra.sum()) / max(int(dst.sum()),1)
    counts, visible = Counter(), Counter()
    flags, differences = [], []
    for kind, box in boxes(page):
        counts[kind] += 1
        rect = pymupdf.Rect(box) * transform
        x,y = max(0,math.floor(rect.x0)), max(0,math.floor(rect.y0))
        r,b = min(w,math.ceil(rect.x1)), min(h,math.ceil(rect.y1))
        if x>=r or y>=b:
            continue
        ink = int(src[y:b,x:r].sum())
        if ink < 4:
            continue
        visible[kind] += 1
        lost = int(miss[y:b,x:r].sum())
        if lost >= 4 and lost >= .4 * ink:
            # Keep all disagreements, including font fallback with similar
            # ink weight. Only call it missing if the local ink mass collapsed.
            observed = int(dst[y:b,x:r].sum())
            differences.append([kind,x,y,r,b,ink,lost,observed])
            if observed * 2 < ink:
                flags.append(differences[-1])
    a,b = low(ref),low(sdk)
    mae = float(np.mean(np.asarray(ImageChops.difference(a,b))))
    return dict(raw=score(ref,sdk),low=score(a,b),rgb_mae=mae,recall=recall,precision=precision,
                counts=dict(counts),visible=dict(visible),flags=flags,differences=differences)


def render_reference(path, side, temp):
    prefix = temp/'ref'
    subprocess.run(['pdftoppm','-scale-to',str(side),'-png',str(path),str(prefix)],check=True)
    return sorted(temp.glob('ref-*.png'),key=lambda f:int(f.stem.split('-')[-1]))


def controls():
    sdk = c.CDLL(str(dll.resolve()))
    sdk.d2f_close.restype = None
    results = {}
    stamp = Image.new('RGB',(64,64),'#064869')
    stamp.paste('#ef7625',(5,12,43,38))
    data = io.BytesIO()
    stamp.save(data, format='PNG')
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work)
        def make(case):
            f = folder/f'{case}.pdf'
            with pymupdf.open() as doc:
                page=doc.new_page(width=540,height=360)
                x = 10 if case=='shift' else 0
                for i, char in enumerate('YEAR2026'):
                    if case!='character' or i!=2:
                        page.insert_text((32+i*26+x,54),char,fontsize=24)
                if case!='line':
                    page.insert_text((32+x,100),'季度营收 2026',fontname='china-s',fontsize=20)
                if case!='image':
                    page.insert_image((32+x,140,162+x,270),stream=data.getvalue())
                if case!='shape':
                    page.draw_rect((230+x,140,400+x,270),color=None,fill=(.15,.42,.25))
                page.draw_line((32+x,311),(450+x,311),color=(0,0,0),width=.5)
                doc.save(f)
            return f
        origin=make('clean')
        ref=Image.open(render_reference(origin,1080,folder)[0]).convert('RGB')
        ref.save(output/'control-ref.png')
        with pymupdf.open(origin) as doc:
            for case in ('clean','character','line','image','shape','shift'):
                path = origin if case=='clean' else make(case)
                handle=c.c_void_p()
                assert sdk.d2f_open(str(path).encode(),c.byref(handle))==0
                try:
                    buf=c.create_string_buffer(1080*720*4)
                    assert sdk.d2f_render_page(handle,1,1080,720,0,buf,c.c_size_t(len(buf)))==0
                    im=Image.frombytes('RGBA',ref.size,buf.raw).convert('RGB')
                    r=audit(doc[0],ref,im)
                    results[case]=r
                    im.save(output/f'control-{case}.png')
                finally:
                    sdk.d2f_close(handle)
        assert sdk.d2f_release_pdfium()==0
    return results


def main():
    rows=[]
    for f in sorted(root.glob('samples/*.pdf'))+sorted(root.glob('ref/*.pdf')):
        with pymupdf.open(f) as doc, tempfile.TemporaryDirectory() as temp:
            high=render_reference(f,3240,Path(temp))
            assert len(doc)==len(high)
            for i,page in enumerate(doc,1):
                key=f'{f.stem}-{i}'
                ref=Image.open(root/'pop'/f'{key}.png').convert('RGB')
                sdk=Image.open(output/f'{key}-sdk.png').convert('RGB')
                result=audit(page,ref,sdk)
                result.update(file=f.stem,page=i)
                hi=Image.open(high[i-1]).convert('RGB').resize(ref.size,Image.Resampling.LANCZOS)
                result.update(self_ssim=score(ref,hi),native_high=score(sdk,hi))
                ref.save(output/f'{key}-ref.png')
                hi.save(output/f'{key}-ref3.png')
                ImageChops.difference(ref,sdk).save(output/f'{key}-diff.png')
                for k in (2,3):
                    image=Image.open(output/f'{key}-sdk{k}.png').convert('RGB')
                    result[f'quality{k}']=score(image,hi)
                    if k==3:
                        ImageChops.difference(hi,image).save(output/f'{key}-diff3.png')
                rows.append(result)
        print(f.stem,len(rows),flush=True)
    controls_result = controls()
    (output/'audit.json').write_text(json.dumps(dict(pages=rows,controls=controls_result),indent=2))
    for k in ('self_ssim','raw','low','rgb_mae','recall','precision','native_high','quality2','quality3'):
        a=[r[k] for r in rows]
        print(k,np.mean(a),np.percentile(a,10),min(a),max(a))
    print('flags',[(r['file'],r['page'],len(r['flags'])) for r in rows if r['flags']])
    for case,r in controls_result.items():
        print(case, r['raw'], r['recall'], sorted({b[0] for b in r['flags']}))
    assert len(rows)==41
    assert min(r['low'] for r in rows)>=.93 and np.mean([r['low'] for r in rows])>=.985
    assert np.percentile([r['low'] for r in rows],10)>=.97
    assert all(r['rgb_mae']<=5 and min(r['recall'],r['precision'])>=.995 for r in rows)
    assert np.mean([r['quality3']-r['native_high'] for r in rows])>0
    assert not controls_result['clean']['flags'] and controls_result['clean']['recall']>=.995
    for name in ('character','line','image','shape'):
        assert any(box[0]==name for box in controls_result[name]['flags']),name
    assert controls_result['shift']['recall']<.995
    assert not any(r['differences'] for r in rows), 'inspect missing-content candidates'


if __name__=='__main__':
    main()
