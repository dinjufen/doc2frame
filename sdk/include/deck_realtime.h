#pragma once
#include "deck.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Optional Windows v1 extension, opt-in before opening. Requires video==NULL.
   During media playback the texture callback may overlap audio, events and
   object notifications. Synchronize shared user data. The borrowed handle and
   keyed mutex lifetime rules in deck.h are unchanged. Pause, navigation and
   close still wait for outstanding texture work. Use continuity + realtime
   to buffer audio and skip stale pictures after a blocked consumer.
   ds_set_texture_callback restores v1's serialized callback behavior. */
DS_API int __cdecl ds_set_isolated_texture_callback(ds_player*,ds_texture_cb);
#ifdef __cplusplus
}
#endif
