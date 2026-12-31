"""Run against the isolated integration DLL, without FFmpeg on the search path.
Arguments: DLL, corpus directory (samples, ref, pop from prototype), output JSON, optional PNG directory.
Requires Pillow, numpy, scikit-image, psutil. Never loads Python PDFium bindings.
"""
import ctypes as c
import json
from pathlib import Path
import hashlib
import sys
import time
import psutil
import numpy as np
from PIL import Image
from skimage.metrics import structural_similarity

dll,root,dest=map(Path,sys.argv[1:4])
manifest=json.loads(Path(__file__).with_name('pdf_corpus.json').read_text())
for name,digest in manifest['files'].items():
    assert hashlib.sha256((root/name).read_bytes()).hexdigest()==digest, name
a=c.CDLL(str(dll.resolve()))
H=c.c_void_p
U=c.c_uint32
a.d2f_close.restype=None
a.d2f_render_page.argtypes=[H,U,U,U,U,H,c.c_size_t]
def check(rc):
    if rc:raise RuntimeError(rc)
def load(path):
    d=H()
    check(a.d2f_open(str(path).encode(),c.byref(d)))
    return d
def count(d):
    k,n,i=U(),U(),U()
    check(a.d2f_info(d,c.byref(k),c.byref(n),c.byref(i)))
    assert k.value==3 and i.value==1
    return n.value
def render(d,p,w,h,b):
    check(a.d2f_render_page(d,p,w,h,1,b,len(b)))
def modules():
    for name in ['avformat-62','avcodec-62','swscale-9','avutil-60','swresample-6']:
        assert not c.windll.kernel32.GetModuleHandleW(name+'.dll'),name
modules()

first=[];turn=[];thumb=[];images=[];quality={2:[],3:[]}
for path in sorted(root.glob('samples/*.pdf'))+sorted(root.glob('ref/*.pdf')):
    d=load(path)
    try:
        n=count(d)
        assert n==len(list((root/'pop').glob(path.stem+'-*.png')))
        dims=[]
        for i in range(1,n+1):
            ratio=c.c_double()
            check(a.d2f_aspect(d,i,c.byref(ratio)))
            w,h=Image.open(root/'pop'/f'{path.stem}-{i}.png').size
            assert abs(w/h-ratio.value)<0.004
            dims.append((w,h))
            buf=c.create_string_buffer(w*h*4)
            render(d,i,w,h,buf)
            rgb=Image.frombytes('RGBA',(w,h),buf.raw,'raw','BGRA').convert('RGB')

            ref=Image.open(root/'pop'/f'{path.stem}-{i}.png').convert('L')
            gray=rgb.convert('L').resize(ref.size,Image.Resampling.LANCZOS)
            s=structural_similarity(np.asarray(ref),np.asarray(gray),data_range=255)
            key=f'{path.stem}-{i}'
            images.append(dict(file=path.stem,page=i,ssim=float(s),previous=manifest['native'][key]))
            if len(sys.argv)>4:
                review=Path(sys.argv[4])
                review.mkdir(parents=True,exist_ok=True)
                rgb.save(review/f'{key}-sdk.png')
            for factor in (2,3):
                check(a.d2f_set_pdf_sampling(d,factor))
                start=time.perf_counter()
                render(d,i,w,h,buf)
                quality[factor].append((time.perf_counter()-start)*1000)
                if len(sys.argv)>4:
                    high=Image.frombytes('RGBA',(w,h),buf.raw,'raw','BGRA').convert('RGB')
                    high.save(review/f'{key}-sdk{factor}.png')
            check(a.d2f_set_pdf_sampling(d,1))
        assert count(d)==n
    finally:a.d2f_close(d)
    buf=c.create_string_buffer(1082**2*4)
    for iteration in range(30):
        start=time.perf_counter()
        d=load(path)
        try:
            assert count(d)==n
            for i,(w,h) in enumerate(dims,1):
                check(a.d2f_goto(d,i))
                render(d,0,w,h,buf)
                now=time.perf_counter()
                (first if i==1 else turn).append((now-start)*1000)
                start=now
            render(d,n,320,180,buf)
            thumb.append((time.perf_counter()-start)*1000)
        finally:a.d2f_close(d)
    modules()
    print(path.name,n,flush=True)
proc=psutil.Process()
memory=[];handles=[]
for i in range(500):
    d=load(root/'samples/quarter.pdf')
    try:
        for j in range(1,count(d)+1):render(d,j,764,1080,buf)
    finally:a.d2f_close(d)
    modules()
    memory.append(proc.memory_info().private/1048576)
    handles.append(proc.num_handles())
summary=dict(pages=len(images),quality_p95={str(k):float(np.percentile(v,95)) for k,v in quality.items()},
             ssim=np.mean([r['ssim'] for r in images]),p10=np.percentile([r['ssim'] for r in images],10),
             p95=[np.percentile(v,95) for v in (first,turn,thumb)],
             private_mib=[np.median(memory[50:100]),np.median(memory[-50:])],
             handles=[min(handles),max(handles)])
dest.write_text(json.dumps(dict(summary=summary,images=images,first=first,turn=turn,thumb=thumb,private=memory,handles=handles),indent=2))
print(json.dumps(summary))
check(a.d2f_release_pdfium())
assert not c.windll.kernel32.GetModuleHandleW('doc2frame-pdfium.dll')
assert len(images)==41 and len({r['file'] for r in images})==8, 'incomplete corpus'
assert all(r['ssim'] >= r['previous']-0.01 for r in images), 'page regression'
assert summary['ssim']>=.94 and summary['p10']>=.90 and min(r['ssim'] for r in images)>=.80
assert all(v<=budget for v,budget in zip(summary['p95'],[50,30,15])), 'page latency'
print('Native raw checks complete. Also run pdf_reference.py and pdf_content.py.')
