# doc2frame v1.0.0-rc4 · Windows x64

2027-01-02 · [预发布标准 / Acceptance](ACCEPTANCE.md) · [版本变更 / Changes](CHANGELOG.md)

**结论**　通过 Windows x64 预发布验收。覆盖本地冻结候选、样本回归与短时硬件测试。正式版仍需对最终二进制做耐久性、干净系统部署和实际设备切换验证。

**Verdict**　Passed Windows x64 prerelease qualification on the frozen local build. Final qualification still requires endurance testing, clean deployment and physical device changes on the final binaries.

## 范围 / Scope

本机使用 Windows x64、MSVC、Rust 1.95.0 和 Radeon RX 6700 XT。下表的帧率、画面和资源数据来自本机候选。GitHub Actions 从同一源码另行编译，CI 验证独立客户端及静态运行。外部 FFmpeg 仅用于构建和本机播放测试。商业文档、截图和私有路径不随源码或 SDK 发布。

Hardware results below come from a local MSVC and Rust 1.95.0 build on Windows x64 with a Radeon RX 6700 XT. GitHub Actions builds the same source independently and tests standalone clients and static rendering. Local hardware tests use a separately installed FFmpeg runtime. Test decks, screenshots and private paths stay local.

Local decksdk.dll SHA-256 `0e611e81b10456845c914706d59689ad30f7d4c54780b975c0928d933e0156f1`

## 幻灯片与媒体 / Slides and media

| 检查 / Check | 结果 / Result |
|---|---|
| 静态渲染 / Static slides | 153 份、548 页，像素差异 0 / 548 of 548 identical |
| 动画与轨迹 / Animation and curves | 11 组 356 帧、2 组 122 帧，帧与 PTS 相同 / all 478 frames and timestamps matched |
| 历史矩阵 / Playback compatibility | 63 项保持原容差，2 个文件名占位用例按既定行为恢复 / 63 unchanged within tolerance, 2 expected recoveries |
| 媒体 / Media | 14 项语义、叠加、混音、对象控制和异常输入通过 / 14 semantic cases, mixing, controls, invalid input passed |
| 普通打开 / Ordinary opens | 151 份文稿，P95 142.41 ms |
| 复杂字体 / Embedded fonts | 3.94 / 4.01 / 4.04 s，13 款均加载，无回退 / all 13 loaded without fallback |
| 双路 1080p30 / Dual | 300/300 × 3，30.018 / 30.020 / 30.015 fps，A/V P95 1.862 / 1.267 / 0.792 ms |
| 四路共享纹理 / Four shared-texture streams | 180.03 s，21,600 次硬解码、5,400 帧输出，29.995 fps，0 skipped, 0 readbacks |
| 四路音画差 / Four-stream A/V | 179 对闪光与 PCM 标记 / flash–PCM pairs, P95 2.950 ms, max 4.484 ms |
| 持续过载 / Persistent backpressure | 45 ms 人工慢回调，跳过 192 张过期输入图，保留 480,375 个音频采样帧 / 192 input pictures skipped, all 480,375 PCM frames kept |
| 生命周期 / Lifecycle | 50 次无效打开、导航、10 次重开通过。500 次销毁后 DXGI 本地用量均为零，句柄 300 → 297，暂停 P95 0.181 ms / zero local GPU usage after each destroy |

首个试编版本有一次双路测试仅交付 299/300 帧。5.47 秒附近的 142 ms 回调间隔触发了同步丢帧。调整 GPU 回读到 CPU 回调的短时容忍窗口后冻结候选，完整复测得到上表结果。测试骨架的 PCM 生成顺序和字体脚本路径也已纠正，缺失输入时不计为通过。

One earlier dual run delivered 299 of 300 frames following a 142 ms callback gap. The GPU-to-CPU readback path now allows roughly one more frame interval of transient jitter. The table reports the full rerun on the frozen candidate. Missing PCM prerequisites and font runner paths were corrected before counting those checks.

500 次销毁首末百次私有内存中位数为 254.47 和 264.76 MiB，最后一次 212.20 MiB。末三组各 50 次的中位数为 265.93、263.41、268.87 MiB。短测不能排除慢增长。

Private memory medians rose by 10.29 MiB between the first and last 100 cycles. The final sample was 212.20 MiB. The last three groups of 50 had medians of 265.93, 263.41 and 268.87 MiB. Slow growth remains a follow-up for endurance qualification.

## 翻页 / Navigation

1920 × 1080，从 ds_goto 到首帧，冻结页码顺序，单位 ms。每轮 548 页均无错误。

Time from ds_goto to the first frame in ms at 1080p. Each pass covered the same 548 pages with zero errors.

| Run | Median | P95 | P99 | Max | >150 ms |
|---|---:|---:|---:|---:|---:|
| RC4 ① | 18.12 | 110.66 | 263.89 | 759.31 | 15 |
| RC4 ② | 17.40 | 111.27 | 293.30 | 656.78 | 16 |
| RC3 同机对照 / paired | 17.36 | 110.51 | 260.84 | 729.37 | 15 |
| RC4 同机对照 / paired | 17.30 | 102.34 | 294.13 | 744.00 | 16 |

RC3 存档的 P95 为 60.48、63.75 ms。本次从已发布的 RC3 ZIP 提取 DLL，在相同运行库和同一测试程序下对照。两轮 RC4 均在 150 ms 以内。同机对照的 RC4 P95 更低，P99 和最大值偏高。不能从单次对照判断相对历史存档的变化原因。

