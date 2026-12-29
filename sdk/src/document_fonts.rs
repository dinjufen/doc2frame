use deckcraft_fonts::{DocumentFaces,FontDb,embedded_sfnt};
use deckcraft_model::{Presentation,Shape,ShapeKind};
use std::collections::BTreeSet;
use std::fmt::Write;
const MB:usize=1<<20;

#[cfg(windows)]
fn decoder()->Option<std::path::PathBuf>{
    use std::{ffi::{c_void,OsString},os::windows::ffi::OsStringExt};
    unsafe extern "system"{
        fn GetModuleHandleExW(flags:u32,addr:*const c_void,module:*mut *mut c_void)->i32;
        fn GetModuleFileNameW(module:*mut c_void,name:*mut u16,len:u32)->u32;
    }
    let mut module=std::ptr::null_mut();
    let mut buf=vec![0u16;32768];
    // Resolve against the containing binary, never against CWD or PATH.
    unsafe{
        if GetModuleHandleExW(6,decoder as *const c_void,&mut module)==0{return None;}
        let n=GetModuleFileNameW(module,buf.as_mut_ptr(),buf.len() as u32) as usize;
        if n==0||n>=buf.len(){return None;}
        let mut p=std::path::PathBuf::from(OsString::from_wide(&buf[..n]));
        p.set_file_name("deck-font.exe");
        Some(p)
    }
}
#[cfg(windows)]
fn expand(data:&[u8])->Option<Vec<u8>>{
    use std::{process::{Stdio,Command},os::windows::process::CommandExt,io::Write};
    let mut child=Command::new(decoder()?).creation_flags(0x08000000)
        .stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::null()).spawn().ok()?;
    let result={
        let mut pipe=child.stdin.take()?;
        pipe.write_all(&(data.len() as u32).to_le_bytes()).and_then(|_|pipe.write_all(data))
    };
    if result.is_err(){let _=child.kill();let _=child.wait();return None;}
    let output=child.wait_with_output().ok()?;
    output.status.success().then_some(output.stdout)
}
#[cfg(not(windows))]
fn expand(_: &[u8])->Option<Vec<u8>>{None}

