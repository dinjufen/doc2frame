//! Optional host-supplied grayscale glyph rasterization. The context lives for one frame.
use super::{Affine,Rect,RenderContext,paint,peniko};
use std::{cell::Cell,sync::Arc};
pub trait Raster {
    fn draw(&mut self,id:u32,bytes:&[u8],index:u32,gid:u32,em:f32,x:f32,y:f32,flags:u32,bounds:&mut [i32;4],mask:&mut [u8;16384])->bool;
}
struct Frame{raster:Box<dyn Raster>,mode:u32}
thread_local!{static FRAME:Cell<Option<Frame>>=const{Cell::new(None)};}
pub struct Scope(Option<Frame>,std::marker::PhantomData<std::rc::Rc<()>>);
pub fn start(mode:u32,raster:Box<dyn Raster>)->Scope{
    Scope(FRAME.with(|s|s.replace(Some(Frame{raster,mode}))),Default::default())
}
impl Drop for Scope{fn drop(&mut self){FRAME.with(|s|s.set(self.0.take()));}}
pub(super) fn draw(ctx:&mut RenderContext,run:&deckcraft_text::GlyphRun,gid:u32,at:Affine,alpha:f64)->bool{

    let [a,b,c,d,x,y]=at.as_coeffs();
    let em=run.size*a;
    if b.abs()+c.abs()+(a-d).abs()>0.00001 || !(7.0..=80.).contains(&em) || !x.is_finite() || !y.is_finite(){return false;}
    let bytes=run.face.data();
    if bytes.len()>32<<20{return false;}
    FRAME.with(|slot|{
        let Some(mut f)=slot.take() else{return false};
        let mode=f.mode;
        if mode==0 || (mode&16!=0 && (!(14.0..=21.).contains(&em) || em.round()==16. || run.fake_bold || run.face.weight>500. || run.face.family!="Microsoft YaHei")){slot.set(Some(f));return false;}
        let mut bounds=[0i32;4];let mut mask=[0u8;128*128];
        let fx=if mode&4!=0{(x*3.).round()/3.}else{x};
        let fy=if mode&8!=0{y.round()}else{y};
        let ok=f.raster.draw(run.face.id(),bytes,run.face.index(),gid,em as f32,
            (fx-fx.floor()) as f32,(fy-fy.floor()) as f32,mode&2|run.fake_bold as u32,&mut bounds,&mut mask);
        slot.set(Some(f));
        let [l,t,w,h]=bounds;
        if !ok||!(1..=128).contains(&w)||!(1..=128).contains(&h){return false;}
        let color=run.color;
        let data=mask[..(w*h) as usize].iter().map(|px|{
            let cov=*px as f64/255.;
            let a=(cov*color.a as f64*alpha.clamp(0.,1.)).round() as u8;
            let mul=|v:u8|((v as u32*a as u32+127)/255) as u8;
            vello_cpu::color::PremulRgba8{r:mul(color.r),g:mul(color.g),b:mul(color.b),a}
        }).collect();
        let pm=Arc::new(vello_cpu::Pixmap::from_parts(data,w as _,h as _));
        let img=vello_cpu::Image{image:vello_cpu::ImageSource::Pixmap(pm),sampler:peniko::ImageSampler{quality:peniko::ImageQuality::Low,..Default::default()}};
        let (x,y)=(fx.floor()+l as f64,fy.floor()+t as f64);
        paint::draw_image(ctx,&img,w as f64,h as f64,Rect::new(x,y,x+w as f64,y+h as f64),Affine::IDENTITY,1.);
        true
    })
}
