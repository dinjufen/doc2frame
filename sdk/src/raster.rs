use std::{ffi::c_void,sync::OnceLock};
pub type Raster=unsafe extern "C" fn(*mut *mut c_void,u32,*const u8,u32,u32,u32,f32,f32,f32,u32,*mut i32,*mut u8)->i32;
pub static RASTER:OnceLock<Raster>=OnceLock::new();
type Key=(u32,u32,u32,u32,u32,u32);
type Entries=std::collections::HashMap<Key,([i32;4],Vec<u8>)>;
#[derive(Default,Clone)]
pub struct Cache(std::sync::Arc<std::sync::Mutex<(Entries,usize)>>);
pub struct Native(pub *mut c_void,pub Cache);
impl Drop for Native{
    fn drop(&mut self){
        if !self.0.is_null() && let Some(cb)=RASTER.get(){
            unsafe{cb(&mut self.0,0,std::ptr::null(),0,0,0,0.,0.,0.,0,std::ptr::null_mut(),std::ptr::null_mut());}
        }
    }
}
impl deckcraft_render::native_mask::Raster for Native{
    fn draw(&mut self,id:u32,b:&[u8],idx:u32,g:u32,em:f32,x:f32,y:f32,flags:u32,bounds:&mut [i32;4],mask:&mut [u8;16384])->bool{
        let key=(id,g,em.to_bits(),x.to_bits(),y.to_bits(),flags);
        if let Ok(cache)=self.1.0.lock() && let Some((rect,pixels))=cache.0.get(&key){
            *bounds=*rect;
            mask[..pixels.len()].copy_from_slice(pixels);
            return true;
        }
        let ok=RASTER.get().is_some_and(|cb|unsafe{cb(&mut self.0,id,b.as_ptr(),b.len() as u32,idx,g,em,x,y,flags,bounds.as_mut_ptr(),mask.as_mut_ptr())==1});
        if ok && (1..=128).contains(&bounds[2]) && (1..=128).contains(&bounds[3]) && let Ok(mut cache)=self.1.0.lock(){
            let size=(bounds[2]*bounds[3]) as usize;
            if cache.1+size>2<<20 || cache.0.len()>=4096{cache.0.clear();cache.1=0;}
            cache.1+=size;
            cache.0.insert(key,(*bounds,mask[..size].to_vec()));
        }
        ok
    }
}
