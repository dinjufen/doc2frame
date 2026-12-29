#define NOMINMAX
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <deck.hpp>
#include <deck_realtime.h>
#include <filesystem>
#include <atomic>
#include <cstdio>
using Microsoft::WRL::ComPtr;
static void check(HRESULT hr){if(hr!=S_OK)throw hr;}
struct consumer {
    ComPtr<ID3D11Device1> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> input,copy;
    uint64_t id=0;
    std::atomic<unsigned> frames{},errors{};
    void init(const ds_shared_texture& f){
        ComPtr<IDXGIFactory1> factory;
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        for(UINT i=0;;++i){
            ComPtr<IDXGIAdapter1> adapter;
            check(factory->EnumAdapters1(i,&adapter));
            DXGI_ADAPTER_DESC1 desc{};
            check(adapter->GetDesc1(&desc));
            if(desc.AdapterLuid.LowPart!=f.adapter_low||desc.AdapterLuid.HighPart!=f.adapter_high)continue;
            ComPtr<ID3D11Device> base;
            check(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,nullptr,0,
                                   D3D11_SDK_VERSION,&base,nullptr,&context));
            check(base.As(&device));return;
        }
    }
    void receive(const ds_shared_texture& f){
        if(!device)init(f);
        if(!input||id!=f.resource_id){
            ComPtr<ID3D11Texture2D> next;
            check(device->OpenSharedResource1(f.nt_handle,IID_PPV_ARGS(&next)));
            D3D11_TEXTURE2D_DESC desc{};
            next->GetDesc(&desc);
            desc.MiscFlags=0;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            ComPtr<ID3D11Texture2D> target;
            check(device->CreateTexture2D(&desc,nullptr,&target));
            copy=target;input=next;id=f.resource_id;
        }
        ComPtr<IDXGIKeyedMutex> lock;
        check(input.As(&lock));
        check(lock->AcquireSync(1,250));
        context->CopyResource(copy.Get(),input.Get());
        check(lock->ReleaseSync(0));
        ++frames;
    }
};
int wmain(int argc,wchar_t**argv) try {
    if(argc!=2)return 2;
    consumer target;
    auto c=deck::config(1280,720);
    c.user=&target;
    deck::player p(c);
    p.realtime(true);
    p.continuity(true);
    deck::require(ds_set_isolated_texture_callback(p.native_handle(),[](void* u,const ds_shared_texture* f) noexcept {
        auto& dst=*static_cast<consumer*>(u);
        try{dst.receive(*f);}catch(...){++dst.errors;}
    }));
    p.open(std::filesystem::path(argv[1]).u8string().c_str());
    if(p.state().pages>=5){p.go(5);p.next();Sleep(1200);}
    p.close();
    auto stats=p.texture_stats();
    std::printf("D3D11 frames=%u readbacks=%llu errors=%u\n",target.frames.load(),stats.readbacks,target.errors.load());
    return target.errors||!target.frames||stats.readbacks||stats.errors?1:0;
} catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
