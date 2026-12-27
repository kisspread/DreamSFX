# DreamSFX 给 Agent 的接入指南

先确认需要交付的结果。一次提示音只要跟随事件播放。水流或引擎声要持续响应游戏输入。远景环境声可以用一段循环录音，近处再按声源预算叠加实时细节。对应工具为 `dream_sfx`，也可使用相同 JSON 请求运行 `DreamSFXAgent` 命令行。

## 第一次调用

```json
{"action":"verify","args":{"preset":"confirm"}}
```

这会校验随插件安装的菜单确认音，分别从 Core 和 MetaSound 读取音频，比较原始试听和手动控制的第二个版本。打开结果中的 `audition.wav` 和 `compare.wav`。波形图上方青色为左声道，下方橙色为右声道，同图使用相同刻度。试听与验证写在项目的 `Saved/DreamMCP/artifacts/sfx/<本次任务>/`，不修改 Content。

[连接 DreamMCP](MCP.md) · [语言速查](Language.md) · [参数轨迹与窗口断言](Verification.md) · [游戏与蓝图](Playback.md) · [多层声音](Cues.md) · [性能对照与复测](Profiling.md)

## 选用哪种声音

| 游戏需要 | 优先方案 | 需要验证 |
|---|---|---|
| 固定点击、短促冲击，重复多次 | 先试听。需要时用 bake 生成 SoundWave，直接 Play One Shot | 首块、起音、尾音、重复触发、冷加载 |
| 调整已有音效的音高、低通、起点或循环区间 | wrap 现有 SoundWave，在原生 Wave Player 图上工作 | 头尾、循环点、音高范围、玩家位置 |
| 水流、摩擦、转速、冲击随模拟持续变化 | build 生成 DreamSFX 图，Start Live 传初始状态 | 初始输入、平滑时间、暂停、关闭和释放 |
| 高密度场景、同种材质有多个变体 | compose 组合模板，映射少数宏参数，配置优先级和介质 | 单路预算、多路预算、恢复、相同 seed 重放 |
| 密集碰撞和粒子 | 先按监听者筛选设施，聚合到 Field 分区，再更新有限个发声组件 | 被选区域、真实组件数、帧耗时、远处合并 |

**烘焙会固定这一遍表演。** 一段曾受流速驱动的录音仍能改变音量、音高和滤波，但原来的 `flow`、`impact`、`State` 不再驱动内部合成。保留 .dsfx 以便迭代。可在同一 Cue 中让一个高优先级的轻量底声保底，低优先级的细节层按预算加入。游戏中的每帧数值应在本地游戏线程提交。工具协议适合编辑、检测和回放，避免把模拟更新逐帧发给模型。

## 建议的工作次序

1. 用 `find` 搜名称、用途或已知输入名。指定 `library:"waves"` 可查已有 /Game SoundWave。对程序化声音把匹配的库名和 ID 一起传给 `describe`。
2. 读 `recommendedMode`、`initialState`、`inputs`、`voiceBanks` 和 `clockHz`。没有作者标注时 mode 为 unknown。所有预设都有 idle，只有持续接管才需要显式送入状态。若输入有试听表达式，手动送入默认值也可能改变效果。
3. 改一件事再做 A/B。用 `check` 查看诊断码、源文件和行列。单 ID 检查只证明选中的定义和依赖可用。交付前对项目库执行一次 all。
4. 对真实输入写 `verify` 时间线。写明何时应该静音、何时该有冲击、左右哪边更响、取消动作后哪些声部应当保持零次启动。显式 `stop` 之后补零只能证明测试截断。检验自然衰减要看 stop 之前的窗口。
5. 选定目标后再生成资产。一张程序图用 `build`，一段固定声音用 `bake`，已有录音用 `import` 或 `wrap`。组合多层时先 `compose`，确认预检结果再传 `validateOnly:false`。
6. 在 PIE 中用 `inspect` 看受管声源、限幅和预算，用 `capture` 实际测主混音。一个组件处于 Playing 不能证明它真的输出了信号。主混音可能含其他声音，测试前规划好需要隔离的音源。

## 从已有素材生成播放器

下列每行是一条独立请求。导入前先把自己有权使用的录音放到 `DSFX/Waves/`。已有项目 SoundWave 可以跳过导入，选用 find 返回的 wave 路径。

```jsonl
{"action":"find","args":{"library":"waves","query":"/Game/Audio/"}}
{"action":"import","args":{"file":"DSFX/Waves/rain.wav","name":"weather.rain","player":true,"lowpassHz":3000}}
{"action":"wrap","args":{"wave":"/Game/DreamSFX/Imported/SW_weather_drain.SW_weather_drain","variant":"dry"}}
```

