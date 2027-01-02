#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#define DECK_BUILD
#include <windows.h>
#include <timeapi.h>
#include "deck.h"
#include "deck_realtime.h"
#include "decode.hpp"
#include "gpu.hpp"
#include "dwrite.hpp"
#include <chrono>
#include <deque>
#include <thread>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <filesystem>
#include <delayimp.h>
#include <string_view>

extern "C" IMAGE_DOS_HEADER __ImageBase;
namespace {
std::filesystem::path sdkDirectory(){
    wchar_t path[32768];
    DWORD len=GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase),path,32768);
    if(!len||len>=32768)throw std::runtime_error("SDK path");
    return std::filesystem::path(path).parent_path();
}

// Resolve the entire delay-import table before starting any worker. A missing
// or incomplete media installation must never raise SEH on a decoder thread.
bool mediaAvailable(){
    static const bool ready=[]{
        auto dir=sdkDirectory();
        for(auto name:{"avutil-60.dll","swresample-6.dll","swscale-9.dll","avcodec-62.dll","avformat-62.dll"}){
            auto path=dir/name;
            HMODULE module=LoadLibraryExW(path.c_str(),nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            if(!module)module=LoadLibraryExA(name,nullptr,LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            if(!module)return false;
            HRESULT hr=__HrLoadAllImportsForDll(name);
            FreeLibrary(module);
            if(FAILED(hr))return false;
        }
        return true;
    }();
    return ready;
}
}


namespace {
using Clock=std::chrono::steady_clock;
using us=std::chrono::microseconds;
struct Track {uint32_t id,video;int64_t delay;const uint8_t* bytes;size_t len;int64_t begin,tail;uint32_t times,pages;};
// Some producers store only a filename in an embedded media part.
// Recognize text stubs without opening a path or suppressing codec errors
// for corrupt binary payloads. These parts have no playable bytes.
static bool filenameOnly(const Track& t){
    if(!t.bytes||t.len<5||t.len>512)return false;
    std::string_view s(reinterpret_cast<const char*>(t.bytes),t.len);
    while(!s.empty()&&(s.back()=='\r'||s.back()=='\n'))s.remove_suffix(1);
    auto dot=s.rfind('.');
    if(!dot||dot==s.npos||s.find_first_of("/\\:")!=s.npos)return false;
    for(unsigned char c:s)if(c<32||c==127)return false;
    auto ext=s.substr(dot);
    for(std::string_view known:{".avi",".mp3",".mp4",".m4a",".mov",".wav",".aac",".wma",".wmv",".webm",".mkv",".ogg",".flac"})
        if(ext.size()==known.size()&&!_strnicmp(ext.data(),known.data(),ext.size()))return true;
    return false;
}
struct Texture {uint32_t id,w,h;const uint8_t* pixels;};
struct Info {
    uint32_t page,pages,step,steps,playing,ended;
    int64_t duration;
    uint32_t count,flags;
    Track tracks[8];
};
extern "C" {
void* core_open(const char*,unsigned);
size_t core_fonts(const void*,char*,size_t);
void core_free(void*);
int core_damage(const void*,uint32_t,uint32_t,int64_t,int64_t,uint32_t*);
int core_draw_region(void*,uint32_t,uint32_t,uint32_t,int64_t,const Texture*,size_t,uint8_t*,uint32_t,uint32_t,uint32_t,uint32_t);
int core_video_uv(const void*,uint32_t,uint32_t,uint32_t,float*);
int core_hit(void*,uint32_t,uint32_t,double,double,uint32_t*,uint32_t*,uint32_t*);
int core_move(void*,uint32_t,uint32_t,Info*);
int core_draw(void*,uint32_t,uint32_t,uint32_t,int64_t,const Texture*,size_t,uint8_t*);
}
struct Raw {int64_t pts;int w,h;std::vector<uint8_t> data;media::Surface surface;};
struct Video {int64_t pts;std::vector<uint8_t> data;std::shared_ptr<gpu::Lease> shared;};
struct Audio {int64_t pts;std::vector<int16_t> data;};
struct Timer {
    bool active=false;
    void set(bool on){
        if(on&&!active)active=timeBeginPeriod(1)==TIMERR_NOERROR;
        if(!on&&active){timeEndPeriod(1);active=false;}
    }
    ~Timer(){set(false);}
};
thread_local unsigned in_callback=0;
struct CallbackScope { CallbackScope(){++in_callback;} ~CallbackScope(){--in_callback;} };
bool dimensions(uint32_t w,uint32_t h){return w&&h&&w<=4096&&h<=4096;}
}

static void swap_rb(uint8_t* data,size_t n) noexcept {
    for(size_t i=0;i<n;i+=4)std::swap(data[i],data[i+2]);
}
struct ds_player {
    ds_log_cb logger=nullptr;
    uint32_t format=DS_RGBA8;
    ds_config cfg;
    void* doc=nullptr;
    std::mutex control,core,gate,mu,textureGate;
    bool isolatedTexture=false;
    unsigned outputPending=0;
    std::condition_variable wake;
    std::atomic<bool> cancel{false};
    std::thread decoderThread,compositor,dispatch;
    std::deque<Raw> raw;
    std::vector<uint8_t> spare;
    std::deque<Video> video;
    std::deque<Audio> audio;
    ds_state state{};
    Timer timer;
    Clock::time_point origin{};
    bool decoded=false,composed=false,hasVideo=false,started=false;
    int error=0;
    int64_t end=0;
    explicit ds_player(const ds_config& opts):cfg(opts){}
    bool continuity=false,pace=false;
    std::atomic<uint64_t> corrections{},heldUs{},peakLag{},reused{},peakDecode{},peakCompose{},peakOutput{};
    struct CachedVideo {
        AVCodecContext* ctx=nullptr;
        const uint8_t* bytes=nullptr;
        size_t size=0;
        void clear(){if(ctx)avcodec_free_context(&ctx);bytes=nullptr;size=0;}
        ~CachedVideo(){clear();}
    } codecs[4];
    void clearCodecs(){for(auto& c:codecs)c.clear();}
    // Under mu. Limit how far the presented timeline can run ahead of PCM.
    int64_t position() const {
        if(state.phase!=DS_PLAYING)return state.position_us;
        int64_t t=std::chrono::duration_cast<us>(Clock::now()-origin).count();
        return pace?std::min(t,timeAt(mixCursor)+10000):t;
    }
    ds_state snapshot(){
        std::lock_guard lk(mu);
        auto s=state;s.position_us=position();return s;
    }
    void event(uint32_t kind,int rc=0){
        if(logger){CallbackScope scope;logger(cfg.user,kind,rc,ds_result_name(rc));}
        if(cfg.event){auto s=snapshot();CallbackScope scope;cfg.event(cfg.user,kind,rc,&s);}
    }
    void output(const Video& v){
        emitTexture(v);
        if(cfg.video){
            std::vector<uint8_t> converted;
            const auto* pixels=v.data.data();
            if(format==DS_BGRA8){converted=v.data;swap_rb(converted.data(),converted.size());pixels=converted.data();}
            CallbackScope scope;cfg.video(cfg.user,pixels,cfg.width,cfg.height,cfg.width*4,v.pts);}
    }
    Video draw(int64_t pts,const Texture* layers=nullptr,size_t count=0){
        Video v{pts,std::vector<uint8_t>(size_t(cfg.width)*cfg.height*4)};
        std::lock_guard lk(core);
        if(core_draw(doc,0,cfg.width,cfg.height,pts,layers,count,v.data.data()))throw std::runtime_error("render");
        return v;
    }
    #include "accelerate.inl"
    template<class T> void push(std::deque<T>& q,T item,size_t cap){
        std::unique_lock lk(mu);
        wake.wait(lk,[&]{return cancel||error||q.size()<cap;});
        if(cancel||error)throw std::runtime_error("cancelled");
        q.emplace_back(std::move(item));wake.notify_all();
    }
    // Demux once, preserving each stream's timestamps. Reuse RGBA buffers
    // only after the compositor no longer needs them for an animation tick.
    void decode(Info m) noexcept {
        int64_t length=0;
        int rc=0;
        try {
            media::Decoder decoder(m.tracks[0].bytes,m.tracks[0].len,cancel);
            if(fast)decoder.device=graphics->av;
            length=m.tracks[0].delay+decoder.run([&](bool present){
                std::lock_guard lk(mu);hasVideo=present;wake.notify_all();
            },[&](int64_t t,std::vector<uint8_t>& pixels,int w,int h,media::Surface surface){
                ++(surface?hwFrames:swFrames);
                std::unique_lock lk(mu);
                wake.wait(lk,[&]{return cancel||error||raw.size()<2;});
                if(cancel||error)throw std::runtime_error("stopped");
                raw.push_back({m.tracks[0].delay+t,w,h,std::move(pixels),std::move(surface)});
                pixels.swap(spare);
                wake.notify_all();
            },[&](int64_t t,std::vector<int16_t> data){
                push(audio,Audio{m.tracks[0].delay+t,std::move(data)},64);
            });
        }catch(...){rc=DS_DECODE_ERROR;}
        std::lock_guard lk(mu);
        if(!cancel&&rc&&!error)error=rc;
        end=std::max(end,length);decoded=true;wake.notify_all();
    }
    // Merge the animation grid and native video PTS, retaining the previous
    // texture between video frames and after EOF. PCM never drives rendering.
    void compose(Info m) noexcept {
        const int64_t length=m.tracks[0].bytes?m.duration:std::max<int64_t>(1,m.duration);
        constexpr int64_t never=INT64_MAX;
        int64_t tick=length?0:never,index=0;
        Raw current{};
        int rc=0;
        try {
            for(;;){
                std::unique_lock lk(mu);
                wake.wait(lk,[&]{return cancel||error||decoded||!hasVideo||
                    !raw.empty()||tick<m.tracks[0].delay;});
                if(cancel||error)break;
                const int64_t next=raw.empty()?never:raw.front().pts;
                if(next==never&&tick==never)break;
                // 1 us tolerance covers rounding between FFmpeg and our FPS grid.
                const bool useVideo=next!=never&&(tick==never||next<=tick+1);
                const auto pts=useVideo?next:tick;
                if(useVideo){
                    spare.swap(current.data);
                    current=std::move(raw.front());raw.pop_front();wake.notify_all();
                }
                if(tick!=never&&tick<=pts+1){
                    if(tick==length)tick=never;
                    else tick=std::min(length,(++index * 1000000) / cfg.animation_fps);
                }
                lk.unlock();
                gpu::Input layer{m.tracks[0].id,current.w,current.h,current.data.data(),current.surface.get()};
                push(video,composite(pts,&layer,current.w?1:0),6);
            }
        }catch(...){rc=DS_INTERNAL;}
        std::lock_guard lk(mu);
        if(!cancel&&rc&&!error)error=rc;
        std::vector<uint8_t>().swap(spare);
        end=std::max(end,length);composed=true;wake.notify_all();
    }
    bool done() const {return decoded&&composed;}
    int64_t next_pts() const {
        int64_t t=INT64_MAX;
        if(!audio.empty())t=audio.front().pts;
        if(!video.empty())t=std::min(t,video.front().pts);
        if(t==INT64_MAX&&done())t=end;
        return t;
    }
    void schedule(){
        for(;;){
            {
                std::unique_lock lk(mu);
                if(cancel)return;
                if(state.phase==DS_PAUSED){wake.wait(lk);continue;}
                if(!started&&!error&&!done()&&video.size()<4&&audio.size()<32){wake.wait(lk);continue;}
                if(started&&!error){
                    int64_t t=next_pts();
                    if(t==INT64_MAX){wake.wait(lk);continue;}
                    if(t>position()){wake.wait_until(lk,origin+us(t));continue;}
                }
            }
            // Serialize the pause acknowledgement with the end of the last callback.
            std::lock_guard cb(gate);
            std::unique_lock lk(mu);
            if(cancel)return;
            if(state.phase==DS_PAUSED)continue;
            if(error){
                state.position_us=position();state.phase=DS_FAULT;timer.set(false);
                int rc=error;lk.unlock();event(DS_ERROR,rc);return;
            }
            if(!started){
                started=true;timer.set(true);origin=Clock::now();state.phase=DS_PLAYING;
                lk.unlock();event(DS_START);continue;
            }
            // The callback ABI remains lossless by default. Preview clients can
            // discard stale media frames, but audio always retains its PTS.
            if(realtime&&hasVideo){
                while(video.size()>1&&video[1].pts<=position()){
                    video.pop_front();++skipped;wake.notify_all();
                }
            }
            const int64_t due=next_pts();
            if(due==INT64_MAX||due>position())continue;
            if(!audio.empty()&&due==audio.front().pts){
                auto a=std::move(audio.front());audio.pop_front();wake.notify_all();lk.unlock();
                if(cfg.audio){CallbackScope scope;cfg.audio(cfg.user,a.data.data(),uint32_t(a.data.size()/2),a.pts);}
            }else if(!video.empty()){
                auto v=std::move(video.front());video.pop_front();wake.notify_all();lk.unlock();output(v);
            }else if(done()){
                state.position_us=end;timer.set(false);lk.unlock();
                Info m{};
                int rc;
                {std::lock_guard cg(core);rc=core_move(doc,4,0,&m);}
                lk.lock();state.step=m.step;state.phase=rc?DS_FAULT:DS_IDLE;lk.unlock();
                event(rc?DS_ERROR:DS_FINISH,rc);return;
            }
        }
    }
    #include "multi.inl"
    // Stop only the step clock on navigation. Audio marked numSld and
    // transition sounds retain the decoder, queued PCM and source cursor.
    void stop(bool navigate=false){
        {
            std::lock_guard lk(mu);cancel=true;
            for(auto& t:objects)if(!navigate||!t->carry)t->abort=true;
            wake.notify_all();
        }
        if(decoderThread.joinable())decoderThread.join();
        if(compositor.joinable())compositor.join();
        if(publisher.joinable())publisher.join();
        if(dispatch.joinable())dispatch.join();
        scene.reset();fast=false;if(!continuity)pool.clear();
        bool interrupted=false;
        {
            std::lock_guard lk(mu);
            interrupted=state.phase==DS_BUFFERING||state.phase==DS_PLAYING||state.phase==DS_PAUSED;
            state.position_us=position();pace=false;state.phase=doc?DS_IDLE:DS_EMPTY;
            for(auto& t:objects){
                if(!active(*t)||!interrupted)t->abort=true;

            }
            wake.notify_all();
        }
        releaseAborted();
        {
            std::lock_guard lk(mu);
            raw.clear();std::vector<uint8_t>().swap(spare);
            audio.clear();video.clear();timer.set(false);
        }
        if(graphics){
            gpu::Device::Lock lock(*graphics);
            graphics->ctx->ClearState();
            graphics->ctx->Flush();
        }
        if(interrupted&&objects.empty())event(DS_CANCEL);
    }
    void releaseAborted(){
        for(auto& t:objects)if(t->abort){
            if(t->worker.joinable())t->worker.join();
            if(active(*t))notifyObject(*t,DS_OBJ_CANCEL);
        }
        std::lock_guard lk(mu);
        std::erase_if(objects,[](auto& t){return t->abort.load();});
    }
    int click(uint32_t shape,uint32_t x,uint32_t y){
        if(!doc)return DS_STATE;
        if(!shape&&(x>=cfg.width||y>=cfg.height))return DS_INVALID;
        uint32_t target=0,action=0;
        int rc;
        {std::lock_guard l(core);rc=core_hit(doc,cfg.width,cfg.height,x,y,&shape,&target,&action);}
        if(rc)return rc;
        if(action){
            auto s=snapshot();
            unsigned cmd=0;
            if(s.phase==DS_PLAYING||s.phase==DS_PAUSED||s.phase==DS_BUFFERING){
                std::lock_guard l(mu);
                for(auto& o:objects)if(o->src.id==target){
                    cmd=action==4?DS_STOP:action==3?DS_HOLD:DS_PLAY;
                    if(action==2&&o->phase==DS_RUNNING)cmd=DS_HOLD;
                    if(action==2&&o->phase==DS_HELD)cmd=DS_CONTINUE;
                }
            }
            if(cmd)return objectControl(s.generation,target,cmd,1);
            if(action>=3)return DS_STATE;
        }
        return move(5,shape);
    }
    int move(uint32_t op,uint32_t page){
        if(!doc)return DS_STATE;
        if(op==3&&(!page||page>snapshot().pages))return DS_INVALID;
        auto old=snapshot();
        bool skip=op==1&&std::any_of(objects.begin(),objects.end(),[](auto& t){return t->carry&&t->src.id!=UINT32_MAX;});
        stop(op!=0);
        Info m{};
        int rc=core_move(doc,op,page,&m);
        if(!rc&&skip&&old.step<m.step&&!m.playing&&m.page==old.page&&m.step==m.steps)
            rc=core_move(doc,op,page,&m);
        Track missing[8]{};
        size_t absent=0;
        if(!rc&&m.count){
            uint32_t kept=0;
            const auto playing=m.count;
            for(uint32_t i=0;i<playing;i++){
                auto t=m.tracks[i];
                if(filenameOnly(t))missing[absent++]=t;
                else m.tracks[kept++]=t;
            }
            if(absent){
                // Entries following count are inactive click targets, not
                // autoplay tracks. Never promote them to the decoder slot.
                m.count=kept;
                if(kept)for(uint32_t i=playing;i<8&&m.tracks[i].bytes;i++)m.tracks[kept++]=m.tracks[i];
                while(kept<8)m.tracks[kept++]={};
            }
        }
        const bool hadCarry=!objects.empty();
        {
            std::lock_guard lk(mu);
            size_t slots=8-m.count;
            for(auto& t:objects){
                bool transition=t->src.id==UINT32_MAX;
                bool discard=rc||m.ended||!slots;
                if(transition)discard|=(m.flags&2)!=0;
                else discard|=m.page<t->originPage||m.page-t->originPage>=t->src.pages||
                    (op==3&&m.page==old.page);
                for(unsigned i=0;i<m.count;i++)discard|=m.tracks[i].id==t->src.id;
                if(discard)t->abort=true;else --slots;
            }
            wake.notify_all();
        }
        releaseAborted();
        // The driver can retain decoder heaps as long as the video device
        // lives. On page exit only audio can survive, so the device is idle.
        const bool recycle=old.page!=m.page&&(!textureCb||recycleAfterStall);
        if(forceReset||(graphics&&(recycle||FAILED(graphics->d->GetDeviceRemovedReason())))){
            forceReset=recycleAfterStall=false;
            clearCodecs();pool.clear();graphics.reset();triedDevice=false;
        }
        else if(graphics&&textureCb&&old.media&&old.page!=m.page){
            graphics->flushIdle();
        }
        if(hadCarry)event(objects.empty()?DS_CANCEL:DS_HANDOFF);
        const bool carry=!objects.empty();
        {
            std::lock_guard lk(mu);
            for(auto& t:objects){
                t->base-=state.position_us;
                t->audioBase-=mixCursor;
            }
            state={m.page,m.pages,m.step,m.steps,uint32_t(rc?DS_FAULT:DS_IDLE),m.count||carry?1u:0u,state.generation+1,0};
            cancel=false;started=composed=false;decoded=!m.tracks[0].bytes;hasVideo=bool(m.tracks[0].bytes);error=0;end=0;
        }
        if(rc){event(DS_ERROR,rc);return rc;}
        for(auto& o:objects)notifyObject(*o,DS_OBJ_CARRY);
        if(m.ended){event(DS_END);return DS_OK;}
        if(op==0)event(DS_OPEN);
        if((m.flags&1)||!m.playing)event(DS_PAGE);
        for(size_t i=0;i<absent;++i){
            if(listener){
                auto o=std::make_unique<Object>();
                o->src=missing[i];o->phase=DS_FAILED;o->stub=true;
                auto failed=o.get();
                {std::lock_guard lk(mu);objects.push_back(std::move(o));}
                notifyObject(*failed,DS_OBJ_ERROR,DS_DECODE_ERROR);
            }
            if(logger){CallbackScope scope;logger(cfg.user,DS_ERROR,DS_DECODE_ERROR,
                "Embedded media contains a filename only. Re-embed the original media.");}
        }
        if((m.count || m.tracks[0].bytes) && !mediaAvailable()){
            if((cfg.video || textureCb) && (!textureCb || ensureDevice()))output(draw(0));
            event(DS_ERROR,DS_UNSUPPORTED);
            return DS_UNSUPPORTED;
        }
        if(textureCb){
            try{if(!ensureDevice())return DS_UNSUPPORTED;}
            catch(...){triedDevice=false;return DS_UNSUPPORTED;}
        }
        if(!m.playing||m.count||absent||(m.flags&1))output(draw(0));
        if(m.playing||carry){
            {std::lock_guard lk(mu);state.phase=DS_BUFFERING;}
            try {
                prepareGraphics(m);
                auto& first=m.tracks[0];
                if(carry||m.count>1||(m.count&&(textureCb||listener||op==5||first.begin||first.tail||first.times!=1||first.pages>1))){
                    startGroup(m);
                    return DS_OK;
                }
                if(m.tracks[0].bytes)decoderThread=std::thread([this,m]{decode(m);});
                compositor=std::thread([this,m]{compose(m);});
                dispatch=std::thread([this]{schedule();});
            } catch(...){stop();throw;}
        }
        return DS_OK;
    }
    int hold(bool on){
        std::scoped_lock cb(gate,textureGate);
        {
            std::lock_guard lk(mu);
            if(on){
                if(state.phase!=DS_PLAYING&&state.phase!=DS_BUFFERING)return DS_STATE;
                ++commandEpoch;
                state.position_us=position();state.phase=DS_PAUSED;timer.set(false);
            }else{
                if(state.phase!=DS_PAUSED)return DS_STATE;
                origin=Clock::now()-us(state.position_us);
                state.phase=started?DS_PLAYING:DS_BUFFERING;timer.set(started);
            }
            wake.notify_all();
        }
        event(on?DS_PAUSE:DS_RESUME);return DS_OK;
    }
    void close(){
        stop();
        recycleAfterStall=false;
        clearCodecs();pool.clear();graphics.reset();triedDevice=false;
        if(doc){
            core_free(doc);doc=nullptr;
            {std::lock_guard lk(mu);auto g=state.generation;state={};state.generation=g;}
            event(DS_CLOSE);
        }
    }
};
template<class Fn> static int api(ds_player* p,Fn f) noexcept{
    if(!p)return DS_INVALID;
    if(in_callback)return DS_REENTRANT;
    try{std::lock_guard lk(p->control);return f();}catch(...){return DS_INTERNAL;}
}
extern "C" {
int ds_media_listen(ds_player* p,ds_object_cb cb){
    return api(p,[&]()->int{if(p->doc)return DS_STATE;p->listener=cb;return DS_OK;});
}
int ds_media_list(ds_player* p,ds_object* dst,uint32_t cap,uint32_t* n){
    if(!p||!n||(!dst&&cap))return DS_INVALID;
    std::lock_guard lk(p->mu);
    *n=uint32_t(p->objects.size());
    if(!dst)return DS_OK;
    if(cap<*n)return DS_INVALID;
    for(uint32_t i=0;i<*n;i++)dst[i]=p->readObject(*p->objects[i]);
    return DS_OK;
}
int ds_media_control(ds_player* p,uint64_t gen,uint32_t id,uint32_t cmd,float gain){
    return api(p,[&]{return p->objectControl(gen,id,cmd,gain);});
}
uint32_t ds_version(){return DS_ABI_VERSION;}
int ds_negotiate(uint32_t lo,uint32_t hi,uint32_t* out){
    if(!out)return DS_INVALID;
    *out=0;
    if(lo>hi)return DS_INVALID;
    if(lo>DS_ABI_VERSION || hi<DS_ABI_VERSION)return DS_UNSUPPORTED;
    *out=DS_ABI_VERSION;return DS_OK;
}
const char* ds_result_name(int rc){
    switch(rc){
    case DS_OK:return "DS_OK";case DS_INVALID:return "DS_INVALID";
    case DS_STATE:return "DS_STATE";case DS_OPEN_ERROR:return "DS_OPEN_ERROR";
    case DS_DECODE_ERROR:return "DS_DECODE_ERROR";case DS_INTERNAL:return "DS_INTERNAL";
    case DS_UNSUPPORTED:return "DS_UNSUPPORTED";case DS_REENTRANT:return "DS_REENTRANT";
    default:return "DS_UNKNOWN";
    }
}
int ds_set_log_callback(ds_player* p,ds_log_cb cb){
    return api(p,[&]{if(p->doc)return DS_STATE;p->logger=cb;return DS_OK;});
}
int ds_set_pixel_format(ds_player* p,uint32_t fmt){
    if(fmt>DS_BGRA8)return DS_INVALID;
    return api(p,[&]{if(p->doc)return DS_STATE;p->format=fmt;return DS_OK;});
}
int ds_render_page_ex(ds_player* p,uint32_t page,uint32_t w,uint32_t h,uint32_t fmt,uint8_t* dst,size_t cap){
    if(fmt>DS_BGRA8)return DS_INVALID;
    int rc=ds_render_page(p,page,w,h,dst,cap);
    if(!rc && fmt==DS_BGRA8)swap_rb(dst,size_t(w)*h*4);
    return rc;
}
int ds_create(const ds_config* c,ds_player** out){
    if(!out)return DS_INVALID;*out=nullptr;
    if(!c||c->size!=sizeof(ds_config)||c->abi!=DS_ABI_VERSION||!dimensions(c->width,c->height)
       ||!c->animation_fps||c->animation_fps>120)return DS_INVALID;
    try{dw::core_raster(dw::mask);*out=new ds_player(*c);return DS_OK;}catch(...){return DS_INTERNAL;}
}
int ds_get_state(ds_player* p,ds_state* s){
    if(!p||!s)return DS_INVALID;
    *s=p->snapshot();return DS_OK;
}
int ds_font_report(ds_player* p,char* out,size_t capacity,size_t* needed){
    return api(p,[&]()->int{
        if(!needed)return DS_INVALID;
        if(!p->doc)return DS_STATE;
        *needed=core_fonts(p->doc,out,capacity);
        return out && capacity<*needed?DS_INVALID:DS_OK;
    });
}
int ds_open(ds_player* p,const char* path){return ds_open_fonts(p,path,DS_FONT_OFFICE);}
int ds_open_fonts(ds_player* p,const char* path,unsigned policy){
    if(policy>DS_FONT_ORIGINAL)return DS_INVALID;
    return api(p,[&]()->int{
        if(!path||!*path)return DS_INVALID;
        void* doc=core_open(path,policy);if(!doc)return DS_OPEN_ERROR;
        p->close();p->doc=doc;return p->move(0,0);
    });
}
int ds_set_texture_callback(ds_player* p,ds_texture_cb cb){
    return api(p,[&]()->int{if(p->doc)return DS_STATE;p->isolatedTexture=false;p->textureCb=cb;return DS_OK;});
}
int ds_set_isolated_texture_callback(ds_player* p,ds_texture_cb cb){
    return api(p,[&]()->int{
        if(p->doc)return DS_STATE;
        if(!cb||p->cfg.video)return DS_INVALID;
        p->isolatedTexture=true;p->textureCb=cb;return DS_OK;
    });
}
int ds_reset_graphics(ds_player* p){
    return api(p,[&]()->int{
        if(!p->doc)return DS_STATE;
        p->forceReset=true;
        return p->move(3,p->snapshot().page);
    });
}
int ds_get_texture_stats(ds_player* p,ds_texture_stats* out){
    if(!p||!out)return DS_INVALID;
    *out={p->delivered.load(),p->readbacks.load(),p->uploads.load(),p->retired.load(),p->textureErrors.load(),p->animated.load()};
    return DS_OK;
}
int ds_get_gpu_stats(ds_player* p,ds_gpu_stats* out){
    if(!p||!out)return DS_INVALID;
    std::lock_guard lk(p->mu);
    *out={p->hwFrames.load(),p->swFrames.load(),p->gpuFrames.load(),p->fallbacks.load(),p->skipped.load()};
    memcpy(out->adapter_utf8,p->adapter,sizeof(p->adapter));
    return DS_OK;
}
int ds_set_continuity(ds_player* p,int enabled){
    return api(p,[&]()->int{if(p->doc)return DS_STATE;p->continuity=enabled!=0;return DS_OK;});
}
int ds_get_continuity_stats(ds_player* p,ds_continuity_stats* out){
    if(!p||!out)return DS_INVALID;
    *out={p->corrections.load(),p->heldUs.load(),p->peakLag.load(),p->reused.load(),
        p->peakDecode.load(),p->peakCompose.load(),p->peakOutput.load()};
    return DS_OK;
}
int ds_set_realtime(ds_player* p,int enabled){
    if(!p)return DS_INVALID;
    p->realtime=enabled!=0;return DS_OK;
}
int ds_next(ds_player* p){return api(p,[&]{return p->move(1,0);});}
int ds_prev(ds_player* p){return api(p,[&]{return p->move(2,0);});}
int ds_goto(ds_player* p,uint32_t page){return api(p,[&]{return p->move(3,page);});}
int ds_click(ds_player* p,uint32_t x,uint32_t y){return api(p,[&]{return p->click(0,x,y);});}
int ds_trigger(ds_player* p,uint32_t shape){return shape?api(p,[&]{return p->click(shape,0,0);}):DS_INVALID;}
int ds_pause(ds_player* p){return api(p,[&]{return p->hold(true);});}
int ds_resume(ds_player* p){return api(p,[&]{return p->hold(false);});}
int ds_render_page(ds_player* p,uint32_t page,uint32_t w,uint32_t h,uint8_t* dst,size_t cap){
    return api(p,[&]()->int{
        if(!p->doc)return DS_STATE;
        if(!page||!dimensions(w,h)||!dst||cap<size_t(w)*h*4)return DS_INVALID;
        std::lock_guard lk(p->core);return core_draw(p->doc,page,w,h,0,nullptr,0,dst);
    });
}
int ds_close(ds_player* p){return api(p,[&]{p->close();return DS_OK;});}
int ds_destroy(ds_player* p){
    if(!p)return DS_OK;
    int rc=ds_close(p);if(!rc)delete p;return rc;
}
}

#include "document.inl"
