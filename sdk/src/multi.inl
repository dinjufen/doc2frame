// Members of ds_player. mu protects track queues, media clocks and snapshots.
// gate serializes v1 callbacks. The opt-in texture path uses textureGate instead.
struct Object {
    Track src{};
    CachedVideo* cache=nullptr;
    bool carry=false,stub=false;
    uint32_t originPage=0;
    int64_t cycle=0,notified=0;
    std::thread worker;
    std::atomic<bool> abort{false};
    std::deque<std::shared_ptr<Raw>> pictures;
    std::shared_ptr<Raw> shown;
    std::deque<Audio> pcm;
    uint32_t phase=DS_WAITING;
    float gain=1;
    bool eof=false,hasPicture=true,hasAudio=false;
    int rc=0;
    int64_t base=0,frozen=0,length=0;
    int64_t audioBase=0,audioFrozen=0;
};
std::vector<std::unique_ptr<Object>> objects;
ds_object_cb listener=nullptr;
uint64_t revision=0;
bool repaint=false,visualDone=false;
int64_t mixCursor=0;
static bool active(const Object& o){return o.phase==DS_WAITING||o.phase==DS_RUNNING||o.phase==DS_HELD;}
static int64_t sampleAt(int64_t us){return av_rescale(us,48000,1000000);}
static int64_t timeAt(int64_t n){return av_rescale(n,1000000,48000);}
ds_object readObject(const Object& o){
    auto t=o.phase==DS_RUNNING?std::max<int64_t>(0,position()-o.base):o.frozen;
    if(o.length)t=std::min(t,o.length);
    return {state.generation,o.src.id,o.src.video,o.phase,o.gain,t,o.length};
}
void notifyObject(Object& o,unsigned kind,int rc=0){
    if(!listener)return;
    ds_object s;
    {std::lock_guard l(mu);s=readObject(o);}
    CallbackScope scope;listener(cfg.user,kind,rc,&s);
}
void readTrack(Object& o) noexcept {
    int rc=0;int64_t len=0;
    try {
        // Reopen demux and audio to preserve priming and exact stream boundaries.
        // Reuse the flushed video codec only for this slot's immutable input.
        // The same bounded queues
        // span loop boundaries, so there is no timeline reset or extra start.
        // A device stall at a loop boundary can prevent the demuxer from
        // opening the next pass. Keep at most two seconds of the original
        // contiguous PCM, local to this decoder generation.
        std::vector<int16_t> prefix;
        int64_t queuedUntil=0,cycle=0;
        bool catchingUp=false;
        for(uint64_t pass=0;!o.abort&&(pass<o.src.times||o.src.times==UINT32_MAX);++pass){
            media::Decoder source(o.src.bytes,o.src.len,o.abort);
            source.audioAhead=isolatedTexture&&continuity&&cfg.audio&&o.src.video;
            if(o.src.video&&fast){
                source.device=graphics->av;
                if(o.cache){source.reusable=&o.cache->ctx;source.reuseCount=&reused;}
                source.decodePeak=&peakDecode;
                if(isolatedTexture&&graphics->av)source.deviceStalled=&recycleAfterStall;
            }
            int64_t limit=INT64_MAX;
            const int64_t begin=o.src.begin;
            bool delivered=false;
            auto decoded=source.run([&](bool picture){
                if(o.src.tail||begin||o.src.times!=1){
                    auto total=source.fmt->duration;
                    if(o.src.tail&&total<=0)throw std::runtime_error("unknown duration");
                    if(total>0)limit=total-o.src.tail;
                    if(limit<=begin)throw std::runtime_error("invalid trim");
                }
                std::lock_guard l(mu);o.hasPicture=picture;o.hasAudio=source.audio!=nullptr;wake.notify_all();
            },[&](int64_t t,std::vector<uint8_t>& rgba,int w,int h,media::Surface surface){
                ++(surface?hwFrames:swFrames);
                if(t<begin||t>=limit)return;
                std::unique_lock l(mu);
                source.discardBefore=0;
                if(source.audioAhead&&surface&&realtime&&!dynamicUntil&&
                   state.phase==DS_PLAYING&&o.phase==DS_RUNNING&&
                   (source.video->codec_id==AV_CODEC_ID_H264||source.video->codec_id==AV_CODEC_ID_HEVC)){
                    const auto cursor=position()-o.base-len+begin;
                    // Keep the tail so that trimming and loop duration are
                    // still determined by the original timestamp sequence.
                    const auto end=std::min(limit,source.fmt->duration);
                    if(cursor-t>100000&&end>100000)
                        source.discardBefore=std::min(cursor-50000,end-100000);
                    if(cursor-t<100000)catchingUp=false;
                    if(!catchingUp&&cursor-t>250000){
                        // One short head start for the cheapest plane after a
                        // device-wide stall. Avoid four reference chains all
                        // competing for the same hardware decoder at once.
                        catchingUp=true;
                        wake.wait_for(l,us(35000),[&]{
                            if(o.abort||state.phase!=DS_PLAYING||o.phase!=DS_RUNNING)return true;
                            if(o.hasAudio){
                                if(o.pcm.empty())return true;
                                const auto& tail=o.pcm.back();
                                auto endSample=o.audioBase+sampleAt(tail.pts)+int64_t(tail.data.size()/2);
                                if(endSample-mixCursor<9600)return true;
                            }
                            for(const auto& other:objects){
                                if(other.get()==&o||other->phase!=DS_RUNNING||other->eof||
                                   !other->shown||other->abort)continue;
                                const auto& p=other->pictures.empty()?other->shown:other->pictures.back();
                                const bool earlier=p->w*p->h<w*h||
                                    (p->w*p->h==w*h&&other->src.id<o.src.id);
                                if(earlier&&other->base+p->pts+50000<position())return false;
                            }
                            return true;
                        });
                    }
                    // The decoder has already retained any references needed
                    // by later pictures. During a long device stall do not
                    // recompose pictures which cannot reach the live sink.
                    // Keep the last shown plane, first frame and stream tail.
                    if(catchingUp&&o.shown&&cursor-t>100000&&end>t+100000&&
                       !o.abort&&state.phase==DS_PLAYING&&o.phase==DS_RUNNING){
                        ++skipped;return;
                    }
                }
                // Keep decoding to the audio clock while the isolated sink is
                // busy. Otherwise, when it returns all four queued pictures can
                // be stale. Never discard the only picture for a timestamp.
                wake.wait(l,[&]{
                    if(o.abort||o.pictures.size()<4)return true;
                    if(!realtime||!isolatedTexture||!pace||!outputPending||
                       state.phase!=DS_PLAYING||o.phase!=DS_RUNNING||dynamicUntil)return false;
                    if(o.base+o.pictures[1]->pts+15000>position())return false;
                    o.pictures.pop_front();
                    ++skipped;
                    return true;
                });
                if(o.abort)throw std::runtime_error("stop");
                delivered=true;
                o.pictures.push_back(std::make_shared<Raw>(Raw{len+t-begin,w,h,std::move(rgba),std::move(surface)}));
                wake.notify_all();
            },[&](int64_t t,std::vector<int16_t> data){
                const auto pos=sampleAt(t),offset=sampleAt(len)-sampleAt(begin);
                const auto lo=std::max({pos,sampleAt(begin),queuedUntil-offset});
                auto hi=pos+int64_t(data.size()/2);
                if(limit!=INT64_MAX)hi=std::min(hi,sampleAt(limit));
                if(hi<=lo)return;
                data.resize(size_t(hi-pos)*2);
                if(lo!=pos)data.erase(data.begin(),data.begin()+2*(lo-pos));
                if(!pass&&source.audioAhead&&o.src.times>1&&!begin&&!o.src.tail&&
                   offset+lo==int64_t(prefix.size()/2)&&prefix.size()<192000){
                    auto n=std::min(data.size(),size_t(192000-prefix.size()));
                    prefix.insert(prefix.end(),data.begin(),data.begin()+n);
                }
                std::unique_lock l(mu);
                wake.wait(l,[&]{return o.abort||o.pcm.size()<(source.audioAhead?192u:64u);});
                if(o.abort)throw std::runtime_error("stop");
                delivered=true;
                o.pcm.push_back({timeAt(offset+lo),std::move(data)});
                // Only bridge a measured repeat whose PCM reaches the exact
                // end of the cycle. Never fill a deliberate gap or extend a
                // finite track. Trim the duplicate samples on the next pass.
                if(cycle>2000000&&!prefix.empty()&&
                   (pass+1<o.src.times||o.src.times==UINT32_MAX)&&
                   offset+hi==sampleAt(len+cycle)){
                    o.pcm.push_back({timeAt(offset+hi),prefix});
                    queuedUntil=offset+hi+int64_t(prefix.size()/2);
                }
                wake.notify_all();
            });
            if(o.abort)break;
            auto span=std::min(decoded,limit)-begin;
            if(!delivered||span<=0||len>INT64_MAX/2-span)throw std::runtime_error("empty interval");
            len+=span;
            if(!pass){std::lock_guard l(mu);o.cycle=cycle=span;}
            if(span!=cycle)prefix.clear();
        }
    }catch(...){rc=DS_DECODE_ERROR;}
    std::lock_guard l(mu);
    if(!o.abort){o.rc=rc;o.length=len;o.eof=true;}
    wake.notify_all();
}
bool primed(const Object& o){
    return o.phase==DS_RUNNING||o.phase==DS_HELD||o.eof||o.pictures.size()>=3||o.pcm.size()>=(isolatedTexture && o.hasPicture ? 160u:12u);
}
void startGroup(const Info& m){
    {
        std::lock_guard l(mu);
        pace=continuity&&cfg.audio;outputPending=0;lastPublished=-1;
        mixCursor=0;revision=0;repaint=visualDone=false;
        for(unsigned i=0;i<8&&objects.size()<8&&m.tracks[i].bytes;i++){
            auto item=std::make_unique<Object>();
            if(std::any_of(objects.begin(),objects.end(),[&](auto& t){return t->src.id==m.tracks[i].id;}))continue;
            item->originPage=state.page;
            item->src=m.tracks[i];item->carry=!item->src.video&&item->src.pages>1;item->base=item->src.delay;
            item->audioBase=sampleAt(item->base);
            if(i>=m.count)item->phase=DS_STOPPED;
            objects.push_back(std::move(item));
        }
    }
    // No preceding video worker survives navigation. A carried audio
    // object never references this cache. Each slot has exactly one owner.
    if(continuity&&fast){
        unsigned k=0;
        for(auto& o:objects)if(o->src.video&&k<4){
            auto& c=codecs[k++];
            if(c.bytes!=o->src.bytes||c.size!=o->src.len)c.clear();
            c.bytes=o->src.bytes;c.size=o->src.len;o->cache=&c;
        }
        while(k<4)codecs[k++].clear();
    }
    for(auto& o:objects)if(active(*o)&&!o->worker.joinable())o->worker=std::thread([this,p=o.get()]{readTrack(*p);});
    asyncPublish=isolatedTexture&&fast&&pace&&realtime&&!m.duration;
    if(asyncPublish)
        publisher=std::thread([this]{publishLoop();});
    compositor=std::thread([this,m]{groupVideo(m.duration);});
    dispatch=std::thread([this,m]{groupClock(m.duration);});
}
int objectControl(uint64_t gen,uint32_t id,uint32_t cmd,float gain){
    std::scoped_lock cb(gate,textureGate);
    std::unique_lock l(mu);
    if(state.generation!=gen||!(state.phase==DS_PLAYING||state.phase==DS_PAUSED||state.phase==DS_BUFFERING))return DS_STATE;
    auto it=std::find_if(objects.begin(),objects.end(),[&](auto& o){return o->src.id==id;});
    if(it==objects.end())return DS_INVALID;
    Object& o=**it;
    if(o.stub)return DS_UNSUPPORTED;
    auto now=position();
    unsigned ev=0;
    if(cmd==DS_GAIN){
        if(!(gain>=0&&gain<=1))return DS_INVALID;
        o.gain=gain;ev=DS_OBJ_GAIN;
    }else if(cmd==DS_HOLD){
        if(o.phase!=DS_RUNNING)return DS_STATE;
        o.frozen=std::max<int64_t>(0,now-o.base);o.audioFrozen=mixCursor-o.audioBase;o.phase=DS_HELD;ev=DS_OBJ_PAUSE;
    }else if(cmd==DS_CONTINUE){
        if(o.phase!=DS_HELD)return DS_STATE;
        o.base=now-o.frozen;o.audioBase=mixCursor-o.audioFrozen;o.phase=DS_RUNNING;ev=DS_OBJ_RESUME;
    }else if(cmd==DS_STOP||cmd==DS_PLAY){
        if(cmd==DS_STOP&&!active(o))return DS_STATE;
        bool wasActive=active(o);
        o.abort=true;o.phase=DS_STOPPED;o.frozen=0;++revision;wake.notify_all();
        l.unlock();
        if(o.worker.joinable())o.worker.join();
        if(wasActive)notifyObject(o,DS_OBJ_STOP);
        l.lock();
        o.pictures.clear();o.pcm.clear();o.shown.reset();repaint=true;
        if(cmd==DS_PLAY){
            o.abort=false;o.eof=false;o.cycle=o.notified=0;o.rc=0;o.hasPicture=true;o.length=0;
            o.phase=DS_WAITING;o.base=position();o.audioBase=-1;
            try{o.worker=std::thread([this,&o]{readTrack(o);});}
            catch(...){o.eof=true;o.rc=DS_INTERNAL;wake.notify_all();throw;}
        }
    }else return DS_INVALID;
    if(cmd!=DS_GAIN){++revision;++commandEpoch;}
    wake.notify_all();l.unlock();
    if(ev)notifyObject(o,ev);
    return DS_OK;
}
// Prepare a frame from the next source PTS. Commit only if no command changed
// any object's local clock while the rasterizer was running.
void groupVideo(int64_t duration) noexcept {
    constexpr int64_t inf=INT64_MAX;
    int64_t tick=duration?0:inf,j=0,last=-1;
    auto refillDeadline=Clock::time_point{};
    // Keep one CPU readback buffer per compositor, never across generations.
    std::vector<uint8_t> pixels;
    try{
        for(;;){
            std::unique_lock l(mu);
            if(cancel||error||state.phase==DS_IDLE||state.phase==DS_FAULT)return;
            if(!started||state.phase==DS_PAUSED){wake.wait(l);continue;}
            // During recovery, keep a delayed plane frozen at its last
            // committed picture. Other streams with current timestamps need
            // not wait for the slowest decoder to replay its reference chain.
            const auto now=position();
            auto behind=[&](const Object& x){
                return asyncPublish&&last>=0&&!repaint&&x.phase==DS_RUNNING&&
                       x.shown&&!x.eof&&x.pictures.size()<=1&&
                       x.base+(x.pictures.empty()?x.shown:x.pictures.front())->pts+50000<now;
            };
            bool independent=false;
            if(realtime&&last>=0&&duration==0){
                bool refill=false;
                for(auto& x:objects)if(x->phase==DS_RUNNING){
                    // Absorb a short scheduling spike before discarding decoded
                    // frames. Still drop backlog for a persistently slow sink.
                    // GPU readback to a CPU callback can briefly stall for
                    // more than one frame. Allow 2/30 s for that path only.
                    // Isolated texture delivery stays on the PCM clock.
                    const int64_t grace=pace?15000:(!textureCb&&fast?66667:0);
                    while(x->pictures.size()>1&&x->base+x->pictures[1]->pts+grace<=now){
                        x->pictures.pop_front();++skipped;wake.notify_all();
                    }
                    // If the device stalled as well, the decoder may only just
                    // have resumed. Give it a bounded chance to supply a newer
                    // frame before presenting the old queue tail. Preserve EOF
                    // and sparse streams, and never manufacture a new PTS.
                    if(isolatedTexture&&pace&&!repaint&&!x->eof&&x->pictures.size()==1&&
                       x->base+x->pictures.front()->pts+50000<now)refill=true;
                }
                if(asyncPublish&&!repaint){
                    for(const auto& x:objects){
                        if(x->phase!=DS_RUNNING||x->pictures.empty())continue;
                        auto t=x->base+x->pictures.front()->pts;
                        if(t+50000>=now&&t<=now+50000){independent=true;break;}
                    }
                }
                if(refill&&!independent){
                    auto current=Clock::now();
                    if(refillDeadline==Clock::time_point{})refillDeadline=current+us(50000);
                    if(current<refillDeadline){wake.wait_until(l,refillDeadline);continue;}
                }
            }
            auto rev=revision;
            auto due=tick;
            if(repaint)due=std::min(due,position());
            for(auto& x:objects){
                if(independent&&behind(*x))continue;
                if(x->phase==DS_RUNNING&&!x->pictures.empty())
                    due=std::min(due,x->base+x->pictures.front()->pts);
                if(x->phase==DS_WAITING)due=std::min(due,x->base);
            }
            bool blocked=false;
            for(auto& x:objects){
                if(x->phase==DS_WAITING&&due>=x->base)blocked=true;
                if(independent&&behind(*x))continue;
                if(x->phase==DS_RUNNING&&x->hasPicture&&x->pictures.empty()&&!x->eof&&due>=x->base)blocked=true;
            }
            if(due==inf||blocked){wake.wait(l);continue;}
            // Give pending PCM callbacks priority over another late video
            // callback. The timeout still permits progress under backpressure.
            if(realtime&&last>=0&&timeAt(mixCursor)+10000<due&&due<position()){
                wake.wait_for(l,us(1000));
                if(cancel||error||rev!=revision||state.phase!=DS_PLAYING)continue;
            }
            due=std::max(last+1,due);
            gpu::Input planes[8]{};size_t count=0;
            std::shared_ptr<Raw> keep[8];
            size_t i=0;
            for(auto& x:objects){
                auto p=x->shown;
                if(!(independent&&behind(*x))&&x->phase==DS_RUNNING&&!x->pictures.empty()&&
                   x->base+x->pictures.front()->pts<=due+1)
                    p=x->pictures.front();
                keep[i++]=p;
                if(p)planes[count++]={x->src.id,p->w,p->h,p->data.data(),p->surface.get()};
            }
            l.unlock();
            auto composeStart=Clock::now();
            auto frame=composite(due,planes,count,&pixels);
            const auto composeUs=std::chrono::duration_cast<us>(Clock::now()-composeStart).count();
            peakCompose=std::max<uint64_t>(peakCompose.load(),composeUs);
            // A long D3D stall can leave driver allocations resident even
            // after Trim. Recycle once at the next page boundary, never in
            // the middle of playback or in response to a slow callback.
            if(asyncPublish&&frame.shared&&composeUs>=250000)recycleAfterStall=true;
            l.lock();
            while(!cancel&&!error&&rev==revision&&state.phase==DS_PLAYING&&position()<due)
                if(pace&&due>timeAt(mixCursor)+10000)wake.wait(l);
                else wake.wait_until(l,origin+us(due));
            l.unlock();
            std::lock_guard cb(isolatedTexture?textureGate:gate);l.lock();
            if(cancel||error)return;
            if(rev!=revision||state.phase!=DS_PLAYING||position()<due)continue;
            i=0;
            for(auto& x:objects){
                if(x->phase==DS_RUNNING&&!x->pictures.empty()&&keep[i]==x->pictures.front()){
                    x->shown=keep[i];x->pictures.pop_front();
                }
                ++i;
            }
            refillDeadline={};
            repaint=false;last=due;
            if(tick<=due+1){
                if(tick==duration)tick=inf;
                else tick=std::min(duration,av_rescale_rnd(++j,1000000,cfg.animation_fps,AV_ROUND_DOWN));
            }
            visualDone=tick==inf;
            if(isolatedTexture)++outputPending;
            if(frame.shared&&asyncPublish&&!publishing){
                pendingEpoch=commandEpoch;
                pendingTexture=std::move(frame);publishing=true;
                wake.notify_all();
                continue;
            }
            wake.notify_all();l.unlock();
            auto submit=Clock::now();output(frame);
            pixels.swap(frame.data);
            if(isolatedTexture){std::lock_guard done(mu);--outputPending;wake.notify_all();}
            recordOutput(submit);
        }
    }catch(...){std::lock_guard l(mu);error=DS_INTERNAL;wake.notify_all();}
}

