// Private PDFium module: no shared initialization state with a host's PDFium.
// All PDFium operations, including document destruction, hold pdfMutex.
#include <filesystem>
#include <fstream>
#include <cmath>
#include "doc2frame.h"
namespace {
namespace fs = std::filesystem;
using Handle = void*;
std::mutex pdfMutex;
struct PdfRuntime {
    HMODULE dll{};
    unsigned users{};
    bool initialized{};
    // Each load can add to PDFium's internal caches. Recycle the engine
    // between small batches, but only when the last document has closed.
    static constexpr unsigned batchLimit = 16;
    unsigned loads{};
    void (*init)(){};
    void (*destroy)(){};
    Handle (*load)(const void*, size_t, const char*){};
    void (*close)(Handle){};
    int (*count)(Handle){};
    Handle (*page)(Handle,int){};
    void (*dropPage)(Handle){};
    float (*width)(Handle){};
    float (*height)(Handle){};
    Handle (*bitmap)(int,int,int,void*,int){};
    void (*dropBitmap)(Handle){};
    struct Matrix {float a,b,c,d,e,f;};
    struct Rect {float left,top,right,bottom;};
    void (*paint)(Handle,Handle,const Matrix*,const Rect*,int){};

    bool acquire(){
        // Loading/unloading this Windows runtime on every document leaves
        // loader allocations behind. Keep the module mapped until shutdown.
        // Never keep a document or its input buffer alive after close.
        if(!dll){
            auto path = sdkDirectory() / L"doc2frame-pdfium.dll";
            dll = LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(!dll)return false;
#define BIND(field,symbol) field=reinterpret_cast<decltype(field)>(GetProcAddress(dll,#symbol)); \
    if(!field){ FreeLibrary(dll); dll=nullptr; return false; }
            BIND(init,FPDF_InitLibrary)
            BIND(destroy,FPDF_DestroyLibrary)
            BIND(load,FPDF_LoadMemDocument64)
            BIND(close,FPDF_CloseDocument)
            BIND(count,FPDF_GetPageCount)
            BIND(page,FPDF_LoadPage)
            BIND(dropPage,FPDF_ClosePage)
            BIND(width,FPDF_GetPageWidthF)
            BIND(height,FPDF_GetPageHeightF)
            BIND(bitmap,FPDFBitmap_CreateEx)
            BIND(dropBitmap,FPDFBitmap_Destroy)
            BIND(paint,FPDF_RenderPageBitmapWithMatrix)
#undef BIND
        }
        if(!initialized){
            init();
            initialized=true;
        }
        ++users;
        if(loads<batchLimit)++loads;
        return true;
    }
    void resetEngine(){
        if(initialized)destroy();
        initialized=false;
        loads=0;
    }
    void release(){
        if(!--users && loads==batchLimit)resetEngine();
    }
} pdf;
extern "C" int core_metadata(const void*,uint32_t*,double*);
}

