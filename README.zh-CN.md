# DreamSFX

[English](README.md) · [使用手册](Docs/zh-CN/index.md) · [快速上手](#快速上手) · [预设库](Resources/Presets/) · [参与贡献](CONTRIBUTING.zh-CN.md) · [更新记录](CHANGELOG.md)

**面向 Agent 的 Unreal Engine 5.8 声效工具。用文本编写程序化声音，接入已有录音，在游戏里验证实际响应。**

一份 `.dsfx` 可以是菜单里两个音符的确认声，可以是钢琴和八音盒的合奏，也可以是按住按钮不断蓄力的法术。用文本编辑器写音符、信号链和触发规则，在 UE 里试听，再生成一个立体声 MetaSound Source。蓝图可以直接播放它，也可以用文件里起的参数名控制它。

## 试听四组声音复刻

**每组先听 A（Codex Sound 参考音），再听 B（DreamSFX 程序合成）。** 两条音轨已匹配响度。建议先听大闸门，留意开锁和撞停之间的声音。

https://github.com/user-attachments/assets/46282fdc-46a2-40a4-a2d2-9eee9ab4676c

| 起点 | 单组试听 | 可以留意的细节 | DreamSFX 源码 |
| --- | --- | --- | --- |
| 0:00 | [大闸门开启](Docs/Audio/README.md#iron-gate) | 开锁和撞停很接近。提升过程中，参考音的滚动声更沉。 | [gate.dsfx](Docs/Audio/Foley/gate.dsfx) |
| 0:14.5 | [汽车引擎启动](Docs/Audio/README.md#engine-start) | 都能听到两次提转。回落到怠速时，合成版更平滑。 | [motor.dsfx](Docs/Audio/Foley/motor.dsfx) |
| 0:25.9 | [硬币落桌](Docs/Audio/README.md#coin-drop) | 第一声金属脆响很像，合成版最后几下弹跳偏软。 | [coin.dsfx](Docs/Audio/Foley/coin.dsfx) |
| 0:32.6 | [气阀泄压](Docs/Audio/README.md#air-valve) | 仔细听关阀前的一瞬，气流里有一丝尖细的哨音。 | [vent.dsfx](Docs/Audio/Foley/vent.dsfx) |

我们先从参考音里测量动作时序、共振频率和各频段的能量变化，再逐条试听调校。播放 B 时，DreamSFX 只使用振荡器、固定种子噪声、滤波器和包络，无需读取参考音频。四份配方均通过 48 kHz 验证，同一配方在 DreamSFX Core 和 UE MetaSound 中的输出逐样本一致。

## 精选三个内置音效

https://github.com/user-attachments/assets/dd77bea1-dd25-407f-92fb-3a4d468d9048

| 起点 | 单独试听 | 读代码时可以试试 | 源码 |
| --- | --- | --- | --- |
| 0:00 | [宝箱开启](Docs/Audio/README.md#treasure-chest) | 找到持续的和弦，再听叠在上面的高音闪烁。 | [chestOpen.dsfx](Resources/Presets/Small%20Magic/World/chestOpen.dsfx) |
| 0:04.5 | [火球](Docs/Audio/README.md#fireball) | 改动 `distance`，听爆炸声到达的时间和强弱如何变化。 | [fireball.dsfx](Resources/Presets/Small%20Magic/Magic/fireball.dsfx) |
| 0:12.2 | [时间停止](Docs/Audio/README.md#time-stop) | 改动 `rewind`，听倒放脉冲怎样变化。 | [timeStop.dsfx](Resources/Presets/Small%20Magic/Time/timeStop.dsfx) |

## 让 Agent 先做一次可复查的试听

用 `dream_sfx` 调用下面的请求，或把它保存成 JSON，交给 `-run=DreamSFXAgent -Request=... -Report=...`。它用 Core 和 MetaSound 分别渲染同一声音，核对两路输出，并给出原版和低音版 WAV、分声道指标与波形。不会写入 Content。

```json
{"action":"verify","args":{"preset":"confirm"}}
```

| 想完成的事 | 推荐入口 |
|---|---|
| 找到合适的声音，了解它需要哪些输入 | [Agent 工作流程](Docs/Agent.zh-CN.md) · [DreamMCP 接入](Docs/MCP.md) |
| 写一份可以由游戏驱动的程序 | [语言速查与通风口示例](Docs/Language.md) |
| 验证方向、时序、静音、取消和重放 | [场景验证](Docs/Verification.md) · [场景 JSON](Resources/Scenarios/) |
| 固定录音、生成可编辑的 Wave Player，控制音量、起点和循环 | [烘焙与录音](Docs/Agent.zh-CN.md#从已有素材生成播放器) · [播放句柄](Docs/Playback.md) |
| 按游戏参数混合程序图和录音，按可用声源预算保留重要层 | [组合声音与蓝图](Docs/Cues.md) |

## 一个声音长什么样

[听这声菜单确认音 · WAV](Docs/Audio/soft-confirm.wav) · [查看预设源码](Resources/Presets/UI/sine-confirm-soft.dsfx)

```text
sound benchmark.sine_confirm_soft
preview .125 s
tail .09 s
input transposeBy range -12 12 default 0
patch bell { tone=voice.sine(gainDb=-26,voiceLimit=4) }
track chime uses bell {
  tempo 180; velocity .7; gate .7; transpose transposeBy
  C5/32 G5/16
}
output chime.tone
```

正弦波先奏 C5，再奏 G5。想让上行的跨度小一点，把 `G5` 改成 `E5` 就能听出区别。想保留音程、把两个音一起移低，可以在音频组件上设置 `transposeBy`。另一个菜单要用低音版，也可以把这个值存进文本实例。

## 让游戏驱动声音

给 Actor 添加一个 Audio Component，指定由 DreamSFX 生成的 MetaSound Source，关闭 Auto Activate。在蓝图中调用 **Drive DreamSFX**，将参数名和值组成数组。第一次填写声音声明的状态名（例如 `idle`），勾选 **Start If Stopped**。状态会持续运行，超过 `preview` 的时长也能接收输入。后续调用把 State 留为 None 即可保持当前状态。结束时调用音频组件的 Fade Out 或 Stop。

在 C++ 模块中依赖 `DreamSFXRuntime`，引入 `DreamSFXLive.h`。以下示例假定声音声明了 `idle` 状态及 `flow`、`impact` 两个输入。

```cpp
FString Error;
if (!UDreamSFXLive::Drive(Audio, {{TEXT("flow"), Flow}, {TEXT("impact"), Impact}},
                          Error, TEXT("idle"), true))
{
    UE_LOG(LogTemp, Warning, TEXT("%s"), *Error);
}
```

调用方在游戏线程提交一批命名参数。数值按各自声明的范围限幅。未知状态、未知输入、重复名称和非有限值会让整批更新失败，并保留之前的参数。未提交的输入沿用原值。在声音程序里用 `target` 控制滑动时间。需要一次性播放时，使用有限时长的声音，保持 State 为空，按事件调用 Play。

| 信号来自 | 建议发送给声音的值 |
| --- | --- |
| DreamComputeShader | 汇总后的流速、冲击能量、单位时间内的入水次数 |
| DreamFX | 由宿主聚合的碰撞次数、法向速度和主碰撞位置 |
| DreamShader | 将宿主用于设置材质的热量、溶解进度等数值同时送给音频组件 |
| DreamGUI | 在按下、松开或滑动回调里发送状态或滑块值 |

接口使用普通 UE 音频组件。后三项是接线示例，具体数值由各自的宿主提供。不要给每个粒子创建音频组件。

## 粒子和连续流的声音分区

蓝图节点 **Group DreamSFX Particle Events** 和 C++ 的 [UDreamSFXField::Group](Source/DreamSFXRuntime/Public/DreamSFXField.h) 接受一批同一时间窗口内的事件。位置用 UE 世界坐标，速度用厘米每秒，能量用焦耳，窗口用秒。另可传入法线、事件率、声音类型、接触介质和容器填充度。GPU 粒子系统应先在设备端汇总，每个区域只提交必要的统计量。

默认监听半径 32 米，最多返回 5 个分区。近处按 90 厘米的格子、类型和介质区分。超过半径的 40% 后按六倍格宽合并，超过 70% 后汇总成一个环境声，达到半径就丢弃。分区按距离衰减后的功率排序，位置和填充度按原始功率加权。宿主可以用 Cell、LOD、Kind 和 Medium 匹配上一帧的音频组件，复用后调用 **Drive DreamSFX**。

每批输入的计算量与传入的事件数相关。大型场景先按玩家位置筛选附近设施，再收集局部事件。Cistern 示例由宿主负责空间索引、分区匹配和范围外停声，组件复用由 DreamSFX 播放服务管理。

## 快速上手

已经在共享引擎中安装了 DreamSFX 和 EightBitMetaSound 时，直接在工程中启用并构建宿主的 Editor 目标。确认加载路径后跳到第 2 步。[查看两种安装位置和目录归属](Docs/getting-started/project-layout.md)。

1. 在自己的 UE 5.8 工程根目录（`.uproject` 所在目录）分别克隆 DreamSFX 和它依赖的合成器，两个插件并排放在 `Plugins/` 下。

   ```sh
   git clone https://github.com/kisspread/DreamSFX.git Plugins/DreamSFX
   git clone https://github.com/kisspread/EightBitMetaSound.git Plugins/EightBitMetaSound
   ```

   EightBitMetaSound 为复古脉冲波、噪声和单发音效提供合成内核。编译当前工程的 Editor 目标，打开 Unreal Editor，在 **Edit → Plugins** 中确认 **DreamSFX** 已启用。

2. 打开 **Window → DreamSFX Sounds → Factory presets**，在 **UI** 分类下双击确认音，听声音、看波形。**Preview volume** 只调节试听音量。
3. 要做低音版，选中确认音，填好实例名，点 **Create project instance**。勾选 `transposeBy`，设为 `-5`，再点 **Save instance**。要从头写声音，就给 UTF-8 的 `.dsfx` 文件取一个唯一的声音 ID，放进工程的 `DSFX/`，然后选 **Project sounds**。
4. 点 **Build MetaSound asset**，到 `Content/DreamSFX/Graphs/` 找到生成的 Source。把它赋给 Audio Component，调用 **Play** 即可。打开资产，画布上能看到一个 **DreamSFX Graph Player**，连着公开参数、立体声输出和播放完成引脚。乐器和效果链在源文本里编辑。

## 可以从哪些声音开始

| 声音 | 值得听的地方 | 源文件 |
| --- | --- | --- |
| 复古方波 | 改 `dutyCycle`，每个周期里的脉冲宽度随之改变，同一个音的音色也会变。 | [复古方波](Resources/Presets/Retro/retro-square.dsfx) |
| 钢琴与八音盒 | 两轨共用一段乐句。钢琴晚半秒进入，低七个半音，走 3.2 秒的大厅混响。八音盒有独立的 1.2 秒小房间。 | [提灯二重奏](Resources/Presets/MusicBox/lantern-duet.dsfx) |
| 从白昼到黄昏 | 改 `worldZ` 听两层铺底音交叉淡入淡出，改 `airSpeed` 听迎面风声增强。单独试听风层的实例只需两行。 | [完整声景](Resources/Presets/Duskward/Scenes/tour.dsfx) · [风层实例](Resources/Presets/Duskward/Layers/wind.dsfx) |
| 蓄力爆炸 | 从符文、下落、冲击波和主爆，一直听到耳鸣。默认试听用 19 秒走完整个过程，游戏也能接管同一组输入。 | [完整法术](Resources/Presets/Magic/blastFull.dsfx) |

## 和 AI 一起写，用命令行试听

把听感要求和最接近的预设交给 AI。拿上面的确认音来说，可以只提一句“保留第一个音，把第二个音降到 E5，音量照旧”，然后直接看 `.dsfx` 的 diff。`DreamSFXGraphAssets` 可以编译这份文本、导出试听 WAV，并在 JSON 报告中给出诊断码、文件路径和可定位的行列号。

在 PowerShell 中把 `UE_ROOT` 环境变量设为引擎安装目录（包含 `Engine/` 的那一层）。从自己工程的 `.uproject` 所在目录执行下面的命令，即可校验并渲染上面的确认音。

```powershell
$editor = Join-Path $env:UE_ROOT 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
$project = (Get-Item ./*.uproject).FullName
$plugin = Join-Path $PWD 'Plugins/DreamSFX'
if (!(Test-Path -LiteralPath "$plugin/DreamSFX.uplugin")) {
    $plugin = Join-Path $env:UE_ROOT 'Engine/Plugins/Marketplace/DreamSFX'
}
$presets = (Resolve-Path -LiteralPath "$plugin/Resources/Presets").Path
$out = Join-Path $PWD ('Saved/DreamSFX/ReadmeAudition/' + [guid]::NewGuid().ToString('N'))
& $editor $project -run=DreamSFXGraphAssets "-SourceDir=$presets" `
    '-Id=benchmark.sine_confirm_soft' -ValidateOnly "-RenderDir=$out" `
    "-Report=$out/report.json" -unattended -nullrhi -nosound -nop4 -NoDreamMCP
if ($LASTEXITCODE -ne 0) { throw "DreamSFX failed. See $out/report.json" }
Write-Output $out
```

到命令输出的本次试听目录中打开 WAV。同目录的 JSON 报告记录了输入范围、时长、峰值、RMS 和过载样本数。试听文件由 DreamSFXCore 以 48 kHz 立体声渲染。去掉 `-ValidateOnly` 会同时写入 MetaSound 资产。去掉 `-Id` 则处理整个源目录。

## 插件结构

| 模块 | 职责 |
| --- | --- |
| [DreamSFXCore](Source/DreamSFXCore/) | 编译 DSL，调度音符和规则，渲染立体声音频。 |
| [DreamSFXRuntime](Source/DreamSFXRuntime/) | 管理编译图、实时输入、播放句柄、组合声音和粒子分区。 |
| [DreamSFXMetaSound](Source/DreamSFXMetaSound/) | 提供 Graph Player，把 UE 的触发器和参数接入正在运行的声音。 |
| [DreamSFXEditor](Source/DreamSFXEditor/) | 提供声音工作台、资产生成、Agent 命令行、场景验证和 Dream MCP 端点。 |

DreamSFX **2.0.0 beta** 已在 **Win64 / UE 5.8** 上编译并运行验证。

## 参与贡献

修复声音问题时，最好带上能复现它的最短输入时间线。提交预设时，告诉评审者从哪一秒开始听、应该听到什么。改播放逻辑时，说明已有声音和用户保存的 MetaSound 接线会怎样。

[贡献指南](CONTRIBUTING.zh-CN.md) · [目录与归属](Docs/getting-started/project-layout.md) · [测试方法](Docs/contributing/testing.md) · [独立评审](Docs/contributing/review.md) · [Agent 协作说明](AGENTS.md)

[命令行试听](#和-ai-一起写用命令行试听) · [常见诊断](Docs/diagnostics/index.md) · [第三方声明](ThirdPartyNotices.md)
