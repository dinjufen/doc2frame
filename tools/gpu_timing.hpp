// Included in the diagnostic build only. Timestamps are raw QPC ticks.
#pragma once
#include <atomic>
#include <thread>
#include <cstdio>
namespace timing {
inline long long now(){LARGE_INTEGER t{};QueryPerformanceCounter(&t);return t.QuadPart;}
inline const long long hz=[](){LARGE_INTEGER t{};QueryPerformanceFrequency(&t);return t.QuadPart;}();
struct Span {
    const char* name;
    long long begin=now();
    ~Span(){
        auto end=now();
        if(end-begin>=hz/1000||name[0]=='@')
            fprintf(stderr,"span,%s,%lu,%lld,%lld\n",name,GetCurrentThreadId(),begin,end);
    }
};
inline bool inject(){
    static std::atomic_uint n{};
    return ++n==75;
}
inline char mode(){
    char buf[8]{};
    GetEnvironmentVariableA("DOC2FRAME_DIAGNOSTIC",buf,sizeof(buf));
    return buf[0];
}
}