// Mix at the final delivery boundary. Only one 10 ms block is committed at
// a time, so muting or stopping an object never affects any other decoder.
void mix(std::unique_lock<std::mutex>& l){
    int32_t sum[960]{};
    int64_t upper=mixCursor+480,first=upper,last=mixCursor;
    for(auto& x:objects){
        if(x->phase!=DS_RUNNING)continue;
        while(!x->pcm.empty()){
            auto& a=x->pcm.front();
            const int64_t start=x->audioBase+sampleAt(a.pts);
            const int64_t stop=start+int64_t(a.data.size()/2);
            auto lo=std::max(start,mixCursor),hi=std::min(upper,stop);
            if(lo<hi){
                first=std::min(first,lo);last=std::max(last,hi);
                for(auto i=lo;i<hi;i++)for(int ch=0;ch<2;ch++)
                    sum[(i-mixCursor)*2+ch]+=int32_t(a.data[(i-start)*2+ch]*x->gain);
            }
            if(stop>upper)break;
            x->pcm.pop_front();wake.notify_all();
        }
    }
    auto base=mixCursor;mixCursor=upper;
    if(pace)wake.notify_all();
    if(first<last&&cfg.audio){
        int16_t pcm[960];
        for(int64_t i=0;i<2*(last-first);i++)pcm[i]=int16_t(std::clamp(sum[(first-base)*2+i],-32768,32767));
        l.unlock();
        {CallbackScope scope;cfg.audio(cfg.user,pcm,uint32_t(last-first),timeAt(first));}
        l.lock();
    }
}
// Do not commit a block while any decoder is still producing its samples.
// A full picture queue may prevent further demux. Let the compositor drain
// overdue frames, but allow the clock to advance across a genuine audio gap
// when the next picture is still in the future. Never wait under gate.
bool awaitingAudio() const {
    for(const auto& track:objects){
        if(track->phase==DS_WAITING&&track->audioBase<mixCursor+480)return false;
    }
    for(const auto& track:objects){
        if(track->phase!=DS_RUNNING||!track->hasAudio||track->eof||track->rc)continue;
        if(!track->pcm.empty()){
            const auto& tail=track->pcm.back();
            if(track->audioBase+sampleAt(tail.pts)+int64_t(tail.data.size()/2)>=mixCursor+480)continue;
        }
        if(track->pictures.size()<4 || track->base+track->pictures.front()->pts<=timeAt(mixCursor))return true;
    }
    return false;
}
void groupClock(int64_t duration){
    {
        std::unique_lock l(mu);
        wake.wait(l,[&]{return cancel||error||std::all_of(objects.begin(),objects.end(),
            [&](auto& x){return !active(*x)||primed(*x);});});
    }
    for(;;){
        {
            std::unique_lock l(mu);
            if(cancel)return;
            if(state.phase==DS_PAUSED){wake.wait(l);continue;}
            if(started&&!error&&awaitingAudio()){wake.wait(l);continue;}
            if(started&&!error&&timeAt(mixCursor)>position()){
                wake.wait_until(l,origin+us(timeAt(mixCursor)));continue;
            }
        }
        std::lock_guard cb(gate);
        std::unique_lock l(mu);
        if(cancel)return;
        if(state.phase==DS_PAUSED)continue;
        if(error){
            state.position_us=position();state.phase=DS_FAULT;timer.set(false);
            for(auto& x:objects)x->abort=true;
            wake.notify_all();l.unlock();event(DS_ERROR,error);return;
        }
        if(!started){
            started=true;origin=Clock::now();timer.set(true);state.phase=DS_PLAYING;
            visualDone=duration==0;
            l.unlock();event(DS_START);l.lock();
        }
        if(pace){
            // Limit catch-up to one 10 ms block. Keep timestamps and all
            // samples intact. Both clocks pause together across a long gap.
            auto lag=std::chrono::duration_cast<us>(Clock::now()-origin).count()-timeAt(mixCursor);
            if(lag>0)peakLag=std::max<uint64_t>(peakLag.load(),lag);
            if(lag>24000){
                origin+=us(lag-10000);heldUs+=lag-10000;++corrections;
                wake.notify_all();
            }
        }
        auto now=position();
        bool live=false,failed=false;
        for(auto& x:objects){
            int ev=0,rc=0;
            if(active(*x)&&x->rc){
                rc=x->rc;x->phase=DS_FAILED;ev=DS_OBJ_ERROR;
                x->pcm.clear();x->pictures.clear();x->shown.reset();repaint=true;
            }else if(x->phase==DS_WAITING&&x->audioBase<mixCursor+480&&primed(*x)){
                if(x->audioBase<0){x->base=now;x->audioBase=mixCursor;}
                x->phase=DS_RUNNING;ev=DS_OBJ_START;
            }else if(x->phase==DS_RUNNING&&x->eof&&x->pictures.empty()&&x->pcm.empty()&&now>=x->base+x->length){
                x->frozen=x->length;x->phase=DS_ENDED;ev=DS_OBJ_END;
            }
            if(!ev&&x->phase==DS_RUNNING&&x->cycle&&x->src.times>1){
                auto pass=(now-x->base)/x->cycle;
                if(pass>x->notified&&pass<x->src.times){x->notified=pass;ev=DS_OBJ_LOOP;}
            }
            if(ev){
                ++revision;wake.notify_all();l.unlock();notifyObject(*x,ev,rc);l.lock();
            }
            live|=active(*x);failed|=x->phase==DS_FAILED&&!x->stub;
        }
        if(!live&&visualDone&&!repaint){
            if(outputPending){wake.wait(l);continue;}
            state.position_us=now;timer.set(false);
            for(auto& x:objects)x->shown.reset();
            l.unlock();Info info{};int rc;
            {std::lock_guard cg(core);rc=core_move(doc,4,0,&info);}
            if(failed&&!rc)rc=DS_DECODE_ERROR;
            l.lock();state.step=info.step;state.phase=rc?DS_FAULT:DS_IDLE;
            wake.notify_all();l.unlock();event(rc?DS_ERROR:DS_FINISH,rc);return;
        }
        mix(l);
    }
}
