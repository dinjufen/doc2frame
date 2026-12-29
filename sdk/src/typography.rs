use deckcraft_model::{Shape,ShapeKind,Run};
fn cjk(c:char)->bool{matches!(c as u32,0x2e80..=0x9fff|0xf900..=0xfaff|0xff01..=0xff60|0x20000..=0x323af)}
fn substitute(s:&str)->bool{
    ["思源黑体","思源宋体","Source Han Sans","Source Han Serif","梦源黑体"].iter().any(|p|s.starts_with(p))
}
pub(crate) fn family(s:&str)->&str{
    if deckcraft_fonts::document_family(s){return s;}
    // Respect installed families. For missing Chinese display fonts use
    // Windows-compatible metrics before generic glyph coverage fallback.
    if substitute(s) {
        let db=deckcraft_fonts::FontDb::global();
        if db.has_family(s){return s;}
        let serif=s.contains("宋体")||s.contains("Serif");
        let candidates=if serif && s.ends_with(" Heavy") {["Source Han Serif SC","Microsoft YaHei","Noto Serif SC"]}else if serif {["Source Han Serif SC","Noto Serif SC","SimSun"]}else{["Source Han Sans SC","Microsoft YaHei","Noto Sans SC"]};
        if let Some(name)=candidates.into_iter().find(|n|db.has_family(n)){return name;}
    }
    match s{
        "微软雅黑"=>"Microsoft YaHei","微软雅黑 Light"=>"Microsoft YaHei Light",
        "隶书"=>"LiSu","华文行楷"=>"STXingkai","华文楷体"=>"STKaiti","华文宋体"=>"STSong",
        "微软雅黑 常规"=>"Microsoft YaHei","微软雅黑 粗体"=>"Microsoft YaHei",
        "苹方-简"|"苹方 简"|"PingFang SC" if !deckcraft_fonts::FontDb::global().has_family(s)=>"Microsoft YaHei",
        "宋体"=>"SimSun","新宋体"=>"NSimSun","黑体"=>"SimHei",
        "楷体"=>"KaiTi","仿宋"=>"FangSong","等线"=>"DengXian","等线 Light"=>"DengXian Light",_=>s,
    }
}
fn split(mut run:Run,out:&mut Vec<Run>){
    if !matches!(run.kind,deckcraft_model::text::RunKind::Text){out.push(run);return;}
    for slot in [&mut run.props.font,&mut run.props.font_ea] {
        if let Some(name)=slot.as_deref() && !deckcraft_fonts::document_family(name) && !substitute(name) {
            if let Some(base)=[" SemiBold"," Semibold"," Bold"," Heavy"," Black"," 粗体"].iter().find_map(|s|name.strip_suffix(s))
                && !deckcraft_fonts::FontDb::global().has_family(name)
                && deckcraft_fonts::FontDb::global().has_family(family(base)){
                run.props.bold.get_or_insert(true);
                *slot=Some(family(base).to_owned());
            }
        }
        if let Some(name)=slot.as_deref() && substitute(name) && name!=family(name){
            if (name.ends_with(" Bold")||name.ends_with(" Heavy")) && run.props.bold.is_none(){run.props.bold=Some(true);}
            *slot=Some(family(name).to_owned());
        }
    }
    let Some(east)=run.props.font_ea.as_deref() else{out.push(run);return};
    if !run.text.chars().any(cjk){out.push(run);return;}
    let face=family(east).to_string();
    let latin=run.props.font.as_deref().map(family).unwrap_or("").to_string();
    if latin.is_empty()||face.starts_with('+')||face.is_empty(){out.push(run);return;}
    run.props.font_ea=Some(face.clone());
    run.props.font=Some(latin.clone());
    if run.text.len()>65536||latin==face||!run.text.chars().any(|c|c.is_ascii()){out.push(run);return;}
    // Keep punctuation and whitespace together with the appropriate script.
    let text=std::mem::take(&mut run.text);
    let mut it=text.char_indices().peekable();
    while let Some((start,ch))=it.next(){
        let western=ch.is_ascii()||ch=='·';
        while it.peek().is_some_and(|(_,c)|(c.is_ascii()||*c=='·')==western){it.next();}
        let end=it.peek().map_or(text.len(),|(i,_)|*i);
        let mut part=run.clone();
        part.text=text[start..end].to_owned();
        if western {
            part.props.lang=Some("en-US".into());part.props.font_ea=Some(latin.clone());
        }else{part.props.font=Some(face.clone());}
        out.push(part);
    }
}
pub fn fix(shape:&mut Shape){
    if let ShapeKind::Group{children,..}=&mut shape.kind{for s in children{fix(s);}}
    let Some(tx)=&mut shape.text else{return};
    // Legacy Chinese foundry weights are frequently part of the family name.
    for run in tx.paragraphs.iter_mut().flat_map(|p|&mut p.runs){
        for slot in [&mut run.props.font,&mut run.props.font_ea] {
            if let Some(name)=slot.as_deref() && ["-75简","-85简","-95简","-75繁","-85繁"].iter().any(|s|name.ends_with(s))
                && !deckcraft_fonts::FontDb::global().has_family(name){
                *slot=Some("Microsoft YaHei".into());
                run.props.bold=Some(true);
            }
        }
    }
    // A single display ideograph has no inter-character gap. Keeping its
    // trailing tracking displaces a centered glyph by half the tracking.
    for para in &mut tx.paragraphs{
        if let [r]=para.runs.as_mut_slice() && r.text.chars().count()==1 && r.text.chars().any(cjk) && r.props.spacing.is_some(){
            r.props.spacing=Some(0.);
        }
    }
    // Single oversized ideographs set in an unavailable display face use
    // fallback ascent. Move the baseline without changing the text extent.
    if tx.paragraphs.len()==1 && tx.paragraphs[0].runs.len()==1{
        let run=&tx.paragraphs[0].runs[0];
        if let Some(sz)=run.props.size && sz>=72. && run.text.chars().count()==1 && run.text.chars().any(cjk)
            && let Some(face)=run.props.font_ea.as_deref() && !face.starts_with('+') && !face.is_empty()
            && !deckcraft_fonts::FontDb::global().has_family(family(face)){
            let delta=sz*0.027;
            tx.body.inset_t=Some(tx.body.inset_t.unwrap_or(3.6)+delta);
            tx.body.inset_b=Some(tx.body.inset_b.unwrap_or(3.6)-delta);
        }
    }
    // Fix an explicit shrink percentage to the half-point text grid.
    // Leave automatic and heterogeneous runs to the layout engine.
    if let Some(deckcraft_model::text::AutoFit::Shrink{font_scale:Some(f),line_reduction})=&mut tx.body.autofit
        && *f>0. && *f<1. && *line_reduction>0.{
        let mut sizes=tx.paragraphs.iter().flat_map(|p|&p.runs).filter_map(|r|r.props.size);
        if let Some(size)=sizes.next() && size>=6. && sizes.all(|s|s==size){
            let adjusted=(size* *f*2.).floor()/2.;
            if adjusted>=4.{
                *f=adjusted/size;
                // The reduced line box also reduces the ascent above the first baseline.
                if let Some(inset)=&mut tx.body.inset_t {
                    *inset=(*inset-adjusted* *line_reduction*0.18).max(0.);
                }
            }
        }
    }
    // PowerPoint aligns mixed runs on a common baseline. CJK square-em
    // fonts use shorter leading than Calibri when the scripts are split.
    let mut top=None;
    for p in &mut tx.paragraphs{
        if let Some(run)=p.runs.iter().find(|r|r.props.font.as_deref()==Some("Calibri")&&r.text.chars().any(cjk)&&r.text.contains(' ')){
            let scale=match family(run.props.font_ea.as_deref().unwrap_or("")){
                "SimSun"|"SimHei"|"KaiTi"|"FangSong"=>0.09,
                "Microsoft YaHei"=>0.025,
                _=>0.,
            };
            if let Some(size)=run.props.size&&(scale>0.||family(run.props.font_ea.as_deref().unwrap_or(""))=="DengXian"){
                let leading=match p.props.line_spacing {
                    Some(deckcraft_model::text::Spacing::Pct(pct)) => pct,
                    _=>1.,
                };
                // Include extra leading before the first baseline for expanded lines.
                let excess=(leading-1.).clamp(0.,0.5);
                top.get_or_insert(size*(scale*0.55+excess*0.5));
                if let Some(deckcraft_model::text::Spacing::Pct(ref mut h))=p.props.line_spacing{
                    *h*=1.-scale*0.65;
                }
            }
        }
        let src=std::mem::take(&mut p.runs);
        for r in src{split(r,&mut p.runs);}
    }
    if let Some(delta)=top {tx.body.inset_t=Some(tx.body.inset_t.unwrap_or(3.6)-delta*0.5);}
}
use deckcraft_model::{resolve::{self,Ctx},text::{AutoFit,TextDir,Spacing}};
use deckcraft_text::{layout,Opts,NoFields};
use deckcraft_geom::Rect;

