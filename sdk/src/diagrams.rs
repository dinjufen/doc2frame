//! Native editable-shape fallback for diagrams without cached drawing shapes.
use deckcraft_model::{Shape,ShapeId,ShapeKind,Xfrm,Geom,Fill,ColorRef,Rgba,SchemeSlot,TextBody,text::{Anchor,Align,Bullet}};
use roxmltree::Document;
use std::collections::HashMap;
#[derive(Default)]
pub struct Diagram{
    tree:Vec<(String,usize,Option<usize>)>,
    accent:Option<usize>,
    layout:String, reverse:bool, colorful:bool, background:Option<Rgba>, nodes:Vec<(String,Vec<String>)>,
}
fn parse(xml:&str)->Option<Diagram>{
    let d=Document::parse(xml).ok()?;
    let mut result=Diagram::default();
    let mut root=None;
    let mut text=HashMap::new();
    let mut links:HashMap<&str,Vec<(usize,&str)>>=HashMap::new();
    for n in d.descendants().filter(|n|n.is_element()){
        match n.tag_name().name(){
            "pt" if n.attribute("type")==Some("doc")=>root=n.attribute("modelId"),
            "pt" if matches!(n.attribute("type"),None|Some("node"|"asst"))=>{
                let mut lines=Vec::new();
                for p in n.descendants().filter(|e|e.has_tag_name("p")){
                    let line=p.descendants().filter(|e|e.has_tag_name("t")).filter_map(|t|t.text()).collect::<String>();
                    if !line.is_empty(){lines.push(line);}
                }
                text.insert(n.attribute("modelId")?,lines.join("\n"));
                if text.len()>256{return None;}
            },
            "cxn" if n.attribute("type").unwrap_or("parOf")=="parOf"=>{
                links.entry(n.attribute("srcId")?).or_default().push((n.attribute("srcOrd").and_then(|v|v.parse().ok()).unwrap_or(0),n.attribute("destId")?));
            }
            "prSet" if n.attribute("loTypeId").is_some()=>{
                result.layout=n.attribute("loTypeId")?.rsplit('/').next()?.into();
                result.accent=n.attribute("csTypeId").and_then(|id|id.rsplit('/').next()?.strip_prefix("accent")?.split('_').next()?.parse().ok());
                result.colorful=n.attribute("csTypeId").unwrap_or("").contains("colorful");
            }
            "dir" if n.attribute("val")==Some("rev")=>result.reverse=true,
            "srgbClr" if n.ancestors().any(|p|p.has_tag_name("bg"))=>{
                let v=u32::from_str_radix(n.attribute("val")?,16).ok()?;
                result.background=Some(Rgba::rgba((v>>16) as u8,(v>>8) as u8,v as u8,255));
            }
            _=>{}
        }
    }
    for a in links.values_mut(){a.sort_by_key(|e|e.0);}
    if result.layout=="orgChart1"{
        let mut next=std::collections::VecDeque::from([(root?,None,0)]);
        while let Some((parent,index,level))=next.pop_front(){
            if let Some(list)=links.get(parent){
                for &(_,key) in list{
                    if let Some(title)=text.remove(key){
                        let current=result.tree.len();
                        result.tree.push((title,level,index));
                        next.push_back((key,Some(current),level+1));
                    }
                }
            }
        }
        return (!result.tree.is_empty()).then_some(result);
    }
    for &(_,id) in links.get(root?)?{
        let Some(label)=text.remove(id) else{continue};
        let mut kids=Vec::new();
        let mut stack=vec![(id,0)];
        while let Some((key,depth))=stack.pop(){
            if depth>0{
                let Some(s)=text.remove(key) else{continue};
                kids.push(format!("{}{}","  ".repeat(depth.min(6)-1),s));
            }
            if let Some(list)=links.get(key){stack.extend(list.iter().rev().map(|e|(e.1,depth+1)));}
        }
        result.nodes.push((label,kids));
    }
    // A radial diagram stores the spokes as children of the central node.
    if result.layout=="radial3" && result.nodes.len()==1 {
        let spokes=std::mem::take(&mut result.nodes[0].1);
        result.nodes.extend(spokes.into_iter().map(|s|(s.trim_start().to_owned(),Vec::new())));
    }
    (!result.nodes.is_empty()).then_some(result)
}
pub fn read(slide:&str,part:&str,mut load:impl FnMut(&str)->Option<String>)->HashMap<u32,Diagram>{
    let mut out=HashMap::new();
    let Some((dir,file))=part.rsplit_once('/') else{return out};
    let Some(xml)=load(&format!("{dir}/_rels/{file}.rels")) else{return out};
    let (Ok(doc),Ok(rel))=(Document::parse(slide),Document::parse(&xml)) else{return out};
    for frame in doc.descendants().filter(|n|n.has_tag_name("graphicFrame")).take(256){
        let Some(id)=frame.descendants().find(|n|n.has_tag_name("cNvPr")).and_then(|n|n.attribute("id")?.parse().ok()) else{continue};
        let Some(dm)=frame.descendants().find(|n|n.has_tag_name("relIds")).and_then(|n|n.attributes().find(|a|a.name()=="dm")).map(|a|a.value()) else{continue};
        let Some(path)=rel.descendants().find(|n|n.attribute("Id")==Some(dm)&&n.attribute("TargetMode")!=Some("External")).and_then(|n|n.attribute("Target")) else{continue};
        let name=if let Some(p)=path.strip_prefix("../"){format!("ppt/{p}")}else{path.trim_start_matches('/').into()};
        if name.starts_with("ppt/diagrams/")&&let Some(data)=load(&name)&&let Some(diagram)=parse(&data){out.insert(id,diagram);}
    }
    out
}
fn solid(color:ColorRef)->Fill{Fill::Solid{color}}
fn tile(id:u32,r:Xfrm,kind:&str,fill:ColorRef,label:&str,size:f64)->Shape{
    let mut t=TextBody::from_text(label);
    t.body.anchor=Some(Anchor::Middle);t.body.inset_l=Some(1.);t.body.inset_r=Some(1.);
    t.body.inset_t=Some(0.);t.body.inset_b=Some(0.);
    for p in &mut t.paragraphs{
        p.props.align=Some(Align::Center);p.props.bullet=Some(Bullet::None);
        for run in &mut p.runs{
            run.props.font=Some("+mn-lt".into());run.props.size=Some(size);
            run.props.fill=Some(solid(ColorRef::rgb(Rgba::rgba(255,255,255,255))));
        }
    }
    Shape{id:ShapeId(id),xfrm:Some(r),geom:Geom::Preset{name:kind.into(),adj:vec![]},
        fill:Some(solid(fill)),text:(!label.is_empty()).then_some(t),..Default::default()}
}
pub fn recover(sp:&mut Shape,d:&Diagram){
    // A single cached hierarchy box can carry stale drawing coordinates after resize.
    if d.layout=="hierarchy2" && d.nodes.len()==1 && d.nodes[0].1.is_empty()
        && let ShapeKind::Group{children,child}=&mut sp.kind
        && children.len()==1 && children[0].text.is_some()
        && let Some(frame)=&sp.xfrm && frame.w>0. && frame.h>0. && child.w>0. && child.h>0.
        && let Some(b)=&mut children[0].xfrm {
        let fit=frame.w.min(frame.h*2.);
        let width=fit*child.w/frame.w;
        let height=fit*0.5*child.h/frame.h;
        b.x=child.x+(child.w-width)*0.5;
        b.y=child.y+(child.h-height)*0.5;
        b.w=width;b.h=height;
        return;
    }
    if !matches!(&sp.kind,ShapeKind::Opaque{preview:None,..})&&!matches!(&sp.kind,ShapeKind::Group{children,..} if children.is_empty()){return;}
    let Some(r)=&sp.xfrm else{return};
    let (w,h)=(r.w,r.h);
    if w<=0.||h<=0.{return;}
    let mut parts=vec![];
    let count=d.nodes.len();
    let n=count as f64;
    let mut insert=|b:Xfrm,g:&str,color:ColorRef,s:&str,sz:f64|{
        parts.push(tile(0xe0000000+parts.len() as u32,b,g,color,s,sz.clamp(4.,65.)));
    };
    if let Some(bg)=d.background{insert(Xfrm::new(0.,0.,w,h),"rect",ColorRef::rgb(bg),"",1.);}
    let blue=ColorRef::scheme(SchemeSlot::Accent1);
    let light=ColorRef::rgb(Rgba::rgba(205,217,236,255));
    if d.layout=="lProcess2" && count>0 {
        // Horizontal list. Keep each heading and its subordinate labels together.
        let width=w/(n+0.08*(n-1.));
        for (i,(title,children)) in d.nodes.iter().enumerate(){
            let col=if d.reverse{count-i-1}else{i};
            let label=std::iter::once(title.as_str()).chain(children.iter().map(String::as_str)).collect::<Vec<_>>().join("\n");
            // Estimate mixed-script width in ems; reserve one line per subordinate.
            let longest=label.lines().map(|l|l.chars().map(|c|if c.is_ascii_whitespace(){0.3}else if c.is_ascii(){0.55}else{1.0}).sum::<f64>()).fold(1.,f64::max);
            let em=(h*0.17).min(h/(label.lines().count().max(1) as f64*1.28+0.25)).min((width-2.)*0.95/longest).clamp(4.,40.);
            let mut item=tile(0xe0000000+parts.len() as u32,Xfrm::new(col as f64*width*1.08,0.,width,h),"roundRect",ColorRef::rgb(Rgba::rgba(208,216,232,255)),&label,em);
            if let Some(t)=&mut item.text {
                t.body.anchor=Some(Anchor::Top);
                t.body.inset_t=Some(em*0.22);
                for p in &mut t.paragraphs{for run in &mut p.runs{run.props.fill=Some(solid(ColorRef::rgb(Rgba::BLACK)));}}
            }
            parts.push(item);
        }
        sp.kind=ShapeKind::Group{children:parts,child:Xfrm::new(0.,0.,w,h)};
        return;
    }
    if d.layout=="vList2" && count>0 {
        // Uniform vertical list with a 10% gap. Preserve cached drawing geometry above.
        let height=(w/15.).min(h/(1.1*n-0.1));
        let slots=[SchemeSlot::Accent1,SchemeSlot::Accent2,SchemeSlot::Accent3,SchemeSlot::Accent4,SchemeSlot::Accent5,SchemeSlot::Accent6];
        let top=(h-height*(1.1*n-0.1))*0.5;
        for (i,(label,kids)) in d.nodes.iter().enumerate(){
            let text=std::iter::once(label.as_str()).chain(kids.iter().map(String::as_str)).collect::<Vec<_>>().join("\n");
            let slot=if d.colorful {i%6} else {d.accent.unwrap_or(1).saturating_sub(1).min(5)};
            insert(Xfrm::new(0.,top+i as f64*height*1.1,w,height),"roundRect",ColorRef::scheme(slots[slot]),&text,height*0.5);
        }
        for child in parts.iter_mut().rev().take(count) {
            if let Some(t)=&mut child.text {
                t.body.inset_l=Some(height*0.15);t.body.inset_r=Some(height*0.15);
                t.body.autofit=Some(deckcraft_model::text::AutoFit::Shrink{font_scale:Some(1.),line_reduction:0.});
                for p in &mut t.paragraphs{p.props.align=Some(if d.reverse{Align::Right}else{Align::Left});}
            }
        }
        sp.kind=ShapeKind::Group{children:parts,child:Xfrm::new(0.,0.,w,h)};
        return;
    }
    if d.layout=="orgChart1"{
        // Reserve space bottom-up. Leaf teams hang vertically below their manager.
        let n=d.tree.len();
        let mut children=vec![Vec::new();n];
        let mut roots=Vec::new();
        for (i,(_,_,parent)) in d.tree.iter().enumerate(){
            if let Some(p)=parent{children[*p].push(i);}else{roots.push(i);}
        }
        let mut widths=vec![1_f64;n];
        let mut hanging=vec![false;n];
        for i in (0..n).rev(){
            let kids=&children[i];
            if kids.is_empty(){continue;}
            hanging[i]=kids.iter().all(|&k|children[k].is_empty());
            widths[i]=if hanging[i]{1.25}else{kids.iter().map(|&k|widths[k]).sum::<f64>()+0.25*(kids.len()-1) as f64};
        }
        let total=roots.iter().map(|&i|widths[i]+0.25).sum::<f64>()-0.25;
        let mut centers=vec![(0.,0.);n];
        let mut left=-total/2.;
        for i in roots{centers[i].0=left+widths[i]*0.5;left+=widths[i]+0.25;}
        for i in 0..n{
            let (x,y)=centers[i];
            left=x-widths[i]*0.5;
            for (j,&k) in children[i].iter().enumerate(){
                centers[k]=if hanging[i]{(x+0.25,y+0.72*(j+1) as f64)}else{(left+widths[k]*0.5,y+0.72)};
                left+=widths[k]+0.25;
            }
        }
        let depth=centers.iter().map(|p|p.1).fold(0.,f64::max);
        let bw=(w/total).min(h/(depth+0.5));
        let bh=bw*0.5;
        for (x,y) in &mut centers{*x=w/2.+*x*bw;*y=h/2.+(*y-depth/2.)*bw;}
        for ((_,_,parent),&(x,y)) in d.tree.iter().zip(&centers){
            if let Some(index)=parent{
                let (px,py)=centers[*index];
                if hanging[*index]{
                    let stem=px-bw*0.4;
                    insert(Xfrm::new(stem,py,1.2,y-py),"rect",blue.clone(),"",1.);
                    insert(Xfrm::new(stem,y,x-stem,1.2),"rect",blue.clone(),"",1.);
                    continue;
                }
                let mid=(py+y)*0.5;
                for line in [Xfrm::new(px-0.6,py,1.2,mid-py),Xfrm::new(px.min(x)-0.6,mid-0.6,(px-x).abs()+1.2,1.2),Xfrm::new(x-0.6,mid,1.2,y-mid)]{
                    insert(line,"rect",blue.clone(),"",1.);
                }
            }

        }
        for ((label,_,_),(x,y)) in d.tree.iter().zip(centers){
            insert(Xfrm::new(x-bw/2.,y-bh/2.,bw,bh),"rect",blue.clone(),label,(bh*0.78).min(bw*1.8/label.chars().count().max(1) as f64));
        }
    }
    if d.layout=="radial3" && count>1 {
        let spokes=count-1;
        let step=std::f64::consts::TAU/spokes as f64;
        // Fit the envelope of the actual spoke angles, keeping a small border.
        let mut span=[-0.5_f64,0.5,-0.5,0.5];
        for idx in 0..spokes {
            let angle=idx as f64*step;
            let x=0.675*angle.sin();
            let y=-0.675*angle.cos();
            span=[span[0].min(x-0.25),span[1].max(x+0.25),span[2].min(y-0.25),span[3].max(y+0.25)];
        }
        let diameter=0.90*(w/(span[1]-span[0])).min(h/(span[3]-span[2]));
        let radius=diameter*0.675;
        let outer=(diameter*0.5).min(1.9*radius*(0.5*step.min(std::f64::consts::PI)).sin());
        let mut low=-diameter/2.;
        let mut high=diameter/2.;
        for i in 0..spokes {
            let y=-radius*(i as f64*step).cos();
            low=low.min(y-outer/2.);high=high.max(y+outer/2.);
        }
        let cy=(h-high-low)/2.;
        let mut fill=blue.clone();
        fill.mods.push(deckcraft_model::ColorTransform::Tint(68000));
        for (i,(label,_)) in d.nodes.iter().enumerate(){
            let theta=(i as f64-1.)*step*if d.reverse{-1.}else{1.};
            let (r,diam)=if i==0{(0.,diameter)}else{(radius,outer)};
            let b=Xfrm::new((w-diam)/2.+r*theta.sin(),cy-diam/2.-r*theta.cos(),diam,diam);
            let width=label.lines().map(|line|line.chars().map(|c|if c.is_ascii(){0.55}else{1.}).sum::<f64>()).fold(1.,f64::max);
            let lines=label.lines().count().max(1) as f64;
            insert(b,"ellipse",fill.clone(),label,(outer*0.55).min(diam*0.82/width).min(diam*0.65/lines));
        }
        for part in parts.iter_mut().rev().take(count){
            part.line=Some(deckcraft_model::Line::solid(ColorRef::rgb(Rgba::rgba(255,255,255,255)),1.));
            if let Some(t)=&mut part.text{for p in &mut t.paragraphs{for r in &mut p.runs{r.props.fill=Some(solid(ColorRef::rgb(Rgba::BLACK)));}}}
        }
        sp.kind=ShapeKind::Group{children:parts,child:Xfrm::new(0.,0.,w,h)};
        return;
    }
    let mut cols=1;
    let mut bh=0.;
    for c in 1..=count{
        let rows=count.div_ceil(c);
        let height=(h/(rows as f64*1.2-0.2)).min(w/(c as f64*1.85-0.18));
        if height>bh{cols=c;bh=height;}
    }
    let rows=count.div_ceil(cols);
    if d.layout=="hProcess9"{insert(Xfrm::new(0.07*w,0.,0.86*w,h),"rightArrow",light.clone(),"",1.);}
    for (i,(s,kids)) in d.nodes.iter().enumerate(){
        let x=i as f64;
        let mut text=s.clone();
        if !kids.is_empty(){text.push_str("\n• ");text.push_str(&kids.join("\n• "));}
        let mut color=blue.clone();
        let mut g="rect";
        let b=match d.layout.as_str(){
            "hProcess"|"hProcess2"|"basicProcess"=>{
                let step=w/n;
                let width=step*0.78;
                let height=(width*0.72).min(h);
                let col=if d.reverse{n-x-1.}else{x};
                if i+1<count{
                    let arrow_x=if d.reverse{col*step-0.09*step}else{(col+1.)*step-0.09*step};
                    insert(Xfrm::new(arrow_x,h*0.5-height*0.16,0.18*step,height*0.32),
                        if d.reverse{"leftArrow"}else{"rightArrow"},light.clone(),"",1.);
                }
                Xfrm::new(col*step+step*0.11,(h-height)*0.5,width,height)
            }
            "default"=>{
                let row=i/cols;
                let items=(count-row*cols).min(cols);
                let col=if d.reverse{items-1-i%cols}else{i%cols};
                Xfrm::new(w*0.5+((col as f64-items as f64*0.5)*1.85+0.09)*bh,
                    h*0.5+((row as f64-rows as f64*0.5)*1.2+0.1)*bh,1.67*bh,bh)
            }
            "process3"=>{
                let step=w/(n-0.25);
                let size=step*0.62;
                let ht=(h*0.53).min(size/1.5);
                insert(Xfrm::new(x*step,(h-ht*1.9)/2.,size,ht),"roundRect",blue.clone(),s,ht*0.28);
                let mut pale=light.clone();
                pale.mods.push(deckcraft_model::ColorTransform::Tint(30000));
                let body=Xfrm::new(x*step+size*0.2,(h-ht*0.7)/2.,size,ht*1.3);
                insert(body,"roundRect",pale,&kids.join("\n"),ht*0.27);
                continue
            }
            "vProcess5"=>{g="roundRect";let step=h/(n-0.18);Xfrm::new(0.15*w*x/(n-1.).max(1.),step*x,w*0.85,step*0.82)}
            "hProcess9"|"chevron1"=>{
                let step=w/n;
                let ht=h.min(step*if d.layout=="chevron1"{0.42}else{0.8});
                g=if d.layout=="chevron1"{"chevron"}else{"roundRect"};
                Xfrm::new(step*x+step*0.03,(h-ht)/2.,step*0.94,ht)
            }
            "hList1"|"pList2"=>{
                let step=w/n;let a=step*0.05;
                let head=h*0.26;
                let y=if d.layout=="pList2"{h*0.42}else{0.};
                if d.colorful{
                    let slots=[SchemeSlot::Accent2,SchemeSlot::Accent3,SchemeSlot::Accent4,SchemeSlot::Accent5,SchemeSlot::Accent6,SchemeSlot::Accent1];
                    color=ColorRef::scheme(slots[i%6]);
                }
                if d.layout=="hList1" && d.colorful {
                    let width=w/(n+(n-1.)/9.);
                    let height=h.min(width*1.8);
                    let top=(h-height)/2.;
                    let left=if d.reverse{n-x-1.}else{x}*width*10./9.;
                    let header=height*0.22;
                    let mut pale=color.clone();
                    pale.mods.push(deckcraft_model::ColorTransform::Tint(31000));
                    pale.mods.push(deckcraft_model::ColorTransform::Shade(90000));
                    insert(Xfrm::new(left,top+header,width,height-header),"rect",pale,&kids.join("\n"),18_f64.min(width*1.5/kids.iter().map(|v|v.chars().count()).max().unwrap_or(1).max(1) as f64));
                    insert(Xfrm::new(left,top,width,header),"rect",color,s,18_f64.min(header*0.7).min(width*1.6/s.chars().count().max(1) as f64));
                    continue;
                }
                let lower=d.layout=="pList2";
                let mut pale=color.clone();pale.mods.push(deckcraft_model::ColorTransform::Tint(20000));
                insert(Xfrm::new(step*x+a,if lower{0.}else{head},step-2.*a,if lower{y}else{h-head}),"roundRect",if d.colorful{pale}else{light.clone()},"",1.);
                g="roundRect";
                Xfrm::new(x*step+a,y,step-2.*a,if lower{h-y}else{head})
            }
            "cycle2"|"radial3"=>{
                let center=d.layout=="radial3";let j=usize::from(center);
                let ang=(x-j as f64)*std::f64::consts::TAU/(count-j).max(1) as f64;
                let size=h.min(w);let rad=size*0.38;
                let dia=(size*0.30).min(rad*5./(count-j).max(1) as f64);
                let delta=if center&&i==0{0.}else{rad};
                g="ellipse";Xfrm::new((w-dia)/2.+delta*ang.sin(),(h-dia)/2.-delta*ang.cos(),dia,dia)
            }
            _=>return,
        };
        let limit=text.lines().map(|l|l.chars().map(|c|if c as u32>=0x2e80{2usize}else{1}).sum::<usize>()).max().unwrap_or(1).max(1) as f64;
        let size=(b.h*0.75/text.lines().count().max(1) as f64).min(b.w*1.8/limit).min(52.);
        insert(b,g,color,&text,size);
    }
    if d.layout=="process3"{
        for part in parts.iter_mut().skip(1).step_by(2){
            part.line=Some(deckcraft_model::Line::solid(blue.clone(),1.));
            if let Some(t)=&mut part.text{for p in &mut t.paragraphs{for r in &mut p.runs{r.props.fill=Some(solid(ColorRef::rgb(Rgba::BLACK)));}}}
        }
    }
    sp.kind=ShapeKind::Group{children:parts,child:Xfrm::new(0.,0.,w,h)};
}
#[cfg(test)]
mod tests{
    use super::*;
    #[test]
    fn radial_respects_reverse(){
        let center=|reverse|{
            let mut s=Shape{kind:ShapeKind::Group{children:vec![],child:Xfrm::new(0.,0.,300.,300.)},xfrm:Some(Xfrm::new(0.,0.,300.,300.)),..Default::default()};
            let d=Diagram{layout:"radial3".into(),reverse,nodes:(0..5).map(|i|(format!("节点 {i}"),vec![])).collect(),..Default::default()};
            recover(&mut s,&d);
            let ShapeKind::Group{children,..}=s.kind else{panic!()};
            let b=children[2].xfrm.as_ref().unwrap();b.x+b.w/2.
        };
        assert!(center(false)>150. && center(true)<150.);
    }
    #[test]
    fn fit_multiline_list(){
        let mut shape=Shape{kind:ShapeKind::Group{children:vec![],child:Xfrm::new(0.,0.,112.,100.)},xfrm:Some(Xfrm::new(0.,0.,112.,100.)),..Default::default()};
        let d=Diagram{layout:"lProcess2".into(),nodes:vec![("混合 ABC 年度指标测试".into(),vec!["研发成本".into();8])],..Default::default()};
        recover(&mut shape,&d);
        let ShapeKind::Group{children,..}=shape.kind else{panic!()};
        let text=children[0].text.as_ref().unwrap();
        assert!(text.paragraphs[0].runs[0].props.size.unwrap()<=100./(9.*1.28));
        assert_eq!(text.text().matches("研发成本").count(),8);
    }
    #[test]
    fn mirrored_process_connects_three_nodes(){
        let mut shape=Shape{kind:ShapeKind::Group{children:vec![],child:Xfrm::new(0.,0.,450.,300.)},xfrm:Some(Xfrm::new(0.,0.,450.,300.)),..Default::default()};
        let d=Diagram{layout:"basicProcess".into(),reverse:true,nodes:(0..3).map(|i|(format!("业务 {i}"),vec![])).collect(),..Default::default()};
        recover(&mut shape,&d);
        let ShapeKind::Group{children,..}=shape.kind else{panic!()};
        let cards:Vec<_>=children.iter().filter(|c|c.text.is_some()).collect();
        assert_eq!(cards.len(),3);
        assert_eq!(children.len(),5);
        assert!(cards[0].xfrm.as_ref().unwrap().x>cards[2].xfrm.as_ref().unwrap().x);
        assert!(children.iter().all(|c|c.xfrm.as_ref().is_some_and(|b|b.x>=0.&&b.x+b.w<=450.)));
    }
    #[test]
    fn vertical_cards_have_uniform_gaps(){
        let mut shape=Shape{kind:ShapeKind::Group{children:vec![],child:Xfrm::new(0.,0.,450.,300.)},xfrm:Some(Xfrm::new(0.,0.,450.,300.)),..Default::default()};
        let d=Diagram{layout:"vList2".into(),nodes:(0..5).map(|i|(format!("业务 {i}"),vec![])).collect(),..Default::default()};
        recover(&mut shape,&d);
        let ShapeKind::Group{children,..}=shape.kind else{panic!()};
        assert_eq!(children.len(),5);
        for (i,c) in children.iter().enumerate(){
            let b=c.xfrm.as_ref().unwrap();
            assert_eq!(b.h,30.);
            assert!((b.y-(69.+33.*i as f64)).abs()<0.001);
            assert_eq!(c.text.as_ref().unwrap().text(),format!("业务 {i}"));
        }
    }
}
