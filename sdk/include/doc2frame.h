#ifndef DOC2FRAME_H
#define DOC2FRAME_H
#include "deck.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Static, local documents. Results and pixel formats use ds_result and
   ds_pixel_format. Playback remains on the existing ds_player API. */
#define D2F_ABI_VERSION 1u
typedef struct d2f_document d2f_document;
enum d2f_kind { D2F_PPTX=1, D2F_PPT=2, D2F_PDF=3 };
DS_API uint32_t __cdecl d2f_version(void);
/* UTF-8. On failure *out is NULL. No playback threads or media codecs. */
DS_API int __cdecl d2f_open(const char* path, d2f_document** out);
DS_API int __cdecl d2f_info(d2f_document*, uint32_t* kind, uint32_t* pages, uint32_t* current);
DS_API int __cdecl d2f_goto(d2f_document*, uint32_t page);
DS_API int __cdecl d2f_next(d2f_document*);
DS_API int __cdecl d2f_prev(d2f_document*);
/* Page 0 means current, otherwise pages start at 1. Random access does
   not move the cursor. The ratio is displayed width / height. */
DS_API int __cdecl d2f_aspect(d2f_document*, uint32_t page, double* ratio);
/* Tightly packed, top-down. Each side 1..4096. Use a smaller canvas for
   thumbnails. PDF content is fitted and centred on opaque white. */
DS_API int __cdecl d2f_render_page(d2f_document*, uint32_t page, uint32_t width,
    uint32_t height, uint32_t format, uint8_t* pixels, size_t capacity);
/* PDF only. 1 = native (default), 2 or 3 = samples per axis followed by
   area averaging. The scaled surface must fit 6144 per side and 20 MP.
   Invalid factors or sizes return DS_INVALID. */
DS_API int __cdecl d2f_set_pdf_sampling(d2f_document*, uint32_t factor);
/* Calls on a document are serialized. Stop all callers before close.
   Close releases the handle itself. NULL is accepted. */
DS_API void __cdecl d2f_close(d2f_document*);
/* Optional at application shutdown. Before dynamically unloading decksdk.dll,
   close all PDFs and release the cached engine and module outside DllMain.
   Returns DS_STATE while PDFs are open. A later open reloads the module. */
DS_API int __cdecl d2f_release_pdfium(void);
#ifdef __cplusplus
}
#endif
#endif
