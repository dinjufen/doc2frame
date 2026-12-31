#include <doc2frame.h>
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#define CHECK(x) do { if(!(x)){fprintf(stderr,"failed at line %d\n",__LINE__);return 1;} }while(0)

int main(int argc,char** argv){
    d2f_document* doc=NULL;
    uint32_t kind=0,pages=0,page=0;
    double ratio=0;
    unsigned char rgba[64*64*4],bgra[sizeof rgba];
    CHECK(argc==2 && d2f_version()==D2F_ABI_VERSION);
    CHECK(d2f_open("x.docx",&doc)==DS_UNSUPPORTED && !doc);
    CHECK(d2f_open(argv[1],&doc)==DS_OK);
    CHECK(d2f_info(doc,&kind,&pages,&page)==0 && page==1 && pages==2 && kind==D2F_PDF);
    CHECK(d2f_aspect(doc,0,&ratio)==0 && ratio==2.0);
    CHECK(d2f_prev(doc)==DS_STATE && d2f_goto(doc,3)==DS_INVALID);
    CHECK(d2f_render_page(doc,1,64,64,DS_RGBA8,rgba,sizeof rgba-1)==DS_INVALID);
    CHECK(d2f_render_page(doc,0,64,64,DS_RGBA8,rgba,sizeof rgba)==DS_OK);
    CHECK(d2f_render_page(doc,1,64,64,DS_BGRA8,bgra,sizeof bgra)==DS_OK);
    CHECK(rgba[0]==255 && rgba[1]==255 && rgba[2]==255 && rgba[3]==255);
    const int center=(32*64+32)*4;
    CHECK(rgba[center]==255 && rgba[center+2]==0 && bgra[center]==0 && bgra[center+2]==255);
    CHECK(d2f_next(doc)==0 && d2f_next(doc)==DS_STATE);
    CHECK(d2f_aspect(doc,0,&ratio)==0 && ratio==0.5);
    CHECK(d2f_render_page(doc,0,64,64,DS_RGBA8,rgba,sizeof rgba)==DS_OK);
    CHECK(rgba[center]==0 && rgba[center+2]==255);
    CHECK(d2f_prev(doc)==0 && d2f_goto(doc,2)==0);
    CHECK(d2f_set_pdf_sampling(doc,0)==DS_INVALID);
    CHECK(d2f_set_pdf_sampling(doc,4)==DS_INVALID);
    for (unsigned factor=1; factor<=3; ++factor) {
        CHECK(d2f_set_pdf_sampling(doc,factor)==DS_OK);
        CHECK(d2f_render_page(doc,0,64,64,DS_BGRA8,bgra,sizeof bgra)==DS_OK);
        CHECK(bgra[center]==255 && bgra[center+2]==0 && bgra[center+3]==255);
    }
    CHECK(d2f_release_pdfium()==DS_STATE);
    d2f_close(doc);
    CHECK(GetModuleHandleW(L"doc2frame-pdfium.dll"));
    CHECK(d2f_release_pdfium()==DS_OK && d2f_release_pdfium()==DS_OK);
    CHECK(!GetModuleHandleW(L"doc2frame-pdfium.dll"));
    CHECK(d2f_open(argv[1],&doc)==DS_OK);
    d2f_close(doc);
    CHECK(d2f_release_pdfium()==DS_OK);
    d2f_close(NULL);
    CHECK(!GetModuleHandleW(L"avutil-60.dll"));
    puts("Unified static PDF contract PASS");
    return 0;
}
