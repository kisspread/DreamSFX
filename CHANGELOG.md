# Changelog · 变更记录

[Home](README.md) · [中文首页](README.zh-CN.md) · [Contributing](CONTRIBUTING.md) · [参与贡献](CONTRIBUTING.zh-CN.md)

## Unreleased · 尚未发布

The plugin descriptor identifies this development line as **2.0.0 beta**. These notes describe the repository and do not announce a release.

当前插件描述文件标记为 **2.0.0 beta**。以下记录仓库中的变化，尚未发布独立版本。

### Sound authoring and verification · 创作与验证

- Added the `dream_sfx` tool and the `DreamSFXAgent` commandlet. Both accept the same actions for discovery, verification, asset creation and game-world inspection. The existing `DreamSFXGraphAssets` batch commandlet remains available.
- Added [scenario files](Resources/Scenarios/) for input timelines, channel balance, silence, event counts and Core/MetaSound comparisons. Background Core jobs support cancellation before committing output.
- 增加统一的 [Agent 入口](Docs/Agent.zh-CN.md)和[场景验证](Docs/Verification.md)。可以检查输入、声像和声部启动次数，区分离线渲染、运行时组件和主混音三种证据。

### Recordings and playback · 录音与播放

- Added PCM16 WAV import, SoundWave baking with optional trimming and crossfading, editable Wave Player graphs and [profiling](Docs/Profiling.md). A compatible agent rebuild updates the embedded program while preserving the MetaSound canvas.
- Added per-world playback handles, component reuse, preloading and [layered cues](Docs/Cues.md). The lower-level `UDreamSFXLive::Drive` entry point remains available.
- 新增[录音播放与句柄](Docs/Playback.md)，可把程序化层和烘焙层放在同一个组合里，按介质、输入、优先级和预算选择声源。兼容更新保留已保存的手工连线。

### Contributor experience · 仓库协作

- Added bilingual entry points, contribution and review guidance, issue and pull request templates, a portable documentation check and a factory-only smoke test.
- 新增中英文手册入口、贡献与评审说明、问题和拉取请求模板，以及[无需示例关卡的快速验证](Docs/contributing/testing.md)。

## Earlier work on the 2.0 beta · 早期基础

- The [text language](Docs/Language.md) replaced legacy JSON sound definitions. JSON is still used for requests, scenarios and cues. Editable sounds use `.dsfx`.
- Added live input batches, listener-relative particle grouping and native block capture. The editor includes a factory library, waveform preview and project instances.
- 声音定义迁移到 `.dsfx`。编辑器支持预设试听、波形和项目实例，运行时提供批量输入与粒子分区。请求、测试场景和组合仍使用 JSON。
