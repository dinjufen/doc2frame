//! Recover DrawingML properties dropped by the normalized slide model.
use super::*;
use deckcraft_model::{ColorRef, Fill, Rgba, chart::ChartType, find_shape_mut};
use semantics::Meta;
use std::sync::Arc;

pub struct TextFx {
    rgb: Option<Rgba>,
    delay: f64,
    reverse: bool,
}
pub fn read(d: &roxmltree::Document, m: &mut Meta) {
    for node in d.descendants().filter(|n| n.has_tag_name("anim")) {
        if node
            .descendants()
            .any(|k| k.attribute("fmla") == Some("#ppt_w*sin(2.5*pi*$)"))
            && node.ancestors().any(|k| {
                k.attribute("presetID") == Some("45") && k.attribute("presetClass") == Some("entr")
            })
            && let Some(id) = node
                .descendants()
                .find(|k| k.has_tag_name("spTgt"))
                .and_then(|k| k.attribute("spid")?.parse().ok())
        {
            m.sine_width.push(id);
        }
    }
    for graphic in d.descendants().filter(|n| n.has_tag_name("graphicFrame")) {
        if graphic.descendants().any(|n| n.has_tag_name("relIds"))
            && let Some(id) = graphic
                .descendants()
                .find(|n| n.has_tag_name("cNvPr"))
                .and_then(|n| n.attribute("id")?.parse().ok())
        {
            m.diagrams.push(id);
        }
    }
    for sp in d.descendants().filter(|n| n.has_tag_name("sp")) {
        let Some(pr) = sp.children().find(|n| n.has_tag_name("spPr")) else {
            continue;
        };
        if let Some(g) = pr.children().find(|n| n.has_tag_name("gradFill"))
            && !g
                .children()
                .any(|n| n.has_tag_name("lin") || n.has_tag_name("path"))
            && let Some(id) = sp
                .descendants()
                .find(|n| n.has_tag_name("cNvPr"))
                .and_then(|n| n.attribute("id")?.parse().ok())
        {
            m.inherited.push(id);
        }
    }
    for n in d
        .descendants()
        .filter(|n| n.attribute("presetClass") == Some("emph"))
    {
        let Some(id) = n
            .descendants()
            .find(|x| x.has_tag_name("spTgt"))
            .and_then(|x| x.attribute("spid")?.parse().ok())
        else {
            continue;
        };
        let Some(preset) = n.attribute("presetID").and_then(|v| v.parse::<u32>().ok()) else {
            continue;
        };
        if preset==6 && let Some(by)=n.descendants().find(|x|x.has_tag_name("animScale"))
            .and_then(|a|a.children().find(|p|p.has_tag_name("by"))){
            let value=|key:&str|by.attribute(key).and_then(|v|v.parse::<u32>().ok()).map_or(1.,|n|n as f64/100000.);
            m.axis_scale.entry(id).or_default().push((value("x"),value("y")));
        }
        let mut fx = TextFx {
            rgb: None,
            delay: 0.,
            reverse: false,
        };
        if preset == 18
            && n.descendants()
                .any(|a| a.text() == Some("style.textDecorationUnderline"))
        {
            if let Some(it) = n
                .children()
                .find(|a| a.has_tag_name("iterate") && a.attribute("type") == Some("lt"))
            {
                fx.delay = it
                    .children()
                    .find(|a| a.has_tag_name("tmPct"))
                    .and_then(|a| a.attribute("val")?.parse::<u32>().ok())
                    .unwrap_or(0) as f64
                    / 100000.;
            }
        } else if let Some(clr) = n.descendants().find(|x| {
            x.has_tag_name("animClr") && x.descendants().any(|a| a.text() == Some("style.color"))
        }) {
            let Some(hex) = clr
                .children()
                .find(|x| x.has_tag_name("to"))
                .and_then(|x| x.children().find(|a| a.has_tag_name("srgbClr")))
                .and_then(|x| x.attribute("val"))
                .filter(|v| v.len() == 6)
                .and_then(|v| u32::from_str_radix(v, 16).ok())
            else {
                continue;
            };
            fx.rgb = Some(Rgba::rgba(
                (hex >> 16) as u8,
                (hex >> 8) as u8,
                hex as u8,
                255,
            ));
            fx.reverse = clr
                .descendants()
                .any(|a| a.attribute("autoRev") == Some("1"));
        } else {
            continue;
        }
        m.text_fx.insert((id, preset), fx);
    }
}
pub fn prepare(doc: &mut Presentation, meta: &[Meta]) {
    let original=doc.clone();
    for (i, m) in meta.iter().enumerate() {
        let ctx=deckcraft_model::resolve::Ctx::for_slide(&original,&original.slides[i]);
        let strokes=doc.master_for(&doc.slides[i]).map(|(master,_)|master.theme.format.lines.clone()).unwrap_or_default();
        let fills = doc
            .master_for(&doc.slides[i])
            .map(|(master, _)| master.theme.format.fills.clone())
            .unwrap_or_default();
        let colors = doc
            .master_for(&doc.slides[i])
            .map(|(master, _)| master.theme.colors.clone());
        let missing_styles = doc.default_text_style.levels.is_empty()
            && doc.master_for(&doc.slides[i]).is_some_and(|(master, _)| {
                master.title_style.levels.is_empty() && master.body_style.levels.is_empty()
            });
        let slide = Arc::make_mut(&mut doc.slides[i]);
        // Slide background directions are already expressed in page space.
        // Keep scaling for local shape and WordArt coordinates.
        if let Some(deckcraft_model::Background::Fill{fill:Fill::Gradient(g)})=&mut slide.background
            && let deckcraft_model::style::GradientShape::Linear{scaled,..}=&mut g.shape{
            *scaled=false;
        }
        for (id,index,fill) in &m.chart_paints {
            if let Some(shape)=find_shape_mut(&mut slide.shapes,ShapeId(*id))
                && let ShapeKind::Chart(chart)=&mut shape.kind
                && let Some(series)=chart.series.get_mut(*index){
                series.fill=Some(fill.clone());
            }
        }
        for (&id,diagram) in &m.recovered {
            if let Some(shape)=find_shape_mut(&mut slide.shapes,ShapeId(id)){
                crate::diagrams::recover(shape,diagram);
            }
        }
        for shape in &mut slide.shapes {
            normalize_group_units(shape);
            crate::text_paint::fix(shape,&original);
            crate::typography::fix(shape);
            if let Some(c)=&ctx {crate::typography::inherit(c,shape);}
            crate::plots::fix(shape);
            inherit_stroke(shape,&strokes);
        }
        if missing_styles {
            use deckcraft_model::{PhType, text::Bullet};
            for sp in &mut slide.shapes {
                let (Some(ph), Some(text)) = (&sp.ph, &mut sp.text) else {
                    continue;
                };
                let size = match ph.kind {
                    PhType::Title | PhType::CtrTitle => 44.,
                    PhType::SubTitle => 28.,
                    _ => continue,
                };
                for p in &mut text.paragraphs {
                    if p.runs.iter().all(|r| r.props.size.is_none()) && p.def_props.size.is_none() {
                        p.def_props.size = Some(size);
                        p.props
                            .line_spacing
                            .get_or_insert(deckcraft_model::text::Spacing::Pct(0.9));
                        if ph.kind == PhType::SubTitle && p.props.bullet.is_none() {
                            p.props.bullet = Some(Bullet::Char { char: "•".into() });
                            p.props.margin_left.get_or_insert(18.);
                            p.props.indent.get_or_insert(-18.);
                        }
                    }
                }
            }
        }
        // Cached SmartArt drawings can use the same theme colour for shape and font.
        // Only repair inherited text; explicit paragraph and run colours take precedence.
        if let Some(colors) = colors {
            for id in &m.diagrams {
                if let Some(group) = find_shape_mut(&mut slide.shapes, ShapeId(*id))
                    && let ShapeKind::Group { children, .. } = &mut group.kind
                {
                    for child in children {
                        if let Some(Fill::Solid { color }) = &child.fill
                            && let Some(style) = &mut child.style
                            && let Some(font) = &style.font_ref.1
                            && let bg = color.resolve(&colors, None)
                            && bg.r > 240
                            && bg.g > 240
                            && bg.b > 240
                            && bg.a == 255
                            && font.resolve(&colors, None) == bg
                        {
                            let dark = colors.get(deckcraft_model::SchemeSlot::Dk2);
                            style.font_ref.1 =
                                Some(ColorRef::rgb(if dark.r.max(dark.g).max(dark.b) < 180 {
                                    dark
                                } else {
                                    Rgba::BLACK
                                }));
                        }
                    }
                }
            }
        }
        for id in &m.inherited {
            if let Some(sp) = find_shape_mut(&mut slide.shapes, ShapeId(*id))
                && let Some(idx) = sp.style.as_ref().and_then(|s| s.fill_ref.0.checked_sub(1))
                && let Some(Fill::Gradient(parent)) = fills.get(idx as usize)
                && let Some(Fill::Gradient(g)) = &mut sp.fill
            {
                g.shape = parent.shape.clone();
            }
        }
        // Whole-number positive column charts need headroom above the tallest column.
        for sp in &mut slide.shapes {
            if let ShapeKind::Chart(ch) = &mut sp.kind
                && matches!(ch.kind, ChartType::Column | ChartType::Bar)
                && ch.y_max.is_none()
                && ch.y_min.is_none()
                && ch.y_major.is_none() && ch.y_log_base.is_none()
                && ch
                    .series
                    .iter()
                    .all(|s| !s.secondary_axis && s.kind.is_none())
            {
                let mut values = ch
                    .series
                    .iter()
                    .flat_map(|s| s.values.iter().flatten().copied());
                let max = values.clone().fold(0., f64::max);
                if max > 0. && max.is_finite() && values.all(|v| v >= 0.) {
                    let unit = 10f64.powf(max.log10().floor());
                    if (4.0..=8.0).contains(&(max / unit)) {
                        ch.y_major = Some(unit);
                        ch.y_max = Some((max * 1.15 / unit).ceil() * unit);
                    }
                }
            }
        }
        for a in &mut slide.animations {
            if a.trigger.is_none()
                && a.class == deckcraft_model::AnimClass::Emphasis
                && let Some(fx) = m.text_fx.get(&(a.shape.0, a.preset_id.unwrap_or(0)))
            {
                // Retain the timeline slot without applying the fallback pulse or box tint.
                a.effect = "spin".into();
                a.amount = Some(0.);
                a.auto_reverse |= fx.reverse;
            }
        }
    }
}
pub fn frame(c: &Core, i: usize, t: f64) -> Option<Presentation> {
    let m = &c.meta[i];
    if m.text_fx.is_empty() {
        return None;
    }
    let mut copy = None;
    let colors = &c.doc.master_for(&c.doc.slides[i])?.0.theme.colors;
    for e in c.tl.effects() {
        if e.sequence != deckcraft_anim::Sequence::Main
            || e.step > c.show.step
            || e.class != deckcraft_model::AnimClass::Emphasis
        {
            continue;
        }
        let anim = &c.doc.slides[i].animations[e.anim];
        let Some(fx) = m.text_fx.get(&(e.shape.0, anim.preset_id.unwrap_or(0))) else {
            continue;
        };
        let elapsed = if e.step < c.show.step {
            e.span
        } else {
            t - e.start
        };
        if elapsed < 0. || (elapsed >= e.span && e.rewind) {
            continue;
        }
        let mut p = (elapsed / e.duration.max(0.001)).min(e.span / e.duration.max(0.001));
        if e.auto_reverse {
            p = 1. - (1. - p % 2.).abs();
        } else if elapsed >= e.span {
            p = 1.;
        } else {
            p = p.fract();
        }
        if p <= 0. {
            continue;
        }
        let doc = copy.get_or_insert_with(|| c.doc.clone());
        let slide = Arc::make_mut(&mut doc.slides[i]);
        let Some(text) = find_shape_mut(&mut slide.shapes, e.shape).and_then(|s| s.text.as_mut())
        else {
            continue;
        };
        let mut left = if fx.delay > 0. && p < 1. {
            (p / fx.delay).ceil() as usize
        } else {
            usize::MAX
        };
        for (idx, para) in text.paragraphs.iter_mut().enumerate() {
            if e.paragraph.is_some_and(|j| j != idx) {
                continue;
            }
            let mut runs = Vec::new();
            for mut r in std::mem::take(&mut para.runs) {
                if let Some(target) = fx.rgb {
                    let from = match r.props.fill.as_ref().or(para.def_props.fill.as_ref()) {
                        Some(Fill::Solid { color }) => color.resolve(colors, None),
                        _ => Rgba::rgba(0, 0, 0, 255),
                    };
                    r.props.fill = Some(Fill::Solid {
                        color: ColorRef::rgb(from.lerp(target, p)),
                    });
                } else if left > 0 {
                    if left >= r.text.len() {
                        left -= r.text.chars().count();
                        r.props.underline = Some("sng".into());
                        runs.push(r);
                        continue;
                    }
                    let cut = r
                        .text
                        .char_indices()
                        .nth(left)
                        .map(|v| v.0)
                        .unwrap_or(r.text.len());
                    let mut head = r.clone();
                    head.text.truncate(cut);
                    head.props.underline = Some("sng".into());
                    left = left.saturating_sub(head.text.chars().count());
                    runs.push(head);
                    r.text.drain(..cut);
                    if r.text.is_empty() {
                        continue;
                    }
                }
                runs.push(r);
            }
            para.runs = runs;
        }
    }
    copy
}
// Only replace the width curve when the original XML supplies this formula.
pub fn swivel(c: &Core, i: usize, t: f64) -> Vec<(ShapeId, f64)> {
    let widths = &c.meta[i].sine_width;
    if widths.is_empty() || !c.show.playing {
        return vec![];
    }
    c.tl.effects()
        .iter()
        .filter_map(|e| {
            if e.sequence != deckcraft_anim::Sequence::Main
                || e.step != c.show.step
                || !widths.contains(&e.shape.0)
                || e.class != deckcraft_model::AnimClass::Entrance
                || c.doc.slides[i].animations[e.anim].preset_id != Some(45)
                || e.duration <= 0.
                || t < e.start
                || t >= e.start + e.duration
            {
                return None;
            }
            let p = (t - e.start) / e.duration;
            Some((e.shape, (2.5 * std::f64::consts::PI * p).sin()))
        })
        .collect()
}
pub fn asymmetric(c:&Core,i:usize,t:f64,id:ShapeId,st:&mut ShapeState){
    let Some(values)=c.meta[i].axis_scale.get(&id.0) else{return};
    let slide=&c.doc.slides[i];
    for e in c.tl.effects().iter().filter(|e|e.sequence==deckcraft_anim::Sequence::Main&&e.shape==id&&e.step<=c.show.step&&e.duration>0.){
        let a=&slide.animations[e.anim];
        if a.preset_id!=Some(6)||a.class!=deckcraft_model::AnimClass::Emphasis{continue;}
        let k=slide.animations[..e.anim].iter().filter(|b|b.shape==id&&b.preset_id==Some(6)&&b.class==a.class).count();
        let Some(&(x,y))=values.get(k) else{continue};
        if x==y || x.max(y)>100.{continue;}
        let elapsed=if e.step<c.show.step{e.span}else{t-e.start};
        if elapsed<0.||e.rewind&&elapsed>=e.span{continue;}
        let progress=elapsed.min(e.span)/e.duration;
        let p=if e.auto_reverse{1.-(1.-progress%2.).abs()}else if elapsed>=e.span{1.}else{progress.fract()};
        let factor=deckcraft_anim::ease(p,a.smooth_start,a.smooth_end,a.bounce_end);
        let scalar=1.+(a.amount.unwrap_or(1.5)-1.)*factor;
        let (sx,sy)=match a.option.as_str(){"horz"=>(scalar,1.),"vert"=>(1.,scalar),_=>(scalar,scalar)};
        if sx.abs()>1e-6&&sy.abs()>1e-6 {
            st.scale.0*=(1.+(x-1.)*factor)/sx;
            st.scale.1*=(1.+(y-1.)*factor)/sy;
        }
    }
}
fn inherit_stroke(sp:&mut deckcraft_model::Shape,styles:&[deckcraft_model::Line]){
    if let ShapeKind::Group{children,..}=&mut sp.kind{
        for child in children{inherit_stroke(child,styles);}
    }
    if let Some(line)=&mut sp.line&&line.width.is_none()
        && matches!(line.fill,Some(Fill::Solid{..}))
        &&let Some(index)=sp.style.as_ref().and_then(|s|s.line_ref.0.checked_sub(1))
        &&let Some(parent)=styles.get(index as usize){
        line.width=parent.width;
        if line.join.is_none(){line.join=parent.join;}
    }
}
// Thin inherited strokes in diagram-only slides align to the output pixel
// grid. Never snap explicit zero-width lines or mutate the source document.
pub fn diagram_strokes(doc:&Presentation,index:usize,scale:f64)->Option<Presentation>{
    let slide=&doc.slides[index];
    let theme=&doc.master_for(slide)?.0.theme.format.lines;
    if scale<0.5||slide.shapes.iter().any(|s|!matches!(s.kind,ShapeKind::Shape|ShapeKind::Connector{..}) || s.text.as_ref().is_some_and(|t|!t.is_empty())){return None;}
    let mut result=None;
    for (idx,shape) in slide.shapes.iter().enumerate(){
        let Some(style)=&shape.style else{continue};
        let Some(parent)=style.line_ref.0.checked_sub(1).and_then(|v|theme.get(v as usize)) else{continue};
        let Some(width)=parent.width else{continue};
        if width<=0.||width*scale>=2.||shape.line.as_ref().is_some_and(|l|matches!(l.fill,Some(Fill::None))||l.width.is_some_and(|w|w!=width)){continue;}
        let snapped=(width*scale).round().max(1.)/scale;
        if (width-snapped).abs()<0.001{continue;}
        let copy=result.get_or_insert_with(||doc.clone());
        let sp=&mut Arc::make_mut(&mut copy.slides[index]).shapes[idx];
        sp.line.get_or_insert_with(Default::default).width=Some(snapped);
    }
    result
}

