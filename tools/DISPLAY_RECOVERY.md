# Windows 显示异常自动恢复

Windows x64 预览器直接打开文档即可。原型中的独立保护档、命令行开关和预合成接口已移除。已发布的 ABI v1 入口和结构保持不变。

```powershell
& .\sdk\bin\DeckPreview.exe "D:\slides\mixed.pptx"
```

本机播放媒体需要 ABI 兼容的 FFmpeg DLL。宿主沿用 [deck_realtime.h](../sdk/include/deck_realtime.h) 的隔离纹理回调、continuity、realtime 与 PCM 回调。接收端应将纹理复制到自有资源，按 `deck.h` 的约定归还键，并将 Present 与交付解耦。隔离回调可以与 PCM 和事件并发，宿主应同步其共享数据。

## 运行方式

- 沿用源 PTS 调度，多个视频可独立暂停、继续、调音量、停止和重播。共享纹理池固定为 3 个槽，1080p RGBA 像素合计约 23.7 MiB。硬件解码器、接收端、驱动和合成资源另计。混合视频的合成回调数可能高于任一输入帧率。
- 遇到 GPU 等待，接收端保留上一次复制的画面。实时播放中跳过过期帧，已追上的视频可先更新，慢的视频暂时保持旧画面。仅对符合条件的无并行动画的硬件 H.264/HEVC 轨道执行追赶优化，保留参考帧和流尾。恢复过程不重置页码或手动暂停状态。
- 带音频的视频采用有界压缩包预读，按帧周期估算目标为 2.2 秒，每路最多 144 包或 16 MiB。码率、封装、稀疏音频和起播阶段都会影响实际覆盖时间。不会为此预合成长队列的纹理。
- 硬件解码或异步合成等待达到 250 ms 会标记设备，在下次跨页时释放相关解码缓存与旧设备。单次慢回调或单独的 ReleaseSync 等待不会强制回收健康设备。
- 预览器响应显示拓扑变化，在绘制时重新绑定交换链。渲染目标重建失败后按 25 至 400 ms 退避重试。消费设备失效时，下一帧尝试按 LUID 重新导入。系统挂起时暂停播放，唤醒只恢复同一代中由系统暂停的播放。
- XAudio2 错误唤醒控制线程。音频设备重建期间暂存最多 40 ms 双声道 PCM，溢出会记录丢块并保留最新音频。设备重试有次数限制，唤醒或新的显示通知可再次触发。已提交到失效端点的音频无法保证播出。

## 自动短测

从 Visual Studio x64 开发者 PowerShell 运行，先完成常规构建。使用第 5 页包含四路混合视频的测试文档，前四页用于跳页。脚本使用隐藏静音窗口，显示和电源通知只传入测试窗口本身。

```powershell
$deck = 'D:\fixtures\mixed.pptx'
$ff = 'D:\ffmpeg'
.\tools\display_recovery.ps1 -MixedDeck $deck -FFmpegRoot $ff
.\tools\texture_regression.ps1 -MixedDeck $deck -FFmpegRoot $ff -Rounds 2
foreach ($ms in 875,1750) {
    python tools/gpu_diagnose.py --deck $deck --ffmpeg $ff --play-ms 5400 --hold-ms $ms --modes baseline other_d3d other_ffmpeg --check-content
}
```

- `display_recovery.ps1` 检查单视频交互、显示变化、目标重建、音频端点异常、重复唤醒、手动暂停、挂起后跳页及常驻宿主显存回收。
- `texture_regression.ps1` 从源码副本构建注入用 DLL，分别检查发布、设备和消费者阻塞，以及关闭释放。
- [GPU 诊断](GPU_DIAGNOSTICS.md) 支持 `--no-etw`。计时用例的 `first_fresh_ms` 为锁释放后首次进入并完成的视频回调耗时。它不代表每个图层都已追上。另两次同步回读单独比较前四秒等 PTS 的抽样像素和等长 PCM 摘要。报告给出解除后全部、250 ms 后、1 秒后三个区间的匹配情况。脚本要求 PCM 相同、1 秒后至少 10 个共同时间戳且无抽样差异。250 ms 结果单列，不能据此推断全部图层在 250 ms 内恢复。检测范围限于共同 PTS，跳过的帧不会计为匹配。
- 产物位于 `build/recovery-*`、`build/texture-*`、`build/gpu-diagnose-*`。软件注入覆盖特定设备锁和消息路径。实际整机睡眠、物理断连、GPU 驱动重置及真实音频设备切换仍需单独验证。
