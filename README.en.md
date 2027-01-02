# doc2frame

[简体中文](README.md) · [Download prerelease](https://github.com/dinjufen/doc2frame/releases/tag/v1.0.0-rc4) · [Builds](https://github.com/dinjufen/doc2frame/actions/workflows/package.yml)

Render local PDFs and slides as static pages or play presentations with video and audio. Step through animations, control media objects and send CPU pixels or D3D11 shared textures to your own application. PowerPoint, a browser and Node.js are unnecessary at runtime.

**Windows x64 · 1.0.0-rc4**, prerelease. This tree supports PDF, PPTX and limited legacy PPT. Only open trusted files in this in-process SDK. Word, Excel, macOS and the OBS plugin are outside this build.

[Changes](CHANGELOG.md) · [Acceptance criteria](ACCEPTANCE.md) · [RC4 validation](https://github.com/dinjufen/doc2frame/blob/v1.0.0-rc4/VALIDATION-rc4.md) · [Roadmap](ROADMAP.md)

## Playback and recovery in RC4

Open a presentation as usual. The viewer schedules frames by source timestamps and supports per-video pause, resume, stop, replay and gain. It rebinds the render target after a display change. On wake it resumes only the same playback generation it paused for suspend. A manual pause stays in effect.

- Real-time shared texture output uses three slots. Keep the last copied image while the device is blocked. Stale pictures are skipped on recovery and individual video layers may catch up at different times. Playback has no additional 24 fps cap.
- The SDK uses bounded read-ahead for video with audio. The viewer holds up to 40 ms of PCM while rebuilding XAudio2. A lost audio endpoint or a GPU stall can still cause silence, a frozen image or dropped frames.
- When upgrading from RC3, replace the DLL, import library and viewer together. Public headers and all 43 export ordinals are compatible. Library names, CMake targets and headers retain the legacy DeckSDK name. See VERSION for the release number.

## Static document API

Install the x64 Visual C++ runtime. Deploy the contents of bin next to the executable, including fonts and notices. PDF requires doc2frame-pdfium.dll next to decksdk.dll. PPT-only deployments can omit PDFium. Neither static path needs FFmpeg.

~~~cpp
#include <doc2frame.hpp>

int main() {
    doc2frame::document doc("report.pdf");
    auto info = doc.info();
    doc.pdf_sampling(2);
    auto frame = doc.render(1280,720);
    doc.pdf_sampling(1);
    auto thumb = doc.render(320,180,info.pages,DS_RGBA8);
    if (info.pages>1) doc.next();
}
~~~

Include doc2frame.h for C or doc2frame.hpp for C++17. d2f_info returns format, page count and current page. d2f_aspect reports displayed width divided by height after rotation. d2f_render_page fits content into a 1–4096 pixel canvas per side, tightly packed BGRA8 by default in C++ or RGBA8 on request. PDFs use a centered white canvas with printable visual content and supported annotations. No scripting, interactive forms or password entry. PDF files are held in memory. Static slides use their final build.

Pages are one-based. Page 0 means current for aspect and rendering only. Rendering a specific page preserves the cursor. d2f_next and d2f_prev move by page and return DS_STATE at the boundary. An invalid jump returns DS_INVALID. Missing PDFium returns DS_UNSUPPORTED. Failed loads return DS_OPEN_ERROR. Calls are serialized per document and PDFium is serialized globally. Stop all callers before d2f_close. C++ handles are move-only and close automatically. See examples/consumer/document.c and pages.cpp.

### Small text and fine lines

PDF defaults to native resolution for navigation and thumbnails. For dense text or image export, use `doc.pdf_sampling(2)` or `doc.pdf_sampling(3)` in C++, or `d2f_set_pdf_sampling(doc, 2)` in C. The renderer samples at this scale on each axis and averages the covered area. The setting is per document. Pass 1 to restore native rendering. Other formats return DS_UNSUPPORTED.

The intermediate canvas for supersampling is limited to 6144 pixels per side and 20 million pixels in total. Invalid sizes or factors return DS_INVALID. A 1920 × 1080 output at 3× requires about 71 MiB of temporary pixel storage, released before return. Use native rendering for 4K.

Closing a PDF releases page data, the document and its input buffer. The SDK caches the PDFium module. After 16 load attempts it resets the engine once all PDFs are closed. Internal caches can persist while any PDF remains open. Before dynamically unloading decksdk.dll, stop all calls, close every PDF and call d2f_release_pdfium() or doc2frame::release_pdfium() outside DllMain. It returns DS_STATE if a PDF is still open. Opening another PDF reloads the module. Avoid unloading it after each document.

## Presentation playback

If an embedded media part contains only a filename, the slide and other objects remain available. Register ds_media_listen to receive DS_OBJ_ERROR with DS_DECODE_ERROR, or ds_set_log_callback for a diagnostic. The SDK does not follow the filename to an external path. Re-embed the original media to restore playback.

DeckPreview.exe still opens presentations only. Use ds_* for animation steps, textures and media. For embedded media install all five shared libraries below from one compatible x64 build in bin before starting the host. ffmpeg.exe alone is insufficient. Media availability is checked once at first texture or media use. Without FFmpeg, static frames and non-media animations work. Operations requiring decoding return DS_UNSUPPORTED. Restart after installing the DLLs.

|Purpose|Required files supplied by the host|
|---|---|
|Demuxing and decoding|avformat-62.dll, avcodec-62.dll, avutil-60.dll|
|Resampling and pixel conversion|swresample-6.dll, swscale-9.dll|

The [CI build](https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/tag/autobuild-2026-11-30-12-45) uses the win64 LGPL shared 8.1 series. Obtain libraries from a trusted source. Do not overwrite another application's DLLs. Neither distribution includes FFmpeg binaries.

## Integrate with C and C++

Existing clients retain DeckSDK C ABI 1, the `ds_*` symbols, the `deck` C++ namespace and binary names. DS_SDK_VERSION and the internal crate remain at 0.9.5 for compatibility. See VERSION for the release identifier. The SDK root is `sdk/` in the source tree and the extracted root in the integration ZIP.

~~~cpp
#include <deck.hpp>

int main() {
    deck::player player(deck::config(1280, 720));
    player.open("slides.pptx");  // UTF-8
    auto state = player.state();
    auto rgba = player.page(1, 320, 180);
    if (state.pages > 1) player.go(2);
    player.close();
}
~~~

From the unpacked integration root in an x64 MSVC developer PowerShell, with the five DLLs in place and CMake 3.21+ installed, run the following.

~~~powershell
cmake -S examples/consumer -B client -G "NMake Makefiles" "-DCMAKE_PREFIX_PATH=$PWD" -DCMAKE_BUILD_TYPE=Release
cmake --build client
.\client\abi.exe
.\client\preview.exe C:\slides\demo.pptx
.\client\texture.exe C:\slides\demo.pptx
~~~

Use `find_package(DeckSDK 1.0.0 CONFIG REQUIRED)` and `target_link_libraries(app PRIVATE DeckSDK::DeckSDK)` in your own project. Deploy the runtime and fonts directory beside your executable. See examples/consumer for abi.c, preview.cpp and texture.cpp. contract.cpp requires a specific five-slide animation and media fixture.

|API|Contract|
|---|---|
|ds_get_state, ds_next, ds_prev, ds_goto|Pages start at 1. Next advances animation steps first. Navigation goes to the start of the destination page.|
|ds_render_page_ex|Render a static page or thumbnail as RGBA8 or BGRA8, four bytes per pixel.|
|ds_config.video / audio|Borrowed buffers expire on return. Audio is interleaved 48 kHz stereo int16. Timestamps are microseconds relative to the current step.|
|ds_media_list, ds_media_control, ds_media_listen|Enumerate and control individual media objects and receive notifications. Enumerate again after navigation.|
|deck_realtime.h|Optional shared texture mode. Disable CPU video, enable realtime and continuity and register the isolated callback before opening.|

Use one control thread per player. Keep callbacks short. Do not issue control or destruction calls from callbacks. Isolated texture delivery can overlap audio and events. Synchronize shared state. Match adapter LUID, open the borrowed NT handle, bound AcquireSync(1) and call ReleaseSync(0) before returning. Stalls can cause dropped stale frames. Pause, navigation and close wait for outstanding callbacks. See include/deck.h for errors and lifetime rules.

## Build from source

Use x64 MSVC developer PowerShell with C++20 desktop tools, Windows SDK, Rust MSVC 1.95.0, Cargo and Python 3.11+. Supply a compatible FFmpeg development root with include and bin containing the five DLLs. MSVC generates delay-load import libraries.

~~~powershell
.\build.ps1 -FFmpegRoot C:\ffmpeg
.\sdk\bin\DeckPreview.exe
python tools/package.py
.\tools\verify.ps1 -FFmpegRoot C:\ffmpeg
~~~

The first build fetches locked Cargo dependencies and PDFium. For offline use pre-stage the locked wheel with python tools/pdfium_runtime.py <wheel>. Use -Offline with a populated cache. Development builds copy external DLLs into sdk/bin for testing. **Only distribute the integration ZIP in dist.** The packager uses an allowlist and embeds SHA256.json. Actions builds and checks the package on main, version tags, PRs and manual runs. Publishing a release is separate. CI does not replace hardware endurance tests.

## License

Original SDK, player and examples are [MIT licensed](LICENSE). See [third-party notices](THIRD-PARTY.md) for DeckCraft, craft-libs, vello_cpu, libeot, fonts and other dependencies. If you distribute FFmpeg yourself, check the exact build and comply with its license terms.
