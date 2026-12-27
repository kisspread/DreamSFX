# .dsfx 声效编写速查

声音是 UTF-8 文本。一个文件只写一个定义或一个实例，保存在工程的 `DSFX/` 下。先找相近的预设，读它的输入和用法，再改动单个维度。下列例子可直接保存在 `DSFX/Tutorial/Vent.dsfx`。

```text
sound tutorial.vent
preview 2 s
clock 50 Hz
seed 314159 mulberry32
input flow range 0 1 default 0
input side range -1 1 default 0
audition {
  flow=clamp(time*2,0,1)*clamp((1.7-time)*3,0,1)
  side=clamp(time-1,-1,1)
}
resources { air=buffer.pink(1.2s) }
bus vent {
  noise(buffer=air) -> tone=bandpass(cutoffHz=580,q=.7) -> amp=gain(level=0) -> place=pan(position=0)
}
state idle { tick drive }
rule drive {
  vent.tone:cutoffHz=target(580+1100*flow,.06) at now
  vent.amp:level=target(.32*flow,.05) at now
  vent.place:position=target(side,.08) at now
}
output vent.place
```

这个通风口在离线试听时先增强再减弱，同时从左向右移动。游戏用状态 `idle` 接管时，flow 默认是零，需要送入正值才有风声。停止时先把 flow 降到零，给平滑留时间，再释放组件。不要用试听长度回收实时声源。

## 从最小定义开始

| 语句 | 约束和用途 |
|---|---|
| `sound tutorial.vent` | 第一条声明。ID 使用小写字母、数字、点、短横线或下划线，最多 96 个字符。在同一个库里唯一。工程与预设是两个库 |
| `preview 2 s` | 必填，0 到 120 秒，不含零。表示作者时间线长度 |
| `tail .1 s` | 可选，0 到 30 秒，限制自然衰减时间。实际帧数读渲染报告 |
| `clock 50 Hz` | 每秒执行控制规则的次数，整数 1 到 200。音频采样率独立 |
| `seed 314159 mulberry32` | 可选，32 位无符号种子，可选 lcg32 或 mulberry32，便于重放 |
| `input flow range 0 1 default 0` | 最多八个数值输入。最小值不大于最大值，默认值在范围内。State 和 Loop 是保留名 |
| `output vent.place` | 指向已有的音频输出节点。每个声音恰好一个最终输出 |

换行或分号可结束语句。注释用行首或空白后的 `#`。信号路径和括号内的表达式保持在一条语句中。大括号围起的块可跨多行。不要用多个 `sound` 声明表示同一场景的多个声音，分层组合见 [Cue](Cues.md)。

## 信号、时间与输入

- `resources` 定义可复用噪声缓冲、房间脉冲响应等。写生成资源时长度紧跟单位，例如 `1.2s`。时间线声明则用 `2 s`。
- `bus` 自动启动。箭头 `->` 连接音频，`amp=gain(level=0)` 给节点命名。多条支路汇入同一节点会累加，预留峰值余量。
- `voice bead[4]` 声明四个声部。可在规则里启动声部，或让多个声部共用一条混音路径。声部数量与世界里同时播放的组件数分开计算。
- 节点参数中的表达式不保证持续重算。要求每次游戏输入变化都能听见时，在 `tick` 调用的规则里显式更新目标。例如 `vent.amp:level=target(.32*flow,.05) at now`。右侧第二个参数是以秒计的平滑时间常数。
- `memory` 保存会变化的值。`start` 在一次播放开始时执行。`state` 中 `enter` 只在进入时执行，`tick` 按控制时钟执行。显式声明状态时须包含 `idle`。无状态定义会自动获得同名状态，所以它本身不能决定播放方式。
- `audition` 可以给输入写试听表达式，也可以用 `at 0 gather` 等语句按严格递增的秒数切换已声明状态。进入 Live 后，未手动控制的字段回到 DSL 默认值，试听曲线及试听状态表不再驱动它们。
- `time` 是控制时间，`now` 是当前调度时间。常见表达式有 `min`、`max`、`clamp`、`if`、`sin`、`sqrt`、`floor`、`wrap`、`rand`、`pow` 和 `pick`。例子 `clamp(impact*2,0,1)`。
- 固定包络可写 `line(0,0,.01,.4,.2,0)`，时间和值成对出现。连续输入适合 `target`。事件调度、曲线及复音的更多用法见 [石门](../Resources/Presets/Architecture/stoneGate.dsfx)、[阵风](../Resources/Presets/Nature/noise-wind-gust.dsfx) 和 [蓄力爆炸](../Resources/Presets/Magic/blastFull.dsfx)。

## 保存变体

将以下两行放进同一库的另一个文件，例如 `DSFX/Instances/LeftVent.dsfx`。

```text
instance tutorial.vent_left of tutorial.vent
side = -.65
```

实例只能引用定义，不能引用另一个实例。每个覆盖项只写一次且值在声明范围内。固定 side 会替换该字段原有的试听表达式。另一个实例不受影响。用 `instance` 动作从内置库复制时，工具会一起带入所需的定义。

## 标注使用意图

可选的 `DSFX/AgentCatalog.json` 只供发现与描述。键是精确的声音 ID，实例优先用自身标注，其次用定义的标注。不要在此文件中放信号或触发逻辑。下面的 `spatial` 表示声像由图控制。

```json
{
  "tutorial.vent": {
    "description": "持续通风口，随风量变亮。Ventilation, fan, wind.",
    "mode": "live",
    "initialState": "idle",
    "spatial": "graph",
    "units": {"flow": "normalized", "side": "pan (-1 left, +1 right)"}
  }
}
```

模式使用 `live` 或 `oneshot`，未标注时为 `unknown`。图内 pan 与 UE 的三维衰减不要重复使用。游戏采用厘米和米等不同单位时，先在宿主转换，再提交批次。

## 自动复验

每行是一次调用。第二行覆盖左、右两个稳定时间窗，第三个窗口验证停止输入后的自然衰减。预期静音要显式写入测试。

```jsonl
{"action":"check","args":{"id":"tutorial.vent"}}
{"action":"verify","args":{"id":"tutorial.vent","mode":"live","initialState":"idle","backend":"both","durationMs":3200,"changes":[{"ms":0,"values":{"flow":0.8,"side":-1}},{"ms":1200,"values":{"side":1}},{"ms":2300,"values":{"flow":0}}],"expect":[{"ms":[700,1100],"leftOverRightDbMin":6},{"ms":[1850,2200],"rightOverLeftDbMin":6},{"ms":[3000,3200],"maxRmsDbfs":-60}]}}
```

失败时先看 `diagnostics` 的文件、行、列与错误码。参数范围和可用状态用 `describe` 查询。双后端不一致时看 `metaComparison`，时间窗失败时看 `firstFailedWindow`。[行为测试字段](Verification.md) · [运行时接线](Playback.md)
