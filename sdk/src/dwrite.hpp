#pragma once
#include <dwrite_3.h>
#include <wrl/client.h>
#include <array>
#pragma comment(lib,"dwrite.lib")
namespace dw {
using Microsoft::WRL::ComPtr;
struct Raster {
    ComPtr<IDWriteFactory5> factory;
    ComPtr<IDWriteInMemoryFontFileLoader> loader;
    struct Entry { unsigned id=0; ComPtr<IDWriteFontFace> face; unsigned size=0; };
    std::array<Entry,6> entries{};
    unsigned next=0,total=0;
    Raster(){
        if(FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED,__uuidof(IDWriteFactory5),
            reinterpret_cast<IUnknown**>(factory.GetAddressOf()))))return;
        if(FAILED(factory->CreateInMemoryFontFileLoader(&loader)) ||
            FAILED(factory->RegisterFontFileLoader(loader.Get())))loader.Reset();
    }
    ~Raster(){
        for(auto& e:entries)e.face.Reset();
        if(loader)factory->UnregisterFontFileLoader(loader.Get());
    }
    IDWriteFontFace* find(unsigned id,const unsigned char* bytes,unsigned len,unsigned index,bool bold){
        if(!loader||!len||len>32u<<20)return nullptr;
        for(auto& e:entries)if(e.id==id&&e.face&&bool(e.face->GetSimulations()&DWRITE_FONT_SIMULATIONS_BOLD)==bold)return e.face.Get();
        ComPtr<IDWriteFontFile> f;
        if(FAILED(loader->CreateInMemoryFontFileReference(factory.Get(),bytes,len,nullptr,&f)))return nullptr;
        BOOL ok=FALSE; DWRITE_FONT_FILE_TYPE fileType{};DWRITE_FONT_FACE_TYPE type{};UINT32 count=0;
        if(FAILED(f->Analyze(&ok,&fileType,&type,&count))||!ok||index>=count)return nullptr;
        auto raw=f.Get();
        ComPtr<IDWriteFontFace> face;
        if(FAILED(factory->CreateFontFace(type,1,&raw,index,bold?DWRITE_FONT_SIMULATIONS_BOLD:DWRITE_FONT_SIMULATIONS_NONE,&face)))return nullptr;
        while(total+len>64u<<20){auto& e=entries[next++%entries.size()];total-=e.size;e={};}
        auto& e=entries[next++%entries.size()];total=total-e.size+len;e={id,face,len};return e.face.Get();
    }
};
using Fn=int(*)(void**,unsigned,const unsigned char*,unsigned,unsigned,unsigned,float,float,float,unsigned,int*,unsigned char*);
extern "C" void core_raster(Fn);
inline int mask(void** state,unsigned id,const unsigned char* bytes,unsigned len,unsigned index,unsigned glyph,
                float size,float x,float y,unsigned flags,int* box,unsigned char* dst) noexcept {
    try{
        if(!bytes){delete static_cast<Raster*>(*state);*state=nullptr;return 0;}
        if(!*state)*state=new Raster;
        auto& r=*static_cast<Raster*>(*state);
        auto face=r.find(id,bytes,len,index,flags&1);
        if(!face||glyph>=face->GetGlyphCount())return 0;
        UINT16 g=static_cast<UINT16>(glyph);
        FLOAT advance=0;DWRITE_GLYPH_OFFSET off{};
        DWRITE_GLYPH_RUN run{face,size,1,&g,&advance,&off,FALSE,0};
        ComPtr<IDWriteGlyphRunAnalysis> a;
        auto mode=flags&2?DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC:DWRITE_RENDERING_MODE_NATURAL;
        if(FAILED(static_cast<IDWriteFactory2*>(r.factory.Get())->CreateGlyphRunAnalysis(&run,nullptr,mode,
            DWRITE_MEASURING_MODE_NATURAL,DWRITE_GRID_FIT_MODE_ENABLED,DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,x,y,&a)))return 0;
        RECT rect{};
        auto tex=DWRITE_TEXTURE_ALIASED_1x1;
        if(FAILED(a->GetAlphaTextureBounds(tex,&rect)))return 0;
        int w=rect.right-rect.left,h=rect.bottom-rect.top;
        if(w<=0||h<=0||w>128||h>128)return 0;
        if(FAILED(a->CreateAlphaTexture(tex,&rect,dst,w*h)))return 0;

        box[0]=rect.left;box[1]=rect.top;box[2]=w;box[3]=h;return 1;
    }catch(...){return 0;}
}
}