fn flags(b:&[u8])->Option<u16>{
    let base=if b.starts_with(b"ttcf"){u32::from_be_bytes(b.get(12..16)?.try_into().ok()?) as usize}else{0};
    let count=u16::from_be_bytes(b.get(base+4..base+6)?.try_into().ok()?) as usize;
    for t in b.get(base+12..base+12+16*count)?.chunks_exact(16){
        if &t[..4]==b"OS/2" {
            let offset=u32::from_be_bytes(t[8..12].try_into().ok()?) as usize;
            if u32::from_be_bytes(t[12..16].try_into().ok()?)<10{return None;}
            return Some(u16::from_be_bytes(b.get(offset+8..offset+10)?.try_into().ok()?));
        }
    }
    None
}
fn wrapped_mtx(b:&[u8])->bool{
    if b.len()<82 || b[12..16]!=[4,0,0,0]{return false;}
    let n=u32::from_le_bytes(b[4..8].try_into().unwrap()) as usize;
    let p=&b[b.len().saturating_sub(n)..];
    if p.len()<14 || p[0]!=3{return false;}
    let block=u32::from_be_bytes([0,p[4],p[5],p[6]]);
    let raw=u32::from_be_bytes(p[10..14].try_into().unwrap())>>7 & 0xffffff;
    block>8388608 && block>raw*2
}
fn unpack(data:&[u8])->Result<(u16,Vec<u8>),&'static str>{
    if data.len()>32*MB||data.len()<12{return Err("长度超限或数据不足");}
    let bytes=if let Some(raw)=embedded_sfnt(data){
        raw.to_vec()
    }else if data.len()>=82 && data[34..36]==[0x4c,0x50] && data[12..16]==[4,0,0,0]{
        if u16::from_le_bytes([data[32],data[33]])&0x202!=0{return Err("限制嵌入或仅位图");}
        expand(data).ok_or("压缩解码不可用或失败")?
    }else{return Err("不支持的封装");};
    if bytes.starts_with(b"ttcf"){return Err("集合需逐字体核验");}
    let bits=flags(&bytes).ok_or("无法核验嵌入标记")?;
    if bits&0x202!=0{return Err("限制嵌入或仅位图");}
    Ok((bits,bytes))
}
fn register(face:Result<(u16,Vec<u8>),&'static str>,name:&str,faces:&mut DocumentFaces,budget:&mut usize)->Result<u16,&'static str>{
    let (bits,bytes)=face?;
    if bytes.len()>*budget{return Err("文稿字体超限");}
    *budget-=bytes.len();
    if faces.add(name,bytes)==0{return Err("字形解析失败");}
    Ok(bits)
}
fn list(shape:&Shape,set:&mut BTreeSet<String>){
    if let ShapeKind::Group{children,..}=&shape.kind{for child in children{list(child,set);}}
    if let Some(tx)=&shape.text{
        for p in &tx.paragraphs{
            for r in p.runs.iter().map(|r|&r.props).chain(std::iter::once(&p.def_props)){
                for f in [&r.font,&r.font_ea].into_iter().flatten(){
                    if !f.is_empty() && !f.starts_with('+') && set.len()<512 {set.insert(f.clone());}
                }
            }
        }
    }
}
fn safe(s:&str)->String{s.chars().filter(|c|!c.is_control()&&!matches!(c,'\u{202a}'..='\u{202e}'|'\u{2066}'..='\u{2069}')).take(96).collect()}
pub fn prepare(doc:&Presentation,original:bool)->(DocumentFaces,String){
    let mut faces=DocumentFaces::default();
    let mut report=String::from("字体预检 · 文稿显式字体与嵌入资源\n授权待核验。系统可用及嵌入标记均不证明直播或再分发授权。开源候选请使用官方 OFL 版本，替换后检查换行。\n");
    let mut budget=192*MB;
    let mut names=BTreeSet::new();
    #[cfg(windows)]
    if original && let Some(dir)=decoder().and_then(|p|p.parent().map(|p|p.join("fonts"))).filter(|p|p.is_dir()){
        faces.bundle(dir);
        report.push_str("随附字体 · 思源黑体 / 思源宋体 CN（OFL 1.1，缺失字重取最近可用项）\n");
    }
    if !original { report.push_str("Office 兼容 · 优先本机已安装字族，超长 MTX 使用系统回退。F9 切换原稿模式。\n"); }
    let mut work=Vec::new();
    for entry in &doc.embedded_fonts{
        names.insert(entry.typeface.clone());
        for (slot,id) in entry.faces().into_iter().enumerate(){
            let Some(id)=id else{continue};
            if work.len()==48{let _=writeln!(report,"字体数量超过限制");break;}
            work.push((entry.typeface.as_str(),slot,id));
        }
        if work.len()==48{break;}
    }
    // Bound live helper processes and commit in document order.
        std::thread::scope(|scope|{
            let mut pending=work.iter().map(|&(name,slot,id)|{
                let data=doc.media(id).map(|m|&m.data[..]);
                (name,slot,data.is_some_and(wrapped_mtx),scope.spawn(move||data.ok_or("资源缺失").and_then(unpack)))
            });
            let mut jobs:std::collections::VecDeque<_>=pending.by_ref().take(4).collect();
            while let Some((name,slot,wrapped,job))=jobs.pop_front(){
                let result=job.join().unwrap_or(Err("解码异常"));
                if let Some(next)=pending.next(){jobs.push_back(next);}
                let db=FontDb::global();
                let cff=!original && !db.has_family(name) && name.chars().any(|c|('一'..='鿿').contains(&c))
                    && result.as_ref().is_ok_and(|(_,b)|b.starts_with(b"OTTO")) && db.has_family("SimSun");
                let local=!original && (wrapped || cff || db.has_family(name));
                let mut unused=DocumentFaces::default();
                let state=match register(result,name,if local{&mut unused}else{&mut faces},&mut budget){
                    Ok(_) if cff=>{
                        faces.alias(name,db.face("SimSun","Regular"));
                        "已加载验证 · CFF 兼容替代 SimSun，原稿模式使用嵌入字体".to_owned()
                    }
                    Ok(_) if local=>"已加载验证 · 本机字族或系统替代".to_owned(),
                    Ok(bits)=>format!("已加载 fsType={bits:#06x}{}",if bits&4!=0{" (仅预览/打印，另核直播许可)"}else{""}),
                    Err(e)=>format!("回退 · {e}"),
                };
                let _=writeln!(report,"嵌入 {} {} · {}",safe(name),["常规","粗体","斜体","粗斜体"][slot],state);
            }
        });
    for slide in &doc.slides{for shape in &slide.shapes{list(shape,&mut names);}}
    let _scope=faces.enter();
    let db=FontDb::global();
    for name in names{
        let mapped=crate::typography::family(&name);
        let label=if db.has_family(&name){"可用"}else if name!=mapped{"别名或替代"}else{"未找到，按字形回退"};
        let serif=["宋","明朝","Serif","Times","Cambria","SimSun"].iter().any(|part|name.contains(part));
        let alternative=if serif{"思源宋体 / Noto Serif CJK SC"}else{"思源黑体 / Noto Sans CJK SC"};
        let _=writeln!(report,"{}  [{}]  {} · 开源候选 {}",safe(&name),label,safe(mapped),alternative);
    }
    (faces,report)
}
#[cfg(test)]
mod tests{
    use super::*;
    #[test]fn reject_restricted(){
        let mut data=vec![0;40];data[1]=1;data[5]=1;data[12..16].copy_from_slice(b"OS/2");
        data[23]=28;data[27]=12;data[37]=2;
        assert_eq!(flags(&data),Some(2));
        assert_eq!(unpack(&data).unwrap_err(),"限制嵌入或仅位图");
    }
}
