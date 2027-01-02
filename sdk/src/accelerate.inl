// Owned by the player. Scene data belongs to the single compositor thread.
// The FFmpeg device lock serializes D3D11 immediate-context operations.
std::unique_ptr<gpu::Device> graphics;
std::unique_ptr<gpu::Scene> scene;
std::atomic<bool> fast{false};
bool triedDevice=false;
std::atomic<uint64_t> hwFrames{},swFrames{},gpuFrames{},fallbacks{},skipped{};
std::atomic<bool> realtime{};
char adapter[160]{};
gpu::Pool pool;
ds_texture_cb textureCb=nullptr;
std::atomic<uint64_t> delivered{},readbacks{},uploads{},retired{},textureErrors{},animated{};
bool forceReset=false;
// A blocked consumer or a slow ReleaseSync alone is not a reason to
// recycle healthy decoders. Track actual hardware decode/composition waits.
// Only the control thread clears this flag, after joining the old workers.
std::atomic<bool> recycleAfterStall{};
int64_t dynamicUntil=0,lastPaint=-1;
bool ensureDevice(){
    if(!triedDevice){
        triedDevice=true;
        auto device=std::make_unique<gpu::Device>();
        device->open(mediaAvailable());
        graphics=std::move(device);
        std::lock_guard l(mu);memcpy(adapter,graphics->name,sizeof(adapter));
    }
    return bool(graphics);
}
// One in-flight handoff, never a queue of old frames. If publication
// blocks, the compositor can use the other two slots. Only textureGate
// admits a consumer, preserving the isolated callback serialization rule.
std::thread publisher;
Video pendingTexture{};
bool publishing=false,asyncPublish=false;
uint64_t commandEpoch=0,pendingEpoch=0;
int64_t lastPublished=-1;
void emitTexture(const Video& v,bool background=false) noexcept {
    if(!textureCb)return;
    try{
        if(!graphics)throw std::runtime_error("no texture device");
        auto lease=v.shared;
        if(!lease){
            lease=pool.acquire(*graphics,cfg.width,cfg.height,retired);
            gpu::Device::Lock lock(*graphics);
            graphics->ctx->UpdateSubresource(lease->slot->texture.Get(),0,nullptr,v.data.data(),cfg.width*4,0);
            ++uploads;
        }
        auto& s=*lease->slot;
        ds_shared_texture desc{s.handle,s.id,graphics->luid.LowPart,graphics->luid.HighPart,
            cfg.width,cfg.height,DXGI_FORMAT_R8G8B8A8_UNORM,v.pts,uint32_t(bool(v.shared))};
        lease->publish();
        // ReleaseSync can stall in the driver even if composition completed
        // on time. Do not send an obsolete frame to a live, isolated sink.
        std::unique_lock<std::mutex> serial(textureGate,std::defer_lock);
        if(background)serial.lock();
        if(v.shared&&asyncPublish){
            bool stale;
            {
                std::lock_guard l(mu);
                stale=cancel||state.phase!=DS_PLAYING||v.pts<=lastPublished||
                      (background&&pendingEpoch!=commandEpoch)||
                      (realtime&&position()>v.pts+50000);
                if(!stale)lastPublished=v.pts;
            }
            if(stale){
                if(serial.owns_lock())serial.unlock();
                lease->retract();
                return;
            }
        }
        CallbackScope scope;
        textureCb(cfg.user,&desc);
        ++delivered;
    }catch(...){++textureErrors;}
}
void publishLoop() noexcept {
    for(;;){
        std::unique_lock l(mu);
        wake.wait(l,[&]{return cancel||pendingTexture.shared;});
        if(!pendingTexture.shared)return;
        auto frame=std::move(pendingTexture);
        const bool send=!cancel;
        l.unlock();
        const auto start=Clock::now();
        if(send)emitTexture(frame,true);
        frame.shared.reset();
        recordOutput(start);
        l.lock();
        publishing=false;--outputPending;wake.notify_all();
    }
}
void recordOutput(Clock::time_point start){
    const uint64_t elapsed=std::chrono::duration_cast<us>(Clock::now()-start).count();
    auto old=peakOutput.load();
    while(old<elapsed&&!peakOutput.compare_exchange_weak(old,elapsed)){}
}
void prepareScene(const gpu::Input* in,size_t n,int64_t at=0,bool refresh=false){

    uint32_t rect[4]={0,0,cfg.width,cfg.height};
    if(refresh){
        std::lock_guard l(core);
        core_damage(doc,cfg.width,cfg.height,lastPaint,at,rect);
    }
    D3D11_BOX box{rect[0],rect[1],0,rect[2],rect[3],1};
    auto paint=[&](int white){
        uint32_t pixel[2]={0xff000000,0xffffffff};
        Texture test[8]{};
        for(size_t i=0;i<n;i++)test[i]={in[i].id,1,1,reinterpret_cast<uint8_t*>(&pixel[white==int(i)])};
        auto w=box.right-box.left,h=box.bottom-box.top;
        std::vector<uint8_t> pixels(size_t(w)*h*4);
        std::lock_guard l(core);
        if(core_draw_region(doc,0,cfg.width,cfg.height,at,test,n,pixels.data(),box.left,box.top,w,h))
            throw std::runtime_error("region render");
        return pixels;
    };
    auto uv=[&](unsigned id,float* values){
        std::lock_guard l(core);
        if(core_video_uv(doc,id,cfg.width,cfg.height,values))throw std::runtime_error("unsupported transform");
    };
    if(refresh)scene->refresh(*graphics,paint,box);
    else{
        auto next=std::make_unique<gpu::Scene>();
        next->prepare(*graphics,cfg.width,cfg.height,in,n,paint,uv,textureCb!=nullptr);
        scene=std::move(next);
    }
    lastPaint=at;
}
void prepareGraphics(const Info& m){
    fast=false;scene.reset();
    dynamicUntil=m.duration;lastPaint=-1;
    if(!m.count||cfg.width<960||cfg.height<540)return;
    char value[8]{};
    if(GetEnvironmentVariableA("DECK_CPU",value,sizeof(value))==1&&value[0]=='1')return;
    gpu::Input list[8]{};size_t n=0;
    for(unsigned i=0;i<m.count;i++)if(m.tracks[i].video)list[n++].id=m.tracks[i].id;
    if(!n)return;
    try{
        if(!ensureDevice())return;
        prepareScene(list,n);
        fast=true;
    }catch(...){++fallbacks;}
}
Video composite(int64_t pts,const gpu::Input* in,size_t n,std::vector<uint8_t>* reuse=nullptr){
    if(n&&fast){
        try{
            auto at=std::min(pts,dynamicUntil);
            if(!scene->matches(in,n))prepareScene(in,n,at);
            else if(at!=lastPaint)prepareScene(in,n,at,true);
            Video result{pts,{}};
            if(textureCb)result.shared=pool.acquire(*graphics,cfg.width,cfg.height,retired);
            if(!textureCb||cfg.video){
                if(reuse)result.data.swap(*reuse);
                result.data.resize(size_t(cfg.width)*cfg.height*4);
            }
            scene->render(*graphics,in,result.data.empty()?nullptr:result.data.data(),
                result.shared?result.shared->slot.get():nullptr);
            if(!result.data.empty())++readbacks;
            if(dynamicUntil&&pts<=dynamicUntil)++animated;
            ++gpuFrames;
            return result;
        }catch(...){++fallbacks;fast=false;}
    }
    Texture layers[8]{};
    std::vector<uint8_t> tmp[8];
    for(size_t i=0;i<n;i++){
        auto& p=in[i];
        if(p.surface)tmp[i]=media::download(p.surface);
        layers[i]={p.id,unsigned(p.w),unsigned(p.h),p.surface?tmp[i].data():p.pixels};
    }
    return draw(pts,layers,n);
}
