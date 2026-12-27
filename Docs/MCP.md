# 在 Agent 里使用 DreamSFX

`dream_sfx` 把声音检索、离线试听、场景验证、生成 UE 资产和运行时检查放在同一个工具中。建议先运行下面的 `verify`。只要安装了内置预设和场景，就能得到短确认音的 A/B WAV、测量结果和波形图。此调用不写入 Content。

```json
{"action":"verify","args":{"preset":"confirm"}}
```

## 连接到工程

1. 在目标工程启用 DreamSFX 及其依赖，构建 Editor 目标。保留插件的 [能力清单](../Resources/DreamMCP.json)、`Resources/Presets`、`Resources/Scenarios` 和 `Docs`。
2. 用 Node.js 20 或更新版本运行支持协议 1 的 [dream-mcp](https://github.com/TypeDreamMoon/dream-mcp)。下面的客户端配置假定已在本地 dream-mcp 仓库运行过 `npm install` 和 `npm run build`。将 `<dream-mcp>` 和 `<project>` 换成本地仓库与工程目录的绝对路径，并把 `MyGame.uproject` 换成实际文件名。
3. 在客户端确认工具列表中出现了 `dream_sfx`，调用 `{"action":"help"}`。需要查看某动作的完整参数时可用 `{"action":"help","args":{"action":"render"}}`。调用 `{"action":"reference"}` 列出本地文档。这两个内置动作不需要启动 UE。

```json
{
  "mcpServers": {
    "dream": {
      "command": "node",
      "args": ["<dream-mcp>/dist/cli.js"],
      "env": {"DREAM_MCP_PROJECT":"<project>/MyGame.uproject"}
    }
  }
}
```

如果源码引擎的关联标识尚未在本机注册，可先用 `dream_workspace` 的 `add` 指定 `project` 和 `engineRoot`。后者应指向包含 Engine 文件夹的安装根目录。随后检查 `dream_workspace` 的 `status`，确认插件和引擎路径正确。

dream-mcp 优先复用已打开的目标编辑器。工程未打开时，服务可以启动后台宿主。DreamSFX 的离线渲染依赖引擎和生成器，不需要显卡绘制或扬声器。运行时检查和混音采集则要求正在运行的游戏世界。查看 `dream_engine` 的 `status` 可确定服务当前连接的进程。

## 选择动作

指定声音 ID 时 `library` 默认值为 `project`，内置库明确传 `factory`。`find` 默认搜索这两个 .dsfx 库。如果需要查工程内已有的 SoundWave，改用 `library="waves"`，可传名称或 `/Game/` 路径前缀，省略 `mode`。两个 .dsfx 库可能有同名定义，选中后请把库名与 ID 一起传给后续动作。

| 动作 | 使用时机 | 写入范围 |
|---|---|---|
| `find` | 按关键词、库、推荐模式检索候选 | 只读 |
| `describe` | 获取输入范围、单位、状态、时间信息和播放建议 | 只读 |
| `check` | 给出 `id` 检查一项，或用 `all=true` 检查所选库 | 只读 |
| `render` | 试听一次性或实时输入，支持 A/B | Saved 下的试听和报告 |
| `verify` | 用时间窗、启动次数、A/B 或双后端检查响应 | Saved 下的试听和报告 |
| `profile` | 估算离线渲染开销，可用已有 SoundWave 对照 | Saved 下的报告与试听 |
| `instance` | 将已确定的参数保存为项目变体，必要时复制母本 | DSFX 下的项目源码 |
| `build` | 生成或更新可接收实时参数的程序化 MetaSound | Content 下的图资产 |
| `bake` | 将一遍有限声音固化成 SoundWave，按需生成播放器 | Content 下的波形与可选播放器，Saved 下的测量资料 |
| `import` | 将工程内的 PCM16 WAV 导入 UE，按需生成播放器 | Content 下的 SoundWave 与可选播放器，保留源文件 |
| `wrap` | 为项目中的普通 SoundWave 生成 MetaSound 播放器 | Content 下的播放器 |
| `compose` | 检查引用录音和程序化声音的 cue | 默认只校验，明确传 `validateOnly=false` 后才写入 Content |
| `inspect` | 读取游戏世界里的 DreamSFX 播放状态 | 只读 |
| `capture` | 启动、查询或取回 UE 主混音采集 | Saved 下的录音与报告 |

## 从试听到资产

以下各行是独立的调用参数。可以先搜索，再按 ID 描述声音，最后把高低两个版本放在相同条件下比较。

```jsonl
{"action":"find","args":{"query":"菜单确认","mode":"oneshot","limit":5}}
{"action":"describe","args":{"library":"factory","id":"benchmark.sine_confirm_soft"}}
{"action":"check","args":{"library":"factory","id":"benchmark.sine_confirm_soft"}}
{"action":"render","args":{"library":"factory","id":"benchmark.sine_confirm_soft","inputs":{"transposeBy":0},"compareInputs":{"transposeBy":-5},"windowMs":20}}
```

查看报告的 `ok`、`outcome`、`diagnostics` 和 `data`。推荐模式可能为 `unknown`，单凭 `idle` 状态无法判断播放是否应持续。一次性音效通常让状态留空，实时控制需要声明的初始状态、输入和停止条件。离线实时模拟还需给出 `durationMs`。

下面四个示例会写入工程，请根据需要分别选择。保留实时可调声音时用 `build`。声音内容固定时可评估 `bake`，此时演出过程已经定型。把现有声音文件导入 UE 后，也能给 `wrap` 一个已存在的 SoundWave 对象路径。请用返回的资产路径做后续引用。

```jsonl
{"action":"instance","args":{"library":"factory","id":"benchmark.sine_confirm_soft","name":"ui.confirm.low","inputs":{"transposeBy":-5}}}
{"action":"build","args":{"id":"ui.confirm.low"}}
{"action":"bake","args":{"id":"ui.confirm.low","variant":"quiet","player":true,"lowpassHz":9500}}
{"action":"wrap","args":{"wave":"/Game/Audio/Drop.Drop","variant":"muffled","lowpassHz":3500}}
```

`lowpassHz` 范围为 20 至 20000 Hz，作用于生成的播放器。用于 `bake` 时需传 `player=true`。不同变体应给出不同的 `variant`，避免互相覆盖。决定采用实时图还是波形时，应结合场景复音、内存、解码成本和实际设备测量。

## 接入项目录音

已有 SoundWave 时，先用 `find` 查找对象路径。只有本地 WAV 时，把文件放进工程 `DSFX/Waves/` 下。导入支持 8 至 96 kHz、单声道或双声道、未压缩 PCM16 的 RIFF WAV，最大 32 MiB。使用项目相对路径和小写资产 ID，不使用链接或上层目录。`import` 拒绝用不同录音覆盖已有名称。需要低通控制时，设置 `player=true` 并传入 `lowpassHz`。

```jsonl
{"action":"find","args":{"library":"waves","query":"/Game/Audio","limit":8}}
{"action":"import","args":{"file":"DSFX/Waves/drop.wav","name":"water.drop","player":true,"lowpassHz":7200}}
```

环境底噪需要循环时，可以在 `bake` 中使用 `trimStartMs` 去除开头的起音，取值 0 到 120000 毫秒。再用 `loopCrossfadeMs` 在 1 到 2000 毫秒内设置首尾交叠。应根据实际时长选择数值，并试听多次循环。切除起音或融合首尾后，新的录音和原始试听会有预期差异。

## 组合声音

把 cue 描述文件放进工程 `DSFX/Cues/`。每个变体引用已有的 UE 资产。下例是两个候选声音共用一个触发事件的最小结构，请把路径换成 `build` 或 `bake` 返回的对象路径。

```json
{
  "id": "water.impact",
  "layers": [
    {
      "name": "hit",
      "mode": "oneshot",
      "trigger": "hit",
      "variants": ["/Game/Audio/Drop.Drop", "/Game/Audio/Splash.Splash"]
    }
  ]
}
```

先检查定义和引用，确定无误后再显式保存。

```jsonl
{"action":"compose","args":{"file":"DSFX/Cues/impact.json"}}
{"action":"compose","args":{"file":"DSFX/Cues/impact.json","validateOnly":false}}
```

## 测量 Wave Player

`profile` 可以单独测程序化声音。加入 `wave` 后，用同一份输入、采样率和演出时长生成对照。下面的 `wave` 是示例路径，请替换成自己的 `bake` 结果中 `data.wavePath` 的完整值。

```jsonl
{"action":"profile","args":{"id":"ui.confirm.low","wave":"/Game/DreamSFX/Baked/SW_example.SW_example"}}
```

UE 的 Wave Player 需要可用的音频解码器与数据。要用兼容版 dream-mcp 在后台做对照，可在启动服务前设置 `DREAM_MCP_HOST_AUDIO=1`。服务会给新启动的命令行宿主加上 `-AllowCommandletAudio -muteaudio`，新启动的无窗口编辑器使用 `-muteaudio` 取代 `-nosound`。这会保留音频处理并静音输出。已打开的编辑器和宿主的设置保持原样。若旧宿主禁用了音频，请在任务完成后重启该后台宿主，或连接已启用音频的目标编辑器。该开关不会将声音内容发送给客户端。

先检查信号等价性，再比较稳定区间的处理耗时。离线生成器计时没有覆盖场景混音、空间化和流式缓存未命中。短样本或单次结果无法代表整场游戏的预算。

## 验证与采集

`verify` 可接收内联参数、内置 `preset` 或工程相对路径 `scenario`。场景文件须位于 `DSFX/` 内，例如 `DSFX/Tests/water.json`。内置场景名不带 .json 后缀。下列第一个例子检查蓄力取消时主爆有没有被触发。第二个要求项目已有 `cistern.bed` 定义。

```jsonl
{"action":"verify","args":{"preset":"blast-cancel"}}
{"action":"verify","args":{"preset":"cistern-bed"}}
```

检查实际游戏时先在开启音频的编辑器进入 PIE。多个世界时先用 `inspect` 获取 `availableWorlds`，再给每个动作传目标 `world`。发出 start 后，在关卡中执行要验证的操作。录音时长为 1 到 30 秒，默认 5 秒。即使已达到时长，也要在退出 PIE 前用 stop 取回结果。关闭世界会丢弃未取回的录音。

```jsonl
{"action":"inspect","args":{"includeFinished":true}}
{"action":"capture","args":{"op":"start","seconds":4}}
{"action":"capture","args":{"op":"status"}}
{"action":"capture","args":{"op":"stop","windowMs":100,"expect":[{"ms":[100,500],"minRmsDbfs":-60}]}}
```

示例阈值需要按场景调整。采集点是所选世界使用的 UE 音频设备主混音，可能包含同设备上的其他声音。检查单个音效时先隔离其他播放。没有活动世界或音频设备时，请将诊断视为运行条件不足，保留离线验证结果。

## 返回的文件

试听与测量附件保存在工程 `Saved/DreamMCP/artifacts/sfx/<唯一目录>/`。结果的 `artifacts` 记录工程相对路径，可以直接用本地播放器打开 WAV。默认只传声音文件路径。

支持音频附件的 dream-mcp 版本可在服务端设置 `DREAM_MCP_INLINE_AUDIO=1`，随 MCP 结果向兼容客户端发送短 WAV。请只在允许客户端接收声音内容时启用。该选项每次最多检查前 8 个音频附件，单文件最多 2 MiB，累计最多 4 MiB，大小按 Base64 编码前计算。仅支持该工程附件目录内的标准 44 字节头、单或双声道整数 PCM WAV。超限文件、链接路径或不兼容文件仍保留路径。UI 是否提供播放控件取决于客户端。

## 端点维护

- 在 Project Settings → Plugins → DreamSFX 可关闭编辑器端点，重启生效。单次启动传 `-NoDreamMCP` 可强制禁用。普通命令行校验和打包过程不会启动此监听器。
- 协议为 1，路由为 `/dream/sfx`，只监听本机回环地址。优先使用本进程已有的回环监听器。找不到可共享的端口时，默认从 47800 开始尝试最多 16 个端口，再由系统选择可用的临时端口。可用 `-DreamMCPPort=<n>` 指定起始端口。请以发现文件中的实际端口为准。
- 插件在本地 hello 检查成功后发布工程 `Saved/DreamMCP/sfx.json`。该文件含凭据，勿提交或转发。服务优先读取进程环境里的 `DREAM_MCP_TOKEN`，未指定则兼容协议参数或生成随机值。所有请求要求 `X-Dream-Token`，拒绝含 `Origin` 的浏览器请求。
- 后台宿主支持 `-DreamMCPHost` 的无窗口编辑器和 `-run=DreamSFXHost -nullrhi -DreamMCPHost` 的命令行模式。其他插件提供的 Dream 宿主同样可以驱动 DreamSFX。后台宿主响应关闭请求，并监测父进程退出。用户编辑器拒绝远端关闭。
- 除 inspect 和 capture 外，端点以任务形式处理调用。dream-mcp 负责轮询。队列最多容纳 16 个待执行或运行中的任务，按顺序调度。最近最多 48 条终态结果保留 10 分钟，进程重启后失效。单次 HTTP 请求体上限为 1 MiB。
- `render` 与 `verify` 对符合条件的纯 Core 渲染会报告后台进度。任务未开始或正在后台渲染时可请求取消。后台工作线程完成清理后，任务才进入 `cancelled` 终态并让出队列位置。A/B 两遍共享一次落盘决定，开始写文件后会拒绝新的取消请求，并报告最终写入结果。MetaSound 创建与渲染、UE 资产保存仍在游戏线程同步进行，进入同步操作后无法强制中断。
- 需要离线批处理时，可直接使用同一套参数的 `DreamSFXAgent` 命令行。参见 [Agent 工作流](Agent.zh-CN.md)、[声音语言](Language.md)、[场景验证](Verification.md) 和 [运行时播放](Playback.md)。

## 复验本机接线

使用 [TestDreamSFXMCP.mjs](../Scripts/TestDreamSFXMCP.mjs) 时，请选择已构建 Editor 目标且当前关闭的测试工程。先在 dream-mcp 源码仓库运行 `npm install` 和 `npm run build`，确保有本地客户端测试依赖。以下 PowerShell 示例假定 `UE_ROOT` 为引擎根目录、`DREAM_MCP_ROOT` 为已构建的服务端源码目录，`DREAM_SFX_ROOT` 为插件根目录，命令从测试工程根目录运行。

```powershell
$project = (Get-Item ./*.uproject).FullName
node "$env:DREAM_SFX_ROOT/Scripts/TestDreamSFXMCP.mjs" --project "$project" --engine "$env:UE_ROOT" --server "$env:DREAM_MCP_ROOT"
```

脚本会用独立工作区和随机测试 ID 启动一个静音的 `DreamSFXHost`。它会检查认证、真实客户端收到的音频数据、重负载渲染进度和取消、重复构建、录音导入、波形检索、循环裁切以及组合资产。后台无游戏世界时，`inspect` 和 `capture` 应返回明确的拒绝原因。测试会临时写入 DSFX 和 Content，结束时关闭自己的宿主，并根据创建记录、文件标识、修改时间和内容摘要清理自己的测试文件。保留的报告在 `Saved/Experiments/DreamSFXAgent/<测试 ID>/proof.json`，WAV 和测量结果位于报告列出的相对路径。测试不会给已有编辑器改音频设置。
