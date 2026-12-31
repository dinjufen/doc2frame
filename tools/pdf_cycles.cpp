// Usage: pdf_cycles.exe path.pdf [cycles] [--heap]. CSV samples after closing each document.
#include "doc2frame.h"
#include <windows.h>
#include <psapi.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#pragma comment(lib,"psapi.lib")

int main(int argc,char** argv){
    if(argc<2)return 2;
    const int iterations=argc>2?atoi(argv[2]):500;
    if(iterations<=0)return 2;
    std::vector<uint8_t> pixels(1080*1080*4);
    const bool heaps=argc==4&&!std::strcmp(argv[3],"--heap");
    if(argc>3&&!heaps)return 2;
    puts(heaps?"iteration,pages,private_bytes,handles,heap_live,heap_blocks":
               "iteration,pages,private_bytes,handles");
    for(int i=1;i<=iterations;i++){
        d2f_document* d=nullptr;
        if(d2f_open(argv[1],&d))return 3;
        uint32_t type,count,current;
        if(d2f_info(d,&type,&count,&current)||type!=D2F_PDF)return 4;
        for(uint32_t n=1;n<=count;n++)
            if(d2f_render_page(d,n,764,1080,DS_BGRA8,pixels.data(),pixels.size()))return 5;
        d2f_close(d);
        if(!GetModuleHandleW(L"doc2frame-pdfium.dll")||GetModuleHandleW(L"avutil-60.dll"))return 6;
        PROCESS_MEMORY_COUNTERS_EX mem{};
        DWORD handles;
        if(!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem))||
           !GetProcessHandleCount(GetCurrentProcess(),&handles))return 7;
        if(!heaps){
            printf("%d,%u,%zu,%lu\n",i,count,mem.PrivateUsage,handles);
        }else if(i==1||i%50==0||i==iterations){
            // Standalone test only. Keep all I/O and allocations outside HeapLock.
            HANDLE list[256];
            DWORD n=GetProcessHeaps(256,list);
            if(!n||n>256)return 9;
            size_t bytes=0,blocks=0;
            for(DWORD j=0;j<n;++j){
                PROCESS_HEAP_ENTRY e{};
                if(!HeapLock(list[j]))return 10;
                while(HeapWalk(list[j],&e)){
                    if(e.wFlags&PROCESS_HEAP_ENTRY_BUSY){bytes+=e.cbData;++blocks;}
                }
                DWORD last=GetLastError();
                if(!HeapUnlock(list[j])||last!=ERROR_NO_MORE_ITEMS)return 11;
            }
            printf("%d,%u,%zu,%lu,%zu,%zu\n",i,count,mem.PrivateUsage,handles,bytes,blocks);
        }else printf("%d,%u,%zu,%lu,,\n",i,count,mem.PrivateUsage,handles);
    }
    if(d2f_release_pdfium()||GetModuleHandleW(L"doc2frame-pdfium.dll"))return 8;
}