The historical RC3 P95 values were 60.48 and 63.75 ms. The paired check used the released RC3 DLL with the same runtime and client as RC4. Both required RC4 passes met 150 ms. In the paired run RC4 had a lower P95 and a higher P99 and maximum. This comparison cannot establish the cause of the change from archival timings.

## PDF

8 份文档、41 页，三种采样倍率共 123 张，逐像素匹配独立 PDFium，也与 RC3 存档相同。与 Poppler 对照时，原始 SSIM 低于 0.900 的两页经目视复核。主要差异为中文笔画粗细及边缘，未发现缺行或高亮丢失。Poppler 报告了字体替代。局部内容检查无缺失候选，单字、行、图片、形状和整体位移负控全部检出。

All 123 images from 8 documents, 41 pages and 3 sampling factors matched independent PDFium and the RC3 archive. Visual review of the two pages below 0.900 raw SSIM found differences in stroke weight and antialiasing, with no observed missing lines or highlights. Poppler reported font substitutions. All five negative controls were detected. These findings apply to the frozen corpus.

| 检查 / Check | 结果 / Result |
|---|---|
| 原始 SSIM / Raw mean, P10, min | 0.94910 / 0.92334 / 0.85220 |
| 低通 SSIM / Filtered mean, P10, min | 0.98939 / 0.98294 / 0.97376 |
| RGB MAE max / Foreground coverage min | 2.291 / 255 · 99.983% |
| 首帧、后续页、缩略图 / First, next, thumbnail P95 | 20.39 / 14.11 / 5.71 ms |
| 2× and 3× rendering P95 | 28.93 / 50.44 ms |
| PDF cycles × 2,000 | Private Δ +3.68 MiB, handles 130 fixed, live blocks 1,307 → 1,193 |
| PDF cycles × 2,000 | Private Δ +1.93 MiB, handles 124 fixed, live blocks 1,258 → 1,144 |

两轮均以独立 C++ 进程使用解压后的 SDK，每次打开文档渲染 6 页，关闭后采样。比较末百次与首百次中位数。两个进程均确认显式释放后 PDFium 已卸载。

Each PDF run used an independent C++ process and the extracted package. Each cycle rendered six pages before close. Deltas compare the last and first 100 medians. Both processes verified explicit PDFium unload.

## 自动恢复 / Recovery

隐藏播放器在自动重绑、手动暂停、跳页及重复唤醒用例中通过。两次 XAudio2 重建，暂存 1,920 个采样帧，过期 0、丢块 0、PCM 断点 0。常驻宿主关闭文档后 DXGI 本地用量回零。发布线程等待、设备锁等待、宿主慢回调及常驻进程测试通过。两轮 79 ms 和一轮 112 ms 回调阻塞每轮各注入 9 次，每轮 300 帧、480,375 个采样帧。并发两轮均交付 300 帧，三个生命周期进程正常退出。

The hidden viewer passed display rebinding, manual pause, navigation and duplicate wake checks. Two XAudio2 rebuilds held 1,920 PCM frames with no expiry, drops or PCM timestamp gaps. The resident host returned to zero local GPU usage after close. Three runs with nine callback delays each (79, 79 and 112 ms) delivered all 300 frames and 480,375 PCM frames per run. Both concurrent runs completed with 300 frames while three lifecycle processes ran.

| Software injection | Max frame gap | First callback after release | Max PCM gap |
|---|---:|---:|---:|
| D3D11 875 ms | 897.32 ms | 14.66 ms | 12.31 ms |
| FFmpeg device 875 ms | 907.41 ms | 32.82 ms | 14.93 ms |
| D3D11 1,750 ms | 1,965.35 ms | 208.75 ms | 12.86 ms |

单独回读抽样对照。阻塞解除 250 ms 后仍有 7/175 和 9/67 个共同时间戳出现像素差异。最后观测到差异分别在 517 和 855 ms。解除 1 秒后，两个用例分别为 121/121 和 43/43 匹配，等长 PCM 摘要相同。只比较共同时间戳，未计入缺帧。软件注入允许画面冻结，不能代表真实显示器断连、硬件重置或扬声器连续性。

In separate readback runs, 7/175 and 9/67 common timestamps after 250 ms still differed, with the last differences at 517 and 855 ms. After one second, 121/121 and 43/43 common frames matched, as did equal-length PCM digests. Skipped frames do not count as matches. A GPU stall can freeze the image. Software simulation does not validate physical monitor removal, driver resets or audible continuity.

## 交付 / Delivery

Rust 14/14。与已发布 RC3 ZIP 比较，公开头文件逐字节相同，43 个导出名称和序号一致。独立 C11 与 C++17 工程验证通过。静态 PPTX、PDF 及无媒体的共享纹理路径无需 FFmpeg。发布 ZIP 包括 PDFium、字体、依赖和许可说明。音视频运行库由宿主单独提供。

Rust passed 14/14. Public headers matched the released RC3 archive byte for byte. All 43 export names and ordinals matched. Standalone C11 and C++17 integration passed. Static PPTX, PDF and non-media texture tests worked without FFmpeg. The archive includes PDFium, fonts, dependencies and notices. Supply the media runtime separately.

[短测说明 / Recovery checks](tools/DISPLAY_RECOVERY.md) · [诊断 / Diagnostics](tools/GPU_DIAGNOSTICS.md) · [发布页 / Release](https://github.com/dinjufen/doc2frame/releases/tag/v1.0.0-rc4)
