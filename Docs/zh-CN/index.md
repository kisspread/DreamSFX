# DreamSFX 使用手册

[English manual](../index.md) · [中文首页](../../README.zh-CN.md) · [参与贡献](../../CONTRIBUTING.zh-CN.md) · [更新记录](../../CHANGELOG.md)

## 第一次打开

[安装插件](../../README.zh-CN.md#快速上手)后，在 **Window → DreamSFX Sounds → Factory presets → UI** 双击确认音。可以先听[参考录音](../Audio/soft-confirm.wav)，再看[声音定义](../../Resources/Presets/UI/sine-confirm-soft.dsfx)。

有 Dream MCP 时把下面的请求交给 `dream_sfx`。没有服务时，用[快速验证](../contributing/testing.md)在已编译的宿主里运行同一个例子。

```json
{"action":"verify","args":{"preset":"confirm"}}
```

当前参考音在 48 kHz 下自然结束于第 7,680 帧之后，共 160 毫秒。先听原版，再听低五个半音的版本。报告中的后端比较检查的是同一表演在两条路径上的一致性。两段 A/B 试听则特意改变了音高。

## 按任务查找

| 我想做什么 | 文档 | 建议先验证 |
|---|---|---|
| 自己写一种声音 | [源码放置位置](../getting-started/project-layout.md) · [通风口示例](../Language.md) | 声音 ID、输入和依赖是否正确 |
| 让 Agent 挑声音和调参 | [工作流程](../Agent.zh-CN.md) · [Dream MCP](../MCP.md) | 用一致的音量和输入比较候选 |
| 生成 UE 资产或复用已有录音 | [资产路径](../getting-started/project-layout.md) · [烘焙与录音](../Agent.zh-CN.md#从已有素材生成播放器) | 游戏过程中还需要哪些参数能实时改变 |
| 在蓝图或 C++ 中播放 | [播放句柄](../Playback.md) · [多层组合](../Cues.md) | 多次触发、Owner 清理、预算变化 |
| 排查无声、方向相反或时序错误 | [场景验证](../Verification.md) · [常见诊断](../diagnostics/index.md) | 第一段失败时间窗和当时的输入 |
| 比较实时图与录音成本 | [性能对照](../Profiling.md) | 先确认信号一致，再比较首块、稳态和内存 |
| 给插件提交修改 | [贡献说明](../../CONTRIBUTING.zh-CN.md) · [测试方法](../contributing/testing.md) · [独立评审](../contributing/review.md) | 复现、回归、资产兼容和未覆盖项 |

[工厂预设](../../Resources/Presets/) · [内置场景](../../Resources/Scenarios/) · [第三方声明](../../ThirdPartyNotices.md)
