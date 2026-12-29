#include <deck.h>
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if(!(x)){fprintf(stderr,"failed at %d\n",__LINE__);return 1;} }while(0)
_Static_assert(sizeof(ds_config)==56 && offsetof(ds_config,user)==24,"config");
_Static_assert(sizeof(ds_state)==40 && offsetof(ds_state,generation)==24,"state");
_Static_assert(sizeof(ds_object)==40 && offsetof(ds_object,position_us)==24,"object");
_Static_assert(sizeof(ds_shared_texture)==56 && offsetof(ds_shared_texture,pts_us)==40,"texture");
_Static_assert(sizeof(ds_gpu_stats)==200 && sizeof(ds_texture_stats)==48 && sizeof(ds_continuity_stats)==56,"stats");
int main(void){
    uint32_t v=99;
    CHECK(ds_version()==1 && ds_negotiate(2,3,&v)==DS_UNSUPPORTED && !v);
    CHECK(ds_negotiate(2,1,&v)==DS_INVALID && ds_negotiate(1,1,NULL)==DS_INVALID);
    CHECK(ds_negotiate(1,2,&v)==DS_OK && v==1);
    ds_config c={0};ds_player* p=NULL;
    c.size=sizeof c;c.abi=v;c.width=320;c.height=180;c.animation_fps=30;
    c.size--;CHECK(ds_create(&c,&p)==DS_INVALID && !p);
    c.size++;c.abi++;CHECK(ds_create(&c,&p)==DS_INVALID && !p);
    c.abi--;CHECK(ds_create(&c,&p)==DS_OK);
    CHECK(ds_set_pixel_format(p,2)==DS_INVALID);
    CHECK(ds_next(p)==DS_STATE && ds_destroy(p)==DS_OK && ds_destroy(NULL)==DS_OK);
    CHECK(!strcmp(ds_result_name(-7),"DS_REENTRANT")&&!strcmp(ds_result_name(55),"DS_UNKNOWN"));
    puts("C11 ABI v1 PASS");
    return 0;
}
