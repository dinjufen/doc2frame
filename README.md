# doc2frame

[English](README.en.md) · [预发布下载](https://github.com/dinjufen/doc2frame/releases/tag/v1.0.0-rc4) · [构建记录](https://github.com/dinjufen/doc2frame/actions/workflows/package.yml)

doc2frame 支持本地 PDF 和演示文稿的静态渲染，也能播放演示文稿的画面及音频，适用于直播、录制和自定义播放器。宿主可以逐步播放动画，接收 CPU 像素帧或 D3D11 共享纹理，并将文稿内的音频混入自己的音频管线。运行时无需 PowerPoint、浏览器或 Node.js。

**Windows x64 · 1.0.0-rc4 预发布版**。支持 PDF、PPTX 及有限的旧版 PPT。只打开可信文件，解析在进程内进行。暂无 Word、Excel、macOS 或 OBS 插件。

[版本变更](CHANGELOG.md) · [验收标准](ACCEPTANCE.md) · [RC4 测试记录](https://github.com/dinjufen/doc2frame/blob/v1.0.0-rc4/VALIDATION-rc4.md) · [路线图](ROADMAP.md)

## RC4 的播放与恢复

直接打开演示文稿即可。预览器按源时间戳调度画面，支持单个视频暂停、继续、停止、重播及增益控制。显示拓扑变化后自动重新绑定渲染目标。系统唤醒时只恢复因挂起而暂停、且仍属于同一播放代次的文稿。手动暂停保持不变。

- 实时共享纹理路径使用三个槽位。设备阻塞期间宿主可保留最后一帧，恢复后跳过过期画面。多路视频可能分批追上音频。正常播放没有额外的 24 fps 限制。
- SDK 对含音频的视频做有界预读。预览器在 XAudio2 重建期间最多暂存 40 ms PCM。真实音频端点失效或 GPU 停摆时仍可能出现静音、画面冻结或丢帧。
- 从 RC3 升级时，替换同一构建中的 DLL、导入库和播放器。公开头文件和 43 个导出序号保持兼容。旧名称 DeckSDK 沿用于库、CMake 目标和头文件，发行版本以 VERSION 为准。

## 统一静态页面接口

安装 VC++ x64 运行库。将集成包的 bin 目录部署到程序旁，保留字体和许可文件。PDF 使用与 decksdk.dll 同目录的 doc2frame-pdfium.dll。仅使用 PPT 时可以省去 PDFium。上述静态功能无需 FFmpeg。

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

C 使用 doc2frame.h，C++17 使用 doc2frame.hpp。d2f_info 查询格式、总页数和当前页。d2f_aspect 返回指定页旋转后的宽高比。d2f_render_page 接受每边 1–4096 像素的画布，紧密排列，默认 C++ 输出 BGRA8，可选 RGBA8。PDF 等比居中，白底，含可绘制批注。无脚本、交互表单填充或密码输入。文件完整读入内存。PPT 输出动画完成后的静态页。

页码从 1 开始，渲染与宽高比查询可用 0 表示当前页。指定页渲染不会改变当前页。d2f_next 和 d2f_prev 一次移动一页，到边界返回 DS_STATE。越界跳转返回 DS_INVALID。缺失 PDFium 返回 DS_UNSUPPORTED。打开失败返回 DS_OPEN_ERROR。同一文档串行操作，所有 PDFium 调用由 SDK 全局串行化。结束所有调用后 d2f_close 一次，C++ 封装自动释放。示例见 examples/consumer/document.c 和 pages.cpp。

### 小字和细线

PDF 默认使用原生分辨率，适合翻页和缩略图。导出或展示密集文字时，C++ 调用 `doc.pdf_sampling(2)` 或 `doc.pdf_sampling(3)`，C 调用 `d2f_set_pdf_sampling(doc, 2)`。SDK 在每个方向上按指定倍率渲染，再对像素取面积平均。设置作用于当前文档，传 1 恢复默认。其他文档类型返回 DS_UNSUPPORTED。

高采样模式的中间画布每边最多 6144 像素，最多 2,000 万像素。倍率或尺寸越界返回 DS_INVALID。1920 × 1080 使用 3 倍采样时，中间画布约需 71 MiB，返回前释放。4K 建议使用原生分辨率。

关闭 PDF 时释放页面、文档和文件缓冲区。SDK 缓存 PDFium 模块。每累计 16 次加载请求，在全部 PDF 关闭后重置引擎。若一直有 PDF 打开，引擎会继续保留内部缓存。动态卸载 decksdk.dll 前，请先停止调用、关闭所有 PDF，再在 DllMain 外调用 d2f_release_pdfium() 或 doc2frame::release_pdfium()。有文档在用时返回 DS_STATE。后续打开 PDF 会重新加载模块。无需每次翻页或关闭文档时卸载 DLL。

## 演示文稿播放

部分文稿只在媒体位置保存了文件名。遇到此类缺失的嵌入内容，SDK 继续显示页面和播放其他对象。可通过 ds_media_listen 收到 DS_OBJ_ERROR 和 DS_DECODE_ERROR，或用 ds_set_log_callback 获取诊断信息。SDK 不会按文件名访问外部路径。要恢复原音视频，需要在源文稿中重新嵌入媒体。

DeckPreview.exe 的文件选择器仍仅支持演示文稿。需要动画步进、共享纹理或音视频时沿用 ds_*。播放嵌入音视频前将以下同版本共享库放入 bin。仅安装 ffmpeg.exe 不够。首次请求纹理或媒体功能时检查媒体运行库，缺失时可使用静态帧和无媒体动画。需要解码的操作返回 DS_UNSUPPORTED。补齐运行库后重启宿主。

|用途|宿主另行提供的文件|
|---|---|
|解封装、音视频解码|avformat-62.dll、avcodec-62.dll、avutil-60.dll|
|重采样和像素转换|swresample-6.dll、swscale-9.dll|

[CI 使用的 FFmpeg 构建](https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/tag/autobuild-2026-11-30-12-45) 使用 win64 LGPL shared 8.1 系列。请从可信来源取得同一构建的整套库，避免覆盖其他应用的 DLL。源码和集成包均不附带 FFmpeg 二进制。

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

在 x64 MSVC 开发者 PowerShell 中进入集成包根目录，运行以下命令。播放媒体时再放入五个 DLL。需要 CMake 3.21+。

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

在 Windows x64 MSVC 开发者 PowerShell 中使用 C++20 桌面工具、Windows SDK、Rust MSVC 1.95.0、Cargo 和 Python 3.11+。构建完整 SDK 需要 FFmpeg 的 include 和 bin 下五个 DLL。构建脚本使用 MSVC 生成延迟加载导入库。

~~~powershell
.\build.ps1 -FFmpegRoot C:\ffmpeg
.\sdk\bin\DeckPreview.exe
python tools/package.py
.\tools\verify.ps1 -FFmpegRoot C:\ffmpeg
~~~

首次构建会下载锁定的 Cargo 依赖及 PDFium。离线可提前运行 python tools/pdfium_runtime.py <wheel路径>，缓存完整后传 -Offline。开发构建会将外部 DLL 复制到 sdk/bin 供自测，**请只分发 dist 下的集成 ZIP**。打包脚本按文件清单收集内容并生成 SHA256.json。Actions 在 main、版本标签、PR 或手动触发时构建并检查集成包，不自动发布 Release。CI 不代替硬件长测。

## 许可

自有 SDK、播放器和示例采用 [MIT](LICENSE)。DeckCraft、craft-libs、vello_cpu、libeot、字体及其他组件保留原许可，详见 [第三方说明](THIRD-PARTY.md)。如自行分发 FFmpeg，需按实际构建履行其许可义务。
