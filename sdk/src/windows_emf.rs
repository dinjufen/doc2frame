//! Last resort for transparent Enhanced Metafile results on Windows.
use std::ffi::c_void;
use std::ptr::null_mut;

type Handle = *mut c_void;
#[repr(C)]
struct Startup { version: u32, debug: Handle, no_thread: i32, no_codecs: i32 }
#[link(name="gdi32")]
unsafe extern "system" {
    fn SetEnhMetaFileBits(size: u32, data: *const u8) -> Handle;
    fn DeleteEnhMetaFile(file: Handle) -> i32;
}
#[link(name="gdiplus")]
unsafe extern "system" {
    fn GdiplusStartup(token: *mut usize, input: *const Startup, output: Handle) -> i32;
    fn GdiplusShutdown(token: usize);
    fn GdipCreateMetafileFromEmf(file: Handle, own: i32, out: *mut Handle) -> i32;
    fn GdipCreateBitmapFromScan0(w:i32,h:i32,stride:i32,format:i32,pixels:*mut u8,out:*mut Handle) -> i32;
    fn GdipGetImageGraphicsContext(image: Handle, graphics: *mut Handle) -> i32;
    fn GdipDrawImageRectI(g:Handle,image:Handle,x:i32,y:i32,w:i32,h:i32) -> i32;
    fn GdipDeleteGraphics(g: Handle) -> i32;
    fn GdipDisposeImage(image: Handle) -> i32;
}

pub(super) fn draw(bytes:&[u8], w:i32, h:i32, px:&mut [u8]) {
    if bytes.len()>32<<20 || !(1..=8192).contains(&w) || !(1..=8192).contains(&h)
        || px.len()!=(4*w*h) as usize { return; }
    let mut token=0;
    let startup=Startup{version:1,debug:null_mut(),no_thread:0,no_codecs:1};
    let mut file=null_mut();
    let mut bitmap=null_mut();
    let mut graphics=null_mut();
    let mut drawn=false;
    // SAFETY: buffers live through disposal, stride is 4*w, each successful
    // allocation has exactly one cleanup in reverse dependency order.
    unsafe {
        if GdiplusStartup(&mut token,&startup,null_mut())!=0 { return; }
        let emf=SetEnhMetaFileBits(bytes.len() as u32,bytes.as_ptr());
        if !emf.is_null() {
            if GdipCreateMetafileFromEmf(emf,0,&mut file)==0 {
                // PixelFormat32bppARGB, straight alpha in BGRA memory order.
                if GdipCreateBitmapFromScan0(w,h,w*4,0x26200a,px.as_mut_ptr(),&mut bitmap)==0 {
                    if GdipGetImageGraphicsContext(bitmap,&mut graphics)==0 {
                        drawn=GdipDrawImageRectI(graphics,file,0,0,w,h)==0;
                        GdipDeleteGraphics(graphics);
                    }
                    GdipDisposeImage(bitmap);
                }
                GdipDisposeImage(file);
            }
            DeleteEnhMetaFile(emf);
        }
        GdiplusShutdown(token);
    }
    if drawn { for p in px.chunks_exact_mut(4) { p.swap(0,2); } } else { px.fill(0); }
}
