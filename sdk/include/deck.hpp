#pragma once
#include "deck.h"
#include <stdexcept>
#include <vector>
#include <string>
#include <utility>
#include <exception>
namespace deck {
class error final : public std::runtime_error {
    int value_;
public:
    explicit error(int rc):std::runtime_error(std::string(ds_result_name(rc))+" ("+std::to_string(rc)+")"),value_(rc){}
    int code() const noexcept {return value_;}
};
inline void require(int rc){if(rc!=DS_OK)throw error(rc);}
inline ds_config config(uint32_t width=1280,uint32_t height=720,uint32_t fps=30){
    ds_config c{};c.size=sizeof c;
    require(ds_negotiate(DS_ABI_VERSION,DS_ABI_VERSION,&c.abi));
    c.width=width;c.height=height;c.animation_fps=fps;
    return c;
}
struct inspection {ds_state state;std::string fonts;};
class player final {
    ds_player* p=nullptr;
    static void check(int rc){require(rc);}
    void dispose() noexcept {
        if(p && ds_destroy(p)!=DS_OK)std::terminate();
        p=nullptr;
    }
public:
    explicit player(const ds_config& c){check(ds_create(&c,&p));}
    ~player() noexcept {dispose();}
    player(player&& other) noexcept:p(std::exchange(other.p,nullptr)){}
    player& operator=(player&& other) noexcept {
        if(this!=&other){dispose();p=std::exchange(other.p,nullptr);}
        return *this;
    }
    explicit operator bool() const noexcept {return p!=nullptr;}
    ds_player* native_handle() const noexcept {return p;}
    void log(ds_log_cb cb){check(ds_set_log_callback(p,cb));}
    void pixel_format(ds_pixel_format fmt){check(ds_set_pixel_format(p,fmt));}
    void open(const char* path,ds_font_policy policy){check(ds_open_fonts(p,path,policy));}
    std::string font_report() const{
        size_t n=0;check(ds_font_report(p,nullptr,0,&n));
        std::string text(n,'\0');check(ds_font_report(p,text.data(),n,&n));
        if(n)text.resize(n-1);
        return text;
    }
    player(const player&)=delete;
    player& operator=(const player&)=delete;
    ds_gpu_stats gpu_stats() const {ds_gpu_stats stats{};check(ds_get_gpu_stats(p,&stats));return stats;}
    void textures(ds_texture_cb cb){check(ds_set_texture_callback(p,cb));}
    ds_texture_stats texture_stats() const{ds_texture_stats s{};check(ds_get_texture_stats(p,&s));return s;}
    void reset_graphics(){check(ds_reset_graphics(p));}
    void continuity(bool enabled){check(ds_set_continuity(p,enabled));}
    ds_continuity_stats continuity_stats() const{ds_continuity_stats s{};check(ds_get_continuity_stats(p,&s));return s;}
    void realtime(bool enabled){check(ds_set_realtime(p,enabled));}
    void open(const char* utf8){check(ds_open(p,utf8));}
    void next(){check(ds_next(p));}
    void prev(){check(ds_prev(p));}
    void go(uint32_t page){check(ds_goto(p,page));}
    void click(uint32_t x,uint32_t y){check(ds_click(p,x,y));}
    void trigger(uint32_t id){check(ds_trigger(p,id));}
    void pause(){check(ds_pause(p));}
    void resume(){check(ds_resume(p));}
    void listen(ds_object_cb cb){check(ds_media_listen(p,cb));}
    std::vector<ds_object> media() const{
        uint32_t n=0;check(ds_media_list(p,nullptr,0,&n));
        for(unsigned tries=0;tries<4;++tries){
            if(!n)return {};
            std::vector<ds_object> items(n);
            auto cap=n;
            int rc=ds_media_list(p,items.data(),cap,&n);
            if(rc==DS_INVALID && n>cap)continue;
            check(rc);items.resize(n);return items;
        }
        throw error(DS_STATE);
    }
    void command(const ds_object& o,uint32_t cmd,float gain=1){
        check(ds_media_control(p,o.generation,o.id,cmd,gain));
    }
    void close(){check(ds_close(p));}
    ds_state state() const{ds_state s{};check(ds_get_state(p,&s));return s;}
    std::vector<uint8_t> page(uint32_t index,uint32_t w,uint32_t h) const{
        return page(index,w,h,DS_RGBA8);
    }
    std::vector<uint8_t> page(uint32_t index,uint32_t w,uint32_t h,ds_pixel_format fmt) const{
        if(!w||!h||w>4096||h>4096)check(DS_INVALID);
        std::vector<uint8_t> a(size_t(w)*h*4);check(ds_render_page_ex(p,index,w,h,fmt,a.data(),a.size()));return a;
    }
};
inline inspection inspect(const char* path,ds_font_policy policy=DS_FONT_OFFICE){
    player probe(config(320,180));probe.open(path,policy);
    return {probe.state(),probe.font_report()};
}
}
