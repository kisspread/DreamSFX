# Common failures · 常见诊断

[Manual](../index.md) · [中文手册](../zh-CN/index.md) · [Report a bug · 反馈问题](../../.github/ISSUE_TEMPLATE/bug_report.md)

Start with the result of the failing action. For a batch, inspect each entry in `results`. The top-level `ok` covers the entire batch. Look for the stable diagnostic code and any file, line and column. A failed response can still include an audition file or writes that finished before a later failure.

批量请求先找失败的那一项。记录 `outcome`、`reason` 和 `diagnostics`，再看 `writes` 与 `artifacts`。有试听文件并不表示校验通过。以下按常见症状整理，完整的错误信息以实际报告为准。

| Code | First check · 从哪里查起 |
|---|---|
| `DSFX222` | Duplicate ID. 在同一库中只保留一个同名定义或实例。 |
| `DSFX223` / `DSFX225` | Instance resolution. 母本须为同一库的定义。检查覆盖名是否重复、数值是否越界。 |
| `DSFX227` | Missing or ambiguous selection. 用 find 核对库名和 ID，内置库要传 factory。 |
| `DSFX229` / `DSFX306` | Asset update refused. 检查正在编辑、未保存、只读、路径受限或输入声明不兼容的目标。保留原图，在新 ID 上试验。 |
| `DSFX232` | Unexpected silence. 核对初始状态和输入。显式接管后不会再使用作者的试听曲线。 |
| `DSFX233` | Out-of-range samples. 查看量化之前的峰值、各层增益和叠加时间。 |
| `DSFX240` / `DSFX241` | Scenario or generator setup. 前者核对时间线、范围和声部名，后者核对生成器能否在指定采样率下初始化。 |
| `DSFX242` / `DSFX243` | Backend mismatch or failed expectation. 分别查看 `metaComparison` 和 `firstFailedWindow` / `voiceAssertions`。 |
| `DSFX244` | Background Core render cancelled. 任务已取消，重新运行前检查实际任务状态。 |
| `DSFX300` | Invalid arguments. 核对动作名、字段、类型和取值。命令行需要不同的请求与输出文件。 |
| `DSFX321` | Native audio is unavailable. Wave Player 对照使用启用音频的进程，见[性能说明](../Profiling.md)。 |
| `DSFX324` / `DSFX325` | WAV path or format. 确认路径在 DSFX/Waves 下，文件完整，PCM16 单或双声道，8–96 kHz，最多 32 MiB。 |
| `DSFX327` | Invalid loop edit. 剪去起音后仍须有声音，交叠长度小于剩余时长的一半。 |
| `DSFX330` / `DSFX333` | Missing game world or audio device. 在有音频设备的 PIE 会话中选择正确的 world。 |
| `DSFX340` / `DSFX341` / `DSFX342` | Cue file, layer contract or occupied asset. 依次检查 JSON、变体引用和宏映射、同名目标内容。 |

For a deliberate failure, try the [review exercise](../contributing/review.md). For a silent game, compare the [playback handle](../Playback.md) and [mix capture](../MCP.md#验证与采集). A component can be active while its output is silent. 若只在游戏中无声，请记录世界、输入值、虚拟化状态、应用音量与实际采集位置。