// Some exporters store group child geometry in a very small logical grid
// (e.g. 1/20 pt), while font sizes and margins remain absolute points.
// Rebase that grid before shaping. Otherwise a 20pt glyph can be scaled
// hundreds of times and exceed the rasterizer's 16-bit tile bounds.
fn normalize_group_units(shape:&mut deckcraft_model::Shape){
    let ShapeKind::Group{child,children}=&mut shape.kind else{return};
    if let Some(frame)=&shape.xfrm && child.w>0. && child.h>0. {
        let sx=frame.w/child.w;
        let sy=frame.h/child.h;
        if sx.min(sy)>=16. && sx.is_finite() && sy.is_finite()
            && (sx-sy).abs()<sx*0.01
            && children.iter().any(|s|s.text.as_ref().is_some_and(|t|!t.is_empty()))
            && children.iter().all(|s|s.xfrm.is_some()) {
            for item in children.iter_mut(){
                if let Some(b)=&mut item.xfrm{
                    b.x=(b.x-child.x)*sx;
                    b.y=(b.y-child.y)*sy;
                    b.w*=sx;
                    b.h*=sy;
                }
            }
            child.x=0.;child.y=0.;child.w=frame.w;child.h=frame.h;
        }
    }
    for item in children{normalize_group_units(item);}
}



#[cfg(test)]
mod grid_tests {
    use super::*;
    use deckcraft_model::{Shape,TextBody,Xfrm};

    #[test]
    fn logical_grid_preserves_font_and_position(){
        let mut text=TextBody::from_text("季度汇报");
        text.paragraphs[0].runs[0].props.size=Some(20.);
        let title=Shape{xfrm:Some(Xfrm::new(0.25,0.5,0.25,0.06)),text:Some(text),..Default::default()};
        let mut group=Shape{xfrm:Some(Xfrm::new(40.,50.,500.,125.)),
            kind:ShapeKind::Group{child:Xfrm::new(0.125,0.5,1.,0.25),children:vec![title]},..Default::default()};
        normalize_group_units(&mut group);
        normalize_group_units(&mut group);
        let ShapeKind::Group{children,..}=group.kind else{panic!()};
        let b=children[0].xfrm.as_ref().unwrap();
        assert_eq!((b.x,b.y,b.w,b.h),(62.5,0.,125.,30.));
        assert_eq!(children[0].text.as_ref().unwrap().paragraphs[0].runs[0].props.size,Some(20.));
    }
}
