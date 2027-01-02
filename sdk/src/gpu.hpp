#pragma once
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <array>
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}
#pragma comment(lib,"d3d11.lib")
#pragma comment(lib,"dxgi.lib")
#pragma comment(lib,"d3dcompiler.lib")

namespace gpu {
using Microsoft::WRL::ComPtr;
inline void check(HRESULT hr){if(FAILED(hr))throw std::runtime_error("D3D11");}
inline constexpr char shader[]=R"(
Texture2D<float> maskTex : register(t0);
Texture2D<float4> source : register(t1);
Texture2D<float2> chroma : register(t2);
SamplerState linearClamp : register(s0);
cbuffer C : register(b0) { float4 uv; float2 extent; uint mode; uint full; };
float4 vs(uint id:SV_VertexID):SV_POSITION {
    return float4(id==2?3:-1,id==1?3:-1,0,1);
}
float4 ps(float4 p:SV_POSITION):SV_Target {
    float mask=maskTex.Load(int3(int2(p.xy),0));
    if(mask==0)discard;
    float2 t=saturate(p.xy*uv.xy+uv.zw)*extent;
    float3 rgb=source.SampleLevel(linearClamp,t,0).rgb;
    if(mode!=0){
        float y=rgb.r;
        float2 c=chroma.SampleLevel(linearClamp,t,0)-128.0/255.0;
        if(!full){ y=(y-16.0/255.0)*255.0/219.0; c*=255.0/224.0; }
        rgb=mode==2 ? y+float3(1.5748*c.y,-.187324*c.x-.468124*c.y,1.8556*c.x)
                    : y+float3(1.402*c.y,-.344136*c.x-.714136*c.y,1.772*c.x);
    }
    return float4(saturate(rgb)*mask,0);
})";

