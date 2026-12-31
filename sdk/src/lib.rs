//! Internal Rust bridge. All calls are serialized by the C++ owner's core mutex.
mod raster;
mod document_fonts;
#[cfg(test)]
mod regression_extra{
    #[test]
    fn smooth_handles(){
        use deckcraft_anim::MotionPath as M;
        assert_eq!(M::parse("M0 0 C1 0 1 1 2 1 s1 1 2 0"),M::parse("M0 0 C1 0 1 1 2 1 C3 1 3 2 4 1"));
        assert_eq!(M::parse("M0 0 Q1 1 2 0 T4 0"),M::parse("M0 0 Q1 1 2 0 Q3 -1 4 0"));
    }
    #[test]
    fn metric_path_in_widescreen(){
        let path=deckcraft_anim::MotionPath::parse("M 0 0 L 1 0 L 1 1 E").fit_aspect(1600.,900.);
        let (x,y)=path.at(0.5);
        assert!((x-0.78125).abs()<1e-9 && y.abs()<1e-9);
        assert_eq!(path.at(1.),(1.,1.));
    }
    #[test]
    fn ramp_and_bounce_share_the_same_clock(){
        use deckcraft_anim::ease;
        assert!(ease(0.2,0.5,0.,0.3)<ease(0.2,0.,0.,0.3));
        for i in 0..=1000{
            let p=i as f64/1000.;
            assert!((0.0..=1.0).contains(&ease(p,0.7,0.6,0.3)));
        }
    }
}
mod semantics;
mod visual;
mod text_paint;
mod chart_paint;
mod diagrams;
mod crossing;
mod typography;
#[cfg(feature="layout-audit")]
#[path="../audit/layout.rs"]
pub mod audit;
mod plots;
use deckcraft_anim::{TriggerPlay,ShowState, Timeline};
use deckcraft_model::{Presentation, ShapeId, ShapeKind};
use deckcraft_render::{ParaState, RenderOpts, ShapeState, render_slide};
use std::{
    ffi::CStr,
    os::raw::c_char,
    panic::{AssertUnwindSafe, catch_unwind},
    ptr, slice,
    sync::Once,
};
#[unsafe(no_mangle)]
pub unsafe extern "C" fn core_fonts(h:*const std::ffi::c_void,dst:*mut u8,cap:usize)->usize{
    let text=&unsafe{&*h.cast::<Core>()}.font_report;
    if cap>text.len() && !dst.is_null(){unsafe{
        ptr::copy_nonoverlapping(text.as_ptr(),dst,text.len());
        *dst.add(text.len())=0;
    }}
    text.len()+1
}
fn playback_timeline(doc:&Presentation,slide:usize,meta:&[semantics::Meta])->Timeline {
    let mut tl=ShowState::timeline(doc,slide);
    if let Some(m)=meta.get(slide){
        let mut count=std::collections::HashMap::<u32,usize>::new();
        for (i,a) in doc.slides[slide].animations.iter().enumerate(){
            if a.class!=deckcraft_model::AnimClass::Path{continue;}
            let n=count.entry(a.shape.0).or_default();
            if let Some(&(outer,inner))=m.ramps.get(&a.shape.0).and_then(|pairs|pairs.get(*n))
                && inner!=(0.,0.){tl.motion_timing(i,outer,inner);}
            *n+=1;
        }
    }
    tl
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn core_raster(cb:raster::Raster){
    let _=raster::RASTER.set(cb);
}
static FONTS: Once = Once::new();
struct Core {
    masks:raster::Cache,
    fonts: deckcraft_fonts::DocumentFaces,
    font_report:String,
    doc: Presentation,
    show: ShowState,
    tl: Timeline,
    meta: Vec<semantics::Meta>,
    triggers: Vec<TriggerPlay>,
    interactive: bool,
    crossing:Option<crossing::Crossing>,

}
#[repr(C)]
pub struct Info {
    page: u32,
    pages: u32,
    step: u32,
    steps: u32,
    playing: u32,
    ended: u32,
    duration: i64,
    count: u32,
    flags: u32,
    tracks: [Track; 8],
}
#[repr(C)]
#[derive(Clone,Copy)]
pub struct Texture {
    id: u32, w: u32, h: u32, pixels: *const u8,
}
#[repr(C)]
#[derive(Clone,Copy)]
pub struct Track {
    id: u32,
    video: u32,
    delay: i64,
    bytes: *const u8,
    len: usize,
    begin:i64,tail:i64,times:u32,pages:u32,
}
fn guarded(f: impl FnOnce() -> i32) -> i32 {
    catch_unwind(AssertUnwindSafe(f)).unwrap_or(-5)
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn core_open(path: *const c_char, original: u32) -> *mut std::ffi::c_void {
    catch_unwind(|| -> Option<_> {
        let name = unsafe { CStr::from_ptr(path) }.to_str().ok()?;
        let bytes = std::fs::read(name).ok()?;
        let mut doc = if name.to_lowercase().ends_with(".ppt") {
            deckcraft_ppt::import(&bytes).ok()?
        } else {
            deckcraft_pptx::import(&bytes).ok()?
        };
        if doc.slides.is_empty() {
            return None;
        }
        FONTS.call_once(|| {
            #[cfg(windows)]
            let _ = deckcraft_render::EMPTY_EMF.set(windows_emf::draw);
            let db=deckcraft_fonts::FontDb::global();
            db.load_system_fonts();
            // Stabilize equal-weight glyph fallback before loading any slide-specific display fonts.
            #[cfg(windows)]
            if db.has_family("Microsoft YaHei"){let _=db.face("Microsoft YaHei","Regular");}
        });
        let (fonts,font_report)=document_fonts::prepare(&doc,original!=0);
        let _scope=fonts.enter();
        let meta=semantics::load(&bytes,doc.slides.len());
        visual::prepare(&mut doc,&meta);
        let show = ShowState::start_at(&doc, 0);
        let tl = playback_timeline(&doc,0,&meta);
        Some(
            Box::into_raw(Box::new(Core {masks:Default::default(),fonts,font_report,
                meta, triggers:vec![], interactive:false,crossing:None,
                doc,
                show,
                tl,

            }))
            .cast(),
        )
    })
    .ok()
    .flatten()
    .unwrap_or(ptr::null_mut())
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn core_free(h: *mut std::ffi::c_void) {
    let _ = guarded(|| {
        let c = unsafe { Box::from_raw(h.cast::<Core>()) };
        deckcraft_render::release_document_images(&c.doc);
        drop(c);
        0
    });
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn core_move(
    h: *mut std::ffi::c_void,
    op: u32,
    page: u32,
    info: *mut Info,
) -> i32 {
    guarded(|| {
        let c = unsafe { &mut *h.cast::<Core>() };
        let _scope=c.fonts.enter();
        let doc = &c.doc;
        let before=c.show.slide;
        if c.interactive {
            if let Some(t)=c.triggers.last_mut(){t.step+=1;t.t=0.;}
            c.interactive=false;
        }
        match op {
            0 => {}
            1 => {
                c.show.next(doc);
            }
            2 => {
                c.show.prev(doc);
            }
            3 => {
                if page == 0 || page as usize > doc.slides.len() {
                    return -1;
                }
                c.show = ShowState::start_at(doc, page as usize - 1);
            }
            5 => {},
            4 => {
                c.show.step_done(doc);
            }
            _ => return -1,
        }
        let s = &c.show;
        if s.slide >= doc.slides.len() {
            return -2;
        }
        c.crossing=None;
        let entering=op==0||op==3||before!=s.slide;
        if entering {c.triggers.clear();}
        c.tl = playback_timeline(doc,s.slide,&c.meta);
        let mut state = Info {
            page: s.slide as u32 + 1,
            pages: doc.slides.len() as u32,
            step: s.step as u32,
            steps: c.tl.steps() as u32,
            playing: s.playing as u32,
            ended: s.ended as u32,
            duration: 0,
            count: 0, flags:if entering {1}else{0},
            tracks: [Track{id:0,video:0,delay:0,bytes:ptr::null(),len:0,begin:0,tail:0,times:1,pages:1};8],
        };
        unsafe { info.write(Info { ..state }) };
        let slide=&doc.slides[s.slide];
        if op==5 {
            let Some((to,action))=semantics::click(c,page) else{return -1};
            if action!=0 {
                if action==3||action==4{return -2;}
                let Some(t)=semantics::track(c,to,0,page,0) else{return -6};
                state.tracks[0]=t;state.count=1;
            }
            let trigger=ShapeId(page);
            let steps=c.tl.trigger_steps(trigger);
            if steps>0 {
                let step=c.triggers.iter().find(|x|x.trigger==trigger).map(|x|x.step%steps).unwrap_or(0);
                c.triggers.retain(|x|x.trigger!=trigger);
                c.triggers.push(TriggerPlay{trigger,step,t:0.});
                state.duration=(c.tl.trigger_step_duration(trigger,step)*1e6).round() as i64;
                if action!=0 {state.duration=0;}
            }
            c.interactive=steps>0;
            state.playing=1;
        } else if s.playing {
            state.duration=(c.tl.step_duration(s.step)*1e6) as i64;
            let cues=c.tl.media_cues(s.step,-1.,f64::INFINITY);
            if cues.len()>8{return -6;}
            if !cues.is_empty(){
                state.duration=c.tl.effects().iter()
                    .filter(|e|e.sequence==deckcraft_anim::Sequence::Main&&e.step==s.step&&e.class!=deckcraft_model::AnimClass::Media)
                    .map(|e|(((e.start+e.span)*1e6).round() as i64).max(1)).max().unwrap_or(0);
            }
            for cue in &cues {
                let effect=&slide.animations[cue.anim];
                if effect.effect=="stop"||effect.effect=="pause"||state.tracks[..state.count as usize].iter().any(|t|t.id==cue.shape.0){return -6;}
                let index=slide.animations[..cue.anim].iter().filter(|a|a.shape==cue.shape&&a.trigger.is_none()&&a.class==deckcraft_model::AnimClass::Media).count();
                let Some(mut t)=semantics::track(c,cue.shape.0,(cue.start*1e6).round() as i64,0,index) else{return -6};
                t.times=t.times.max(effect.repeat);
                state.tracks[state.count as usize]=t;
                state.count+=1;
            }
        }
        if entering && !s.ended {
            if let Some(tr)=&slide.transition {
                if op==1 && before!=s.slide && tr.duration_ms>0 && !matches!(tr.kind.as_str(),"none"|"cut"|""){
                    let span=i64::from(tr.duration_ms.min(60000))*1000;
                    c.crossing=Some(crossing::Crossing::new(before,span));
                    state.playing=1;
                    state.duration=state.duration.saturating_add(span);
                    for layer in &mut state.tracks[..state.count as usize] {
                        layer.delay=layer.delay.saturating_add(span);
                    }
                }
                if tr.stop_sound||tr.sound.is_some(){state.flags|=2;}
                if let Some(item)=tr.sound.and_then(|id|doc.media(id)).filter(|m|!m.data.is_empty()&&m.link.is_none()){
                    if state.count>=8{return -6;}
                    state.tracks[state.count as usize]=Track{id:u32::MAX,video:0,delay:0,bytes:item.data.as_ptr(),len:item.data.len(),
                        begin:0,tail:0,times:if tr.sound_loop{u32::MAX}else{1},pages:u32::MAX};
                    state.count+=1;state.playing=1;
                }
            }
        }
        if state.count>0 {
            let mut n=state.count as usize;
            for sh in &slide.shapes{
                if n>=8{break;}
                if state.tracks[..n].iter().any(|t|t.id==sh.id.0){continue;}
                if let Some(t)=semantics::track(c,sh.id.0,-1,0,0){state.tracks[n]=t;n+=1;}
            }
        }
        unsafe {
            info.write(state);
        }
        0
    })
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn core_draw(h:*mut std::ffi::c_void,page:u32,w:u32,height:u32,us:i64,textures:*const Texture,count:usize,dst:*mut u8)->i32{
    unsafe{core_draw_region(h,page,w,height,us,textures,count,dst,0,0,w,height)}
}
// Only restrict rendering when all changing objects are simple translated
// shapes. Text overflow, transforms and filters require the entire viewport.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn core_damage(h:*const std::ffi::c_void,w:u32,height:u32,prev:i64,now:i64,out:*mut u32)->i32{
    guarded(||{
        let c=unsafe{&*h.cast::<Core>()};
        if c.crossing.is_some()||!c.show.playing || !c.triggers.is_empty(){return -1;}
        let slide=&c.doc.slides[c.show.slide];
        let z=c.doc.slide_size;
        let k=(w as f64/z.width).min(height as f64/z.height);
        let mut r=[w,height,0,0];
        for e in c.tl.effects(){
            if e.sequence!=deckcraft_anim::Sequence::Main || e.step!=c.show.step || e.class==deckcraft_model::AnimClass::Media{continue;}
            if e.class!=deckcraft_model::AnimClass::Path{return -1;}
            let Some(sh)=slide.shapes.iter().find(|s|s.id==e.shape) else{return -1};
            let Some(x)=sh.xfrm else{return -1};
            if x.rot!=0. || sh.effects.is_some()||sh.text.is_some()||sh.style.is_some()||!matches!(sh.kind,ShapeKind::Shape){return -1;}
            for t in [prev,now]{
                let a=c.tl.state(e.shape,None,e.step,t as f64/1e6);
                if a.rotate!=0.||a.scale_x!=1.||a.scale_y!=1.{return -1;}
                let left=(w as f64-z.width*k)/2.+(x.x+a.offset_x)*k;
                let top=(height as f64-z.height*k)/2.+(x.y+a.offset_y)*k;
                let pad=8.+sh.line.as_ref().map(|v|v.width.unwrap_or(1.)*k).unwrap_or(0.);
                r[0]=r[0].min((left-pad).floor() as u32);
                r[1]=r[1].min((top-pad).floor() as u32);
                r[2]=r[2].max(((left+x.w*k+pad).ceil() as u32).min(w));
                r[3]=r[3].max(((top+x.h*k+pad).ceil() as u32).min(height));
            }
        }
        if r[2]<=r[0]||r[3]<=r[1]{return -1;}
        unsafe{ptr::copy_nonoverlapping(r.as_ptr(),out,4)};
        0
    })
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn core_draw_region(
    h: *mut std::ffi::c_void,
    page: u32,
    w: u32,
    height: u32,
    us: i64,
    textures: *const Texture,
    count: usize,
    dst: *mut u8,
    left:u32,top:u32,rw:u32,rh:u32,
) -> i32 {
    guarded(|| {
        let c = unsafe { &*h.cast::<Core>() };
        let _scope=c.fonts.enter();
        let doc = &c.doc;
        let _native=deckcraft_render::native_mask::start(if std::env::var_os("DECK_DISABLE_DWRITE").is_some(){0}else{18},Box::new(raster::Native(ptr::null_mut(),c.masks.clone())));
        let i = if page == 0 {
            c.show.slide
        } else {
            page as usize - 1
        };
        if i >= doc.slides.len() {
            return -1;
        }
        let z = doc.slide_size;
        let scale = (w as f64 / z.width).min(height as f64 / z.height);
        let prefix=c.crossing.as_ref().filter(|_|page==0);
        let t=us.saturating_sub(prefix.map_or(0,|x|x.span)).max(0) as f64/1e6;
        let mut triggers=c.triggers.clone();
        if c.interactive {if let Some(last)=triggers.last_mut(){last.t=t;}}
        let main_t=if c.show.playing{t}else{0.};
        let widths=visual::swivel(c,i,main_t);
        let state = |id| {
            let mut st=ShapeState {
            paras: c
                .tl
                .paragraph_targets(id)
                .into_iter()
                .map(|idx| {
                    (
                        idx,
                        ParaState::from(c.tl.state_with(id, Some(idx), c.show.step, main_t,&triggers)),
                    )
                })
                .collect(),
            ..ShapeState::from(c.tl.state_with(id, None, c.show.step, main_t,&triggers))
            };
            visual::asymmetric(c,i,main_t,id,&mut st);
            if let Some((_,width))=widths.iter().find(|(shape,_)|*shape==id){st.scale.0=*width;}
            st
        };
        let mut live=Vec::new();
        if count>8 {return -1;}
        if count>0 {
            for plane in unsafe {slice::from_raw_parts(textures,count)} {
                let buf=unsafe {slice::from_raw_parts(plane.pixels,plane.w as usize*plane.h as usize*4)};
                live.push((ShapeId(plane.id),plane.w,plane.h,buf));
            }
        }
        let opts = RenderOpts {
            scale,
            size: Some((rw, rh)),
            offset: (
                (w as f64 - z.width * scale) / 2.-left as f64,
                (height as f64 - z.height * scale) / 2.-top as f64,
            ),
            layers: &live,
            state: if page == 0 { Some(&state) } else { None },
            ..Default::default()
        };
        let frame = if page==0 {visual::frame(c,i,main_t)}else{None}.or_else(||visual::diagram_strokes(doc,i,scale));
        let im = prefix.filter(|x| us<x.span).and_then(|x|x.draw(doc,i,us,&opts))
            .unwrap_or_else(||render_slide(frame.as_ref().unwrap_or(doc), i, &opts));
        if im.pixels.len() != rw as usize * rh as usize * 4 {
            return -5;
        }
        unsafe { ptr::copy_nonoverlapping(im.pixels.as_ptr(), dst, im.pixels.len()) };
        0
    })
}
// Geometry for a cached, non-animated media step. Unsupported transforms
// retain the regular renderer, including nested group coordinates.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn core_video_uv(h:*const std::ffi::c_void,id:u32,w:u32,height:u32,out:*mut f32)->i32 {
    guarded(||{
        let c=unsafe{&*h.cast::<Core>()};
        let Some(slide)=c.doc.slides.get(c.show.slide) else{return -1};
        let Some(sh)=slide.shapes.iter().find(|s|s.id.0==id) else{return -1};
        let (ShapeKind::Media(mc),Some(x))=(&sh.kind,sh.xfrm) else{return -1};
        if !mc.video || x.rot!=0. || x.flip_h || x.flip_v || !(x.w>0. && x.h>0.)
            || slide.animations.iter().any(|a|a.shape==sh.id && a.class!=deckcraft_model::AnimClass::Media){return -1;}
        let z=c.doc.slide_size;
        let scale=(w as f64/z.width).min(height as f64/z.height);
        let [l,t,r,b]=mc.crop;
        if [l,t,r,b].iter().any(|v|!(0.0..1.0).contains(v))||l+r>=1.||t+b>=1.{return -1;}
        let dx=(1.-l-r)/(scale*x.w);
        let dy=(1.-t-b)/(scale*x.h);
        let u=l-dx*(x.x*scale+(w as f64-z.width*scale)/2.);
        let v=t-dy*(x.y*scale+(height as f64-z.height*scale)/2.);
        let uv=[dx as f32,dy as f32,u as f32,v as f32];
        if !uv.iter().all(|n|n.is_finite()){return -1;}
        unsafe{ptr::copy_nonoverlapping(uv.as_ptr(),out,4)};
        0
    })
}
#[cfg(windows)]
mod windows_emf;

// Static SDK metadata. This path never advances the show or activates media.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn core_metadata(h: *const std::ffi::c_void, pages: *mut u32, aspect: *mut f64) -> i32 {
    guarded(|| {
        let c = unsafe { &*h.cast::<Core>() };
        let size = c.doc.slide_size;
        unsafe {
            *pages = c.doc.slides.len() as u32;
            *aspect = size.width / size.height;
        }
        0
    })
}
