#pragma once
#include <cstdint>
#include <vector>
#include <deque>
#include <atomic>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <limits>
#include <memory>
#include <chrono>
#include <exception>
extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}
namespace media {
using Surface=std::shared_ptr<AVFrame>;
inline Surface retain(AVFrame* f){
    if(!f)throw std::bad_alloc();
    return Surface(f,[](AVFrame* p){av_frame_free(&p);});
}
inline std::vector<uint8_t> download(AVFrame* frame){
    auto tmp=retain(av_frame_alloc());
    if(av_hwframe_transfer_data(tmp.get(),frame,0)<0)throw std::runtime_error("GPU download");
    int w=frame->width,h=frame->height;
    std::vector<uint8_t> dst(size_t(w)*h*4+64);
    auto sw=sws_getContext(w,h,AVPixelFormat(tmp->format),w,h,AV_PIX_FMT_RGBA,SWS_BILINEAR,nullptr,nullptr,nullptr);
    uint8_t* planes[]={dst.data(),nullptr,nullptr,nullptr};int stride[]={4*w,0,0,0};
    if(!sw)throw std::runtime_error("GPU fallback");
    int n=sws_scale(sw,tmp->data,tmp->linesize,0,h,planes,stride);
    sws_freeContext(sw);
    if(n!=h)throw std::runtime_error("GPU conversion");
    return dst;
}
struct Decoder {
    AVBufferRef* device=nullptr;
    const uint8_t* bytes;
    int64_t size,pos=0;
    std::atomic<bool>& cancel;
    AVFormatContext* fmt=avformat_alloc_context();
    AVIOContext* io=nullptr;
    AVCodecContext** reusable=nullptr;
    bool canRecycle=false;
    std::atomic<uint64_t>* reuseCount=nullptr;
    std::atomic<uint64_t>* decodePeak=nullptr;
    std::atomic<bool>* deviceStalled=nullptr;
    bool audioAhead=false;
    int64_t discardBefore=0;
    AVCodecContext *video=nullptr,*audio=nullptr;
    SwsContext* scale=nullptr;
    SwrContext* swr=nullptr;
    AVFrame* f=av_frame_alloc();
    AVPacket* pkt=av_packet_alloc();
    Decoder(const uint8_t* b,size_t len,std::atomic<bool>& stop):bytes(b),size(int64_t(len)),cancel(stop){}
    ~Decoder(){
        av_frame_free(&f);av_packet_free(&pkt);
        // A flushed, interrupted HEVC context can block the next shared
        // texture acquisition. Keep uninterrupted loops and AVC reuse.
        const bool interruptedHevc=video && audioAhead && cancel.load()
            && video->codec_id==AV_CODEC_ID_HEVC;
        if(video&&!interruptedHevc&&canRecycle&&reusable&&(!std::uncaught_exceptions()||cancel.load())){
            avcodec_flush_buffers(video);
            *reusable=video;video=nullptr;
        }
        avcodec_free_context(&video);avcodec_free_context(&audio);
        sws_freeContext(scale);swr_free(&swr);
        avformat_close_input(&fmt);
        if(io){av_freep(&io->buffer);avio_context_free(&io);}
    }
    Decoder(const Decoder&)=delete;
    static void need(bool ok){if(!ok)throw std::runtime_error("decode");}
    static int read(void* ctx,uint8_t* out,int n){
        auto& d=*static_cast<Decoder*>(ctx);
        // Memory-only AVIO: complete this read even on cancellation. Returning
        // EXIT halfway through a packet makes the demuxer flag a corrupt input.
        auto count=int(std::min<int64_t>(n,d.size-d.pos));
        if(count<=0)return AVERROR_EOF;
        memcpy(out,d.bytes+d.pos,count);d.pos+=count;return count;
    }
    static int64_t seek(void* ctx,int64_t off,int mode){
        auto& d=*static_cast<Decoder*>(ctx);
        mode&=~AVSEEK_FORCE;
        if(mode==AVSEEK_SIZE)return d.size;
        int64_t base=mode==SEEK_SET?0:mode==SEEK_CUR?d.pos:mode==SEEK_END?d.size:-1;
        if(base<0||off< -base||off>d.size-base)return AVERROR(EINVAL);
        return d.pos=base+off;
    }
    int open_track(AVMediaType type,AVCodecContext*& codec){
        const AVCodec* dec=nullptr;
        int i=av_find_best_stream(fmt,type,-1,-1,&dec,0);
        if(i==AVERROR_STREAM_NOT_FOUND)return -1;
        need(i>=0&&dec);
        auto stream=fmt->streams[i];
        if(stream->disposition&AV_DISPOSITION_ATTACHED_PIC)return -1;
        if(type==AVMEDIA_TYPE_VIDEO&&reusable&&*reusable){
            codec=*reusable;*reusable=nullptr;
            ++*reuseCount;
            return i;
        }
        codec=avcodec_alloc_context3(dec);
        need(codec&&avcodec_parameters_to_context(codec,stream->codecpar)>=0);
        codec->pkt_timebase=stream->time_base;
        codec->thread_count=type==AVMEDIA_TYPE_VIDEO?2:1;
        codec->max_pixels=4096*2304;
        if(device&&type==AVMEDIA_TYPE_VIDEO&&(codec->codec_id==AV_CODEC_ID_H264||codec->codec_id==AV_CODEC_ID_HEVC)&&
           (codec->pix_fmt==AV_PIX_FMT_YUV420P||codec->pix_fmt==AV_PIX_FMT_NONE)){
            codec->hw_device_ctx=av_buffer_ref(device);
            // Isolated playback queues four pictures, retains the last
            // displayed picture and can have one more waiting to enqueue.
            codec->extra_hw_frames=audioAhead?6:8;
            codec->thread_count=1;
            codec->get_format=[](AVCodecContext* c,const AVPixelFormat* list){
                AVPixelFormat cpu=AV_PIX_FMT_NONE;
                for(auto p=list;*p!=AV_PIX_FMT_NONE;++p){
                    if(*p==AV_PIX_FMT_D3D11 && c->sw_pix_fmt==AV_PIX_FMT_YUV420P)return *p;
                    auto d=av_pix_fmt_desc_get(*p);
                    if(cpu==AV_PIX_FMT_NONE&&d&&!(d->flags&AV_PIX_FMT_FLAG_HWACCEL))cpu=*p;
                }
                return cpu;
            };
        }
        need(avcodec_open2(codec,dec,nullptr)>=0);
        return i;
    }
    template<class Tracks,class Video,class Audio>
    int64_t run(Tracks tracks,Video on_video,Audio on_audio){
        need(fmt&&f&&pkt);
        auto buf=static_cast<uint8_t*>(av_malloc(65536));
        need(buf);
        io=avio_alloc_context(buf,65536,0,this,read,nullptr,seek);
        if(!io){av_free(buf);need(false);}
        fmt->pb=io;fmt->flags|=AVFMT_FLAG_CUSTOM_IO;
        fmt->interrupt_callback={[](void* p)->int{return static_cast<Decoder*>(p)->cancel.load();},this};
        AVDictionary* opts=nullptr;
        av_dict_set(&opts,"protocol_whitelist","",0);
        av_dict_set(&opts,"format_whitelist","mov,mp4,m4a,3gp,3g2,mj2,asf,avi,mp3,wav,aac,flac,ogg,matroska,webm",0);
        int rc=avformat_open_input(&fmt,nullptr,nullptr,&opts);
        av_dict_free(&opts);
        need(rc>=0&&avformat_find_stream_info(fmt,nullptr)>=0);
        int v=open_track(AVMEDIA_TYPE_VIDEO,video),a=open_track(AVMEDIA_TYPE_AUDIO,audio);
        need(v>=0||a>=0);
        tracks(v>=0);
        const int64_t zero=fmt->start_time==AV_NOPTS_VALUE?0:fmt->start_time;
        int64_t period=33333,end=0,next_sample=AV_NOPTS_VALUE,last=-1;
        if(v>=0){
            auto fps=av_guess_frame_rate(fmt,fmt->streams[v],nullptr);
            if(fps.num>0 && fps.den>0)period=av_rescale(1000000,fps.den,fps.num);
        }
        if(a>=0){
            AVChannelLayout stereo=AV_CHANNEL_LAYOUT_STEREO;
            need(audio->sample_rate>0&&swr_alloc_set_opts2(&swr,&stereo,AV_SAMPLE_FMT_S16,48000,&audio->ch_layout,
                audio->sample_fmt,audio->sample_rate,0,nullptr)>=0&&swr_init(swr)>=0);
        }
        std::vector<uint8_t> pixels;
        auto convert=[&](const uint8_t** src,int count){
            int cap=swr_get_out_samples(swr,count);need(cap>=0&&cap<=65536);
            std::vector<int16_t> data(size_t(cap)*2);
            auto dst=reinterpret_cast<uint8_t*>(data.data());
            int n=swr_convert(swr,&dst,cap,src,count);
            need(n>=0);
            if(!n)return false;
            auto first=next_sample;next_sample+=n;
            int64_t drop=std::max<int64_t>(0,-first);
            if(drop<n){
                data.resize(size_t(n)*2);
                if(drop)data.erase(data.begin(),data.begin()+drop*2);
                on_audio(av_rescale(first+drop,1000000,48000),std::move(data));
                end=std::max(end,av_rescale(next_sample,1000000,48000));
            }
            return true;
        };
        auto feed=[&](int idx,AVCodecContext* codec,AVPacket* packet){
            auto stamp=std::chrono::steady_clock::now();
            // While catching up after a device stall, skip only non-reference
            // pictures already behind the presentation clock. Use packet PTS,
            // not decode order. Restore the policy even for a recycled codec.
            const auto saved=codec->skip_frame;
            if(idx==v&&discardBefore>0&&packet&&packet->pts!=AV_NOPTS_VALUE){
                const auto pts=av_rescale_q(packet->pts,fmt->streams[v]->time_base,AVRational{1,1000000});
                if(pts>=zero&&pts<=1000000000000LL&&zero>=-1000000000000LL&&
                   pts-zero<discardBefore)codec->skip_frame=AVDISCARD_NONREF;
            }
            auto sent=avcodec_send_packet(codec,packet);
            codec->skip_frame=saved;
            need(sent>=0);
            while(!cancel){
                int r=avcodec_receive_frame(codec,f);
                if(decodePeak&&idx==v){
                    uint64_t dt=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-stamp).count();
                    if(dt>=250000&&deviceStalled&&codec->hw_device_ctx)deviceStalled->store(true);
                    auto prev=decodePeak->load();
                    while(dt>prev&&!decodePeak->compare_exchange_weak(prev,dt)){}
                }
                if(r==AVERROR(EAGAIN)||r==AVERROR_EOF)break;
                need(r>=0);
                int64_t t=f->best_effort_timestamp;
                if(t!=AV_NOPTS_VALUE){
                    auto u=av_rescale_q(t,fmt->streams[idx]->time_base,AVRational{1,1000000});
                    need(u>=-1000000000000LL&&u<=1000000000000LL&&zero>=-1000000000000LL&&zero<=1000000000000LL);
                    t=u-zero;
                }
                if(idx==v){
                    if(t==AV_NOPTS_VALUE)t=last<0?0:last+period;
                    t=std::max<int64_t>(t,last+1);last=t;
                    int w=f->width,h=f->height;need(w>0&&h>0&&w<=4096&&h<=4096&&int64_t(w)*h<=4096LL*2160);
                    if(f->format==AV_PIX_FMT_D3D11){
                        canRecycle=true;
                        on_video(t,pixels,w,h,retain(av_frame_clone(f)));
                    }else{
                    scale=sws_getCachedContext(scale,w,h,AVPixelFormat(f->format),w,h,AV_PIX_FMT_RGBA,SWS_BILINEAR,nullptr,nullptr,nullptr);
                    pixels.resize(size_t(w)*h*4+64);
                    uint8_t* dst[]={pixels.data(),nullptr,nullptr,nullptr};int stride[]={w*4,0,0,0};
                    need(scale&&sws_scale(scale,f->data,f->linesize,0,h,dst,stride)==h);
                    on_video(t,pixels,w,h,Surface{});
                    }
                    end=std::max(end,t+period);
                }else{
                    if(next_sample==AV_NOPTS_VALUE)next_sample=t==AV_NOPTS_VALUE?0:av_rescale(t,48000,1000000);
                    else if(t!=AV_NOPTS_VALUE&&std::abs(t-av_rescale(next_sample,1000000,48000))>50000)
                        next_sample=std::max(next_sample,av_rescale(t,48000,1000000));
                    need(f->sample_rate==codec->sample_rate&&f->format==codec->sample_fmt&&f->ch_layout.nb_channels==codec->ch_layout.nb_channels);
                    convert(const_cast<const uint8_t**>(f->extended_data),f->nb_samples);
                }
                av_frame_unref(f);stamp=std::chrono::steady_clock::now();
            }
        };
        // Keep compressed packets rather than dozens of decoded D3D surfaces.
        // FIFO order and PTS stay unchanged. Flush early on sparse audio or
        // variable bit rates; never retain an unbounded GOP.
        struct DropPacket {void operator()(AVPacket* p)const{av_packet_free(&p);}};
        std::deque<std::unique_ptr<AVPacket,DropPacket>> pending;
        size_t bytes=0;
        const size_t ahead=(audioAhead&&a>=0&&v>=0)
            ?size_t(std::clamp<int64_t>(2200000/std::max<int64_t>(period,1),1,144)):0;
        auto consume=[&]{
            auto& first=pending.front();
            bytes-=size_t(first->size);
            feed(v,video,first.get());
            pending.pop_front();
        };
        while(!cancel&&(rc=av_read_frame(fmt,pkt))>=0){
            if(cancel)break; // Do not submit a packet after cancellation.
            int i=pkt->stream_index;
            if(i==v && ahead){
                need(pkt->size>=0);
                while(!cancel&&!pending.empty()&&(pending.size()>=ahead||bytes+size_t(pkt->size)>16*1024*1024))consume();
                if(cancel)break;
                if(pkt->size>16*1024*1024)feed(v,video,pkt);
                else{
                    std::unique_ptr<AVPacket,DropPacket> copy(av_packet_clone(pkt));
                    need(bool(copy));bytes+=size_t(pkt->size);pending.push_back(std::move(copy));
                }
            }else if(i==v||i==a)feed(i,i==v?video:audio,pkt);
            av_packet_unref(pkt);
        }
        if(cancel)return 0;
        need(rc==AVERROR_EOF);
        while(!cancel&&!pending.empty())consume();
        if(cancel)return 0;
        if(v>=0)feed(v,video,nullptr);
        if(a>=0){
            feed(a,audio,nullptr);
            while(!cancel&&next_sample!=AV_NOPTS_VALUE&&convert(nullptr,0)){}
        }
        need(end>0);return end;
    }
};
}
