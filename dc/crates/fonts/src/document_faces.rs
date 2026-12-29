//! Document-private fonts. No mutation of the system or process catalogue.
use super::*;
use std::{cell::RefCell, sync::Arc, rc::Rc, marker::PhantomData};
#[derive(Clone,Default)]
struct Set{ items:Vec<(String,Arc<FontFace>)>, bundled:Option<std::path::PathBuf> }
thread_local!{static ACTIVE: RefCell<Vec<Arc<Set>>> = const {RefCell::new(Vec::new())};}
#[derive(Default)]
pub struct DocumentFaces(Arc<Set>);
pub struct FaceScope(PhantomData<Rc<()>>);
impl Drop for FaceScope {
    fn drop(&mut self){ACTIVE.with(|s|{s.borrow_mut().pop();});}
}
impl DocumentFaces {
    pub fn add(&mut self, alias:&str, data:Vec<u8>)->usize {
        let bytes:Arc<[u8]>=data.into();
        let set=&mut Arc::make_mut(&mut self.0).items;
        let start=set.len();
        for (i,family,style,coords) in enumerate_faces(&bytes).into_iter().take(32) {
            if let Some(face)=make_face(FontBytes::Owned(bytes.clone()),i,family,style,coords){
                set.push((alias.to_owned(),Arc::new(face)));
            }
        }
        set.len()-start
    }
    pub fn alias(&mut self,name:&str,face:Arc<FontFace>){
        Arc::make_mut(&mut self.0).items.push((name.to_owned(),face));
    }
    pub fn bundle(&mut self,dir:std::path::PathBuf){Arc::make_mut(&mut self.0).bundled=Some(dir);}
    pub fn enter(&self)->FaceScope {
        ACTIVE.with(|s|s.borrow_mut().push(self.0.clone()));
        FaceScope(PhantomData)
    }
}
pub(crate) fn lookup(name:&str,style:&str)->Option<Arc<FontFace>>{
    ACTIVE.with(|active|{
        let stack=active.borrow();
        let set=stack.last()?;

        let (w,it)=(style_weight(style),style_italic(style));
        set.items.iter().filter(|(alias,f)|alias.eq_ignore_ascii_case(name)||f.family.eq_ignore_ascii_case(name))
            .min_by_key(|(_,f)|(it!=f.italic) as u32*1200+(f.weight-w).abs() as u32)
            .map(|(_,f)|f.clone()).or_else(||bundled(set.bundled.as_ref()?,name,style))
    })
}
fn bundled(dir:&std::path::Path,name:&str,style:&str)->Option<Arc<FontFace>>{
    use std::sync::{OnceLock,Mutex};
    use std::collections::HashMap;
    let (family,suffix)=[("思源黑体","Sans"),("思源宋体","Serif"),("Source Han Sans","Sans"),("Source Han Serif","Serif")]
        .into_iter().find_map(|(prefix,f)|name.strip_prefix(prefix).map(|r|(f,r.trim())))?;
    let suffix=suffix.strip_prefix("CN").or_else(||suffix.strip_prefix("SC")).unwrap_or(suffix).trim();
    let weight=match suffix{
        ""| "Regular"|"常规"=>match style_weight(style) as i32{..=349=>"Light",350..=449=>"Regular",450..=599=>"Medium",600..=799=>"Bold",_=>"Heavy"},
        "ExtraLight"|"Light"|"细体"=>"Light","Normal"|"Medium"=>"Medium","Bold"|"粗体"=>"Bold","Heavy"|"Black"=>"Heavy",_=>return None
    };
    static CACHE:OnceLock<Mutex<HashMap<std::path::PathBuf,Option<Arc<FontFace>>>>>=OnceLock::new();
    let mut cache=CACHE.get_or_init(Default::default).lock().ok()?;
    let path=dir.join(format!("SourceHan{family}CN-{weight}.otf"));
    cache.entry(path).or_insert_with_key(|p|{
        if std::fs::metadata(p).ok()?.len()>32<<20{return None;}
        let bytes=std::fs::read(p).ok()?;
        let (idx,f,s,c)=enumerate_faces(&bytes).into_iter().next()?;
        make_face(FontBytes::Owned(bytes.into()),idx,f,s,c).map(Arc::new)
    }).clone()
}
