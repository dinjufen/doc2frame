# doc2frame

[简体中文](README.md) · [Download prerelease](https://github.com/dinjufen/doc2frame/releases/tag/v1.0.0-rc2b) · [Builds](https://github.com/dinjufen/doc2frame/actions/workflows/package.yml)

Render a local presentation as video frames and PCM audio. Step through animations, control media objects and send CPU pixels or D3D11 shared textures to your own application. PowerPoint, a browser and Node.js are unnecessary at runtime.

**v1.0.0-rc2b · Windows x64 prerelease.** Supports PPTX with limited legacy PPT coverage. Word, PDF, macOS and an installable OBS plugin are outside this release. Use trusted files only. Parsing runs inside the host process. Clean Windows deployment testing is pending.

## Try the player

1. Download and unpack `doc2frame-1.0.0-rc2b-windows-x64-integration.zip`. GitHub source archives do not include the player binary.
2. Install a compatible Visual C++ x64 runtime. Put the following five DLLs from one compatible Windows x64 FFmpeg shared build in `bin`. All five must be present even for static slides. ffmpeg.exe alone is insufficient.
3. Launch `bin\DeckPreview.exe` and open a local PPTX. Use the thumbnail panel and playback controls to navigate, advance animations and pause. The player retains its original Deck Preview name.

|Purpose|Required files supplied by the host|
|---|---|
|Demuxing and decoding|avformat-62.dll, avcodec-62.dll, avutil-60.dll|
|Resampling and pixel conversion|swresample-6.dll, swscale-9.dll|

The [reference build](https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/tag/autobuild-2026-12-17-12-44) uses the win64 LGPL shared 8.1 series. Obtain libraries from a trusted source. Do not overwrite another application's DLLs. Neither distribution includes FFmpeg binaries.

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

Use x64 MSVC developer PowerShell with C++20 desktop tools, Windows SDK, Rust MSVC 1.95.0, Cargo and Python 3.11+. Supply a compatible FFmpeg development root with include, lib containing MSVC import libraries and bin containing the five DLLs.

~~~powershell
.\build.ps1 -FFmpegRoot C:\ffmpeg
.\sdk\bin\DeckPreview.exe
python tools/package.py
.\tools\verify.ps1 -FFmpegRoot C:\ffmpeg
~~~

The first build fetches locked Cargo dependencies. Use -Offline with a populated cache. Development builds copy external DLLs into sdk/bin for testing. **Only distribute the integration ZIP in dist.** The packager uses an allowlist and embeds SHA256.json. Actions builds and checks the package on main, version tags, PRs and manual runs. Publishing a release is separate. CI does not replace hardware endurance tests.

## License

Original SDK, player and examples are [MIT licensed](LICENSE). See [third-party notices](THIRD-PARTY.md) for DeckCraft, craft-libs, vello_cpu, libeot, fonts and other dependencies. If you distribute FFmpeg yourself, check the exact build and comply with its license terms.
