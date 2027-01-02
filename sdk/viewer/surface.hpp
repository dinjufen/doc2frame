#pragma once
#include <d3d11_4.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <map>
using Microsoft::WRL::ComPtr;

// Serialized with paint through Engine::frameLock. Never keep the SDK key
// while waiting on Present, the UI message loop or a control operation.
struct Surface {
    ComPtr<IDXGIAdapter3> adapter;
    ComPtr<ID3D11Device1> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> image;
    struct Input { ComPtr<ID3D11Texture2D> t; ComPtr<IDXGIKeyedMutex> key; };
    map<uint64_t,Input> cache;
    LUID luid{};
    atomic_uint errors{},gpuFrames{};
    static void check(HRESULT hr){if(hr!=S_OK)throw hr;}
    void init(const ds_shared_texture& f){
        ComPtr<IDXGIFactory1> factory;
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        for(UINT i=0;;i++){
            ComPtr<IDXGIAdapter1> a;
            check(factory->EnumAdapters1(i,&a));
            DXGI_ADAPTER_DESC1 desc{};
            check(a->GetDesc1(&desc));
            auto id=desc.AdapterLuid;
            if(id.LowPart!=f.adapter_low||id.HighPart!=f.adapter_high)continue;
            ComPtr<ID3D11Device> d;
            check(D3D11CreateDevice(a.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&context));
            ComPtr<ID3D11Multithread> mt;
            check(d.As(&mt));mt->SetMultithreadProtected(TRUE);
            D3D11_TEXTURE2D_DESC t{W,H,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE};
            check(d->CreateTexture2D(&t,nullptr,&image));
            check(a.As(&adapter));check(d.As(&device));luid=id;
            return;
        }
    }
    void clear(){
        cache.clear();image.Reset();
        if(context){context->ClearState();context->Flush();}
        context.Reset();device.Reset();adapter.Reset();
    }
    void consume(const ds_shared_texture& f){
        if(f.width!=W||f.height!=H||f.dxgi_format!=DXGI_FORMAT_R8G8B8A8_UNORM)throw E_INVALIDARG;
        if(!device||luid.LowPart!=f.adapter_low||luid.HighPart!=f.adapter_high||FAILED(device->GetDeviceRemovedReason())){
            clear();init(f);
        }
        if(cache.size()>=6&&!cache.contains(f.resource_id))cache.clear();
        auto& src=cache[f.resource_id];
        if(!src.key){
            check(device->OpenSharedResource1(f.nt_handle,IID_PPV_ARGS(&src.t)));
            check(src.t.As(&src.key));
        }
        check(src.key->AcquireSync(1,50));
        context->CopyResource(image.Get(),src.t.Get());
        check(src.key->ReleaseSync(0));
        gpuFrames+=f.gpu_composed;
    }
};
