// Diagnostic process independent of the player and its FFmpeg/D3D locks.
// Use --etl to export only event IDs and timestamps for the two test PIDs.
#define NOMINMAX
#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using Microsoft::WRL::ComPtr;
#pragma comment(lib,"dxgi.lib")
#pragma comment(lib,"d3d11.lib")
#pragma comment(lib,"advapi32.lib")
static DWORD player,observer;
static const GUID dxg={0x802ec45a,0x1e99,0x4b83,{0x99,0x20,0x87,0xc9,0x82,0x77,0xba,0x9d}};
static void WINAPI record(PEVENT_RECORD r){
    const auto& h=r->EventHeader;
    if(h.ProviderId!=dxg||(h.ProcessId!=player&&h.ProcessId!=observer))return;
    printf("%lld,%lu,%lu,%u,%u\n",h.TimeStamp.QuadPart,h.ProcessId,h.ThreadId,
           h.EventDescriptor.Id,h.EventDescriptor.Opcode);
}
static int exportEvents(wchar_t** args){
    player=wcstoul(args[3],nullptr,10);observer=wcstoul(args[4],nullptr,10);
    EVENT_TRACE_LOGFILEW log{};
    log.LogFileName=args[2];log.EventRecordCallback=record;
    log.ProcessTraceMode=PROCESS_TRACE_MODE_EVENT_RECORD|PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    auto session=OpenTraceW(&log);
    if(session==INVALID_PROCESSTRACE_HANDLE)return 2;
    puts("qpc,pid,tid,event,opcode");
    auto rc=ProcessTrace(&session,1,nullptr,nullptr);
    CloseTrace(session);
    fprintf(stderr,"clock=%lu events_lost=%lu buffers_lost=%lu status=%lu\n",
        log.LogfileHeader.ReservedFlags,log.LogfileHeader.EventsLost,log.LogfileHeader.BuffersLost,rc);
    return (rc||log.LogfileHeader.EventsLost||log.LogfileHeader.BuffersLost)?3:0;
}
static long long tick(){
    LARGE_INTEGER v{};QueryPerformanceCounter(&v);return v.QuadPart;
}
static void check(HRESULT hr){if(FAILED(hr))throw hr;}
int wmain(int argc,wchar_t** args)try{
    if(argc==5&&!wcscmp(args[1],L"--etl"))return exportEvents(args);
    if(argc!=2)return 2;
    ComPtr<IDXGIFactory1> factory;
    check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    ComPtr<IDXGIAdapter1> chosen;
    DXGI_ADAPTER_DESC1 desc{};
    for(UINT i=0;;++i){
        ComPtr<IDXGIAdapter1> a;
        if(factory->EnumAdapters1(i,&a)==DXGI_ERROR_NOT_FOUND)break;
        DXGI_ADAPTER_DESC1 d{};check(a->GetDesc1(&d));
        if((d.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)|| (chosen&&d.DedicatedVideoMemory<=desc.DedicatedVideoMemory))continue;
        chosen=a;desc=d;
    }
    if(!chosen)return 3;
    ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(chosen.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,nullptr,0,
          D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    D3D11_TEXTURE2D_DESC t{256,256,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET};
    ComPtr<ID3D11Texture2D> tex;ComPtr<ID3D11RenderTargetView> view;
    check(dev->CreateTexture2D(&t,nullptr,&tex));
    check(dev->CreateRenderTargetView(tex.Get(),nullptr,&view));
    D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
    ComPtr<ID3D11Query> fence;check(dev->CreateQuery(&q,&fence));
    LARGE_INTEGER hz{};QueryPerformanceFrequency(&hz);
    fprintf(stderr,"adapter=%08lx%08lx hz=%lld\n",desc.AdapterLuid.HighPart,desc.AdapterLuid.LowPart,hz.QuadPart);
    puts("begin,submitted,done");fflush(stdout);
    const auto until=tick()+hz.QuadPart*wcstol(args[1],nullptr,10);
    for(unsigned i=0;tick()<until;++i){
        const float color[]={float(i%251)/251,0,0,1};
        auto start=tick();
        ctx->ClearRenderTargetView(view.Get(),color);
        ctx->End(fence.Get());ctx->Flush();
        auto sent=tick();
        BOOL done=FALSE;
        while(!done){
            check(ctx->GetData(fence.Get(),&done,sizeof(done),D3D11_ASYNC_GETDATA_DONOTFLUSH));
            if(tick()-start>5*hz.QuadPart)return 4;
            if(!done)Sleep(1);
        }
        printf("%lld,%lld,%lld\n",start,sent,tick());fflush(stdout);
        if(GetFileAttributesW(L"observer.stop")!=INVALID_FILE_ATTRIBUTES)break;
        Sleep(12);
    }
    return 0;
}catch(HRESULT hr){fprintf(stderr,"HRESULT=%08lx\n",hr);return 1;}
