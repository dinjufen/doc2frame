#include <deck.hpp>
#include <filesystem>
#include <iostream>
#include <atomic>
#include <thread>
#include <chrono>
struct monitor {
    std::atomic<unsigned> frames{0}, samples{0};
    std::atomic<int> failure{0};
};
int wmain(int argc,wchar_t** argv) try {
    if(argc!=2){std::cerr<<"preview.exe file.pptx\n";return 2;}
    auto path=std::filesystem::path(argv[1]).u8string(); // C++17
    monitor m;
    auto c=deck::config();
    c.user=&m;
    c.video=[](void* u,const uint8_t*,uint32_t,uint32_t,uint32_t,int64_t) noexcept {
        ++static_cast<monitor*>(u)->frames;
    };
    c.audio=[](void* u,const int16_t*,uint32_t count,int64_t) noexcept {
        static_cast<monitor*>(u)->samples+=count;
    };
    deck::player p(c);
    p.log([](void* u,uint32_t,int rc,const char*) noexcept {
        if(rc)static_cast<monitor*>(u)->failure=rc;
    });
    p.open(path.c_str());
    auto s=p.state();
    auto thumb=p.page(1,320,180,DS_BGRA8);
    std::cout<<"pages="<<s.pages<<" thumbnail_bytes="<<thumb.size()<<"\n"<<p.font_report()<<"\n";
    if(s.steps||s.pages>1)p.next();
    std::this_thread::sleep_for(std::chrono::seconds(1));
    p.close();
    std::cout<<"frames="<<m.frames.load()<<" stereo_frames="<<m.samples.load()<<"\n";
    return m.failure.load()?1:0;
} catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
