// Private, one-shot, in-memory EOT decoder for the Windows SDK.

#include <io.h>
#include <fcntl.h>
#include <vector>
#include <cstdint>
#include <cstdio>
extern "C" {
#include <libeot/libeot.h>
}
#include <windows.h>
int main(){
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    HANDLE job=CreateJobObjectW(nullptr,nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
    lim.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_PROCESS_MEMORY|JOB_OBJECT_LIMIT_PROCESS_TIME;
    lim.BasicLimitInformation.PerProcessUserTimeLimit.QuadPart=60000000;
    lim.ProcessMemoryLimit=256u<<20;
    if(!job||!SetInformationJobObject(job,JobObjectExtendedLimitInformation,&lim,sizeof lim)||
       !AssignProcessToJobObject(job,GetCurrentProcess()))return 2;
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
    uint32_t n=0;
    if(fread(&n,4,1,stdin)!=1 || n<82 || n>32u<<20)return 3;
    std::vector<uint8_t> buf(n);
    if(fread(buf.data(),1,n,stdin)!=n || buf[34]!=0x4c || buf[35]!=0x50 ||
       (buf[32]&2) || (buf[33]&2) || buf[12]!=4)return 4;

    EOTMetadata meta{};
    uint8_t* data=nullptr;
    unsigned size=0;
    if(EOT2ttf_buffer(buf.data(),n,&meta,&data,&size)!=EOT_SUCCESS||!data||size<12||size>64u<<20)return 5;
    bool ok=fwrite(data,1,size,stdout)==size;
    EOTfreeBuffer(data);
    EOTfreeMetadata(&meta);
    return ok?0:6;
}