// Resolve placeholder defaults before splitting scripts. Keep explicit faces intact.
pub fn inherit(ctx:&Ctx,shape:&mut Shape){
    if let ShapeKind::Group{children,..}=&mut shape.kind {
        for item in children{inherit(ctx,item);}
        return;
    }
    let Some(src)=shape.text.as_ref() else{return};
    if !src.paragraphs.iter().flat_map(|p|&p.runs).any(|r|r.text.chars().any(cjk)){return;}
    let body=resolve::body(ctx,shape);
    if !matches!(body.vert,None|Some(TextDir::Horizontal))||body.columns.unwrap_or(1)!=1{return;}
    let theme=&ctx.master.theme;
    let mut tx=src.clone();
    let mut lead=None;
    let uniform_level=src.paragraphs.iter().all(|p|p.level==0);
    let mut mins=f64::INFINITY;
    for (p,target) in src.paragraphs.iter().zip(&mut tx.paragraphs){
        let mut chinese=false;
        for (r,t) in p.runs.iter().zip(&mut target.runs){
            let resolved=resolve::run(ctx,shape,p,&r.props);
            if let Some(size)=resolved.size {mins=mins.min(size);}
            let lang=resolved.lang.as_deref().unwrap_or("");
            let han=r.text.chars().any(|c|matches!(c as u32,0x3400..=0x9fff|0x20000..=0x323af));
            if lang.starts_with("ja")||lang.starts_with("ko")||(!han&&!lang.starts_with("zh")){continue;}
            let ea=resolved.font_ea.as_deref().unwrap_or("");
            let major=ea.starts_with("+mj") || (ea.is_empty()&&resolved.font.as_deref().is_some_and(|f|f.starts_with("+mj")));
            let set=if major{&theme.fonts.major}else{&theme.fonts.minor};
            let script=if matches!(lang,"zh-TW"|"zh-HK"|"zh-MO")||lang.contains("Hant"){"Hant"}else{"Hans"};
            let raw=theme.font(ea);
            let face=family(if raw.is_empty(){set.script(script).unwrap_or(&set.ea)}else{&raw});
            if face.is_empty()||face.starts_with('+'){continue;}
            let latin=resolve::font_family(ctx,&resolved);
            if (substitute(ea)&&family(ea)!=ea) || r.props.font_ea.as_ref().is_none_or(|f|f.starts_with('+')||f.is_empty()) {
                t.props.font_ea=Some(face.to_owned());
                if han {
                    chinese=true;
                    if matches!(face,"DengXian"|"DengXian Light") && uniform_level && (shape.ph.is_some()||shape.style.is_some() && resolved.size.unwrap_or(18.)<=16.) {
                        lead.get_or_insert((resolved.size.unwrap_or(18.)/28.).min(1.));
                    }
                }
                if !latin.is_empty() {t.props.font=Some(family(&latin).to_owned());}
            }
        }
        if chinese {
            // Theme faces are concrete now. Only split plain mixed-script runs,
            // preserving dynamic fields and hard line breaks as single atoms.
            for run in std::mem::take(&mut target.runs){
                split(run,&mut target.runs);
            }
            let style=resolve::para(ctx,shape,p);
            // Keep Latin words intact by default. Honour explicit Latin breaks
            // and punctuation hanging from the master or list style.
            target.props.latin_line_break=Some(style.latin_line_break.unwrap_or(false));
            target.props.hanging_punct=Some(style.hanging_punct.unwrap_or(false));
            target.props.line_spacing=style.line_spacing;
            if let Some(Spacing::Pct(pitch))=target.props.line_spacing && pitch<=0. {
                target.props.line_spacing=Some(Spacing::Pct(1.));
            }
        }
    }
    if let Some(shift)=lead && (mins>=18. || shape.ph.is_none()) {
        // Shift the baseline without changing the available height or vertical anchor.
        tx.body.inset_t=Some(body.inset_t.unwrap_or(3.6)-shift);
        tx.body.inset_b=Some(body.inset_b.unwrap_or(3.6)+shift);
    }
    shape.text=Some(tx);
    if !matches!(body.autofit,Some(AutoFit::Shrink{font_scale:None,..})){return;}
    let bounds=resolve::xfrm(ctx,shape);
    if bounds.w<=0.||bounds.h<=0.{return;}
    let opts=Opts{rect:Rect::new(0.,0.,bounds.w,bounds.h),fields:&NoFields,prompt_color:None,no_shrink:false};
    if let Some(t)=shape.text.as_ref(){
        let natural=layout(ctx,shape,t,&opts);
        // An empty normAutofit is saved at 100%. Retain the wrapped text if only
        // line leading or paragraph spacing projects beyond the inner box.
        let pitch=natural.content_height/natural.lines.len().max(1) as f64;
        let excess=natural.content_height-bounds.h;
        // A final empty paragraph is a caret position, not a line of painted text.
        let trailing=t.paragraphs.iter().rev().take_while(|p|p.runs.iter().all(|r|r.text.trim().is_empty())).count();
        let excess=excess-pitch*trailing as f64;
        let clipped=matches!(body.vert_overflow,Some(deckcraft_model::text::TextOverflow::Clip|deckcraft_model::text::TextOverflow::Ellipsis));
        let width_limit=natural.inner.width();
        let wide=body.wrap==Some(false)&&width_limit>0.&&natural.content_width>width_limit+0.5;
        if !wide && (!natural.overflow || (!clipped && excess<pitch)){return;}
        let mut trial=shape.clone();
        if let Some(t)=trial.text.as_mut(){t.body.autofit=Some(AutoFit::Shrink{font_scale:Some(1.),line_reduction:0.});}
        let Some(sample)=trial.text.as_ref() else{return};
        let mut fit=layout(ctx,&trial,sample,&opts);
        // For explicitly unwrapped text the normal height-only fit can still
        // overflow horizontally. Re-shape after scaling (kerning may change).
        if wide && fit.content_width>width_limit {
            let mut lo=0.1;
            let mut hi=fit.font_scale;
            // Indents and tab stops are fixed in points. Scaling the total
            // width proportionally would under-estimate the required shrink.
            for pass in 0..11 {
                let mid=if pass==0{lo}else{(lo+hi)*0.5};
                if let Some(t)=trial.text.as_mut(){
                    t.body.autofit=Some(AutoFit::Shrink{font_scale:Some(mid),line_reduction:fit.line_reduction});
                }
                let Some(t)=trial.text.as_ref() else{return};
                let candidate=layout(ctx,&trial,t,&opts);
                if candidate.content_width<=width_limit+0.5 && !candidate.overflow{
                    fit=candidate;lo=mid;
                }else if pass==0{return;}else{hi=mid;}
            }
        }
        if !fit.overflow && (!wide||fit.content_width<=width_limit+0.5) && fit.font_scale<1. && let Some(t)=shape.text.as_mut(){
            t.body.autofit=Some(AutoFit::Shrink{font_scale:Some(fit.font_scale),line_reduction:fit.line_reduction});
        }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    use deckcraft_model::{Presentation,defaults,LayoutType,TextBody,Xfrm};
    fn setup(value:&str,w:f64,h:f64)->(Presentation,Shape){
        deckcraft_fonts::FontDb::global().load_system_fonts();
        let mut p=Presentation::default();
        let id=defaults::layout_of_kind(&p,LayoutType::TitleAndContent).unwrap();
        let mut slide=defaults::new_slide(&mut p,id).unwrap();
        let mut sh=slide.shapes.remove(1);
        sh.xfrm=Some(Xfrm::new(0.,0.,w,h));
        let mut t=TextBody::from_text(value);
        t.body.autofit=Some(AutoFit::Shrink{font_scale:None,line_reduction:0.});
        for para in &mut t.paragraphs{
            para.def_props.size=Some(24.);
            para.def_props.font_ea=Some("微软雅黑".into());
            para.def_props.font=Some("Calibri".into());
        }
        sh.text=Some(t);
        p.slides=vec![std::sync::Arc::new(slide)];
        (p,sh)
    }
    #[test]
    fn mixed_default_and_explicit_override(){
        let (doc,mut sh)=setup("营收 FY2026 同比\n备注",420.,130.);
        sh.text.as_mut().unwrap().paragraphs[1].runs[0].props.font_ea=Some("SimSun".into());
        inherit(&Ctx::for_slide(&doc,&doc.slides[0]).unwrap(),&mut sh);
        let tx=sh.text.unwrap();
        assert_eq!(tx.text(),"营收 FY2026 同比\n备注");
        let r=&tx.paragraphs[0].runs;
        assert_eq!(r.len(),3);
        assert_eq!(r[0].props.font_ea.as_deref(),Some("Microsoft YaHei"));
        assert_eq!(r[1].props.font.as_deref(),Some("Calibri"));
        assert_eq!(tx.paragraphs[1].runs[0].props.font_ea.as_deref(),Some("SimSun"));
    }
    #[test]
    fn fit_wrap_and_single_line(){
        for wrap in [true,false]{
            let (doc,mut sh)=setup("本季度收入同比增长 27%，业务保持稳定。",175.,52.);
            sh.text.as_mut().unwrap().body.wrap=Some(wrap);
            let ctx=Ctx::for_slide(&doc,&doc.slides[0]).unwrap();
            inherit(&ctx,&mut sh);
            let tx=sh.text.as_ref().unwrap();
            let view=layout(&ctx,&sh,tx,&Opts{rect:Rect::new(0.,0.,175.,52.),fields:&NoFields,prompt_color:None,no_shrink:false});
            assert!(view.font_scale<1. && !view.overflow,"wrap={wrap} scale={}",view.font_scale);
            if !wrap{assert_eq!(view.lines.len(),1);assert!(view.content_width<=view.inner.width()+0.5);}
            else{assert!(view.lines.len()>1);}
        }
    }
}
