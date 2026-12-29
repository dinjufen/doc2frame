// Integration test for a deck with animation on page 2 and AV on page 5.
#include <deck.hpp>
#include <chrono>
#include <filesystem>
#include <cstdio>
#include <thread>
#include <atomic>
#include <cstring>
#include <type_traits>
using namespace std::chrono_literals;
#define VERIFY(x) do{if(!(x))throw std::runtime_error(#x);}while(0)
struct context {
    ds_player* p{};
    std::atomic<unsigned> events{},logs{},frames{},samples{},errors{};
    std::atomic<int64_t> last{-1};
    uint8_t first[320*180*4]{};
};
static void video(void* u,const uint8_t* b,uint32_t w,uint32_t h,uint32_t stride,int64_t) noexcept {
    auto& c=*static_cast<context*>(u);
    ds_state s{};
    if(!b||w!=320||h!=180||stride!=w*4||ds_get_state(c.p,&s)||ds_destroy(c.p)!=DS_REENTRANT||ds_next(c.p)!=DS_REENTRANT){++c.errors;return;}
    if(!c.frames.load())std::memcpy(c.first,b,sizeof c.first);
    ++c.frames;
}
static void audio(void* u,const int16_t* b,uint32_t n,int64_t t) noexcept {
    auto& c=*static_cast<context*>(u);
    if(!b||!n||t<0||t<c.last.exchange(t))++c.errors;
    c.samples+=n;
}
static void event(void* u,uint32_t,int rc,const ds_state* s) noexcept {
    auto& c=*static_cast<context*>(u);
    if(!s||rc)++c.errors;
    ++c.events;
}
static void log_event(void* u,uint32_t,int rc,const char* msg) noexcept {
    auto& c=*static_cast<context*>(u);
    if(std::strcmp(msg,ds_result_name(rc))||ds_close(c.p)!=DS_REENTRANT)++c.errors;
    ++c.logs;
}
template<class F> void until(F f){
    auto end=std::chrono::steady_clock::now()+12s;
    while(!f()){VERIFY(std::chrono::steady_clock::now()<end);std::this_thread::sleep_for(10ms);}
}
int wmain(int argc,wchar_t**argv) try {
    static_assert(!std::is_copy_constructible_v<deck::player>);
    VERIFY(argc==2);
    auto path=std::filesystem::path(argv[1]).u8string();
    auto info=deck::inspect(path.c_str());
    VERIFY(info.state.pages>=5);
    context raw,blue;
    auto cfg=deck::config(320,180);
    cfg.video=video;cfg.audio=audio;cfg.event=event;
    auto setup=[&](context& c,ds_pixel_format fmt){
        cfg.user=&c;
        deck::player p(cfg);
        c.p=p.native_handle();p.log(log_event);p.pixel_format(fmt);
        p.open(path.c_str());
        VERIFY(p.state().page==1&&c.frames>0);
        return p;
    };
    {
        auto a=setup(raw,DS_RGBA8);
        auto b=setup(blue,DS_BGRA8);
        deck::player p(std::move(b));VERIFY(!b);
        auto rgb=a.page(1,320,180),bgr=p.page(1,320,180,DS_BGRA8);
        bool color=false;
        for(size_t i=0;i<rgb.size();++i){
            auto j=(i%2==0)?(i^2):i;
            VERIFY(rgb[i]==bgr[j]&&raw.first[i]==blue.first[j]);
            color|=rgb[i]!=bgr[i];
        }
        VERIFY(color);
        VERIFY(ds_render_page_ex(blue.p,1,320,180,DS_RGBA8,rgb.data(),1)==DS_INVALID);
        VERIFY(ds_set_pixel_format(blue.p,DS_RGBA8)==DS_STATE);
        try{p.go(0);VERIFY(false);}catch(const deck::error& e){VERIFY(e.code()==DS_INVALID);}
        try{p.open("absent-test-file.pptx");VERIFY(false);}catch(const deck::error& e){VERIFY(e.code()==DS_OPEN_ERROR);}
        VERIFY(p.state().pages==info.state.pages&&p.font_report()==info.fonts);
        p.go(2);p.next();until([&]{return p.state().position_us>100000;});
        p.pause();VERIFY(p.state().phase==DS_PAUSED);p.resume();
        p.go(5);blue.last=-1;unsigned initial=blue.frames;p.next();
        until([&]{return blue.samples>4800 && blue.frames>initial+2;});
        p.go(1);VERIFY(p.state().page==1);p.close();p.close();
        VERIFY(p.state().phase==DS_EMPTY);
        p=std::move(a);VERIFY(!a&&p.state().page==1);
    }
    auto count=blue.frames.load();
    std::this_thread::sleep_for(100ms);
    VERIFY(blue.frames==count&&!raw.errors&&!blue.errors&&blue.events>0&&blue.logs==blue.events);
    std::printf("C++17 PASS pages=%u frames=%u PCM=%u events=%u logs=%u\n",info.state.pages,count,blue.samples.load(),blue.events.load(),blue.logs.load());
    return 0;
} catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}
