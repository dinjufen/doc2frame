// One compositor per player. A queued frame owns key 0 until
// dispatch. Cancellation without dispatch releases the key on that slot.
struct Slot {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> view;
    ComPtr<IDXGIKeyedMutex> key;
    HANDLE handle=nullptr;
    uint64_t id=0;
    ~Slot(){if(handle)CloseHandle(handle);}
    void create(Device& g,UINT w,UINT h,uint64_t number){
        id=number;
        D3D11_TEXTURE2D_DESC t{};
        t.Width=w;t.Height=h;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
        t.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        t.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        t.MiscFlags=D3D11_RESOURCE_MISC_SHARED_NTHANDLE|D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        check(g.d->CreateTexture2D(&t,nullptr,&texture));
        check(g.d->CreateRenderTargetView(texture.Get(),nullptr,&view));
        check(texture.As(&key));
        ComPtr<IDXGIResource1> resource;
        check(texture.As(&resource));
        check(resource->CreateSharedHandle(nullptr,DXGI_SHARED_RESOURCE_READ|DXGI_SHARED_RESOURCE_WRITE,nullptr,&handle));
    }
};
struct Lease {
    std::shared_ptr<Slot> slot;
    Device* device=nullptr;
    bool owned=false;
    ~Lease(){if(owned){Device::Lock lock(*device);slot->key->ReleaseSync(0);}}
    // No consumer has seen the handle yet. Take back key 1 on an
    // obsolete publication. Let the pool retire a still-busy slot.
    void retract(){
        Device::Lock lock(*device);
        if(slot->key->AcquireSync(1,0)==S_OK)check(slot->key->ReleaseSync(0));
    }
    void publish(){
        // This call operates on the leased resource, not the immediate
        // context. A driver wait here must not take FFmpeg's decoder lock.
        check(slot->key->ReleaseSync(1));
        owned=false;
    }
};
struct Pool {
    std::array<std::shared_ptr<Slot>,3> slots;
    unsigned cursor=0;
    uint64_t serial=0;
    void clear(){slots={};cursor=0;}
    std::shared_ptr<Lease> acquire(Device& g,unsigned w,unsigned h,std::atomic<uint64_t>& retired){
        Device::Lock lock(g);
        auto lease=std::make_shared<Lease>();lease->device=&g;
        // Never retire a slot whose producer still owns a lease. An
        // isolated publisher may still be in ReleaseSync on another slot.
        unsigned index=cursor++%slots.size();
        for(size_t n=1;n<slots.size()&&slots[index].use_count()>1;++n)
            index=cursor++%slots.size();
        auto& slot=slots[index];
        if(slot.use_count()>1)throw std::runtime_error("shared pool exhausted");
        if(slot&&slot->key->AcquireSync(0,0)!=S_OK){
            // Busy, abandoned, or a consumer that never acknowledged a frame.
            ++retired;slot.reset();
        }
        if(!slot){
            auto fresh=std::make_shared<Slot>();
            fresh->create(g,w,h,++serial);
            if(fresh->key->AcquireSync(0,0)!=S_OK)throw std::runtime_error("shared key");
            slot=std::move(fresh);
        }
        lease->slot=slot;lease->owned=true;
        return lease;
    }
};