struct Device {
    AVBufferRef* av=nullptr;
    AVD3D11VADeviceContext* hw=nullptr;
    ID3D11Device* d=nullptr;
    ID3D11DeviceContext* ctx=nullptr;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11Buffer> constants;
    char name[160]{};
    LUID luid{};
    // Texture-only slides can use a native multithread-protected device.
    ComPtr<ID3D11Device> native;
    ComPtr<ID3D11DeviceContext> immediate;
    void flushIdle() noexcept {
        if(!ctx)return;
        // Only after the last worker has stopped. Drop deferred references
        // before asking the driver to discard its unused allocations.
        ctx->ClearState();
        ctx->Flush();
        ComPtr<IDXGIDevice3> dxgi;
        if(SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&dxgi))))dxgi->Trim();
    }
    ~Device(){
        if(ctx){
            vs.Reset();ps.Reset();sampler.Reset();blend.Reset();constants.Reset();
            flushIdle();
        }
        if(av)av_buffer_unref(&av);
    }
    struct Lock {
        AVD3D11VADeviceContext* hw;
        explicit Lock(Device& device):hw(device.hw){if(hw)hw->lock(hw->lock_ctx);}
        ~Lock(){if(hw)hw->unlock(hw->lock_ctx);}
    };
    void open(bool withMedia){
        ComPtr<IDXGIFactory1> factory;
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        ComPtr<ID3D11Device> chosen;
        SIZE_T memory=0;
        for(UINT i=0;;i++){
            ComPtr<IDXGIAdapter1> adapter;
            if(FAILED(factory->EnumAdapters1(i,&adapter)))break;
            DXGI_ADAPTER_DESC1 desc{};
            if(FAILED(adapter->GetDesc1(&desc))||(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)||
                (chosen&&desc.DedicatedVideoMemory<=memory))continue;
            ComPtr<ID3D11Device> candidate;
            D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
            if(FAILED(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,
                D3D11_CREATE_DEVICE_VIDEO_SUPPORT,&level,1,D3D11_SDK_VERSION,&candidate,nullptr,nullptr)))continue;
            ComPtr<ID3D11VideoDevice> video;
            if(FAILED(candidate.As(&video))||!video->GetVideoDecoderProfileCount())continue;
            // Keyed mutex transitions may submit work on the immediate context
            // even on a different thread from the decoder.
            ComPtr<ID3D11Multithread> mt;
            if(FAILED(candidate.As(&mt)))continue;
            mt->SetMultithreadProtected(TRUE);
            luid=desc.AdapterLuid;chosen=candidate;memory=desc.DedicatedVideoMemory;
            WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,name,sizeof(name),nullptr,nullptr);
        }
        if(!chosen)throw std::runtime_error("no D3D11 video adapter");
        if(!withMedia){
            native=chosen;
            native->GetImmediateContext(&immediate);
            d=native.Get();ctx=immediate.Get();
        }else{
            av=av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
            if(!av)throw std::bad_alloc();
            hw=static_cast<AVD3D11VADeviceContext*>(reinterpret_cast<AVHWDeviceContext*>(av->data)->hwctx);
            hw->device=chosen.Detach();
            if(av_hwdevice_ctx_init(av)<0)throw std::runtime_error("FFmpeg D3D11VA");
            d=hw->device;ctx=hw->device_context;
        }
        auto compile=[](const char* entry,const char* profile){
            ComPtr<ID3DBlob> code,err;
            HRESULT hr=D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,entry,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&err);
            if(FAILED(hr)&&err)OutputDebugStringA((char*)err->GetBufferPointer());
            check(hr);return code;
        };
        auto v=compile("vs","vs_5_0"),p=compile("ps","ps_5_0");
        check(d->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs));
        check(d->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps));
        D3D11_SAMPLER_DESC s{};
        s.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        s.ComparisonFunc=D3D11_COMPARISON_NEVER;s.MaxLOD=D3D11_FLOAT32_MAX;
        check(d->CreateSamplerState(&s,&sampler));
        D3D11_BLEND_DESC b{};
        auto& r=b.RenderTarget[0];r.BlendEnable=TRUE;
        r.SrcBlend=r.DestBlend=r.SrcBlendAlpha=r.DestBlendAlpha=D3D11_BLEND_ONE;
        r.BlendOp=r.BlendOpAlpha=D3D11_BLEND_OP_ADD;r.RenderTargetWriteMask=15;
        check(d->CreateBlendState(&b,&blend));
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=32;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        check(d->CreateBuffer(&bd,nullptr,&constants));
    }
    ComPtr<ID3D11Texture2D> tex(UINT w,UINT h,DXGI_FORMAT fmt,UINT bind,const void* data=nullptr,UINT pitch=0,bool read=false){
        D3D11_TEXTURE2D_DESC t{};
        t.Width=w;t.Height=h;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;t.Format=fmt;t.BindFlags=bind;
        if(read){t.Usage=D3D11_USAGE_STAGING;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;}
        D3D11_SUBRESOURCE_DATA init{data,pitch,0};
        ComPtr<ID3D11Texture2D> tmp;check(d->CreateTexture2D(&t,data?&init:nullptr,&tmp));return tmp;
    }
    ComPtr<ID3D11ShaderResourceView> view(ID3D11Texture2D* tex,DXGI_FORMAT fmt){
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format=fmt;sd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sd.Texture2D.MipLevels=1;
        ComPtr<ID3D11ShaderResourceView> v;check(d->CreateShaderResourceView(tex,&sd,&v));return v;
    }
};
#include "shared.inl"
struct Input {uint32_t id;int w,h;const uint8_t* pixels;AVFrame* surface;};
struct Layer {
    UINT id=0,w=0,h=0;
    bool hw=false;
    struct Params {float uv[4];float extent[2];UINT mode,full;} params{};
    ComPtr<ID3D11ShaderResourceView> mask,y,uv;
    ComPtr<ID3D11Texture2D> src,coverageTex;
    void bind(Device& g,const Input& input){
        auto f=input.surface;
        UINT width=input.w,height=input.h;
        ID3D11Texture2D* decoded=nullptr;
        if(f){
            decoded=reinterpret_cast<ID3D11Texture2D*>(f->data[0]);
            D3D11_TEXTURE2D_DESC desc{};decoded->GetDesc(&desc);
            if(desc.Format!=DXGI_FORMAT_NV12)throw std::runtime_error("non-NV12");
            width=desc.Width;height=desc.Height;
        }
        if(!src||w!=width||h!=height||hw!=bool(f)){
            hw=bool(f);w=width;h=height;
            src=g.tex(w,h,hw?DXGI_FORMAT_NV12:DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE);
            y=g.view(src.Get(),hw?DXGI_FORMAT_R8_UNORM:DXGI_FORMAT_R8G8B8A8_UNORM);
            uv.Reset();if(hw)uv=g.view(src.Get(),DXGI_FORMAT_R8G8_UNORM);
        }
        if(f)g.ctx->CopySubresourceRegion(src.Get(),0,0,0,0,decoded,UINT(uintptr_t(f->data[1])),nullptr);
        else g.ctx->UpdateSubresource(src.Get(),0,nullptr,input.pixels,4*w,0);
        params.extent[0]=float(input.w)/w;params.extent[1]=float(input.h)/h;
        params.mode=f?(f->colorspace==AVCOL_SPC_BT709?2:1):0;
        params.full=f&&f->color_range==AVCOL_RANGE_JPEG;
        g.ctx->UpdateSubresource(g.constants.Get(),0,nullptr,&params,0,0);
        ID3D11ShaderResourceView* views[]={mask.Get(),y.Get(),uv.Get()};
        g.ctx->PSSetShaderResources(0,3,views);
        g.ctx->Draw(3,0);
        ID3D11ShaderResourceView* none[3]{};g.ctx->PSSetShaderResources(0,3,none);
    }
};
struct Scene {
    UINT w=0,h=0;
    std::vector<Layer> layers;
    ComPtr<ID3D11Texture2D> background,target,staging;
    ComPtr<ID3D11RenderTargetView> rtv;
    bool matches(const Input* in,size_t n)const{
        if(layers.size()!=n)return false;
        for(size_t i=0;i<n;i++)if(layers[i].id!=in[i].id)return false;
        return true;
    }
    // A black substitution captures the non-video contribution. Each white
    // substitution measures one plane's visibility through higher layers.
    template<class Paint,class Geometry>
    void prepare(Device& g,UINT width,UINT height,const Input* in,size_t count,Paint paint,Geometry geometry,bool sharedOnly){
        w=width;h=height;
        const auto rgba=DXGI_FORMAT_R8G8B8A8_UNORM;
        auto base=paint(-1);
        background=g.tex(w,h,rgba,0,base.data(),4*w);
        if(!sharedOnly){
            target=g.tex(w,h,rgba,D3D11_BIND_RENDER_TARGET);
            check(g.d->CreateRenderTargetView(target.Get(),nullptr,&rtv));
        }
        for(size_t i=0;i<count;i++){
            Layer l;l.id=in[i].id;
            geometry(l.id,l.params.uv);
            auto white=paint(int(i));
            std::vector<uint8_t> coverage(size_t(w)*h);
            for(size_t j=0;j<coverage.size();j++)coverage[j]=uint8_t(std::max(0,int(white[j*4])-int(base[j*4])));
            l.coverageTex=g.tex(w,h,DXGI_FORMAT_R8_UNORM,D3D11_BIND_SHADER_RESOURCE,coverage.data(),w);
            l.mask=g.view(l.coverageTex.Get(),DXGI_FORMAT_R8_UNORM);
            layers.push_back(std::move(l));
        }
    }
    // Rasterize animated slide contributions at this PTS, keeping the
    // decoder textures and all D3D resources resident across animation ticks.
    template<class Paint>
    void refresh(Device& g,Paint paint,const D3D11_BOX& box){
        auto pitch=box.right-box.left;
        auto base=paint(-1);
        {
            Device::Lock lock(g);
            g.ctx->UpdateSubresource(background.Get(),0,&box,base.data(),pitch*4,0);
        }
        std::vector<uint8_t> mask(base.size()/4);
        for(size_t i=0;i<layers.size();i++){
            auto white=paint(int(i));
            for(size_t j=0;j<mask.size();j++)
                mask[j]=uint8_t(std::max(0,int(white[j*4])-int(base[j*4])));
            Device::Lock lock(g);
            g.ctx->UpdateSubresource(layers[i].coverageTex.Get(),0,&box,mask.data(),pitch,0);
        }
    }
    void render(Device& g,const Input* in,uint8_t* out,Slot* shared){
        auto c=g.ctx;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        {
            Device::Lock lock(g);
            auto dest=shared?shared->texture.Get():target.Get();
            auto view=shared?shared->view.Get():rtv.Get();
            c->CopyResource(dest,background.Get());
            c->OMSetRenderTargets(1,&view,nullptr);
            c->OMSetBlendState(g.blend.Get(),nullptr,~0u);
            D3D11_VIEWPORT viewport{0,0,float(w),float(h),0,1};
            c->RSSetViewports(1,&viewport);
            c->IASetInputLayout(nullptr);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->VSSetShader(g.vs.Get(),nullptr,0);c->PSSetShader(g.ps.Get(),nullptr,0);
            c->PSSetSamplers(0,1,g.sampler.GetAddressOf());
            c->PSSetConstantBuffers(0,1,g.constants.GetAddressOf());
            for(size_t i=0;i<layers.size();i++)layers[i].bind(g,in[i]);
            c->OMSetRenderTargets(0,nullptr,nullptr);
            if(!out)return;
            if(!staging)staging=g.tex(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,0,nullptr,0,true);
            c->CopyResource(staging.Get(),dest);
            check(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));
        }
        // Only this compositor owns staging. Do not stall FFmpeg's immediate
        // context while copying a mapped 8 MiB frame into the host buffer.
        if(mapped.RowPitch==4*w)memcpy(out,mapped.pData,size_t(w)*h*4);
        else for(UINT row=0;row<h;row++)memcpy(out+size_t(row)*w*4,(const uint8_t*)mapped.pData+size_t(row)*mapped.RowPitch,4*w);
        Device::Lock lock(g);
        c->Unmap(staging.Get(),0);
    }
};
}