- import 接受 8–96 kHz、单或双声道的无压缩 PCM16 WAV，最多 32 MiB。导入保留采样率、通道数和 PCM，不迁移标记、嵌入循环区段或第三方元数据。原 WAV 不变。其他编码可先在 UE 中导入，再用 wrap。
- 包装器输出立体声。原生输入包含 Wave、PitchSemitones、StartSeconds、Loop、LoopStartSeconds 和 LoopDurationSeconds。只有请求 `lowpassHz` 时才加两个低通节点和 LowpassHz。具体可实时修改的字段见 [播放控制](Playback.md)。
- 直接引用原 SoundWave 即可播放普通片段。需要编辑效果时使用返回的 playerPath。复用同一个包装器时不会重新连接已经手动调整的节点。为了保留不同处理链，可另设 variant。
- 已生成的 Wave Player 把完成触发推迟约一个采样点，避免 UE 5.8 在最后一帧清零。真实时长仍以自然完成与实际信号为准。节拍级调度使用原生 MetaSound 触发，不靠游戏计时器估算结束帧。

## 验证、烘焙与性能对照

```jsonl
{"action":"render","args":{"library":"factory","id":"benchmark.sine_confirm_soft","compareInputs":{"transposeBy":-5}}}
{"action":"bake","args":{"library":"factory","id":"benchmark.sine_confirm_soft","variant":"ui","player":true}}
{"action":"profile","args":{"library":"factory","id":"benchmark.sine_confirm_soft","wave":"/Game/DreamSFX/Baked/SW_benchmark_dsine_uconfirm_usoft_vui.SW_benchmark_dsine_uconfirm_usoft_vui"}}
```

每个 bake 产生 16 位立体声 PCM，默认 48 kHz。原始占用约等于帧数 × 4 字节，不含资产、编解码和缓存开销。player 默认关闭。指定 variant 可同时保留不同输入生成的波形。附加 `trimStartMs` 时剪去开头，`loopCrossfadeMs` 用互补余弦权重让尾部过渡到开头，交叠长度须小于剪切后时长的一半。最终长度为原长度减去剪切和交叠的帧数。请求中包含这些处理时，audition.wav 是原始试听，baked.wav 是实际烘焙结果，bakedSignal 单独报告了测量与接缝幅度。循环播放还需对包装图调用 Start Loop。带明显起音、节奏或长尾的素材要亲自听接缝。

profile 的程序化路径和 Wave Player 都读原生音频块。比较路径使用干声版本，忽略包装器中后来添加的效果。没有提供 wave 时只报告程序化结果和预计 PCM 大小。带 wave 时必须能初始化音频，命令行启用 `-AllowCommandletAudio -muteaudio`，不要传 `-nosound`。与播放器比较时临时预取最多 32 MiB 音频块，单列 prepareMs。以播放器为分母的稳态比值只在两边采样对齐、量化误差在限值内、各有至少 5 个完整稳态块时提供。未指定 durationMs 时还检查完整长度、生成器终止和尾块。截取窗口的结果只说明窗口内情况。

每次判断都一起看首次加载、首块、后续 p50/p95、声音长度、可用内存和控制需求。录音在持续播放中可能节约大量计算，极短或首次播放的声音则可能主要花时间在读取和初始化。不要把单个离线生成器的比值当成整体游戏帧率提升。

## 文件和重试

- `factory` 为插件预设，`project` 为工程 DSFX。实例 ID 应唯一。导入或生成时使用返回的 assetPath、wavePath、playerPath 或 cuePath，不自行猜测编码路径。
- `check`、`describe` 和 `render` 不会生成持久资产。生成图保存到 `/Game/DreamSFX/Graphs`。代理更新兼容的声音图只替换嵌入的声音程序，保留已保存的画布。当输入声明或生成文档版本发生不兼容变化时请使用新 ID 或自行在编辑器审阅后重建。正在编辑或有未保存修改的目标会被拒绝。
- `Baked`、`Imported`、`Players` 和 `Cues` 也位于 `/Game/DreamSFX/` 下。可识别且未被手工改写的烘焙 PCM 可重新生成。导入的录音与组合资产内容有变化时用新名称或 ID，防止覆盖。跨多个文件的写入不保证数据库式回滚。发生磁盘错误时检查每一项 writes。
- 关卡或可进入 Cook 的资产应引用运行时需要的声音及组合。仅使用字符串在编辑器中查到资产不能证明已打包。插件只在 Editor 模块处理原始 JSON 和文本，运行时使用已构建的 UE 资产。
- 保存工作时把 DSL、组合 JSON、原始录音及项目所需资产纳入版本管理。临时试听放 Saved。不要把 discovery 文件和认证信息提交进仓库。
