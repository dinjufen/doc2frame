//! The page change is a prefix of the entering slide, not a build step.
use super::*;
use deckcraft_render::{Image,composite_transition,transition_frame,render_transition,uses_slide_parts};
use std::cell::RefCell;
pub struct Crossing {
    pub span:i64,
    previous:usize,
    pair:RefCell<Option<(Image,Image)>>,
}
impl Crossing{
    pub fn new(previous:usize,span:i64)->Self{
        Self{span,previous,pair:RefCell::new(None)}
    }
    pub fn draw(&self,doc:&Presentation,i:usize,t:i64,opts:&RenderOpts)->Option<Image>{
        let tr=doc.slides.get(i)?.transition.as_ref()?;
        let (kind,opt)=(tr.kind.as_str(),tr.option.as_str());
        let progress=if self.span<=0{1.}else{(t as f64/self.span as f64).clamp(0.,1.)};
        let base=RenderOpts{size:opts.size,scale:opts.scale,offset:opts.offset,..Default::default()};
        if self.previous+1==i&&(kind=="morph"||uses_slide_parts(kind,opt)){
            return Some(render_transition(doc,i,progress,&base));
        }
        let mut pair=self.pair.borrow_mut();
        if pair.as_ref().is_none_or(|(_,b)|Some((b.width,b.height))!=opts.size){
            *pair=Some((render_slide(doc,self.previous,&base),render_slide(doc,i,opts)));
        }
        let (old,new)=pair.as_ref()?;
        let layers=transition_frame(kind,opt,progress,doc.slide_size.width/doc.slide_size.height.max(1.));
        rectangles(old,new,&layers).or_else(||Some(composite_transition(Some(old),new,None,&layers)))
    }
}
// Axis-aligned, unscaled layers can copy spans without tessellating every
// quad. Other effects retain the renderer's perspective mesh path.
fn rectangles(old:&Image,new:&Image,layers:&[deckcraft_anim::Layer])->Option<Image>{
    use deckcraft_anim::Source;
    let (w,h)=(new.width as usize,new.height as usize);
    let mut result=Image{width:new.width,height:new.height,pixels:vec![0;new.pixels.len()]};
    for l in layers{
        let src=match l.source{Source::Old=>old,Source::New=>new,_=>return None};
        let [[x,y],[r,t],[u,b],[v,q]]=l.quad;
        if t!=y||u!=r||v!=x||q!=b||x>=r||y>=b{return None;}
        let [x0,y0,x1,y1]=l.src;
        if l.uv!=[[x0,y0],[x1,y0],[x1,y1],[x0,y1]]||(x1-x0-r+x).abs()>1e-6||(y1-y0-b+y).abs()>1e-6{return None;}
        let px=|z:f64,n:usize|(z*n as f64).round() as isize;
        let dx=px(x0-x,w);let dy=px(y0-y,h);
        let left=px(x,w).max(0).max(-dx);
        let right=px(r,w).min(w as isize).min(w as isize-dx);
        let top=px(y,h).max(0).max(-dy);
        let bottom=px(b,h).min(h as isize).min(h as isize-dy);
        if left>=right||top>=bottom{continue;}
        let [a,c,d,e]=l.fade;
        let width=(right-left) as usize;
        let alpha=|f:f64|(256.*l.alpha*f).round().clamp(0.,256.) as u16;
        // Fade belongs to the full quad. A clipped gradient must not restart at
        // the viewport edge when an entering or leaving layer is partly offscreen.
        let tx=|j:usize|(((left as f64+j as f64+0.5)/w as f64-x)/(r-x)).clamp(0.,1.);
        let ty=|row:isize|(((row as f64+0.5)/h as f64-y)/(b-y)).clamp(0.,1.);
        let xmask=if a==e&&c==d&&a!=c{Some((0..width).map(|j|alpha(a+(c-a)*tx(j))).collect::<Vec<_>>())}else{None};
        if xmask.is_none()&&(a!=c||d!=e){return None;}
        for row in top..bottom{
            let begin=(row as usize*w+left as usize)*4;
            let from=((row+dy) as usize*w+(left+dx) as usize)*4;
            let out=&mut result.pixels[begin..begin+width*4];
            let input=&src.pixels[from..from+width*4];
            let k=alpha(a+(e-a)*ty(row));
            if let Some(mask)=&xmask{
                for ((p,s),&k) in out.chunks_exact_mut(4).zip(input.chunks_exact(4)).zip(mask){
                    for i in 0..4{p[i]=((s[i] as u16*k+p[i] as u16*(256-k)+128)>>8) as u8;}
                }
            }else if k==256{out.copy_from_slice(input);}
            else if k>0{for (p,s) in out.iter_mut().zip(input){*p=((*s as u16*k+*p as u16*(256-k)+128)>>8) as u8;}}
        }
    }
    Some(result)
}

#[cfg(test)]
#[test]
fn cropped_transition_uses_original_fade(){
    use deckcraft_anim::{Layer,Source};
    let image=Image{width:4,height:1,pixels:vec![255;16]};
    let mut l=Layer::rect(Source::New,[0.,0.,1.,1.],[-0.5,0.,0.5,1.],1.);
    l.fade=[0.,1.,1.,0.];
    let out=rectangles(&image,&image,&[l]).unwrap();
    assert_eq!([out.pixels[0],out.pixels[4],out.pixels[8]],[159,223,0]);
}
