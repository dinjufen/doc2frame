// Hidden, muted UI integration run. Drive the same work queue as the viewer.
struct Soak {
    FILE* log=nullptr;
    int stage=0;
    unsigned jumps=0,finishedBefore=0;
    ULONGLONG entered=0,start=0,last=0,progress=0;
    unsigned frames=0;
    atomic<ULONGLONG> schedulerGap{};
    jthread watchdog;

    bool jumping=false,bench=false,inject=false;
    ULONGLONG target=7201000;
    void init(const Str& mode,const Str& file){
        inject=mode==L"--stall";v.e.inject=inject;
        jumping=mode==L"--jumps"||mode==L"--jump-check";
        bench=mode==L"--bench"||inject;
        if(mode==L"--jump-check"||mode==L"--loop-check")target=51000;
        Str path=file+mode+L".csv";
        log=_wfopen(path.c_str(),L"w");
        if(!log){PostMessage(v.win,WM_CLOSE,0,0);return;}
        fputs("status,ms,page,phase,position_us,jumps,gpu,drawn,hw,sw,skipped,readbacks,retired,errors,samples,drops,private,local,handles,cpu,starts,loops,finish_ms,max_video_gap_ms,realignments,held_us,lag_us,reused,decode_us,compose_us,output_us,frame_lock_ms,queue_peak,throttled,max_audio_gap_ms,pcm_gaps,max_av_pts_us,last_av_pts_us,injected,watchdog_gap_ms,entry_av_us,consume_ms,delivered,uploads,composed\n",log);
        entered=GetTickCount64();v.e.sound.mute();
        watchdog=jthread([this](stop_token token){
            auto last=GetTickCount64();
            while(!token.stop_requested()){
                Sleep(25);
                auto t=GetTickCount64();schedulerGap=max(schedulerGap.load(),t-last);last=t;
            }
        });
    }
    void record(const char* status,ULONGLONG now){
        auto& e=v.e;
        ds_gpu_stats g{};ds_get_gpu_stats(e.p,&g);
        ds_texture_stats t{};ds_get_texture_stats(e.p,&t);
        ds_continuity_stats c{};ds_get_continuity_stats(e.p,&c);
        DWORD handles=0;GetProcessHandleCount(GetCurrentProcess(),&handles);
        DXGI_QUERY_VIDEO_MEMORY_INFO m{};
        lock_guard l(e.frameLock);
        if(e.surface.adapter)e.surface.adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&m);
        fprintf(log,"%s,%llu,%u,%u,%lld,%u,%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%u,%u,%.2f,%.2f,%lu,%.3f,%u,%u,%llu,%llu",
            status,start?now-start:0,v.s.page,v.s.phase,v.s.position_us,jumps,e.surface.gpuFrames.load(),v.drawn,
            g.hardware_frames,g.software_frames,g.skipped_frames,t.readbacks,t.retired,t.errors+e.surface.errors.load()+e.faults.load(),
            e.samples.load(),e.sound.drops.load(),v.mem,m.CurrentUsage/1048576.,handles,v.cpu,e.starts.load(),e.loops.load(),
            e.finishMs.load(),e.maxGap.load());
        fprintf(log,",%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%u,%u,%llu,%u,%llu,%lld,%u,%llu,%llu,%llu,%llu,%llu,%llu\n",
            c.resets,c.held_us,c.max_lag_us,c.decodes_reused,c.max_decode_us,c.max_compose_us,c.max_output_us,e.maxLock.load(),
            e.sound.maxQueued.load(),e.sound.throttled.load(),e.sound.maxSilence.load(),e.pcmGaps.load(),
            e.maxAV.load(),e.lastAV.load(),e.injected.load(),schedulerGap.load(),
            e.maxEntryAV.load(),e.maxConsume.load(),t.delivered,t.uploads,g.composed_frames);
        fflush(log);last=now;
    }
    void done(bool pass,ULONGLONG now){
        record(pass?"PASS":"FAIL",now);fclose(log);log=nullptr;PostMessage(v.win,WM_CLOSE,0,0);
    }
    void tick(){
        if(!log)return;
        auto& e=v.e;auto now=GetTickCount64();
        if(e.surface.gpuFrames!=frames){frames=e.surface.gpuFrames;progress=now;}
        if(e.faults||e.error||e.sound.failed||e.surface.errors||v.s.phase==DS_FAULT||
            (stage!=2&&now-entered>30000)||(stage==2&&now-progress>10000)){
            done(false,now);return;
        }
        if(now-last>=1000)record("tick",now);
        switch(stage){
        case 0:
            if(v.s.page!=1||!v.frame||e.loading)return;
            e.send({Jump,5});stage=1;break;
        case 1:
            if(v.s.page!=5||v.s.phase!=DS_IDLE)return;
            finishedBefore=e.finished;e.send({Forward});stage=2;progress=now;break;
        case 2:
            if(!start&&e.starts)start=e.startedAt;
            if(!start)return;
            if(bench&&e.finished){done(frames>0&&v.drawn>4&&e.samples>0&&(!inject||e.injected==2)&&!e.sound.drops,now);return;}
            if(e.finished!=finishedBefore||now-start>target+300000){done(false,now);return;}
            if(now-start>=target&&v.s.phase==DS_PLAYING&&v.s.position_us>1000000&&
                (jumping||v.s.position_us>=int64_t(target-1000)*1000)){
                done(frames>0&&v.drawn>100&&e.samples>0&&!e.sound.drops&&!e.pcmGaps&&(jumping?jumps>=target/15000:e.loops>0),now);return;
            }
            if(jumping&&v.s.phase==DS_PLAYING&&v.s.position_us>=6000000){
                e.send({Jump,1+jumps%4});stage=3;
            }
            break;
        case 3:
            if(v.s.page!=1+jumps%4||v.s.phase!=DS_IDLE)return;
            ++jumps;e.send({Jump,5});stage=1;break;
        }
        if(stage!=2)entered=now;
    }
} soak;
