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
enum Action {Open=1,Back,Forward,Pause,Jump,Mute,Quit,Thumb,Replay,Objects,Command,Click,SuspendPlayback,WakePlayback};
struct Work {int op;unsigned page=0;wstring file;uint64_t gen=0;unsigned command=0;float gain=1;};
struct Audio final:IXAudio2VoiceCallback,IXAudio2EngineCallback {
    IXAudio2 *xa=nullptr;
    IXAudio2MasteringVoice *master=nullptr;
    IXAudio2SourceVoice *voice=nullptr;
    struct Block{atomic_bool used{};int16_t data[8192];} pool[24];
    atomic<unsigned> drops{},played{},maxQueued{},throttled{};
    atomic<ULONGLONG> lastSubmit{},maxSilence{};
    atomic_bool failed{true},muted{};
    mutex mx;
    bool started=false,paused=false;
    atomic_bool lost{};
    atomic_uint recoveries{},deferred{},expired{};
    atomic_bool repairSignal{},repairing{};
    condition_variable* controlWake=nullptr;
    // This short bridge is PCM only. An unavailable endpoint must not
    // make the SDK clock wait for XAudio2 engine construction.
    static constexpr unsigned bridgeFrames=1920; // 40 ms stereo
    int16_t bridge[2*bridgeFrames]{};
    unsigned pending=0;
    mutex bridgeLock;
    atomic_bool rearm{};
    void requestRepair(bool newDevice=false){
        if(newDevice)rearm=true;
        repairSignal=true;
        if(controlWake)controlWake->notify_one();
    }
    void signalLoss(){
        failed=true;requestRepair();
    }
    void defer(const int16_t* p,unsigned n){
        lock_guard l(bridgeLock);
        if(n>bridgeFrames){expired+=n-bridgeFrames;p+=2*(n-bridgeFrames);n=bridgeFrames;}
        if(n+pending>bridgeFrames){
            unsigned trim=n+pending-bridgeFrames;
            ++drops;expired+=trim;pending-=trim;
            memmove(bridge,bridge+2*trim,pending*4);
        }
        memcpy(bridge+pending*2,p,n*4);pending+=n;deferred+=n;
    }
    bool registered=false;
    void closeDevice(){
        if(voice){voice->DestroyVoice();voice=nullptr;}
        if(master){master->DestroyVoice();master=nullptr;}
        if(xa){
            if(registered)xa->UnregisterForCallbacks(this);
            xa->Release();xa=nullptr;registered=false;
        }
    }
    void openDevice(){
        failed=true;lost=false;
        if(FAILED(XAudio2Create(&xa)))return;
        registered=SUCCEEDED(xa->RegisterForCallbacks(this));
        if(FAILED(xa->CreateMasteringVoice(&master)))return;
        resetVoice();
    }
    void init(condition_variable& cv){controlWake=&cv;lock_guard l(mx);openDevice();}
    void recover(){
        lock_guard l(mx);
        if(!failed&&!lost)return;
        repairing=true;
        bool wasPaused=paused;
        closeDevice();openDevice();paused=wasPaused;
        if(!failed&&!lost)++recoveries;
        repairing=false;
    }
    void reset(){
        lock_guard l(mx);resetVoice();
        lock_guard q(bridgeLock);pending=0;
    }
    void resetVoice(){
        if(voice){voice->DestroyVoice();voice=nullptr;}
        for(auto& b:pool)b.used=false;
        started=paused=false;lastSubmit=0;
        if(!master||lost){failed=true;return;}
        WAVEFORMATEX fmt{WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
        failed=FAILED(xa->CreateSourceVoice(&voice,&fmt,0,1.f,this));
        if(voice)voice->SetVolume(muted?0.f:1.f);
    }
    void mute(){
        lock_guard l(mx);muted=!muted;
        if(voice)voice->SetVolume(muted?0.f:1.f);
    }
    void hold(bool on){
        lock_guard l(mx);paused=on;lastSubmit=0;
        if(voice&&started&&FAILED(on?voice->Stop():voice->Start()))signalLoss();
    }
    void start(){
        if(!started&&!paused&&voice){started=true;if(FAILED(voice->Start()))signalLoss();}
    }
    void drain(){lock_guard l(mx);start();}
    void submit(const int16_t* p,unsigned n){
        if(failed||lost||repairing){defer(p,n);return;}
        lock_guard l(mx);
        if(!voice||failed||lost){defer(p,n);return;}
        {
            lock_guard q(bridgeLock);
            if(pending){writePcm(bridge,pending);pending=0;}
        }
        writePcm(p,n);
    }
    void writePcm(const int16_t* p,unsigned n){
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
            if(FAILED(voice->SubmitSourceBuffer(&buf))){b->used=false;signalLoss();++drops;return;}
            XAUDIO2_VOICE_STATE state{};voice->GetState(&state,XAUDIO2_VOICE_NOSAMPLESPLAYED);
            maxQueued=max(maxQueued.load(),unsigned(state.BuffersQueued));
            auto t=GetTickCount64(),prev=lastSubmit.exchange(t);
            if(prev)maxSilence=max(maxSilence.load(),t-prev);
            if(state.BuffersQueued>=3)start();
            p+=2*k;n-=k;
        }
    }
    void STDMETHODCALLTYPE OnBufferEnd(void* p) override{static_cast<Block*>(p)->used=false;++played;}
    void STDMETHODCALLTYPE OnVoiceError(void*,HRESULT) override{signalLoss();}
    void STDMETHODCALLTYPE OnBufferStart(void*) override{}
    void STDMETHODCALLTYPE OnLoopEnd(void*) override{}
    void STDMETHODCALLTYPE OnStreamEnd() override{}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override{}
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override{}
    // Callback threads only signal the control worker. Never recreate an
    // engine from an XAudio2 callback or the synchronous power handler.
    void STDMETHODCALLTYPE OnCriticalError(HRESULT) override{lost=true;signalLoss();}
    void STDMETHODCALLTYPE OnProcessingPassStart() override{}
    void STDMETHODCALLTYPE OnProcessingPassEnd() override{}
    ~Audio(){closeDevice();}
};
struct Preview{unsigned page;uint64_t id;vector<BYTE> pixels;};
struct Engine {
    HWND hwnd{};
    ds_player* p=nullptr;
    condition_variable cv; // outlives the audio callbacks
    Audio sound;
    atomic_uint frames{},skipped{},samples{},events{},finished{},transientFrames{};
    unsigned failedImports=0;
    atomic_int error{};
    atomic_uint faults{},starts{},loops{},injected{},pcmGaps{};
    atomic_bool inject{};
    int64_t expected=-1;
    atomic_int64_t latestAudio{-1};
    atomic<ULONGLONG> maxAV{},maxLock{},maxConsume{},maxEntryAV{};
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
    thread worker;
    static void texture(void* u,const ds_shared_texture* f){
        auto& e=*(Engine*)u;
        if(f->gpu_composed&&e.inject&&e.injected<2&&f->pts_us>=(e.injected?6500000:1800000)){
            ++e.injected;Sleep(1200);
        }
        auto stamp=GetTickCount64();
        auto audioAtEntry=e.latestAudio.load();
        if(f->gpu_composed&&audioAtEntry>=0)
            e.maxEntryAV=max<ULONGLONG>(e.maxEntryAV.load(),llabs(f->pts_us-audioAtEntry));
        lock_guard l(e.frameLock);
        e.maxLock=max(e.maxLock.load(),GetTickCount64()-stamp);
        auto beforeCopy=GetTickCount64();
        try{
            e.surface.consume(*f);
            e.failedImports=0;
        }catch(HRESULT hr){
            // Keep the last independent image on transient key timeouts.
            // For a removed device the next frame will reopen on the LUID
            // in the shared descriptor. Do not seek or restart the document.
            const bool removed=hr==DXGI_ERROR_DEVICE_REMOVED||hr==DXGI_ERROR_DEVICE_RESET||
                (e.surface.device&&FAILED(e.surface.device->GetDeviceRemovedReason()));
            if(removed)e.surface.clear();
            else e.surface.cache.erase(f->resource_id);
            if(f->gpu_composed&&(removed||hr==WAIT_TIMEOUT||hr==WAIT_ABANDONED)&&++e.failedImports<=5){
                ++e.transientFrames;return;
            }
            ++e.surface.errors;e.error=DS_INTERNAL;PostMessage(e.hwnd,StatusMsg,0,0);return;
        }catch(...){++e.surface.errors;e.error=DS_INTERNAL;PostMessage(e.hwnd,StatusMsg,0,0);return;}
        e.maxConsume=max(e.maxConsume.load(),GetTickCount64()-beforeCopy);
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
        if(ev==DS_PAGE||ev==DS_CANCEL||ev==DS_FINISH){
            // The preview image owns its copy. Drop imports of old slots
            // immediately, even if the next slide does not start a video.
            lock_guard l(e.frameLock);e.surface.cache.clear();
        }
        if(ev==DS_CLOSE){
            // ds_close has joined the texture producer. Do not retain imports
            // from a previous document in a long-lived viewer.
            lock_guard l(e.frameLock);
            e.ready=false;e.surface.clear();
        }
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
            if(w.op==SuspendPlayback||w.op==WakePlayback){
                if(!jobs.empty()&&jobs.back().op==w.op)return;
            }else if(jobs.size()>32)return;
            jobs.insert(find_if(jobs.begin(),jobs.end(),[](auto& j){return j.op==Thumb;}),move(w));
        }
        cv.notify_one();
    }
    void loop(){
        CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        bool autoPaused=false;
        uint64_t suspendedGeneration=0;
        unsigned attempts=0;
        ULONGLONG retryAt=0;
        while(!stop){
            if(sound.repairSignal.exchange(false)){
                if(sound.rearm.exchange(false))attempts=0;
                if(!attempts)retryAt=0;
            }
            if(!sound.failed&&!sound.lost)attempts=0;
            else if(attempts<8&&GetTickCount64()>=retryAt){
                ++attempts;sound.recover();retryAt=GetTickCount64()+500;
            }
            Work w;
            {
                unique_lock l(queueLock);
                cv.wait_for(l,chrono::milliseconds(500),[&]{return stop||!jobs.empty()||sound.repairSignal;});
                if(stop)break;
                if(jobs.empty())continue;
                w=move(jobs.front());jobs.pop_front();
            }
            int rc=0;
            if(w.op==SuspendPlayback||w.op==WakePlayback){
                auto s=state();
                if(w.op==SuspendPlayback){
                    if((s.phase==DS_PLAYING||s.phase==DS_BUFFERING)&&ds_pause(p)==DS_OK){
                        autoPaused=true;suspendedGeneration=s.generation;
                    }
                }else{
                    attempts=0;
                    if(sound.failed||sound.lost)sound.recover();
                    // A second resume notification or a manually paused
                    // document must never turn playback back on.
                    if(autoPaused&&s.phase==DS_PAUSED&&s.generation==suspendedGeneration)
                        ds_resume(p);
                    autoPaused=false;
                }
                continue;
            }
            if(w.op==Thumb){
                Preview r{w.page,id.load(),vector<BYTE>(TW*TH*4)};
                if(ds_render_page(p,w.page,TW,TH,r.pixels.data(),r.pixels.size()))r.pixels.clear();
                lock_guard l(queueLock);
                results.push_back(move(r));
            }else{
                if(w.op!=Command)autoPaused=false;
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
        hwnd=w;sound.init(cv);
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
