//! Recover internal picture relationships scoped to the chart, not the slide.
use std::{collections::HashMap,io::{Read,Cursor}};
use deckcraft_model::Fill;
use roxmltree::{Document,Node};
fn rel<'a>(doc:&'a Document<'_>,id:&str)->Option<&'a str>{
    doc.descendants().find(|n|n.attribute("Id")==Some(id)&&n.attribute("TargetMode")!=Some("External"))?.attribute("Target")
}
fn rid<'a>(n:Node<'a,'_>,key:&str)->Option<&'a str>{n.attributes().find(|a|a.name()==key).map(|a|a.value())}
pub fn resolve(slide:&str,part:&str,mut read:impl FnMut(&str)->Option<String>)->Vec<(u32,usize,String)>{
    let mut paths=vec![];
    let Some((dir,file))=part.rsplit_once('/') else{return paths};
    let Some(xml)=read(&format!("{dir}/_rels/{file}.rels")) else{return paths};
    let (Ok(doc),Ok(rels))=(Document::parse(slide),Document::parse(&xml))else{return paths};
    for frame in doc.descendants().filter(|n|n.has_tag_name("graphicFrame")).take(128){
        let Some(id)=frame.descendants().find(|n|n.has_tag_name("cNvPr")).and_then(|n|n.attribute("id")?.parse().ok()) else{continue};
        let Some(refid)=frame.descendants().find(|n|n.has_tag_name("chart")).and_then(|n|rid(n,"id")) else{continue};
        let Some(file)=rel(&rels,refid).and_then(|s|s.strip_prefix("../charts/").or_else(||s.strip_prefix("/ppt/charts/"))).filter(|s|!s.contains('/')) else{continue};
        let Some(chart)=read(&format!("ppt/charts/{file}")) else{continue};
        let Some(rx)=read(&format!("ppt/charts/_rels/{file}.rels"))else{continue};
        let (Ok(c),Ok(r))=(Document::parse(&chart),Document::parse(&rx))else{continue};
        for (i,series) in c.descendants().filter(|n|n.has_tag_name("ser")).take(256).enumerate(){
            let Some(sp)=series.children().find(|n|n.has_tag_name("spPr")) else{continue};
            let Some(blip)=sp.children().find(|n|n.has_tag_name("blipFill")).and_then(|n|n.children().find(|b|b.has_tag_name("blip"))) else{continue};
            if let Some(p)=rid(blip,"embed").and_then(|id|rel(&r,id)).and_then(|s|s.strip_prefix("../media/").or_else(||s.strip_prefix("/ppt/media/")))
                && !p.contains('/') {paths.push((id,i,format!("ppt/media/{p}")));}
        }
    }
    paths
}
pub fn recover(z:&mut zip::ZipArchive<Cursor<&[u8]>>,pages:&mut [crate::semantics::Meta]){
    let mut cache=HashMap::<String,Fill>::new();
    let mut budget=32u64<<20;
    for page in pages{
        for (id,i,path) in page.chart_paths.drain(..){
            if !cache.contains_key(&path){
                let Ok(file)=z.by_name(&path) else{continue};
                let n=file.size();
                if n>budget||n>8<<20{continue;}
                budget-=n;
                let mut data=Vec::new();
                if file.take(n+1).read_to_end(&mut data).is_err()||data.len()!=n as usize{continue;}
                if let Some(fill)=crate::text_paint::profile(&data,&Default::default()){cache.insert(path.clone(),fill);}
            }
            if let Some(fill)=cache.get(&path){page.chart_paints.push((id,i,fill.clone()));}
        }
    }
}