struct d2f_document {
    std::mutex mutex;
    uint32_t kind{},pages{},current{1},sampling{1};
    double aspect{};
    void* deck{};
    // Keep the PDF snapshot off the host heap. Releasing it returns the
    // complete allocation even after many differently sized documents.
    struct ReleaseBytes {
        void operator()(uint8_t* p) const noexcept {VirtualFree(p,0,MEM_RELEASE);}
    };
    std::unique_ptr<uint8_t,ReleaseBytes> bytes;
    Handle file{};
    ~d2f_document(){
        if(deck)core_free(deck);
        if(file){
            std::lock_guard lock(pdfMutex);
            pdf.close(file);
            pdf.release();
        }
    }
    int openPdf(const fs::path& path){
        std::ifstream input(path,std::ios::binary|std::ios::ate);
        auto length=input.tellg();
        if(length<=0)return DS_OPEN_ERROR;
        bytes.reset(static_cast<uint8_t*>(VirtualAlloc(nullptr,size_t(length),MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE)));
        if(!bytes)return DS_INTERNAL;
        if(!input.seekg(0).read(reinterpret_cast<char*>(bytes.get()),length))return DS_OPEN_ERROR;
        std::lock_guard lock(pdfMutex);
        if(!pdf.acquire())return DS_UNSUPPORTED;
        file=pdf.load(bytes.get(),size_t(length),nullptr);
        if(!file){pdf.release();return DS_OPEN_ERROR;}
        int n=pdf.count(file);
        if(n<=0)return DS_OPEN_ERROR;
        pages=uint32_t(n);
        return DS_OK;
    }
    int pdfPage(uint32_t n,double& ratio,uint32_t w=0,uint32_t h=0,uint8_t* dst=nullptr){
        std::unique_lock lock(pdfMutex);
        std::unique_ptr<void,decltype(pdf.dropPage)> page(pdf.page(file,int(n-1)),pdf.dropPage);
        if(!page)return DS_DECODE_ERROR;
        double x=pdf.width(page.get()),y=pdf.height(page.get());
        if(!(x>0 && y>0 && std::isfinite(x) && std::isfinite(y)))return DS_DECODE_ERROR;
        ratio=x/y;
        if(!dst)return DS_OK;
        // The extra surface belongs only to this render. Never retain a
        // full-size scratch allocation between documents or callbacks.
        const uint32_t outW=w,outH=h;
        auto out=dst;
        std::unique_ptr<uint8_t[]> scratch;
        if(sampling!=1){
            w*=sampling;h*=sampling;
            if(w>6144 || h>6144 || uint64_t(w)*h>20000000)return DS_INVALID;
            scratch.reset(new uint8_t[size_t(w)*h*4]);
            dst=scratch.get();
        }
        std::unique_ptr<void,decltype(pdf.dropBitmap)> bitmap(pdf.bitmap(w,h,4,dst,w*4),pdf.dropBitmap);
        if(!bitmap)return DS_DECODE_ERROR;
        memset(dst,255,size_t(w)*h*4);
        double scale=std::min(w/x,h/y);
        // Preserve the same fractional scale on both axes. Rounding the page
        // width to whole pixels before rendering moves glyphs and thin rules.
        // Snap the horizontal origin to the pixel grid for glyph hinting,
        // but retain vertical subpixel placement for baselines and rules.
        float left=std::floor(std::max(0.,w-scale*x)*.5);
        float top=float(std::max(0.,h-scale*y)*.5);
        PdfRuntime::Matrix matrix{float(scale),0,0,float(scale),left,top};
        PdfRuntime::Rect clip{left,std::floor(top),float(std::min<double>(w,std::ceil(left+scale*x))),
            float(std::min<double>(h,std::ceil(top+scale*y)))};
        pdf.paint(bitmap.get(),page.get(),&matrix,&clip,1); // FPDF_ANNOT
        if(sampling>1){
            bitmap.reset();
            page.reset();
            lock.unlock();
            if(sampling==2)resolve<2>(dst,out,outW,outH);
            else resolve<3>(dst,out,outW,outH);
        }
        return DS_OK;
    }
    template<unsigned N>
    static void resolve(const uint8_t* src,uint8_t* dst,uint32_t w,uint32_t h){
        const size_t stride=size_t(w)*N*4;
        for(uint32_t y=0;y<h;y++){
            for(uint32_t x=0;x<w;x++){
                const auto p=src+y*N*stride+x*N*4;
                unsigned sums[4]{};
                for(unsigned j=0;j<N;j++)
                    for(unsigned i=0;i<N;i++)
                        for(unsigned ch=0;ch<4;ch++)sums[ch]+=p[j*stride+i*4+ch];
                for(unsigned ch=0;ch<4;ch++)*dst++=uint8_t((sums[ch]+N*N/2)/(N*N));
            }
        }
    }
};
namespace {
template<class F> int accessDocument(d2f_document* d,F fn) noexcept {
    if(!d)return DS_INVALID;
    try{std::lock_guard lock(d->mutex);return fn();}
    catch(...){return DS_INTERNAL;}
}
}
extern "C" {
uint32_t d2f_version(){return D2F_ABI_VERSION;}
int d2f_open(const char* path,d2f_document** out){
    if(!out)return DS_INVALID;
    *out=nullptr;
    if(!path||!*path)return DS_INVALID;
    try{
        auto name=fs::u8path(path);
        auto ext=name.extension().wstring();
        auto d=std::make_unique<d2f_document>();
        if(!_wcsicmp(ext.c_str(),L".pdf")){
            d->kind=D2F_PDF;
            int rc=d->openPdf(name);
            if(rc)return rc;
        }else{
            if(!_wcsicmp(ext.c_str(),L".pptx"))d->kind=D2F_PPTX;
            else if(!_wcsicmp(ext.c_str(),L".ppt"))d->kind=D2F_PPT;
            else return DS_UNSUPPORTED;
            dw::core_raster(dw::mask);
            d->deck=core_open(path,DS_FONT_OFFICE);
            if(!d->deck)return DS_OPEN_ERROR;
            if(core_metadata(d->deck,&d->pages,&d->aspect)||!d->pages||
               !(d->aspect>0 && std::isfinite(d->aspect)))return DS_OPEN_ERROR;
        }
        *out=d.release();
        return DS_OK;
    }catch(...){return DS_INTERNAL;}
}
int d2f_info(d2f_document* d,uint32_t* kind,uint32_t* pages,uint32_t* current){
    if(!kind||!pages||!current)return DS_INVALID;
    return accessDocument(d,[&]{*kind=d->kind;*pages=d->pages;*current=d->current;return DS_OK;});
}
int d2f_goto(d2f_document* d,uint32_t n){
    return accessDocument(d,[&]{if(!n||n>d->pages)return DS_INVALID;d->current=n;return DS_OK;});
}
int d2f_next(d2f_document* d){
    return accessDocument(d,[&]{if(d->current==d->pages)return DS_STATE;++d->current;return DS_OK;});
}
int d2f_prev(d2f_document* d){
    return accessDocument(d,[&]{if(d->current==1)return DS_STATE;--d->current;return DS_OK;});
}
int d2f_aspect(d2f_document* d,uint32_t n,double* ratio){
    if(!ratio)return DS_INVALID;
    return accessDocument(d,[&]()->int{
        if(n>d->pages)return DS_INVALID;
        if(d->file)return d->pdfPage(n?n:d->current,*ratio);
        *ratio=d->aspect;
        return DS_OK;
    });
}
int d2f_render_page(d2f_document* d,uint32_t n,uint32_t w,uint32_t h,uint32_t fmt,uint8_t* dst,size_t cap){
    if(!dimensions(w,h)||fmt>DS_BGRA8||!dst||cap<size_t(w)*h*4)return DS_INVALID;
    return accessDocument(d,[&]()->int{
        if(n>d->pages)return DS_INVALID;
        if(!n)n=d->current;
        double ratio;
        int rc=d->file?d->pdfPage(n,ratio,w,h,dst):core_draw(d->deck,n,w,h,0,nullptr,0,dst);
        if(!rc && fmt!=(d->file?DS_BGRA8:DS_RGBA8))swap_rb(dst,size_t(w)*h*4);
        return rc;
    });
}
int d2f_set_pdf_sampling(d2f_document* d,uint32_t factor){
    return accessDocument(d,[&]{
        if(!d->file)return DS_UNSUPPORTED;
        if(!factor||factor>3)return DS_INVALID;
        d->sampling=factor;
        return DS_OK;
    });
}
void d2f_close(d2f_document* d){delete d;}
int d2f_release_pdfium(){
    try{
        std::lock_guard lock(pdfMutex);
        if(pdf.users)return DS_STATE;
        pdf.resetEngine();
        if(pdf.dll&&!FreeLibrary(pdf.dll))return DS_INTERNAL;
        pdf={};
        return DS_OK;
    }catch(...){return DS_INTERNAL;}
}
}
