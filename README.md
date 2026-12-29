# doc2frame

[English](README.en.md) · [预发布下载](https://github.com/dinjufen/doc2frame/releases/tag/v1.0.0-rc2b) · [构建记录](https://github.com/dinjufen/doc2frame/actions/workflows/package.yml)

doc2frame 把本地演示文稿渲染成视频帧和音频采样，适用于直播、录制和自定义播放器。宿主可以逐步播放动画，接收 CPU 像素帧或 D3D11 共享纹理，并将文稿内的音频混入自己的音频管线。运行时无需 PowerPoint、浏览器或 Node.js。

**v1.0.0-rc2b · Windows x64 预发布。** 支持 PPTX，旧版 PPT 仅做有限验证。当前没有 Word、PDF、macOS 支持或可安装的 OBS 插件。仅打开可信文件，解析发生在宿主进程内。干净 Windows 环境验证尚未完成。

## 运行播放器

1. 在发布页下载 `doc2frame-1.0.0-rc2b-windows-x64-integration.zip` 并解压。GitHub 的 Source code 是源码，里面没有播放器。
2. 准备 x64 Visual C++ 运行库和兼容的 Windows x64 FFmpeg **共享库**。将下表五个文件一起放到解压后的 `bin`。即使只看静态页面也需要它们。只安装 ffmpeg.exe 无法满足要求。
3. 运行 `bin\DeckPreview.exe`，打开本地 PPTX，使用翻页、动画步进、暂停和缩略图预览。Deck Preview 是播放器沿用的名称。

|用途|宿主另行提供的文件|
|---|---|
|解封装、音视频解码|avformat-62.dll、avcodec-62.dll、avutil-60.dll|
|重采样和像素转换|swresample-6.dll、swscale-9.dll|

[参考 FFmpeg 构建](https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/tag/autobuild-2026-12-17-12-44) 使用 win64 LGPL shared 8.1 系列。请从可信来源取得同一构建的整套库，避免覆盖其他应用的 DLL。源码和集成包均不附带 FFmpeg 二进制。

## 接入 C / C++

保留原有 DeckSDK C ABI 1、`ds_*` 符号、`deck` 命名空间和文件名，既有客户端无需改名。历史头文件的 DS_SDK_VERSION 和内部 crate 版本保留 0.9.5，发行版本见 VERSION。源码树的 SDK 根目录是 `sdk/`，集成包则直接使用解压根目录。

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

在 x64 MSVC 开发者 PowerShell 中进入集成包根目录，放好五个 DLL 后运行以下命令。需要 CMake 3.21+。

~~~powershell
cmake -S examples/consumer -B client -G "NMake Makefiles" "-DCMAKE_PREFIX_PATH=$PWD" -DCMAKE_BUILD_TYPE=Release
cmake --build client
.\client\abi.exe
.\client\preview.exe C:\slides\demo.pptx
.\client\texture.exe C:\slides\demo.pptx
~~~

自己的工程使用 `find_package(DeckSDK 1.0.0 CONFIG REQUIRED)` 和 `target_link_libraries(app PRIVATE DeckSDK::DeckSDK)`。将运行文件和 fonts 目录放在程序旁边。参考 examples/consumer 下的 abi.c、preview.cpp 和 texture.cpp。contract.cpp 需要具有特定动画和媒体的五页测试稿。

|接口|关键约定|
|---|---|
|ds_get_state、ds_next、ds_prev、ds_goto|页码从 1 开始。下一步优先推进动画。跳页回到页首|
|ds_render_page_ex|按指定尺寸取静态图或缩略图，RGBA8 或 BGRA8，每像素 4 字节|
|ds_config.video / audio|视频和音频缓冲只在回调内有效。PCM 为 48 kHz 双声道交错 int16，时间戳为当前步骤内的微秒|
|ds_media_list、ds_media_control、ds_media_listen|枚举、控制和监听独立媒体对象。跳页后重新枚举|
|deck_realtime.h|仅共享纹理路径可选，打开前关闭 CPU 视频回调并启用 realtime、continuity 和独立纹理回调|

每个实例由一个线程串行控制，回调内仅做短操作，不要重入控制或销毁接口。独立纹理回调可能与音频、事件并发，需同步共享状态。按适配器 LUID 打开借用的 NT 句柄，有限等待 AcquireSync(1)，返回前 ReleaseSync(0)。阻塞时可跳过过期视频帧。暂停、翻页和关闭仍会等待回调返回。错误码和生命周期约定见 include/deck.h。

## 从源码构建

在 Windows x64 MSVC 开发者 PowerShell 中使用 C++20 桌面工具、Windows SDK、Rust MSVC 1.95.0、Cargo 和 Python 3.11+。FFmpeg 开发目录需包含 include、lib 下的 MSVC 导入库及 bin 下的五个 DLL。

~~~powershell
.\build.ps1 -FFmpegRoot C:\ffmpeg
.\sdk\bin\DeckPreview.exe
python tools/package.py
.\tools\verify.ps1 -FFmpegRoot C:\ffmpeg
~~~

首次构建需下载 Cargo.lock 中锁定的依赖，缓存完整后可传 -Offline。开发构建会将外部 DLL 复制到 sdk/bin 供自测，**请只分发 dist 下的集成 ZIP**。打包脚本按文件清单收集内容并生成 SHA256.json。Actions 在 main、版本标签、PR 或手动触发时构建并检查集成包，不自动发布 Release。CI 不代替硬件长测。

## 许可

自有 SDK、播放器和示例采用 [MIT](LICENSE)。DeckCraft、craft-libs、vello_cpu、libeot、字体及其他组件保留原许可，详见 [第三方说明](THIRD-PARTY.md)。如自行分发 FFmpeg，需按实际构建履行其许可义务。
