#ifndef DECK_SDK_H
#define DECK_SDK_H
#include <stdint.h>
#include <stddef.h>
#ifdef DECK_BUILD
#define DS_API __declspec(dllexport)
#else
#define DS_API __declspec(dllimport)
#endif
#ifdef __cplusplus
extern "C" {
#endif
#define DS_ABI_VERSION 1u
#define DS_SDK_VERSION "0.9.5"
#pragma pack(push,8)
typedef struct ds_player ds_player;
enum ds_result {DS_OK=0, DS_INVALID=-1, DS_STATE=-2, DS_OPEN_ERROR=-3, DS_DECODE_ERROR=-4, DS_INTERNAL=-5, DS_UNSUPPORTED=-6, DS_REENTRANT=-7};
enum ds_event {DS_OPEN=1, DS_PAGE, DS_START, DS_PAUSE, DS_RESUME, DS_FINISH, DS_CANCEL, DS_ERROR, DS_END, DS_CLOSE, DS_HANDOFF};
enum ds_phase {DS_EMPTY=0, DS_IDLE, DS_BUFFERING, DS_PLAYING, DS_PAUSED, DS_FAULT};
typedef struct ds_state {
    uint32_t page,pages,step,steps,phase,media;
    uint64_t generation;
    int64_t position_us;
} ds_state;
/* All PTS are microseconds from the current step. Buffers are valid only during
   the call. Callbacks are serialized per player. They may query ds_get_state,
   but must not block, throw, destroy the handle or call control functions. */
typedef void (__cdecl *ds_video_cb)(void*,const uint8_t* pixels,uint32_t width,uint32_t height,uint32_t stride,int64_t pts_us);
typedef void (__cdecl *ds_audio_cb)(void*,const int16_t* stereo,uint32_t sample_frames,int64_t pts_us);
typedef void (__cdecl *ds_event_cb)(void*,uint32_t event,int32_t result,const ds_state*);
typedef struct ds_config {
    uint32_t size,abi,width,height,animation_fps;
    void* user;
    ds_video_cb video;
    ds_audio_cb audio;
    ds_event_cb event;
} ds_config;
/* Optional object API. Register before opening a deck to include single-object
   steps. Multi-object steps always expose their tracks. All commands use the
   current generation and slide shape ID. Gain is linear, 0..1. */
enum ds_object_phase {DS_WAITING=1, DS_RUNNING, DS_HELD, DS_STOPPED, DS_ENDED, DS_FAILED};
enum ds_object_event {DS_OBJ_START=1, DS_OBJ_PAUSE, DS_OBJ_RESUME, DS_OBJ_STOP,
                      DS_OBJ_END, DS_OBJ_ERROR, DS_OBJ_CANCEL, DS_OBJ_GAIN, DS_OBJ_LOOP, DS_OBJ_CARRY};
enum ds_object_command {DS_PLAY=1, DS_HOLD, DS_CONTINUE, DS_STOP, DS_GAIN};
typedef struct ds_object {
    uint64_t generation;
    uint32_t id, video, phase;
    float gain;
    int64_t position_us, duration_us;
} ds_object;
typedef void (__cdecl *ds_object_cb)(void*,uint32_t event,int result,const ds_object*);
DS_API int __cdecl ds_media_listen(ds_player*,ds_object_cb);
DS_API int __cdecl ds_media_list(ds_player*,ds_object* items,uint32_t capacity,uint32_t* count);
DS_API int __cdecl ds_media_control(ds_player*,uint64_t generation,uint32_t id,uint32_t command,float gain);
DS_API uint32_t __cdecl ds_version(void);
DS_API int __cdecl ds_create(const ds_config*,ds_player**);
/* Cumulative counts per player. Decoded frames include buffered frames. */
typedef struct ds_gpu_stats {
    uint64_t hardware_frames,software_frames,composed_frames,fallbacks,skipped_frames;
    char adapter_utf8[160];
} ds_gpu_stats;
/* Windows D3D11. Register before opening. For texture-only delivery leave
   ds_config.video NULL. nt_handle is borrowed: open with OpenSharedResource1
   on the same adapter, AcquireSync(1, finite_timeout), consume and ReleaseSync(0)
   before returning. Do not close it. Cache by resource_id within a player. */
typedef struct ds_shared_texture {
    void* nt_handle;
    uint64_t resource_id;
    uint32_t adapter_low;
    int32_t adapter_high;
    uint32_t width,height,dxgi_format;
    int64_t pts_us;
    uint32_t gpu_composed;
} ds_shared_texture;
typedef void (__cdecl *ds_texture_cb)(void*,const ds_shared_texture*);
typedef struct ds_texture_stats {
    uint64_t delivered,readbacks,uploads,retired,errors,animated;
} ds_texture_stats;
DS_API int __cdecl ds_set_texture_callback(ds_player*,ds_texture_cb);
DS_API int __cdecl ds_get_texture_stats(ds_player*,ds_texture_stats*);
/* Cancel current playback, rebuild device and return to the current page start. */
DS_API int __cdecl ds_reset_graphics(ds_player*);
DS_API int __cdecl ds_get_gpu_stats(ds_player*,ds_gpu_stats*);
/* Opt in before opening. Keep the mixer and video clocks together across
   stalls, and retain at most four GPU codecs for repeat playback. Retained
   contexts are released on a different video set, device reset or close. */
typedef struct ds_continuity_stats {
    uint64_t resets,held_us,max_lag_us,decodes_reused,max_decode_us,max_compose_us,max_output_us;
} ds_continuity_stats;
DS_API int __cdecl ds_set_continuity(ds_player*,int enabled);
DS_API int __cdecl ds_get_continuity_stats(ds_player*,ds_continuity_stats*);
DS_API int __cdecl ds_set_realtime(ds_player*,int enabled);
/* UTF-8, including NUL. Query with NULL,0 first. Informational only. */
DS_API int __cdecl ds_font_report(ds_player*,char* out,size_t capacity,size_t* needed);
enum ds_font_policy { DS_FONT_OFFICE=0, DS_FONT_ORIGINAL=1 };
DS_API int __cdecl ds_open_fonts(ds_player*,const char* utf8_path,unsigned policy);
DS_API int __cdecl ds_open(ds_player*,const char* utf8_path);
DS_API int __cdecl ds_get_state(ds_player*,ds_state*);
DS_API int __cdecl ds_next(ds_player*);
DS_API int __cdecl ds_prev(ds_player*);
DS_API int __cdecl ds_goto(ds_player*,uint32_t page_1based);
/* Physical pixels in the configured frame, or the on-slide shape identifier.
   An unbound click returns DS_INVALID without advancing the main sequence. */
DS_API int __cdecl ds_click(ds_player*,uint32_t x,uint32_t y);
DS_API int __cdecl ds_trigger(ds_player*,uint32_t shape);
DS_API int __cdecl ds_pause(ds_player*);
DS_API int __cdecl ds_resume(ds_player*);
/* Fully built static page. Caller supplies at least width * height * 4 bytes. */
DS_API int __cdecl ds_render_page(ds_player*,uint32_t page_1based,uint32_t width,uint32_t height,uint8_t* rgba,size_t capacity);
DS_API int __cdecl ds_close(ds_player*);
DS_API int __cdecl ds_destroy(ds_player*);
#pragma pack(pop)
/* v1 additive exports since 0.9.5. All strings are UTF-8. Constant result
   strings are owned by the DLL. Negotiate before creating a player. */
DS_API int __cdecl ds_negotiate(uint32_t minimum,uint32_t maximum,uint32_t* selected);
DS_API const char* __cdecl ds_result_name(int result);
enum ds_pixel_format {DS_RGBA8=0, DS_BGRA8=1};
/* Configure before open. Only affects CPU video callbacks. Static output
   remains RGBA unless an explicit format is supplied to ds_render_page_ex. */
DS_API int __cdecl ds_set_pixel_format(ds_player*,uint32_t format);
DS_API int __cdecl ds_render_page_ex(ds_player*,uint32_t page,uint32_t width,uint32_t height,uint32_t format,uint8_t* pixels,size_t capacity);
/* Event log. Same lifetime, threading and user context as ds_event_cb.
   Synchronous validation failures are returned directly, without a log. */
typedef void (__cdecl *ds_log_cb)(void*,uint32_t event,int result,const char* result_name);
DS_API int __cdecl ds_set_log_callback(ds_player*,ds_log_cb);
#ifdef __cplusplus
}
#endif
#endif
