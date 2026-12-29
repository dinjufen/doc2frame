//! Fallback for texture-filled glyphs. Project the dominant colour axis onto
//! the line gradient. Preserve alpha and leave explicit native gradients intact.
use deckcraft_model::{ColorRef,Fill,Rgba,Presentation,Shape,ShapeKind,style::{Gradient,GradientShape,GradientStop}};

fn projected(p:&deckcraft_model::style::PictureFill,doc:&Presentation)->Option<Fill>{
    profile(&doc.media(p.media)?.data,p)
}
pub fn profile(bytes:&[u8],p:&deckcraft_model::style::PictureFill)->Option<Fill>{
    let img=deckcraft_render::decode_image(bytes)?;
    let (w,h)=img.dimensions();
    if w==0 || h==0{return None;}
    let sample=|x:usize,y:usize|{
        let i=|t:usize,n:u32,l:f64,r:f64| ((l+(1.-l-r)*t as f64/16.).clamp(0.,1.)*(n-1) as f64).round() as u32;
        img.get_pixel(i(x,w,p.crop[0],p.crop[2]),i(y,h,p.crop[1],p.crop[3])).0
    };
    let axis=|vertical:bool|{
        let mut stops=Vec::new();
        let mut energy=0.;
        let mut prev=[0.;4];
        for i in 0..17{
            let mut col=[0.;4];
            for j in 0..17{
                let rgb=if vertical{sample(j,i)}else{sample(i,j)};
                for k in 0..4{col[k]+=rgb[k] as f64/17.;}
            }
            if i>0{for k in 0..4{energy+=(col[k]-prev[k]).abs();}}
            prev=col;
            let c=Rgba::rgba(col[0].round() as u8,col[1].round() as u8,col[2].round() as u8,(col[3]*p.alpha.unwrap_or(1.)).round() as u8);
            stops.push(GradientStop{pos:i as f64/16.,color:ColorRef::rgb(c)});
        }
        (energy,stops)
    };
    let a=axis(false);let b=axis(true);
    let (angle,stops)=if a.0>b.0{(0.,a.1)}else{(90.,b.1)};
    Some(Fill::Gradient(Gradient{stops,shape:GradientShape::Linear{angle,scaled:false},flip:None,tile:[0.;4],rotate_with_shape:true}))
}
pub fn fix(shape:&mut Shape,doc:&Presentation){
    if let ShapeKind::Group{children,..}=&mut shape.kind{for c in children{fix(c,doc);}}
    if let Some(t)=&mut shape.text{
        for p in &mut t.paragraphs{
            for r in p.runs.iter_mut().map(|r|&mut r.props).chain(std::iter::once(&mut p.def_props)){
                match &mut r.fill {
                    Some(Fill::Picture(pic))=>if let Some(fill)=projected(pic,doc){r.fill=Some(fill);},
                    Some(Fill::Gradient(g))=>g.stops.sort_by(|a,b|a.pos.total_cmp(&b.pos)),
                    _=>{}
                }
            }
        }
    }
}
