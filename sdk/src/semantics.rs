//! Read the timing fields lost by DeckCraft's normalized animation list.
use super::*;
use std::{collections::HashMap,io::{Cursor,Read}};
use roxmltree::{Document,Node};
#[derive(Default,Clone,Copy)]
pub struct Spec {pub offset:i64,pub times:u32,pub pages:u32}
#[derive(Default)]
pub struct Meta {
    pub chart_paths:Vec<(u32,usize,String)>,
    pub chart_paints:Vec<(u32,usize,deckcraft_model::Fill)>,
    pub ramps:HashMap<u32,Vec<((f64,f64),(f64,f64))>>,
    pub axis_scale:HashMap<u32,Vec<(f64,f64)>>,
    pub sine_width:Vec<u32>,
    pub diagrams:Vec<u32>,
    pub recovered: HashMap<u32, diagrams::Diagram>,
    pub inherited:Vec<u32>,
    pub text_fx:HashMap<(u32,u32),visual::TextFx>,
    pub clips: HashMap<u32,Spec>,
    pub commands: HashMap<(u32,u32),Vec<Spec>>,
    pub clicks: HashMap<u32,(u32,u32)>,
}
fn tag(n:Node<'_,'_>,s:&str)->bool { n.is_element() && n.tag_name().name()==s }
fn target(n:Node<'_,'_>)->Option<u32>{
    n.descendants().find(|x|tag(*x,"spTgt"))?.attribute("spid")?.parse().ok()
}
fn times(s:&str)->u32 {
    if s=="indefinite"{u32::MAX}else{s.parse::<u32>().unwrap_or(1000).div_ceil(1000).max(1)}
}
fn parse(s:&str)->Meta{
    let mut m=Meta::default();
    let Ok(d)=Document::parse(s) else{return m};
    visual::read(&d,&mut m);
    let ramp=|n:Node<'_,'_>|{
        let pct=|key:&str|n.attribute(key).and_then(|v|{
            let (num,den)=v.strip_suffix('%').map_or((v,100000.),|p|(p,100.));
            let x=num.parse::<f64>().ok()?/den;
            x.is_finite().then(||x.clamp(0.,1.))
        }).unwrap_or(0.);
        (pct("accel"),pct("decel"))
    };
    for n in d.descendants().filter(|n|n.attribute("presetClass")==Some("path")){
        for motion in n.descendants().filter(|a|tag(*a,"animMotion") &&
            a.ancestors().find(|p|p.attribute("presetClass")==Some("path"))==Some(n)){
            if let Some(id)=target(motion)
            && let Some(child)=motion.descendants().find(|a|tag(*a,"cTn")){
            m.ramps.entry(id).or_default().push((ramp(n),ramp(child)));
            }
        }
    }
    for node in d.descendants().filter(|x|tag(*x,"cMediaNode")){
        let Some(id)=target(node) else{continue};
        let spec=m.clips.entry(id).or_default();
        spec.pages=node.attribute("numSld").and_then(|s|s.parse().ok()).unwrap_or(1);
        if let Some(v)=node.children().find(|x|tag(*x,"cTn")).and_then(|x|x.attribute("repeatCount")){spec.times=times(v);}
    }
    for cmd in d.descendants().filter(|x|tag(*x,"cmd")){
        let Some(id)=target(cmd) else{continue};
        let op=cmd.attribute("cmd").unwrap_or("");
        let mut spec=Spec::default();
        if let Some(v)=op.strip_prefix("playFrom(").and_then(|v|v.strip_suffix(')')).and_then(|v|v.parse::<f64>().ok()){
            spec.offset=(v.clamp(0.,864000.)*1e6).round() as i64;
        }
        if let Some(v)=cmd.descendants().chain(cmd.ancestors()).find_map(|x|x.attribute("repeatCount")){
            spec.times=times(v);
        }
        let click=cmd.ancestors().find(|x|x.attribute("nodeType")==Some("interactiveSeq"))
            .and_then(|x|x.descendants().find(|a|a.attribute("evt")==Some("onClick"))).and_then(target).unwrap_or(0);
        if click!=0 {
            let action=match op {"togglePause"=>2,"pause"=>3,"stop"=>4,_=>1};
            m.clicks.entry(click).or_insert((id,action));
        }
        m.commands.entry((click,id)).or_default().push(spec);
    }
    m
}
pub fn load(data:&[u8],n:usize)->Vec<Meta>{
    let mut pages:Vec<Meta>=(0..n).map(|_|Meta::default()).collect();
    let Ok(mut z)=zip::ZipArchive::new(Cursor::new(data)) else{return pages};
    let mut read=|name:&str|->Option<String>{
        let mut f=z.by_name(name).ok()?;
        if f.size()>32*1024*1024{return None;}
        let mut text=String::new();
        f.read_to_string(&mut text).ok()?;
        Some(text)
    };
    let Some(pres)=read("ppt/presentation.xml") else{return pages};
    let Some(rels)=read("ppt/_rels/presentation.xml.rels") else{return pages};
    let (Ok(p),Ok(r))=(Document::parse(&pres),Document::parse(&rels)) else{return pages};
    let links:HashMap<_,_>=r.descendants().filter_map(|x|Some((x.attribute("Id")?,x.attribute("Target")?))).collect();
    for (i,node) in p.descendants().filter(|x|tag(*x,"sldId")&&x.parent().is_some_and(|p|tag(p,"sldIdLst"))).take(n).enumerate(){
        let Some(rel)=node.attributes().find(|a|a.name()=="id"&&a.namespace().is_some()) else{continue};
        let Some(name)=links.get(rel.value()) else{continue};
        let part=if name.starts_with('/') {name[1..].to_string()}else{format!("ppt/{name}")};
        if let Some(text)=read(&part){pages[i]=parse(&text);
            if text.contains(":chart"){pages[i].chart_paths=crate::chart_paint::resolve(&text,&part,&mut read);}
            if !pages[i].diagrams.is_empty(){pages[i].recovered=diagrams::read(&text,&part,&mut read);}}
    }
    crate::chart_paint::recover(&mut z,&mut pages);
    pages
}
pub fn track(c:&Core,id:u32,delay:i64,trigger:u32,index:usize)->Option<Track>{
    let i=c.show.slide;
    let shape=deckcraft_model::find_shape(&c.doc.slides[i].shapes,ShapeId(id))?;
    let ShapeKind::Media(mc)=&shape.kind else{return None};
    let item=c.doc.media(mc.media)?;
    if item.data.is_empty()||item.link.is_some(){return None}
    let src=&c.meta[i];
    let common=src.clips.get(&id).copied().unwrap_or_default();
    let spec=src.commands.get(&(trigger,id)).and_then(|v|v.get(index)).copied().unwrap_or_default();
    let times=if mc.loop_play{u32::MAX}else{common.times.max(spec.times).max(1)};
    let pages=if mc.play_across_slides && common.pages<2{999}else{common.pages.max(1)};
    Some(Track{id,video:mc.video as u32,delay,bytes:item.data.as_ptr(),len:item.data.len(),
        begin:spec.offset.max(mc.trim_start_ms as i64*1000),tail:mc.trim_end_ms as i64*1000,times,pages})
}
pub fn click(c:&Core,id:u32)->Option<(u32,u32)>{
    let i=c.show.slide;
    if let Some(pair)=c.meta[i].clicks.get(&id){return Some(*pair);}
    if c.tl.trigger_steps(ShapeId(id))>0{return Some((id,0));}
    let sh=deckcraft_model::find_shape(&c.doc.slides[i].shapes,ShapeId(id))?;
    if matches!(sh.kind,ShapeKind::Media(_)){Some((id,2))}else{None}
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn core_hit(h:*mut std::ffi::c_void,w:u32,height:u32,x:f64,y:f64,shape:*mut u32,target:*mut u32,action:*mut u32)->i32{
    guarded(||{
        let c=unsafe{&*h.cast::<Core>()};
        let z=c.doc.slide_size;
        let scale=(w as f64/z.width).min(height as f64/z.height);
        let px=(x-w as f64/2.)/scale+z.width/2.;
        let py=(y-height as f64/2.)/scale+z.height/2.;
        let mut id=unsafe{*shape};
        if id==0{
            for s in c.doc.slides[c.show.slide].shapes.iter().rev(){
                if s.hidden||click(c,s.id.0).is_none(){continue;}
                if let Some(b)=s.xfrm{
                    let (sn,cs)=b.rot.to_radians().sin_cos();
                    let dx=px-b.x-b.w/2.;let dy=py-b.y-b.h/2.;
                    if (cs*dx+sn*dy).abs()<=b.w/2.&&(-sn*dx+cs*dy).abs()<=b.h/2.{id=s.id.0;break;}
                }
            }
        }
        let Some((to,op))=click(c,id) else{return -1};
        unsafe{*shape=id;*target=to;*action=op;}
        0
    })
}

#[cfg(test)]
#[test]
fn path_ramps_keep_each_child(){
    let m=parse(r#"<cTn presetClass="path" accel="25%">
      <animMotion><cTn decel="30000"/><spTgt spid="4"/></animMotion>
      <animMotion><cTn accel="40%"/><spTgt spid="4"/></animMotion>
    </cTn>"#);
    assert_eq!(m.ramps[&4],vec![((0.25,0.),(0.,0.3)),((0.25,0.),(0.4,0.))]);
}
