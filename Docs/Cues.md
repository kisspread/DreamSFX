# 用 Cue 组合程序化声音与录音

一个水池可以只使用一个 **DreamSFX Cue Component**。低沉的环境声循环播放预录素材，近处的水柱由实时图驱动，碰到水面时才触发水花录音。组件用同一个能量值控制各层，按介质选择声音，按可用预算限制同时播放的层数。

Cue 是 [UDreamSFXCue 数据资产](../Source/DreamSFXRuntime/Public/DreamSFXCue.h)。实际播放由[世界播放服务](Playback.md)负责。一个物体或一个聚合区域通常只需要一个组件。粒子事件先交给 `UDreamSFXField::Group`，不要给每个粒子创建组件。

## 制作和引用

在内容浏览器创建 Data Asset，选择 DreamSFXCue 类，或在项目 `DSFX/Cues/` 下维护 JSON，调用 Agent 的 `compose` 动作。检查请求和创建请求可以分别发送。

```json
{
  "requests": [
    {"action": "compose", "args": {"file": "DSFX/Cues/Water.json"}},
    {"action": "compose", "args": {"file": "DSFX/Cues/Water.json", "validateOnly": false}}
  ]
}
```

动作默认只检查。创建时会读取每个变体，检查已经保存的 UE 声音资产、实际可用的参数和范围。已有同源且内容相同的 Cue 会返回 `unchanged`。同名资产不一致时保留现有内容，需要先核对差异或更改 ID。运行时使用返回的 `cuePath` 对应的数据资产。确保项目引用它，并验证软引用的所有变体及它们的素材依赖进入 Cook。

### DreamGroundDemo 的 Water 示例

项目源文件为 `DSFX/Cues/Water.json`，生成路径为 `/Game/DreamSFX/Cues/DA_demo_dwater.DA_demo_dwater`。两个宏 `energy` 和 `side` 的默认值均为 0.5。以下规则来自这份示例。

| 层 | 方式与优先级 | 输入与用途 |
|---|---|---|
| bed | Loop，100 | 带滤波的 Wave Player。energy 控制增益倍率 0 到 0.75，低通从 620 Hz 变到 4,400 Hz。 |
| jet | Live，30 | 仅匹配 stone，进入 idle，energy 映射到 jet，side 从 0 到 1 映射到声像 −1 到 1。fill 固定为 0.3。 |
| hit | OneShot，10 | 只在显式 splash 事件时从两份水花录音里选一份，按事件当下的 energy 计算增益。 |

这份示例用图内声像。需要引擎定位时，设置层的 Spatial 为 World，并配置声音资产的衰减。World 层跟随 Cue 组件位置。Stereo 层默认关闭组件空间化，适合已经在程序里混合左右声道的声景。

## 接到游戏

1. 给发声的 Actor 加一个 DreamSFX Cue Component，指定需要的空间位置。可在进入场景前用 Preload 预热所有变体。通过 Get Preload State 和 Get Preload Error 检查结果。
2. 调用 **Start DreamSFX Cue**，传入 Cue、首批 Macro Inputs、Medium、Seed 和 Budget。Start 只启动适用的持续层。对同一组件再次调用会重开组合并重置变体序列。
3. 流量变化时调用 **Update DreamSFX Cue**。Macro Inputs 是增量批次，未提到的宏保持原值。每次都要明确传入本次要使用的介质和预算。需要改介质或预算时可以不填宏数组。
4. 确认发生碰撞时调用 **Trigger DreamSFX Cue**，传入 `splash`。事件只尝试一次。后续宏变化不追改已经触发的录音。
5. 用 **Inspect DreamSFX Cue** 查看正在管理的层、变体索引和句柄。将句柄交给世界播放服务的 Inspect，可进一步检查加载、组件状态和实际提交的输入。离开区域时调用 **Stop DreamSFX Cue**，结束预热时调用 Release Preload。

C++ 使用示例。以下四段操作应放在各自的游戏事件中，组件已注册，Water 已加载。

