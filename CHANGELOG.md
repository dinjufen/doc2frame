# 版本变更 · Changelog

## 1.0.0-rc4 · Windows x64

- 播放器自动处理显示变化、挂起、唤醒和 XAudio2 端点错误。用户手动暂停的播放不会因唤醒而启动。
- 实时共享纹理保留三个槽位。遇到设备等待时保留最后一帧，丢弃已经过期的画面，并在必要时跨页回收设备。多路视频可独立追赶音频。
- GPU 回读至 CPU 回调时，为短暂的调度延迟多留约一帧的恢复时间。持续过载时仍会降载。
- 新增隐藏播放器测试、常驻宿主回收测试和 GPU 停顿诊断。C 接口保持 ABI v1，打包时校验全部 43 个 RC3 导出序号。
- 仍只分发源码及不含 FFmpeg 的集成包。已知限制见 [README](README.md)。

### English

- The viewer handles display changes, suspend, resume and XAudio2 endpoint errors automatically. A manual pause survives wake.
- Real-time output retains three shared texture slots. On a device stall the host keeps the last image, stale pictures are skipped, and stalled devices can be recycled at navigation. Video layers can catch up independently.
- GPU readback to CPU callbacks tolerates roughly one additional frame of transient scheduling jitter. Sustained overload still sheds stale frames.
- Added a hidden viewer test, resident host teardown checks and GPU stall diagnostics. ABI v1 is unchanged. Packaging checks all 43 RC3 export ordinals.
- Distribution remains source plus one integration package without FFmpeg. See the [English README](README.en.md) for limitations.

## 1.0.0-rc3

引入统一静态文档接口、PDFium、按需加载媒体运行库及并行栅格化。

Introduced a common static document API, PDFium, optional media loading and parallel rasterization.
