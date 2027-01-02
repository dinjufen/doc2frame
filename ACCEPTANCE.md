# Windows x64 验收标准 · Acceptance criteria

## v1.0.0-rc4

RC4 沿用 [RC3 的冻结语料和计算规则](https://github.com/dinjufen/doc2frame/blob/v1.0.0-rc4/ACCEPTANCE-rc3.md)。性能项独立执行。任何未解释的失败都会阻止发布。保留失败记录及修复后的完整复测，避免只报告表现最好的一轮。

| 范围 | 预发布必过条件 |
|---|---|
| PPT / PPTX | 153 份、548 页像素无回退。11 组动画和 2 组曲线的帧与时间戳一致。65 个历史用例保持原有容差，仅允许两个文件名占位媒体按已批准行为恢复导航 |
| 导航与资源 | 548 页两轮翻页 P95 各 ≤150 ms。普通打开 P95 ≤2 秒，复杂嵌入字体三轮中位数 ≤5 秒。500 次生命周期检查暂停 P95 ≤100 ms，无持续句柄或 GPU 资源增长 |
| 媒体 | 多对象交互、混音、坏文件、短时阻塞恢复和过载降载通过。双路 1080p30 三轮及四路共享纹理 180 秒均 ≥29.5 fps，零跳帧，音画差 P95 ≤20 ms。四路零回读 |
| 恢复 | 显示变更、挂起、重复唤醒、手动暂停、音频端点错误的模拟用例通过。关闭后的常驻进程 DXGI 本地显存回零。记录故障期间最大画面间隔、解除后首帧和各图层追赶差异 |
| PDF | 固定 8 份、41 页。同版本独立 PDFium 像素一致。跨引擎原图 SSIM 均值 / P10 / 最低 ≥0.940 / 0.900 / 0.800，低通 ≥0.985 / 0.970 / 0.930。前景双向覆盖率 ≥99.5%，无确认内容缺失。执行负控和高质量采样对照 |
| PDF 性能 | 首帧、后续页、缩略图 P95 分别 ≤50、30、15 ms。两轮各 2,000 次开关，末百次与首百次私有内存中位数增幅各 ≤5 MiB，句柄和活动堆无持续增长，卸载成功 |
| 交付 | Rust 单测、C11 和 C++17 独立工程、43 个 RC3 导出序号、无 FFmpeg 静态运行、依赖及 SHA-256 检查通过。公开源码和一个 Windows x64 集成 ZIP，预发布标记开启 |

**测量边界**　稳态帧率和音画门槛适用于正常播放。故障注入允许画面停止更新和丢弃过期视频帧，保留 PCM 连续性和恢复检查。首次新回调不代表各图层已对齐。单列解除后 250 ms 和 1 秒的共同时间戳差异。预发布短测不覆盖真实显示器断连、整机睡眠、驱动重置或长时间耐久性。

## English

RC4 keeps the [RC3 frozen corpus and measurement rules](https://github.com/dinjufen/doc2frame/blob/v1.0.0-rc4/ACCEPTANCE-rc3.md). Run performance checks in isolation. Record failures, their causes and complete reruns after fixes. An unexplained failure blocks the prerelease.

| Area | Required for prerelease |
|---|---|
| Slides | No pixel regression across 153 decks and 548 pages. Match frames and timestamps for 11 animation and 2 curve cases. Preserve the tolerances of 65 historical cases, including the two approved filename-only media recoveries |
| Navigation | Both 548-page runs at P95 ≤150 ms. Ordinary open P95 ≤2 s, median of three complex font opens ≤5 s. Pause P95 ≤100 ms across 500 cycles, no sustained handle or GPU growth |
| Playback | Pass object controls, mixing, invalid inputs, transient stalls and sustained overload. Three dual 1080p30 runs and 180 s of four-stream texture output at ≥29.5 fps, zero skips, A/V P95 ≤20 ms. Zero readbacks for four streams |
| Recovery | Simulate display changes, suspend, duplicate wake, manual pause and endpoint failure. Return local DXGI usage to zero after closing in a resident host. Report frame gaps, time to first callback after release and layer convergence |
| PDF | 8 files, 41 pages, exact independent PDFium parity. Cross-engine mean / P10 / minimum SSIM ≥0.940 / 0.900 / 0.800 raw and ≥0.985 / 0.970 / 0.930 filtered. Bidirectional foreground coverage ≥99.5%, no confirmed missing content, negative controls and sampling checks |
| PDF performance | First page, next page and thumbnail P95 ≤50, 30 and 15 ms. Two runs of 2,000 cycles, last vs first 100 private memory median growth ≤5 MiB each, stable handles and live heap, successful unload |
| Delivery | Rust tests, independent C11 and C++17 clients, 43 RC3 ordinals, static operation without FFmpeg, inventory and SHA-256 checks. Publish source and one Windows x64 integration ZIP as a prerelease |

Steady-state performance targets apply to normal playback. Fault injections can freeze the image and skip stale frames. Check PCM continuity and recovery separately. Report differences at matching timestamps after 250 ms and 1 s because individual layers can lag the first new callback. Physical disconnects, actual sleep, driver resets and endurance testing remain outside this prerelease run.
