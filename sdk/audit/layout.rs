//! Read-only inspector. Use the same loader, font registry and layout pass as the SDK.
use super::*;
use deckcraft_model::{Shape,resolve};
use deckcraft_render::{place_slide,PlacedText};
use deckcraft_geom::{Affine,Rect};
use serde_json::{json,Value};
fn bounds(r:Rect)->[f64;4]{[r.x0,r.y0,r.width(),r.height()]}
fn add_text(obj:&mut Value,t:&PlacedText){
    let layout=&t.layout;
    let mut rows=Vec::new();
    let paragraphs:Vec<Vec<char>>=t.body.paragraphs.iter().map(|p|p.text().chars().collect()).collect();
    for line in &layout.lines{
        let Some(chars)=paragraphs.get(line.para) else{continue};
        let text:String=chars.iter().skip(line.start).take(line.end.saturating_sub(line.start)).collect();
        if text.trim().is_empty(){continue;}
        let rect=t.transform.transform_rect_bbox(Rect::new(line.extent.0,line.top,line.extent.1,line.bottom));
        let mut fonts=Vec::new();
        for r in layout.runs.iter().filter(|r|r.para==line.para&&r.chars.1>line.start&&r.chars.0<line.end&&r.alpha>0.){
            let f=json!([r.face.family,r.size]);
            if !fonts.contains(&f){fonts.push(f);}
        }
        rows.push(json!({"text":text,"box":bounds(rect),"para":line.para,"start":line.start,
            "font":fonts.first().map(|f|&f[0]),"size":fonts.first().map(|f|&f[1]),"fonts":fonts,
            "baseline":(t.transform*deckcraft_geom::Point::new(line.extent.0,line.baseline)).y}));
    }
    obj["text"]=json!(t.body.text());obj["lines"]=json!(rows);obj["overflow"]=json!(layout.overflow);
    obj["scale"]=json!(layout.font_scale);obj["reduction"]=json!(layout.line_reduction);
}
fn page(doc:&Presentation,index:usize)->Value{
    let slide=&doc.slides[index];
    let ctx=resolve::Ctx::for_slide(doc,slide).unwrap();
    let drawn=place_slide(doc,index);
    let mut objects=Vec::new();
    let mut owners=Vec::new();
    // Placement emits master text first, followed by slide shapes in depth-first paint order.
    // Walk the same tree for the owner indices, including non-empty table cells.
    fn visit(ctx:&resolve::Ctx,s:&Shape,m:Affine,depth:usize,
        objects:&mut Vec<Value>,owners:&mut Vec<usize>,parent:Option<String>){
        if depth>32||s.hidden{return;}
        let x=resolve::xfrm(ctx,s);
        if !x.is_finite(){return;}
        let tr=m*x.affine();
        let id=s.id.0.to_string();
        let kind=match &s.kind{
            ShapeKind::Group{..}=>"group",ShapeKind::Chart(_)=>"chart",ShapeKind::Media(_)=>"media",
            ShapeKind::Table(_)=>"table",ShapeKind::Connector{..}=>"line",ShapeKind::Picture{..}=>"image",
            ShapeKind::Opaque{..}=>"opaque",_=>"shape"};
        let own=objects.len();
        objects.push(json!({"id":id,"name":s.name,"parent":parent,"kind":kind,"lines":[],
            "box":bounds(tr.transform_rect_bbox(Rect::new(0.,0.,x.w,x.h)))}));
        match &s.kind{
            ShapeKind::Group{children,child}=>{
                let gm=m*deckcraft_geom::group_child_affine(&x,Rect::new(child.x,child.y,child.x+child.w,child.y+child.h));
                for c in children{visit(ctx,c,gm,depth+1,objects,owners,Some(id.clone()));}
            },
            ShapeKind::Table(t)=>{
                let heights=deckcraft_render::table_row_heights(ctx,t,&deckcraft_text::NoFields);
                for (r,c,rect) in deckcraft_render::table_cell_rects(t,&heights){
                    if t.cell(r,c).is_some_and(|cell|!cell.text.is_empty()){
                        owners.push(objects.len());
                        objects.push(json!({"id":format!("{}/{}/{}",id,r+1,c+1),"parent":id,
                            "box":bounds(tr.transform_rect_bbox(rect)),"kind":"cell","lines":[]}));
                    }
                }
            },
            ShapeKind::Chart(_)|ShapeKind::Ink{..}=>{},
            _=>if s.text.as_ref().is_some_and(|b|!b.is_empty()){owners.push(own);}
        }
    }
    for s in &slide.shapes{visit(&ctx,s,Affine::IDENTITY,0,&mut objects,&mut owners,None);}
    assert_eq!(objects.iter().filter(|o|o["kind"]!="cell").count(),drawn.shapes.len());
    for (o,s) in objects.iter_mut().filter(|o|o["kind"]!="cell").zip(&drawn.shapes){
        assert_eq!(o["id"],s.id.0.to_string());
        o["box"]=json!(bounds(s.rect));
    }
    let offset=drawn.texts.len().checked_sub(owners.len()).expect("unpaired text");
    for (i,placed) in owners.into_iter().zip(&drawn.texts[offset..]){add_text(&mut objects[i],placed);}
    json!({"objects":objects,"inherited_texts":offset})
}
pub fn extract(filename:&str,pages:&[usize])->Value{
    let path=std::ffi::CString::new(filename).unwrap();
    let core=unsafe{core_open(path.as_ptr(),std::env::var_os("DECK_AUDIT_ORIGINAL").is_some() as u32)};
    assert!(!core.is_null(),"SDK open failed");
    let c=unsafe{&*core.cast::<Core>()};
    let _scope=c.fonts.enter();
    let doc=&c.doc;
    let mut result=json!({"font_report":c.font_report,"w":doc.slide_size.width,"h":doc.slide_size.height,"pages":{}});
    for &n in pages{result["pages"][n.to_string()]=page(doc,n-1);}
    unsafe{core_free(core)};
    result
}
