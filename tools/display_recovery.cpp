// Hidden, muted viewer smoke test. Calls only our own window procedure.
// No system messages, power requests or display configuration changes.
#define wWinMain viewerMain
#include "../sdk/viewer/main.cpp"
#undef wWinMain
#include <stdexcept>
#define CHECK(x) do { if(!(x))throw runtime_error(#x); }while(0)
static void pump(){
    MSG msg{};
    while(PeekMessage(&msg,nullptr,0,0,PM_REMOVE)){
        TranslateMessage(&msg);DispatchMessage(&msg);
    }
    if(v.newFrame||v.rebuildTarget)v.paint();
    Sleep(3);
}
static void tickFor(unsigned ms){
    auto until=GetTickCount64()+ms;
    do{pump();}while(GetTickCount64()<until);
}
template<typename F> static void until(const char* tag,F ok){
    auto end=GetTickCount64()+9000;
    for(;;){
        pump();auto s=v.e.state();
        if(ok(s))break;
        if(s.phase==DS_FAULT||GetTickCount64()>end)throw runtime_error(tag);
    }
    printf("%s drawn=%u frames=%u samples=%u played=%u\n",tag,v.drawn,v.e.frames.load(),
           v.e.samples.load(),v.e.sound.played.load());fflush(stdout);
}
static void controls(Engine& e){
    auto media=e.media();
    CHECK(count_if(media.begin(),media.end(),[](auto& o){return o.video&&o.phase==DS_RUNNING;})==4);
    auto selected=*find_if(media.begin(),media.end(),[](auto& o){return o.video;});
    auto query=[&]{
        auto list=e.media();
        for(auto& item:list)if(item.id==selected.id)return item;
        throw runtime_error("selected object went missing");
    };
    auto command=[&](unsigned code,unsigned phase,float gain=1.f){
        e.send({Command,selected.id,{},selected.generation,code,gain});
        until("object",[&](auto s){
            CHECK(!e.error&&s.generation==selected.generation);
            auto item=query();
            return item.phase==phase&&(code!=DS_GAIN||item.gain==gain);
        });
    };
    command(DS_HOLD,DS_HELD);
    auto frozen=query().position_us;auto before=e.frames.load();
    tickFor(130);
    CHECK(query().position_us==frozen&&e.frames>before);
    command(DS_CONTINUE,DS_RUNNING);
    command(DS_GAIN,DS_RUNNING,.5f);
    command(DS_STOP,DS_STOPPED);
    command(DS_PLAY,DS_RUNNING);
    CHECK(query().position_us<frozen);
    printf("independent controls PASS\n");
}
static void runTest(HWND h,wchar_t* path){
    auto& e=v.e;
    e.sound.mute();
    v.open(path);
    until("open",[&](auto s){return s.page==1&&s.phase==DS_IDLE&&!e.loading;});
    auto power=[h](WPARAM w){proc(h,WM_POWERBROADCAST,w,0);};
    for(int i=0;i<3;i++){
        e.send({Jump,5});
        until("jump",[](auto s){return s.page==5&&s.phase==DS_IDLE;});
        e.send({Forward});
        until("playing",[](auto s){return s.phase==DS_PLAYING&&s.position_us>1200000;});
        if(i==0)controls(e);
        if(i==1){
            auto recovered=v.recoveredTargets;
            v.targetFailed();
            until("target recovery",[&](auto){return v.frame&&v.recoveredTargets>recovered;});
            auto restarts=e.sound.recoveries.load(),played=e.sound.played.load();
            e.sound.OnCriticalError(XAUDIO2_E_DEVICE_INVALIDATED);
            until("endpoint recovery",[&](auto){return e.sound.recoveries>restarts&&e.sound.played>played+5;});
        }
        auto gen=e.state().generation;
        auto f=v.drawn,pcm=e.samples.load();
        if(i==1){lock_guard guard(e.frameLock);e.surface.clear();}
        for(int k=0;k<3;k++){
            proc(h,WM_DISPLAYCHANGE,32,MAKELPARAM(1920,1080));tickFor(80);
        }
        CHECK(v.frame&&v.drawn>f&&e.samples>pcm&&gen==e.state().generation);
        power(PBT_APMSUSPEND);power(PBT_APMSUSPEND);
        until("suspended",[](auto s){return s.phase==DS_PAUSED;});
        auto pos=e.state().position_us;
        f=e.frames;pcm=e.samples;auto played=e.sound.played.load();
        tickFor(180);
        CHECK(e.state().position_us==pos&&f==e.frames&&pcm==e.samples);
        if(i==2)e.sound.OnCriticalError(XAUDIO2_E_DEVICE_INVALIDATED);
        power(PBT_APMRESUMEAUTOMATIC);power(PBT_APMRESUMESUSPEND);
        until("resumed",[&](auto s){return s.phase==DS_PLAYING&&s.position_us>=pos+300000&&
            e.frames>f&&e.samples>pcm&&e.sound.played>played;});
        CHECK(e.state().generation==gen);
        e.send({Pause});
        until("manual",[](auto s){return s.phase==DS_PAUSED;});
        pos=e.state().position_us;
        ComPtr<ID3D11Texture2D> still;
        {lock_guard guard(e.frameLock);still=e.surface.image;}
        f=e.frames;pcm=e.samples;
        proc(h,WM_DISPLAYCHANGE,32,MAKELPARAM(1920,1080));tickFor(60);
        CHECK(v.frame&&still&&e.frames==f&&e.samples==pcm);
        {lock_guard guard(e.frameLock);CHECK(still.Get()==e.surface.image.Get());}
        still.Reset();
        power(PBT_APMSUSPEND);power(PBT_APMRESUMEAUTOMATIC);tickFor(200);
        CHECK(e.state().phase==DS_PAUSED&&e.state().position_us==pos);
        e.send({Pause});
        until("running",[&](auto s){return s.phase==DS_PLAYING&&s.position_us>pos+100000;});
        if(i==2){
            power(PBT_APMSUSPEND);
            until("suspend before jump",[](auto s){return s.phase==DS_PAUSED;});
        }
        e.send({Jump,1});
        until("away",[](auto s){return s.page==1&&s.phase==DS_IDLE;});
        if(i==2){
            power(PBT_APMRESUMEAUTOMATIC);tickFor(150);
            CHECK(e.state().page==1&&e.state().phase==DS_IDLE);
        }
        {lock_guard guard(e.frameLock);CHECK(e.surface.cache.size()<=3);}
    }
    CHECK(e.sound.recoveries>=2&&e.sound.muted&&v.recoveredTargets>=1);
    CHECK(!e.surface.errors&&!e.sound.failed&&!e.sound.drops&&!e.sound.expired&&!e.pcmGaps&&!e.faults&&!e.error);
}
int wmain(int argc,wchar_t** argv){
    if(argc!=2)return 2;
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    WNDCLASS wc{};wc.lpfnWndProc=proc;wc.hInstance=GetModuleHandle(nullptr);
    wc.lpszClassName=L"Doc2FrameHiddenTest";
    RegisterClass(&wc);
    HWND h=CreateWindow(wc.lpszClassName,L"Recovery Test",WS_OVERLAPPEDWINDOW,
        0,0,1100,710,nullptr,nullptr,wc.hInstance,nullptr);
    if(!h)return 3;
    int result=0;
    try{runTest(h,argv[1]);}
    catch(const exception& ex){printf("FAIL %s\n",ex.what());result=1;}
    auto& e=v.e;
    printf("faults=%u error=%d gpu_errors=%u pcm_gaps=%u drops=%u audio_failed=%d recoveries=%u max_submit_ms=%llu\n",
        e.faults.load(),e.error.load(),e.surface.errors.load(),e.pcmGaps.load(),e.sound.drops.load(),
        int(e.sound.failed.load()),e.sound.recoveries.load(),e.sound.maxSilence.load());
    printf("target_recoveries=%u deferred_samples=%u expired_samples=%u transient_frames=%u\n",
        v.recoveredTargets,e.sound.deferred.load(),e.sound.expired.load(),e.transientFrames.load());
    DestroyWindow(h);v.resetTarget();CoUninitialize();
    return result;
}
