#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <xaudio2.h>
#include <atomic>
#include <vector>
#include <deque>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <string>
#include <algorithm>
#include <memory>
#include <chrono>
#include "deck.h"
#include "deck_realtime.h"
using namespace std;
constexpr UINT FrameMsg=WM_APP+1,StatusMsg=WM_APP+2;
constexpr int W=1920,H=1080,TW=320,TH=180;
#include "surface.hpp"
enum Action {Open=1,Back,Forward,Pause,Jump,Mute,Quit,Thumb,Replay,Objects,Command,Click};
struct Work {int op;unsigned page=0;wstring file;uint64_t gen=0;unsigned command=0;float gain=1;};
struct Audio final:IXAudio2VoiceCallback {
    IXAudio2 *xa=nullptr;
    IXAudio2MasteringVoice *master=nullptr;
    IXAudio2SourceVoice *voice=nullptr;
    struct Block{atomic_bool used{};int16_t data[8192];} pool[24];
    atomic<unsigned> drops{},played{},maxQueued{},throttled{};
    atomic<ULONGLONG> lastSubmit{},maxSilence{};
    atomic_bool failed{true},muted{};
    mutex mx;
    bool started=false,paused=false;
    void init(){
        if(FAILED(XAudio2Create(&xa))||FAILED(xa->CreateMasteringVoice(&master)))return;
        reset();
    }
    void reset(){
        lock_guard l(mx);
        if(voice){voice->DestroyVoice();voice=nullptr;}
        for(auto& b:pool)b.used=false;
        started=paused=false;lastSubmit=0;
        if(!master)return;
        WAVEFORMATEX fmt{WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
        failed=FAILED(xa->CreateSourceVoice(&voice,&fmt,0,1.f,this));
        if(voice)voice->SetVolume(muted?0.f:1.f);
    }
    void mute(){
        lock_guard l(mx);muted=!muted;
        if(voice)voice->SetVolume(muted?0.f:1.f);
    }
    void hold(bool on){
        lock_guard l(mx);paused=on;
        if(voice&&started){if(on)voice->Stop();else voice->Start();}
    }
    void start(){
        if(!started&&!paused&&voice){started=true;if(FAILED(voice->Start()))failed=true;}
    }
    void drain(){lock_guard l(mx);start();}
    void submit(const int16_t* p,unsigned n){
        lock_guard l(mx);
        if(!voice||failed){++drops;return;}
        while(n){
            // Keep XAudio2 latency bounded even if the hardware clock is
            // slightly slower than the QPC timeline. Never wait indefinitely.
            if(started&&!paused){
                XAUDIO2_VOICE_STATE q{};
                voice->GetState(&q,XAUDIO2_VOICE_NOSAMPLESPLAYED);
                if(q.BuffersQueued>=6){
                    ++throttled;
                    const auto until=GetTickCount64()+80;
                    while(q.BuffersQueued>=6&&!failed&&GetTickCount64()<until){
                        Sleep(1);voice->GetState(&q,XAUDIO2_VOICE_NOSAMPLESPLAYED);
                    }
                }
            }
            Block* b=nullptr;
            for(auto& item:pool)if(!item.used.exchange(true)){b=&item;break;}
            if(!b){++drops;return;}
            auto k=min(n,4096u);
            memcpy(b->data,p,k*4);XAUDIO2_BUFFER buf{};
            buf.AudioBytes=k*4;buf.pAudioData=(BYTE*)b->data;buf.pContext=b;
            if(FAILED(voice->SubmitSourceBuffer(&buf))){b->used=false;++drops;return;}
            XAUDIO2_VOICE_STATE state{};voice->GetState(&state,XAUDIO2_VOICE_NOSAMPLESPLAYED);
            maxQueued=max(maxQueued.load(),unsigned(state.BuffersQueued));
            auto t=GetTickCount64(),prev=lastSubmit.exchange(t);
            if(prev)maxSilence=max(maxSilence.load(),t-prev);
            if(state.BuffersQueued>=3)start();
            p+=2*k;n-=k;
        }
    }
    void STDMETHODCALLTYPE OnBufferEnd(void* p) override{static_cast<Block*>(p)->used=false;++played;}
    void STDMETHODCALLTYPE OnVoiceError(void*,HRESULT) override{failed=true;}
    void STDMETHODCALLTYPE OnBufferStart(void*) override{}
    void STDMETHODCALLTYPE OnLoopEnd(void*) override{}
    void STDMETHODCALLTYPE OnStreamEnd() override{}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override{}
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override{}
    ~Audio(){if(voice)voice->DestroyVoice();if(master)master->DestroyVoice();if(xa)xa->Release();}
};
struct Preview{unsigned page;uint64_t id;vector<BYTE> pixels;};
struct Engine {
    HWND hwnd{};
    ds_player* p=nullptr;
    Audio sound;
    atomic_uint frames{},skipped{},samples{},events{},finished{};
    atomic_int error{};
    atomic_uint faults{},starts{},loops{},injected{},pcmGaps{};
    atomic_bool inject{};
    int64_t expected=-1;
    atomic_int64_t latestAudio{-1};
    atomic<ULONGLONG> maxAV{},maxLock{};
    atomic_int64_t lastAV{};
    atomic<ULONGLONG> startedAt{},finishMs{},maxGap{},lastVideo{};
    atomic_bool ended{},loading{},stop{};
    atomic<uint64_t> id{};
    recursive_mutex frameLock;
    mutex queueLock;
    Surface surface;
    bool ready=false;
    deque<Work> jobs;
    deque<Preview> results;
    wstring file,fontReport;
    condition_variable cv;
    thread worker;
    static void texture(void* u,const ds_shared_texture* f){
        auto& e=*(Engine*)u;
        if(f->gpu_composed&&e.inject&&e.injected<2&&f->pts_us>=(e.injected?6500000:1800000)){
            ++e.injected;Sleep(1200);
        }
        auto stamp=GetTickCount64();
        lock_guard l(e.frameLock);
        e.maxLock=max(e.maxLock.load(),GetTickCount64()-stamp);
        try{e.surface.consume(*f);}
        catch(...){++e.surface.errors;e.error=DS_INTERNAL;PostMessage(e.hwnd,StatusMsg,0,0);return;}
        if(f->gpu_composed){
            if(e.latestAudio>=0){
                auto diff=f->pts_us-e.latestAudio;
                e.lastAV=diff;e.maxAV=max<ULONGLONG>(e.maxAV.load(),llabs(diff));
            }
            auto t=GetTickCount64(),prev=e.lastVideo.exchange(t);
            if(prev&&t-prev>e.maxGap)e.maxGap=t-prev;
        }
        ++e.frames;
        if(e.ready)++e.skipped;
        else{e.ready=true;PostMessage(e.hwnd,FrameMsg,0,0);}
    }
    static void audio(void* u,const int16_t* src,unsigned n,int64_t pts){
        auto& e=*(Engine*)u;
        if(e.expected>=0&&llabs(e.expected-pts)>2)++e.pcmGaps;
        e.expected=pts+int64_t(n)*1000000/48000;e.latestAudio=pts;
        e.samples+=n;e.sound.submit(src,n);
    }
    static void event(void* u,unsigned ev,int rc,const ds_state*){
        auto& e=*(Engine*)u;
        if(ev==DS_START){e.expected=e.latestAudio=-1;e.startedAt=GetTickCount64();e.lastVideo=0;++e.starts;}
        if(ev==DS_FINISH)e.finishMs=GetTickCount64()-e.startedAt;
        if(ev==DS_PAUSE)e.sound.hold(true);
        if(ev==DS_RESUME||ev==DS_HANDOFF)e.sound.hold(false);
        if(ev==DS_CANCEL||ev==DS_CLOSE||ev==DS_ERROR)e.sound.reset();
        if(ev==DS_FINISH){e.sound.drain();++e.finished;}
        if(ev==DS_END)e.ended=true;
        if(rc){e.error=rc;++e.faults;}
        e.events=ev;PostMessage(e.hwnd,StatusMsg,0,0);
    }
    static void onObject(void* u,unsigned kind,int rc,const ds_object* item){
        auto& e=*(Engine*)u;
        if(kind==DS_OBJ_LOOP)++e.loops;
        if(rc){e.error=rc;++e.faults;}
        PostMessage(e.hwnd,StatusMsg,0,0);
    }
    vector<ds_object> media(){
        vector<ds_object> a(8);uint32_t count=0;
        if(ds_media_list(p,a.data(),8,&count))return {};
        a.resize(count);return a;
    }
    ds_state state(){ds_state s{};ds_get_state(p,&s);return s;}
    void send(Work w){
        lock_guard l(queueLock);
        if(w.op==Thumb){
            erase_if(jobs,[](auto& j){return j.op==Thumb;});
            jobs.push_back(move(w));
        }else{
            if(w.op==Open){jobs.clear();loading=true;}
            if(jobs.size()>32)return;
            jobs.insert(find_if(jobs.begin(),jobs.end(),[](auto& j){return j.op==Thumb;}),move(w));
        }
        cv.notify_one();
    }
    void loop(){
        CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        while(!stop){
            Work w;
            {
                unique_lock l(queueLock);
                cv.wait(l,[&]{return stop||!jobs.empty();});if(stop)break;
                w=move(jobs.front());jobs.pop_front();
            }
            int rc=0;
            if(w.op==Thumb){
                Preview r{w.page,id.load(),vector<BYTE>(TW*TH*4)};
                if(ds_render_page(p,w.page,TW,TH,r.pixels.data(),r.pixels.size()))r.pixels.clear();
                lock_guard l(queueLock);
                results.push_back(move(r));
            }else{
                error=0;ended=false;
                auto s=state();
                if(w.op!=Pause&&s.phase==DS_IDLE&&s.media)sound.reset();
                switch(w.op){
                case Open:{
                    auto len=WideCharToMultiByte(CP_UTF8,0,w.file.c_str(),-1,nullptr,0,nullptr,nullptr);
                    string path(len,0);WideCharToMultiByte(CP_UTF8,0,w.file.c_str(),-1,path.data(),len,nullptr,nullptr);
                    rc=ds_open_fonts(p,path.c_str(),w.page);
                    if(!rc && w.command>1)rc=ds_goto(p,w.command);
                    if(!rc){
                        size_t len=0;wstring report;
                        if(!ds_font_report(p,nullptr,0,&len)&&len>1&&len<(1u<<21)){
                            string text(len,0);
                            if(!ds_font_report(p,text.data(),len,&len)){
                                int count=MultiByteToWideChar(CP_UTF8,0,text.c_str(),-1,nullptr,0);
                                if(count>0){
                                    report.resize(count);
                                    MultiByteToWideChar(CP_UTF8,0,text.c_str(),-1,report.data(),count);
                                    report.pop_back();
                                }
                            }
                        }
                        lock_guard l(queueLock);fontReport=move(report);file=w.file;++id;
                    }
                    loading=false;
                    break;}
                case Click:
                    if(w.gen==s.generation)rc=ds_click(p,w.page,w.command);
                    if(rc==DS_INVALID)rc=0;
                    break;
                case Command:rc=ds_media_control(p,w.gen,w.page,w.command,w.gain);break;
                case Jump:rc=ds_goto(p,w.page);break;
                case Forward:rc=ds_next(p);break;
                case Back:rc=ds_prev(p);break;
                case Replay:rc=ds_goto(p,s.page);break;
                case Pause:rc=s.phase==DS_PAUSED?ds_resume(p):ds_pause(p);break;
                }
                if(rc)error=rc;
            }
            PostMessage(hwnd,StatusMsg,0,0);
        }
        ds_close(p);surface.clear();CoUninitialize();
    }
    bool init(HWND w){
        hwnd=w;sound.init();
        ds_config c{sizeof(c),DS_ABI_VERSION,W,H,30,this,nullptr,audio,event};
        if(ds_create(&c,&p))return false;
        if(ds_set_continuity(p,1)||ds_set_isolated_texture_callback(p,texture)||ds_set_realtime(p,1)||ds_media_listen(p,onObject)){ds_destroy(p);p=nullptr;return false;}
        worker=thread([this]{loop();});return true;
    }
    void shutdown(){
        {lock_guard l(queueLock);stop=true;cv.notify_one();}
        if(worker.joinable())worker.join();
        ds_destroy(p);p=nullptr;
    }
};
