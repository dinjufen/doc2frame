# 路线图 · Roadmap

| 阶段 | 范围 | 完成条件 |
|---|---|---|
| Windows v1.0.0-rc4 | 冻结 C ABI、原生播放调度、低显存恢复、打包检查 | 通过[预发布验收](ACCEPTANCE.md)，在 GitHub 提供可复验的 Actions 集成包 |
| Windows v1.0.0 | 仅修复阻塞问题，冻结最终二进制 | 验证干净系统部署、真实显示与音频设备异常恢复、连续播放和重复跳页耐久性，完成最终分发复核 |
| 宿主集成 | 单独分支验证 OBS 接入 | 对比原有源的输出、交互、资源占用与回退路径 |
| 后续平台与格式 | macOS arm64，随后评估 Word 与 Excel | 各自建立原生渲染、媒体、视觉和许可验收，达标后再承诺支持 |

正式版验收单独安排。此处的后续条目仅表达优先顺序，不承诺发布日期。

## English

| Stage | Scope | Exit criteria |
|---|---|---|
| Windows v1.0.0-rc4 | Freeze the C ABI, native scheduling, low-memory recovery and packaging checks | Pass the [prerelease gates](ACCEPTANCE.md) and publish a verifiable Actions integration archive |
| Windows v1.0.0 | Fix blockers only and freeze final binaries | Validate clean deployment, real display and audio recovery, playback and navigation endurance, and final distribution requirements |
| Host integration | Evaluate OBS on a separate branch | Compare output, controls, resource use and fallback behavior with the existing source |
| Future platforms and formats | macOS arm64, then evaluate Word and Excel | Establish native rendering, playback, fidelity and licensing gates before declaring support |

Final qualification is a separate activity. Future items describe priorities without release dates.