```cpp
#include "DreamSFXCue.h"

// Enter the region.
auto Started = Emitter->Start(Water, {{TEXT("energy"), .5f}}, TEXT("stone"), 771, 3);
if (!Started.bAccepted)
{
    UE_LOG(LogTemp, Warning, TEXT("%s %s"), *Started.Code.ToString(), *Started.Message);
}

// Change the water flow and listener bearing.
Emitter->Update({{TEXT("energy"), .8f}, {TEXT("side"), .25f}}, TEXT("stone"), 3);

// A new impact.
Emitter->Trigger(TEXT("splash"));

// Leave the region.
Emitter->Stop();
Emitter->ReleasePreload();
```

## 参数与失败语义

- 宏必须预先声明，默认值和提交值都在 0 到 1 之间。未知、重复、越界和非有限值会使整个宏批次失败，保留之前的宏、介质、预算和句柄。每个 Cue 至多 16 个宏、32 层，每层 1 到 16 个变体，所有层合计至多 128 个引用。
- 映射采用线性插值。宏为 0 时取 Min，为 1 时取 Max，允许反向。Target 为 Input 时，Input 必须是所有变体都支持的名字。每个输入只能由一个固定值或一条映射写入。固定值和动态输入合计最多 8 个。Gain 与 Pitch 各允许一条映射，结果乘以层的基准值。增益允许为零，音高倍率必须大于零。
- 每个层名必须唯一。Medium 为 None 时匹配所有介质，其他名字按 FName 比较。介质切换会释放不匹配的层。Live 只接受有指定 State 的 DreamSFX 图，Loop 接受原生循环声音或有布尔 Loop 输入的 MetaSound，OneShot 必须有 Trigger 且使用有限声音。普通 SoundWave 可以映射音量和音高，需动态改变滤波或循环区间时使用 Wave Player 包装器。
- Validate 检查结构和已载入的变体，不会为检查阻塞游戏线程。推荐在编辑器完成 compose 校验，或在启动前预热整个 Cue。运行中允许软引用异步加载。请求被接受可能仍处于 Loading。Get Last Result 可以读取后续错误。如果持续层意外结束、加载失败或输入校验失败，组件释放该组合，返回具体原因，避免每帧重复启动失败的声音。
- 预热为每个组件独立持有 UE 加载引用，底层共享包加载。Release Preload 不删除其他组件或世界预热的引用，也不停止已启动的声音。Stop 只释放播放句柄，便于再次进入同一区域。组件注销、销毁或 EndPlay 时释放两者。

## 预算和确定性

预算为 0 至 32，实际可用数还受世界播放服务剩余名额限制。组件只在自己的候选层之间分配，不抢占其他组件。优先级较高的层先播放，相同优先级按资产中的层顺序，重复触发同一层时保留较早实例。已有持续层只要仍入选就保留句柄。预算不足时先释放落选层，再启动新层。释放后恢复的持续层会从头播放，不能保证相位连续。

Water 示例预算为 2 时，石质水池保留 bed 与 jet，splash 会返回 `VoiceBudget`。随后预算恢复到 3 也不会重播那次水花。若希望冲击声优先，可提高 hit 的优先级，让它临时替换较低优先级的持续层。水花自然结束后组件会重新评估可用名额。

Gain 映射恰好为零时，持续层释放名额，恢复正增益后重新启动。需要保持内部相位时，应把强度映射到图输入。例如 Water 的 energy 变为零时，bed 释放，jet 继续运行并收到零输入，由合成程序自行处理水声衰减。已匹配但所有增益都为零的新事件返回 `Muted`。

变体选择使用 Seed、层名和该层的事件序号。预算拒绝和零增益事件仍推进对应的事件序号，避免改变其他事件的随机序列。持续层在同一会话内因降级而重建时保持变体。重放时保持相同层名、变体顺序、种子、介质和触发顺序，才能比较同一版本的结果。

## 验收

`DreamSFX.Runtime.CueContracts` 检查宏批次、输入范围、变体兼容性与确定性。`DreamSFX.Runtime.CueDevice` 需要 DreamGroundDemo 的 Water 示例。给启用音频设备的编辑器传入 `-DreamSFXTestCue=/Game/DreamSFX/Cues/DA_demo_dwater.DA_demo_dwater`。设备用例在独立 Game 世界运行，使用 UI 音频路径让编辑器在未进入 PIE 时也能推进声音。它检查实际组件、参数、介质切换、预算、预热和到期清理。完整场景的音量与听感另需监听或采集游戏混音。
