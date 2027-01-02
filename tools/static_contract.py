"""Isolated Windows package checks. No external documents or Python wheels."""
import ctypes as c
import json
from pathlib import Path
import sys
import zipfile


def fixture(path):
    base = "http://schemas.openxmlformats.org"
    p = base + "/presentationml/2006/main"
    a = base + "/drawingml/2006/main"
    r = base + "/officeDocument/2006/relationships"
    rel = base + "/package/2006/relationships"
    def relationship(kind, target):
        return f'<Relationships xmlns="{rel}"><Relationship Id="rId1" Type="{r}/{kind}" Target="{target}"/></Relationships>'
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("[Content_Types].xml", f"""<Types xmlns="{base}/package/2006/content-types">
          <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
          <Default Extension="xml" ContentType="application/xml"/>
          <Override PartName="/ppt/presentation.xml" ContentType="application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml"/>
          <Override PartName="/ppt/slides/slide1.xml" ContentType="application/vnd.openxmlformats-officedocument.presentationml.slide+xml"/>
        </Types>""")
        z.writestr("_rels/.rels", relationship("officeDocument","ppt/presentation.xml"))
        z.writestr("ppt/_rels/presentation.xml.rels", relationship("slide","slides/slide1.xml"))
        z.writestr("ppt/presentation.xml", f"""<p:presentation xmlns:p="{p}" xmlns:r="{r}">
          <p:sldIdLst><p:sldId id="256" r:id="rId1"/></p:sldIdLst>
          <p:sldSz cx="12192000" cy="6858000"/><p:notesSz cx="6858000" cy="9144000"/>
        </p:presentation>""")
        z.writestr("ppt/slides/slide1.xml", f"""<p:sld xmlns:p="{p}" xmlns:a="{a}"><p:cSld>
          <p:bg><p:bgPr><a:solidFill><a:srgbClr val="00FF00"/></a:solidFill></p:bgPr></p:bg>
          <p:spTree><p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr>
          <p:grpSpPr/></p:spTree></p:cSld></p:sld>""")


class Config(c.Structure):
    _fields_ = [('fields',c.c_uint32*5),('user_callbacks',c.c_void_p*4)]


def test(folder):
    assert c.sizeof(Config)==56
    path = folder / '静态.PPTX'
    fixture(path)
    name = str(path).encode()
    dll = c.CDLL(str(folder / 'decksdk.dll'))
    meta = Path(__file__).resolve().parents[1] / 'sdk/notices'
    legacy = json.loads((meta/'abi-v1.json').read_text())['exports']
    legacy += json.loads((meta/'rc2b-abi.json').read_text())['additional']
    frozen = json.loads((meta/'rc3-abi.json').read_text())['ordinals']
    assert len(frozen) == len(set(frozen)) == 43
    assert frozen[:len(legacy)] == sorted(legacy)
    for i, symbol in enumerate(frozen,1):
        assert c.cast(dll[i],c.c_void_p).value == c.cast(dll[symbol],c.c_void_p).value, symbol
    doc, player = c.c_void_p(), c.c_void_p()
    dll.d2f_close.restype = None
    assert dll.d2f_open(name,c.byref(doc))==0
    config=Config((56,1,160,90,30))
    assert dll.ds_create(c.byref(config),c.byref(player))==0
    try:
        assert dll.ds_open(player,name)==0
        size=160*90*4
        x,y=c.create_string_buffer(size),c.create_string_buffer(size)
        assert dll.d2f_render_page(doc,1,160,90,0,x,c.c_size_t(size))==0
        assert dll.ds_render_page(player,1,160,90,y,c.c_size_t(size))==0
        assert x.raw==y.raw and x.raw[:4]==bytes([0,255,0,255])
    finally:
        dll.d2f_close(doc)
        assert dll.ds_destroy(player)==0
    for lib in ['avformat-62','avcodec-62','avutil-60','swresample-6','swscale-9','doc2frame-pdfium']:
        assert not c.windll.kernel32.GetModuleHandleW(lib+'.dll'), lib
    print('All 43 RC3 ordinals and static PPTX checks passed without PDF or media imports')


if __name__=='__main__':
    if not __debug__:
        raise RuntimeError("Run tests without -O")
    test(Path(sys.argv[1]).resolve())
