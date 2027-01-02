// Windows x64 shared-texture regression. Build with MSVC /std:c++20 /EHsc /I sdk/include.
#define NOMINMAX
#include <windows.h>
#include <dxgi1_4.h>
#include <psapi.h>
#include <atomic>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <chrono>
#include <stdexcept>
#include <string>
#include <map>
#include "deck_realtime.h"
#pragma comment(lib,"dxgi.lib")
#pragma comment(lib,"d3d11.lib")
#pragma comment(lib,"psapi.lib")
using namespace std;
constexpr unsigned W=1920,H=1080;
#include "../sdk/viewer/surface.hpp"
#define REQUIRE(expr) do{if(!(expr))throw runtime_error(#expr);}while(0)
static int64_t micros(){
    return chrono::duration_cast<chrono::microseconds>(chrono::steady_clock::now().time_since_epoch()).count();
}
struct Host {
    Surface surface;
    atomic_uint errors{},gaps{},frames{},injections{};
    atomic<int64_t> audioPts{-1},expected{-1},last{},maxGap{},maxSkew{},maxEntry{},maxAfter{},maxConsume{};
    atomic<int64_t> pcmAt{},maxPcmGap{};
    atomic<uint64_t> signature{14695981039346656037ULL};
    atomic<bool> inject{};
    int delay=0;
    FILE* digest=nullptr;
    ComPtr<ID3D11Texture2D> staging;
    // Opt in separately. Synchronous readback invalidates timing measurements.
    void digestFrame(int64_t pts){
        if(!staging){
            D3D11_TEXTURE2D_DESC d{};surface.image->GetDesc(&d);
            d.BindFlags=d.MiscFlags=0;d.Usage=D3D11_USAGE_STAGING;
            d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            Surface::check(surface.device->CreateTexture2D(&d,nullptr,&staging));
        }
        surface.context->CopyResource(staging.Get(),surface.image.Get());
        D3D11_MAPPED_SUBRESOURCE data{};
        Surface::check(surface.context->Map(staging.Get(),0,D3D11_MAP_READ,0,&data));
        uint64_t hash=14695981039346656037ULL;
        for(unsigned y=0;y<H;y+=4){
            auto row=reinterpret_cast<const uint32_t*>(static_cast<const BYTE*>(data.pData)+data.RowPitch*y);
            for(unsigned x=0;x<W;x+=4)hash=(hash^row[x])*1099511628211ULL;
        }
        surface.context->Unmap(staging.Get(),0);
        fprintf(digest,"%lld,%llu,%lld\n",pts,hash,micros());
    }
    atomic<int64_t> lastPTS{-1};
    atomic_flag consuming=ATOMIC_FLAG_INIT;
    static void event(void* u,unsigned e,int rc,const ds_state*){
        Host& h=*static_cast<Host*>(u);
        if(e==DS_CANCEL||e==DS_PAGE||e==DS_FINISH)h.surface.cache.clear();
        if(e==DS_CLOSE){h.staging.Reset();h.surface.clear();}
        if(e==DS_START){h.lastPTS=-1;h.last=0;h.pcmAt=0;h.audioPts=-1;h.expected=-1;}
        if(rc||e==DS_ERROR)++h.errors;
    }
    static void pcm(void* u,const int16_t* samples,unsigned n,int64_t t){
        Host& h=*static_cast<Host*>(u);
        if(h.expected>=0&&llabs(t-h.expected)>2)++h.gaps;
        h.expected=t+int64_t(n)*1000000/48000;
        auto now=micros(),last=h.pcmAt.exchange(now);
        if(last)h.maxPcmGap=max<int64_t>(h.maxPcmGap,now-last);
        // Compare the same first 25 s of interleaved PCM regardless of the
        // callback alignment at the end of a loop stress run.
        auto hash=h.signature.load();
        for(int64_t i=0;i<2*min<int64_t>(n,(h.digest?192000:1200000)-(t*48+500)/1000);++i)
            hash=(hash^uint16_t(samples[i]))*1099511628211ULL;
        h.signature=hash;
        h.audioPts=t;
    }
    static void texture(void* u,const ds_shared_texture* f){
        Host& h=*static_cast<Host*>(u);
        if(h.consuming.test_and_set()){++h.errors;return;}
        struct Exit{atomic_flag& flag;~Exit(){flag.clear();}} exit{h.consuming};
        if(f->gpu_composed&&h.lastPTS.exchange(f->pts_us)>=f->pts_us)++h.errors;
        int64_t a=micros(),t=h.audioPts.load();
        if(f->gpu_composed&&t>=0)h.maxEntry=max<int64_t>(h.maxEntry,llabs(t-f->pts_us));
        const bool block=f->gpu_composed&&f->pts_us>=400000&&h.inject.exchange(false);
        if(block){++h.injections;Sleep(h.delay);}
        try{h.surface.consume(*f);if(h.digest&&f->gpu_composed)h.digestFrame(f->pts_us);}catch(...){++h.errors;return;}
        auto b=micros();
        h.maxConsume=max<int64_t>(h.maxConsume,b-a);
        if(!f->gpu_composed)return;
        t=h.audioPts.load();
        if(t>=0){
            auto diff=llabs(t-f->pts_us);
            h.maxSkew=max<int64_t>(h.maxSkew,diff);
            if(!block&&h.injections)h.maxAfter=max<int64_t>(h.maxAfter,diff);
        }
        auto prev=h.last.exchange(b);
        if(prev)h.maxGap=max<int64_t>(h.maxGap,b-prev);
        ++h.frames;
    }
};
static void sample(Host& h,ds_player* p,int round,int jump,const char* stage){
    PROCESS_MEMORY_COUNTERS_EX m{};DWORD handles=0;
    REQUIRE(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof(m)));
    REQUIRE(GetProcessHandleCount(GetCurrentProcess(),&handles));
    ComPtr<IDXGIFactory1> factory;
    REQUIRE(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    uint64_t used=0;
    for(UINT i=0;;i++){
        ComPtr<IDXGIAdapter1> ad;
        if(factory->EnumAdapters1(i,&ad)==DXGI_ERROR_NOT_FOUND)break;
        ComPtr<IDXGIAdapter3> a;
        REQUIRE(SUCCEEDED(ad.As(&a)));
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        REQUIRE(SUCCEEDED(a->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info)));
        used+=info.CurrentUsage;
    }
    ds_gpu_stats gpu{};ds_texture_stats tx{};ds_continuity_stats rt{};
    if(p){ds_get_gpu_stats(p,&gpu);ds_get_texture_stats(p,&tx);ds_get_continuity_stats(p,&rt);}
    printf("%d,%d,%s,%.3f,%.3f,%lu,%u,%u,%u,%u,%lld,%lld,%lld,%lld,%lld,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%lld,%llu\n",
        round,jump,stage,m.PrivateUsage/1048576.,used/1048576.,handles,h.frames.load(),h.errors.load(),h.gaps.load(),h.injections.load(),
        h.maxGap.load(),h.maxSkew.load(),h.maxEntry.load(),h.maxAfter.load(),h.maxConsume.load(),gpu.hardware_frames,gpu.software_frames,
        gpu.skipped_frames,tx.retired,tx.errors,rt.decodes_reused,rt.max_decode_us,rt.max_compose_us,rt.max_output_us,micros(),h.maxPcmGap.load(),h.signature.load());
    fflush(stdout);
    REQUIRE(!gpu.software_frames&&!gpu.fallbacks&&!tx.errors&&!tx.readbacks&&!h.errors&&!h.gaps);
}
int main(int argc,char** argv)try{
    if(argc<6||argc>7){fprintf(stderr,"host.exe mixed.pptx rounds jumps_per_round play_ms stall_ms [digest.csv]\n");return 2;}
    const int rounds=atoi(argv[2]),jumps=atoi(argv[3]),play=atoi(argv[4]);
    Host h;if(argc==7)REQUIRE(!fopen_s(&h.digest,argv[6],"w"));h.delay=atoi(argv[5]);REQUIRE(rounds>0&&jumps>0&&play>0&&h.delay>=0);
    puts("round,jump,stage,private_mib,dxgi_mib,handles,frames,errors,pcm_gaps,injected,max_gap_us,max_skew_us,max_entry_us,max_after_us,max_consume_us,hw,sw,skipped,retired,texture_errors,reused,decode_us,compose_us,output_us,clock_us,max_pcm_gap_us,pcm_signature");
    sample(h,nullptr,0,0,"host");
    ds_player* p=nullptr;
    for(int r=1;r<=rounds;r++){
        ds_config cfg{sizeof(cfg),DS_ABI_VERSION,W,H,30,&h,nullptr,Host::pcm,Host::event};
        if(!p)REQUIRE(!ds_create(&cfg,&p));
        REQUIRE(!ds_set_continuity(p,1)&&!ds_set_isolated_texture_callback(p,Host::texture)&&!ds_set_realtime(p,1));
        REQUIRE(!ds_open(p,argv[1]));
        sample(h,p,r,0,"open");
        for(int j=1;j<=jumps;j++){
            REQUIRE(!ds_goto(p,5));
            auto n=h.frames.load();h.inject=h.delay>0;
            REQUIRE(!ds_next(p));
            auto until=micros()+int64_t(play+h.delay+9000)*1000;
            ds_state state{};
            do{
                Sleep(5);REQUIRE(!ds_get_state(p,&state));
                REQUIRE(state.phase!=DS_FAULT&&micros()<until);
            }while(state.phase!=DS_PLAYING||state.position_us<int64_t(play)*1000||h.frames<n+3);
            REQUIRE(h.audioPts>=0);
            sample(h,p,r,j,"active");
            if(j<jumps||r%2==0){
                REQUIRE(!ds_goto(p,1+(j-1)%4));
                sample(h,p,r,j,"away");
            }
        }
        REQUIRE(!ds_close(p));
        auto n=h.frames.load();auto pts=h.audioPts.load();
        sample(h,p,r,jumps,"close");
        REQUIRE(!h.surface.device&&h.surface.cache.empty());
        Sleep(25);
        sample(h,p,r,jumps,"release");
        if(r%2==0||r==rounds){
            REQUIRE(!ds_destroy(p));p=nullptr;
            Sleep(20);
            sample(h,nullptr,r,jumps,"destroy");
        }
        REQUIRE(h.frames==n&&pts==h.audioPts);
    }
    Sleep(2000);sample(h,nullptr,rounds,jumps,"idle");
    REQUIRE(!h.errors&&!h.gaps);
    if(h.delay)REQUIRE(h.injections==rounds*jumps);
    if(h.digest)fclose(h.digest);
    return 0;
}catch(const exception& e){fprintf(stderr,"Failure: %s\n",e.what());return 1;}
