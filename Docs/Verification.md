# 用时间线验证 DreamSFX

声音接入游戏以后，输入、状态和时间共同决定听到的结果。例如水池的 `level` 默认是 0，作者试听会自动填入 0.65。只验证试听很容易漏掉运行时没有绑定流量的问题。可以把一段确定的操作写成场景，先验证打开、转向和关闭，再对实际混音执行相同的声道与音量断言。

## 先跑一个例子

在已启用 DreamSFX 的工程里，通过 `dream_sfx` 的 `verify` 动作传入 `{"preset":"confirm"}`。也可以在工程根目录用 PowerShell 7 运行下列命令。先将环境变量 `UE_ROOT` 指向包含 Engine 目录的 UE 安装目录。

```powershell
$editor = Join-Path $env:UE_ROOT 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
$project = (Get-Item ./*.uproject).FullName
$run = Join-Path $PWD ('Saved/DreamSFX/Check-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $run | Out-Null
'{"action":"verify","args":{"preset":"confirm"}}' |
    Set-Content -LiteralPath "$run/request.json" -Encoding utf8
& $editor $project -run=DreamSFXAgent "-Request=$run/request.json" `
    "-Report=$run/report.json" -unattended -nullrhi -nosound -nop4 -NoDreamMCP
$r = Get-Content -Raw "$run/report.json" | ConvertFrom-Json
$r.ok
$r.data.render
$r.artifacts
```

检查 `ok`、`diagnostics` 和 `data.render`。路径在 `artifacts` 中，基于工程根目录。一次性的验证结果和 WAV 在 Saved 目录内，运行 `render` 或 `verify` 不会写入 Content。程序化离线渲染可在 `-nosound` 下运行。文件解码和实际设备混音采集需要 UE 初始化音频。

| preset | 需要的声音 | 验证内容 |
|---|---|---|
| [confirm](../Resources/Scenarios/confirm.json) | 内置 `benchmark.sine_confirm_soft` | 自然结束、尾音、双后端和移调前后两份音频 |
| [cistern-bed](../Resources/Scenarios/cistern-bed.json) | DreamGroundDemo 工程 `DSFX/Cistern/CisternBed.dsfx` | 初始静音、左侧水流、持续超过试听时长、右侧水流、关阀后的衰减 |
| [tide-wake](../Resources/Scenarios/tide-wake.json) | DreamGroundDemo 工程 `DSFX/Tide/TideWater.dsfx` | 使用全部八个输入，单独打开尾流并切换左右方向。A 组位于水面，B 组浸没。比较两组 `bandRms.high` 可观察高频衰减 |
| [blast-cancel](../Resources/Scenarios/blast-cancel.json) | 内置 `small_magic.blastfull` | 蓄力后切换至 fade，主爆与耳鸣声部的启动次数为 0 |
| [blast-impact](../Resources/Scenarios/blast-impact.json) | 同上 | 先执行相同的蓄力轨迹，再落下、撞击，主爆与耳鸣声部各启动 1 次 |

省略 `preset` 可直接在 `args` 提供 `id`、`library` 和下文的场景字段。也可以将场景保存为工程内的 UTF-8 JSON 文件，传入 `{"scenario":"DSFX/Checks/water.json"}`。场景文件中接受 `sound` 或 `id` 之一，不能包含嵌套场景。调用时提供的同名字段会整体替换场景中的字段，两个来源的声音 ID 与库必须一致。

## 编写场景

下面的场景让水流从左移到右，再逐渐安静。控制脚本只提交发生变化的量。3.6 秒关阀，4.4 秒测量自然衰减，4.6 秒才截断输出。把测量放在截断前，能防止测试把人工补零当成正确的关阀响应。

```json
{
  "sound": "cistern.bed",
  "library": "project",
  "mode": "live",
  "initialState": "idle",
  "backend": "both",
  "sampleRate": 48000,
  "durationMs": 4800,
  "windowMs": 200,
  "changes": [
    {"ms": 0, "values": {"level": 0, "side": 0}},
    {"ms": 400, "values": {"level": 0.65, "side": -1}},
    {"ms": 2000, "values": {"side": 1}},
    {"ms": 3600, "values": {"level": 0}},
    {"ms": 4600, "stop": true}
  ],
  "expect": [
    {"ms": [0, 350], "silent": true},
    {"ms": [1200, 1900], "leftOverRightDbMin": 6, "minRmsDbfs": -50},
    {"ms": [3000, 3500], "rightOverLeftDbMin": 6, "minRmsDbfs": -50},
    {"ms": [4400, 4580], "maxRmsDbfs": -60},
    {"ms": [4600, 4800], "silent": true}
  ]
}
```

### 模式、时间和数值

| 字段 | 语义 |
|---|---|
| `mode` | 默认 `oneshot`，按作者的试听时间线运行，允许覆盖输入。指定 `live` 时由调用方接管状态和输入，要求 `initialState` 与 `durationMs`。即使只有 idle，也不要根据状态列表自动决定播放模式 |
| `backend` | 默认 `core`。另可选 `metasound` 或 `both`，差异见下节 |
| `sampleRate` | 8,000 到 96,000 Hz 的整数，默认 48,000。若 MetaSound 质量设置强制使用其他采样率，会明确报错 |
| `durationMs` | 最多 150,000 ms，按最接近的帧计，至少 1 帧。单次播放省略此值时一直渲染到实际自然结束。显式时长会截取或以零补足输出 |
| `inputs` | 至多 8 个初始输入，名称与范围见 `describe`。缺省时，单次播放采用试听表达式或默认值，实时接管采用默认值。必须是范围内的有限 JSON 数值，越界会报错。实时游戏的 `Drive` 仍使用限幅规则 |
| `changes` | 至多 4,096 项，按 `ms` 严格递增。相同时间的多个变化写入同一项。时间必须在输出结束前，不能在单次播放自然结束后更新 |
| `windowMs` | 10 到 150,000 ms，输出连续时间窗，最后一窗可较短。最多 512 窗，预算按渲染上限估算，包含默认尾音上限 |
| `compareInputs` | B 组在 A 组的初始值上覆盖指定参数。两组各自从相同的图和初始随机种子开始，后续 `changes` 相同。用于单因素试听和测量，允许预期中的差异 |
| `expectStarts` | 在整个测量期间，1 到 64 个命名声部组的预期累计启动次数。可用名称见 `describe` 返回的 `voiceBanks`。计数对应 Core 的程序声部组，每次启动加一。它不等同于同时在响的声音数，也不按单个振荡器或音符计数 |

每个 `changes` 项可以包含 `values`、`clear` 和 `state`。例如 `{"ms":250,"clear":["level"]}` 会撤销对 level 的覆盖，使单次播放重新跟随试听表达式，或使实时模式恢复默认值。未提及的量保持原值。同一输入不能在同一个时间点同时被设置和清除，也不能同时出现在 `inputs` 与时间零的更新中。实时模式在时间零使用 `initialState`，之后才能提交 `state`。

最后一项可以单独写成 `{"ms":4600,"stop":true}`。它只表示离线信号在指定帧截断，显式时长内的剩余帧补零。要验证淡出，请先提交游戏中会使用的参数或状态变化，测量衰减，最后再截断。此操作不能证明 UE 组件已回收。

### 读取时间线证据

`trace` 同时记录请求时间 `ms`、送到渲染器的 `submittedFrame`，以及程序下一次可取值的 `nextControlFrame`。更新在请求时刻之后的首个可用处理块边界提交，刚好落在边界时立即提交。Core 使用内部量化帧，原生后端及其 Core 对照使用 MetaSound 实际块大小。程序控制时钟还会引入等待，之后的 `target` 平滑也会影响最终听到声音的时间。

例如 48 kHz、25 Hz 控制时钟下，程序每约 40 ms 检查一次输入。晚到的更新不会修改已生成的样本。若前一个值还未被程序读取就被覆盖，结果通过 `supersededInputs` 与 `supersedesBeforeTick` 记录。两次状态更新落到同一个控制 tick 时，验证会失败，以免漏掉状态切换。未读到最后一个更新的请求也会失败，请延长时间线。

### 分窗断言

`expect` 接受 1 到 128 项。每项提供 `ms:[起点, 终点]` 和至少一个条件。区间包含起点，不包含终点，二者按最接近的样本帧取值。允许窗口重叠，检查总长度最多为请求渲染上限的 8 倍。

| 条件 | 单位与含义 |
|---|---|
| `silent` | 两声道所有样本的绝对值均不超过 0.00001 时为 true。预期全程静音时，要求显式的 `silent:true` 窗口覆盖整段输出 |
| `minRmsDbfs`、`maxRmsDbfs` | 两声道全部样本均方根的上下界，范围 −180 到 0 dBFS |
| `minPeakDbfs`、`maxPeakDbfs` | 两声道绝对峰值的上下界，范围 −180 到 0 dBFS |
| `leftOverRightDbMin` 或 `rightOverLeftDbMin` | 指定方向的最小 RMS 电平差，范围 0 到 180 dB。双声道都静音时不通过方向检查 |
| `maxAbsDc` | 两声道各自均值的绝对值中较大者，范围 0 到 1 |
| `minCorrelation`、`maxCorrelation` | 去均值后的左右声道皮尔逊相关系数，范围 −1 到 1。静音或任一声道方差过低时相关性为 null，相关断言不通过 |

实际测量基于量化前的交错浮点 PCM。峰值和 RMS 都用 20 × log10(幅度)，最低显示 −180 dBFS。过载、非有限值及空输出都无法用静音断言绕过。音量与启动次数断言针对 A 组。B 组仍执行信号安全检查和指定的后端对照。需要验证 B 组的独立目标时，单独提交对应输入的验证请求。

`assertions` 列出每个窗口的期望、实测、是否通过和失败项。先看 `firstFailedWindow`，它按最早的音频时间定位，即使原始列表没有按时间排序也如此。声部启动次数看 `voiceStarts` 与 `voiceAssertions`。

### 比较与性能

- `core` 在指定采样率渲染 DreamSFXCore。它不需要声卡或游戏世界。
- `metasound` 生成临时 MetaSound Source，通过真实生成器的完整立体声块与参数发送器播放。用相同输入依次调用 Core 和生成器。Core 提供自然结束的帧数，以便去掉原生最后一块的传输补零。结果记录 `metaComparison`。
- `both` 额外要求两路浮点 PCM 逐位一致。该要求适合同一图的两种后端。输入或音色刻意不同的两组声音使用 `compareInputs`，读取 `alternate`、`comparison`、`audition.wav` 与 `compare.wav`。差值统计使用两组共有的帧区间，时长差另见 `frameDelta`。
- `frames` 是最终输出长度，`renderedFrames` 是截断或补齐前实际取用的帧数。`naturallyFinished`、`endReason`、`truncated` 可用于检查尾音是否被人为截短。原生后端另报 `generatorFinished`。
- `firstActiveFrame` 与 `lastActiveFrame` 均以 0 为第一帧，包含最后一个可听帧。全程静音时二者均为 −1。`silentFrames` 和 `longestSilentFrames` 记录总安静帧数及最长连续安静帧数。
- `bandRms` 用 250 Hz 与 2,000 Hz 两个一阶低通分成低频、两滤波器的差值和高频余量。三个频带有重叠，适合观察同一声音修改前后的趋势，请勿直接相加当作能量占比。
- `performance` 分别给出各渲染器的初始化耗时、首块耗时和稳态完整块的均值、P50、P95 与最大值。临时图构造耗时 `graphBuildMs` 独立列出。`realtimeRatio` 为实测平均每块耗时除以该块对应的音频时长。仅在 `steadyBlocks > 0` 时参考该比值。它是当前进程的离线墙钟测量，排除了文件写入和指标计算，未覆盖真实设备、混音台或跨线程调度的成本。

后台 Core 任务在游戏线程完成源文件检查和编译后，向工作线程传递只读声音程序。每个任务使用独立的运行器，在各个渲染块之间检查取消标志。A/B 任务的进度由两组均分，完成两次渲染后才开始写试听文件。原生 MetaSound 需要在游戏线程建立临时对象。

## 比较实时合成与文件播放

先用 `bake` 把固定声音保存为 SoundWave，再将返回的 `wavePath` 作为 `profile` 的 `wave`。保持声音、输入、时长和采样率一致，使用 `-AllowCommandletAudio -muteaudio` 并去掉 `-nosound`。这样可保留 UE 的音频解码能力，同时静音该测试进程的最终输出。

程序化 MetaSound 和原生 Wave Player 都读取完整的原生块。检查 `data.wavePlayer.pcm16Equivalent` 与 `signalDelta`，确认进入比较的两条信号确实一致。若文件路径的启动更慢，应一并考虑 `prepareMs`、`setupMs`、`firstBlockUs`、存储成本和是否需要运行中修改参数。预热后的稳态开销只能回答持续播放阶段的成本问题。

`peakDeltaFrame` 给出绝对差最大的首个样本帧，`framesOutsidePcm16Tolerance` 表示共有帧中至少一个声道超出 1.6 / 32768 误差的帧数。另列 `maxAbsDeltaBeforeLastFrame` 与 `lastFrameMaxAbsDelta`，用来发现完成事件提前截断尾部的情况。整段 `maxAbsDelta` 始终包含末帧。时长不同时还要检查 `frameDelta`。

播放器的 `frames` 是交付的采样帧数，`transportFrames` 是完整回调占用的帧数。为了检查落到下一块起点的完成事件，性能测试会视需要多读取一个原生块。`probeFrames` 标记额外检查的帧数，这些数据不会进入 WAV 或稳态统计。`postRollPeak` 包括最后一块超出预定长度的余量与额外检查块的峰值。正常的纯补零结果为 0。

自动化测试 `DreamSFX.Agent.Verification.WavePlayer` 可以在新的编辑器进程内检查已保存资产。使用内置确认音生成的 PCM16 立体声 SoundWave、默认播放器和 1,800 Hz 低通播放器。把三者完整的 UE 对象路径分别传给 `-DreamSFXTestWave=`、`-DreamSFXTestPlayer=`、`-DreamSFXTestFilter=`，可加 `-DreamSFXRequireCold` 强制从未载入状态打开。测试先读取播放器引用，再对照 PCM、寻址、循环区间、变调、重启和两声道低通响应。没有对应参数或音频未启用时，日志中会出现 `DSFX_WAVE_PLAYER SKIPPED`，表示这些路径没有经过验证。测试本身不创建和保存资产。

## 排错与复验

| 诊断 | 复查位置 |
|---|---|
| DSFX230 / DSFX231 | 图准备、程序运行、非有限值或缺少完整的立体声帧。核心输出遇到非有限样本时保持播放保护，验证报告同时记录首个问题帧 `nonFiniteFrame` |
| DSFX232 | 全程无声且没有完整静音预期。先检查 live 初始值、状态与试听表达式 |
| DSFX233 | 量化前有样本超出 ±1。即使 WAV 经限幅后可试听，仍需修正增益 |
| DSFX234 | 试听输出目录不可写或文件名已占用 |
| DSFX240 | 时间线、值域、窗口、声部名称或采样率无效 |
| DSFX241 | 原生生成器不能创建、设置不兼容或初始化超时 |
| DSFX242 | 双后端数据、自然结束或传输补零不符 |
| DSFX243 | 窗口或声部启动条件未达成，查看 `firstFailedWindow` 或 `voiceAssertions` |
| DSFX244 | 后台 Core 任务收到取消请求，未返回可烘焙的 PCM |

修改信号时保留原始请求与源文件版本。同一输入在不同后端、采样率、控制时钟或分块条件下可能产生不同的响应时间。要对照两次结果，先核对这些条件。离线结果只能证明到指定环节的信号，游戏中的空间衰减、虚拟化和混音需要在目标关卡另行采集。

自动化测试组为 `DreamSFX.Agent.Verification`，包含输入错误、故障注入、方向断言、显式静音、控制时钟、原生播放、A/B、参数清除和文件防覆盖用例。
