use deckcraft_model::{Shape,ShapeId,ShapeKind,Geom,Fill,CustomPath,Xfrm,chart::ChartType};
use std::fmt::Write;
pub fn fix(shape:&mut Shape){
    if let ShapeKind::Group{children,..}=&mut shape.kind{for child in children{fix(child);}}
    let ShapeKind::Chart(ch)=&mut shape.kind else{return};
    // Signed unstacked axes use individual observations, never the stack totals.
    if matches!(ch.kind,ChartType::Column|ChartType::Bar)
        && ch.y_major.is_none() && ch.y_min.is_none() && ch.y_max.is_none() && ch.y_log_base.is_none()
        && ch.series.iter().all(|s|!s.secondary_axis && s.kind.is_none()){
        let (lo,hi)=ch.series.iter().flat_map(|s|s.values.iter().flatten()).fold((0f64,0f64),|(a,b),&y|(a.min(y),b.max(y)));
        if lo<0. && hi>0. {
            let scale=10f64.powf(((hi-lo)/6.).log10().floor());
            if let Some(step)=[1.,2.,2.5,5.,10.].map(|v|v*scale).into_iter().find(|&s|s>0.&&s.is_finite()&&(hi/s).ceil()-(lo/s).floor()<=8.){
                ch.y_major=Some(step);ch.y_min=Some((lo/step).floor()*step);ch.y_max=Some((hi/step).ceil()*step);
            }
        }
    }
    // Divergent stacks accumulate positive and negative values separately.
    if matches!(ch.kind,ChartType::StackedColumn|ChartType::StackedBar)
        && ch.y_major.is_none()&&ch.y_min.is_none()&&ch.y_max.is_none()&&ch.y_log_base.is_none()
        && ch.series.iter().all(|s|!s.secondary_axis&&s.kind.is_none())
        && ch.series.iter().any(|s|s.values.iter().flatten().any(|v|*v<0.)){
        let mut pos=vec![];let mut neg=vec![];
        for s in &ch.series{
            pos.resize(pos.len().max(s.values.len()),0f64);
            neg.resize(pos.len(),0f64);
            for (i,y) in s.values.iter().enumerate(){
                let v=y.unwrap_or(0.);
                pos[i]+=v.max(0.);neg[i]+=v.min(0.);
            }
        }
        let hi=pos.into_iter().fold(0.,f64::max);
        let lo=neg.into_iter().fold(0.,f64::min);
        let scale=10f64.powf(((hi-lo)/6.).log10().floor());
        if let Some(step)=[1.,2.,2.5,5.,10.].map(|k|k*scale).into_iter().find(|v|v.is_finite()&&*v>0.&&(hi-lo)/v<=8.){
            ch.y_major=Some(step);ch.y_min=Some((lo/step).floor()*step);ch.y_max=Some((hi/step).ceil()*step);
        }
    }
    // Stacked axis headroom uses column totals, not individual series.
    if matches!(ch.kind,ChartType::StackedColumn|ChartType::StackedBar)
        &&ch.y_major.is_none()&&ch.y_min.is_none()&&ch.y_max.is_none()&&ch.y_log_base.is_none()
        &&ch.series.iter().all(|s|!s.secondary_axis && s.kind.is_none() && s.values.iter().flatten().all(|v|*v>=0.)){
        let mut sums=Vec::new();
        for s in &ch.series{
            if sums.len()<s.values.len(){sums.resize(s.values.len(),0.);}
            for (a,v) in sums.iter_mut().zip(&s.values){*a+=v.unwrap_or(0.);}
        }
        let top=sums.into_iter().fold(0.,f64::max);
        if top>0.&&top.is_finite(){
            let step=10f64.powf((top/6.).log10().floor());
            let tick=[1.,2.,5.,10.].into_iter().map(|x|step*x).find(|v|top/ *v<=8.);
            if let Some(v)=tick{
                ch.y_major=Some(v);ch.y_max=Some((top*1.1/v).ceil()*v);
                if ch.kind==ChartType::StackedColumn && let Some(b)=shape.xfrm.as_ref() {
                    let units=ch.categories.iter().map(|s|s.lines().map(|l|l.chars().map(|c|if c as u32>=0x2e80{2usize}else{1}).sum::<usize>()).max().unwrap_or(0)).max().unwrap_or(0);
                    let size=ch.text_size.unwrap_or(18.);
                    let width=0.68*b.w/ch.categories.len().max(1) as f64;
                    if units>0 && size*units as f64*0.5>width{
                        ch.text_size=Some((width/(units as f64*0.5)).max(size*0.8));
                    }
                }
            }
        }
    }
    // Only convert plain solid pies. Keep the chart renderer for legends, labels and textures.
    if ch.kind!=ChartType::Pie||ch.title.is_some()||ch.legend.is_some()||ch.series.len()!=1{return;}
    let s=&ch.series[0];
    if s.point_fills.is_empty(){return;}
    if ch.series_data_labels(s)||s.values.is_empty()||s.values.len()>128{return;}
    let Some(xml)=ch.raw.as_ref().and_then(|x|roxmltree::Document::parse(x).ok()) else{return};
    let Some(angle)=xml.descendants().find(|x|x.has_tag_name("firstSliceAng")).and_then(|x|x.attribute("val")?.parse::<u16>().ok()) else{return};
    if angle==0||angle>=360{return;}
    let Some(bounds)=shape.xfrm.as_ref() else{return};
    let total=s.values.iter().flatten().map(|v|v.abs()).sum::<f64>();
    if total<=0.||!total.is_finite(){return;}
    let diameter=bounds.h.min(bounds.w)*0.92;
    let mut children=Vec::new();
    let mut start=(angle as f64-90.).to_radians();
    for (i,v) in s.values.iter().enumerate(){
        let sweep=v.unwrap_or_default().abs()/total*std::f64::consts::TAU;
        let Some(fill @ Fill::Solid{..})=s.point_fills.iter().find(|(k,_)|*k==i).map(|(_,f)|f).or(s.fill.as_ref()) else{return};
        let steps=(sweep*80.).ceil().max(1.) as usize;
        let mut d=String::from("M 500 500 ");
        for k in 0..=steps{
            let t=start+sweep*k as f64/steps as f64;
            let _=write!(d,"L {:.3} {:.3} ",500.+500.*t.cos(),500.+500.*t.sin());
        }
        d.push('Z');
        let b=Xfrm::new((bounds.w-diameter)*0.5,(bounds.h-diameter)*0.5,diameter,diameter);
        children.push(Shape{id:ShapeId(0xd0000000+i as u32),xfrm:Some(b),geom:Geom::Custom{paths:vec![CustomPath{w:1000.,h:1000.,d,stroke:false,..Default::default()}]},fill:Some(fill.clone()),..Default::default()});
        start+=sweep;
    }
    shape.kind=ShapeKind::Group{children,child:Xfrm::new(0.,0.,bounds.w,bounds.h)};
}

#[cfg(test)]
#[test]
fn signed_axis_and_explicit_override(){
    use deckcraft_model::chart::{Chart,Series};
    for explicit in [None,Some(75.)]{
        let chart=Chart{kind:ChartType::Column,y_max:explicit,series:vec![Series{values:vec![Some(-17.),None,Some(35.)],..Default::default()}],..Default::default()};
        let mut shape=Shape{kind:ShapeKind::Chart(Box::new(chart)),..Default::default()};
        fix(&mut shape);
        let ShapeKind::Chart(c)=shape.kind else{panic!()};
        if explicit.is_some(){assert_eq!(c.y_max,explicit);assert!(c.y_major.is_none());}
        else{assert!(c.y_min.unwrap()<=-17. && c.y_max.unwrap()>=35. && c.y_major.unwrap()>0.);}
    }
}
