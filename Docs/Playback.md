# 用 DreamSFX 管理游戏中的声音

在蓝图中获取当前世界的 **Dream SFX Playback Subsystem**，或在 C++ 模块中依赖 `DreamSFXRuntime` 并包含 [DreamSFXPlaybackSubsystem.h](../Source/DreamSFXRuntime/Public/DreamSFXPlaybackSubsystem.h)。每个 Game / PIE 世界有独立的播放服务。所有调用都在游戏线程上执行。

## 先确定播放方式

| 需要的行为 | 节点 | 传入的资源 | 停止方式 |
|---|---|---|---|
| 菜单提示、碰撞、一次性机关 | Play DreamSFX One Shot | 有限 DreamSFX 图、普通 SoundWave、有限 MetaSound | 走完作者时间线或调用 Stop |
| 流量、冲击或蓄力持续改变 | Start DreamSFX Live | 生成的 DreamSFX MetaSound Source，首批数值和初始状态 | 显式 Stop 或随 Owner 失效 |
| 持续重复录音或作者时间线 | Start DreamSFX Loop | 已启用循环的声音，或提供布尔输入 `Loop` 的 MetaSound | 显式 Stop 或随 Owner 失效 |

One Shot 与 Loop 都保留作者的试听曲线，允许按名字覆盖图输入。Live 由外部状态接管，不再走试听曲线，未覆盖的输入使用定义默认值。同一个 `idle` 名字可能来自自动补齐，不能据此认定声音应持续运行。将启动模式和声音用途写进项目说明。

对普通 Wave 播放一次只需选择 Source。要循环一段有限录音，可先用带 `Loop` 输入的 MetaSound 包装它。服务不会为某一次播放修改共享 SoundWave 的循环设置。Start Loop 只承认资源自己的循环约定或 MetaSound 的布尔输入，无法推断任意作者图内部是否实现无缝循环。每次播放可通过 Set Gain、Set Pitch 改变组件音量和音高。DreamSFX 图支持命名合成参数和状态控制。带 DreamSFX 标记的 Wave Player 包装器也接受一组数值输入。普通录音没有 `flow` 等程序输入。

## 播放烘焙的声音和已有录音

直接播放一份 SoundWave 时，把它放进 Source 即可。需要剪辑起点、调音、变更循环区间或滤波时，选择 DreamSFX 生成的 Wave Player 包装器。Inspect 的 `bWavePlayer` 表示服务已识别这种资源。手动修改包装图后仍需保留控件名字与兼容类型，否则 Update 会拒绝对应批次。

| Values 参数 | 接受的值 | 何时生效 |
|---|---|---|
| PitchSemitones | 限幅到 −24 至 24 半音 | 启动和播放中 |
| StartSeconds | 从 0 到录音结束之前 | 仅启动时，播放中请求会收到 `StartupOnly` |
| LoopStartSeconds | 从 0 开始，至少保留 50 ms，短于 50 ms 的录音从 0 开始 | 仅 Start Loop，可动态更新 |
| LoopDurationSeconds | −1 使用剩余录音，正秒数在 50 ms 至录音长度间限幅，短录音取整段 | 仅 Start Loop，可动态更新 |
| LowpassHz | 限幅到 20 至 20,000 Hz | 仅带滤波器的版本，启动和播放中 |

`Loop` 由播放模式决定。Start Live 需要真正的 DreamSFX 图。Wave Player 的 Clear 会读取当前 MetaSound 页的默认值。具体循环边界由 UE Wave Player 处理，选择的区间应落在录音内。PitchSemitones 控制图中 Wave Player 的读取速度，Set Pitch 控制组件的音高倍率，同时设置会叠加。下例适用于至少 1.25 秒的滤波包装器。

```cpp
FDreamSFXPlayRequest R;
R.Source = FilteredPlayer;
R.Owner = &Owner;
R.Values = {{TEXT("LoopStartSeconds"), .25f},
            {TEXT("LoopDurationSeconds"), 1.f},
            {TEXT("LowpassHz"), 1200.f}};
const auto Playing = SFX->StartLoop(R);
if (Playing.bAccepted)
{
    SFX->Update(Playing.Handle, {{TEXT("PitchSemitones"), -2.f}});
}
```

## 在蓝图中连接

1. 获取世界中的播放子系统。将 **Make Dream SFX Play Request** 接到启动节点。Source、Soft Source、Sound Id 三选一。持续声音或使用 Key 的请求必须提供同世界的 Owner，例如蓝图里的 Self。
2. 给单次音效使用 **Play DreamSFX One Shot**。对持续水声，使用 **Start DreamSFX Live**，State 设为 `idle`，在 Values 中添加 `level` 和 `side`。
3. 拆分返回值，先检查 `bAccepted`，将 Handle 保存为变量。后续在流量变化时调用 **Update DreamSFX**。未填入的数值沿用上次值，State 留空表示保持。输入 Clear 接受要撤销覆盖的参数名。同一名字不能同时提交和清除。
4. 需要暂停时调用 Set Paused。结束使用 **Stop DreamSFX**，例如 Fade Out Seconds = 0.07。若在淡出中重新分配同一发射槽，先对旧句柄调用 Stop 且时长设为 0。这样新旧声音不会同时占用一个槽的预算。
5. 用 Inspect 区分 Loading、Playing、FadingIn、Paused、FadingOut 与终态。用 Code 和 Message 排查失败。播放被接受只说明服务已接单，不能据此判断扬声器已输出声音。

## C++ 示例

调用者持有 `FDreamSFXHandle WaterHandle`。以下示例假设作为 Owner 的 Actor 在当前世界内，`WaterSound` 已经加载，声音声明了 `idle`、`level`、`side`，且以图内声像混合。

```cpp
#include "DreamSFXPlaybackSubsystem.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Sound/SoundBase.h"

FDreamSFXHandle BeginWater(AActor& Owner, USoundBase* WaterSound)
{
    auto* SFX = Owner.GetWorld()->GetSubsystem<UDreamSFXPlaybackSubsystem>();
    if (!SFX) return {};

    FDreamSFXPlayRequest Request;
    Request.Source = WaterSound;
    Request.Owner = &Owner;
    Request.Key = TEXT("WaterBed");
    Request.FadeInSeconds = .028f;
    Request.Gain = .69f;
    Request.Values = {{TEXT("level"), .65f}, {TEXT("side"), -.3f}};
    auto Result = SFX->StartLive(Request, TEXT("idle"));
    if (!Result.bAccepted)
    {
        UE_LOG(LogTemp, Warning, TEXT("%s %s"), *Result.Code.ToString(), *Result.Message);
        return {};
    }
    return Result.Handle;
}
```

在后续游戏事件中，通过同一世界的 `SFX` 使用该句柄。

```cpp
const auto Changed = SFX->Update(WaterHandle, {{TEXT("level"), .35f}});
if (!Changed.bAccepted)
    UE_LOG(LogTemp, Warning, TEXT("%s"), *Changed.Message);

// Restore the authored default for side without changing the current state.
SFX->Update(WaterHandle, {}, NAME_None, {TEXT("side")});
SFX->Stop(WaterHandle, .07f);
```

对异步播放，示例中的 `Request.Source = WaterSound` 可以改为 `Request.SoundId = TEXT("cistern.bed")`，也可改为 `Request.SoftSource = MySoftSound`。字符串 ID 对应 `/Game/DreamSFX/Graphs` 下的生成图。项目必须确保该资源及其依赖进入 Cook，例如在项目持久化资产里保留软引用。单靠运行时字符串无法保证资源被打包。

## 加载和重试

- 资源可用时直接启动。异步启动返回 `Loading`，默认超时为 5 个真实秒，TimeoutSeconds 只约束加载。加载期间用 Stop 取消，之后即使资产进入缓存也不会补播。延迟的点击声音可选择更短的超时。
- 资源未就绪时 Update 可暂存连续数值，同一名字保留最新值，返回 `Queued`。需要图定义才能完成名称和范围检查。请在加载完成后检查 Inspect 的 `Overrides` 和 `LastClamped`。加载期间切换状态或清除覆盖会收到 `LoadPending`，由调用者决定重试或放弃，避免丢掉一次性状态边沿。
- 对已加载图，Update 在触碰组件前验证整个批次。未知状态、未知输入、重复字段、非有限值会使整批失败。超出范围的数值会被限幅。Applied 列出本批实际提交的值，Clamped 列出被限幅前的请求值。若希望每帧直接操作自有组件，可继续使用 [Drive](../Source/DreamSFXRuntime/Public/DreamSFXLive.h)。
- Key 只用于同一 Owner 的在途重试。相同 Key、资源与模式返回 `Existing` 和原句柄，不覆盖当前参数。改变控制值用 Update。换源、切模式或复用淡出中的 Key 时，先停止旧句柄或换一个 Key。省略 Key 时每次启动均独立。
- 可先调用 Preload(SoundId) 或 PreloadAsset(SoftSource)，再次调用查询 Loading、Ready 或 Failed。服务保留资源引用，并尝试初始化尚未注册的 MetaSound。预热不启动发生器，也不承诺长录音的所有流式数据都已驻留。预热按资源路径去重，每个世界最多保留 32 项，超时 30 秒。结束调用 ReleasePreload 或 ReleasePreloadedAsset。它们释放世界级预热引用，不影响已启动的组件。重试失败的预热前先释放旧项。

## 身份、空间与预算

每个 Handle 由 WorldId、Slot、Generation 构成。组件可以重用，播放身份不会重用。跨世界、旧代次或淡出中的更新返回 `StaleHandle`。对仍保留在终态记录中的已结束句柄重复 Stop 会返回 `AlreadyEnded`。不要跨 PIE 保存句柄，也不要缓存 C++ GetComponent 借出的对象。直接修改借出的组件会绕过服务记录和状态检查。

暂停菜单或编辑器音频测试需要在游戏暂停时继续播放，可以显式开启 `bUISound`。它与声像策略相互独立。普通游戏声音默认关闭此项，淡出的超时计时采用随游戏暂停的音频时钟。

空间模式默认 Stereo，关闭 UE 组件的空间化。图内已经计算声像和衰减时沿用此模式。使用 UE 定位时选择 World，设置世界坐标 Location，可在 Attenuation 指定衰减资产，或沿用声音资源自己的设置。跟随移动源时调用 Set Location。Owner 限定声音生命周期，不会自动建立空间附着，也不会把管理组件挂到指定 Actor 上。UE 按拥有者的并发规则需要单独核实，不能把服务 Key 当作 UE 并发组。

Set Budgets 的两个参数相互独立，取值均为 0 至 256。默认同时占用上限为 32，包括加载、暂停、虚拟化和淡出。超限新请求返回 `VoiceBudget`。下调上限不会抢占已经播放的声音，宿主应主动撤销超额声源。默认空闲保留数为 8，包括等待 UE 确认停止的组件。服务不把仍有旧完成通知的组件交给新句柄，若必须立刻换源，会先注销待确认的旧组件再申请独立组件。

Get Stats 的 Active 统计活动组件。Paused、Virtualized、FadingOut 是它的子集，不能重复相加。Loading 尚未占用组件。Registered 是受管组件的当前数量，ComponentsCreated 和 ComponentsReused 为累计数。图内复音、空间分区和 UE 自身的并发规则另行管理。

## 检查和测试

List Playbacks 可包括最近 64 条终态。Get Events Since 返回最多 256 条有序事件，把上次看到的最后一个 Sequence 传回即可增量读取。若第一条序号已跳过预期值，应重新查询当前状态。事件记录生命周期变化，不逐帧保存所有输入。

`EngineFinished` 表示收到了 UE 完成通知，无法据此区分自然结束与并发抢占。明确主动停止记录 `Stopped`，取消加载记录 `Cancelled`，Owner 失效记录 `OwnerEnded`，启动未确认记录 `StartUnconfirmed`。这些都是组件级证据。验证实际电平、声像、衰减和总线效果仍需采集目标混音。

RunTests 过滤器 `DreamSFX.Runtime` 覆盖已有的 LiveControls 和 ParticleField，以及新增的 PlaybackControls、PlaybackLifecycle、PlaybackDevice 和 WaveControls。使用 `-nosound` 时设备部分可能被跳过。实机回归应去掉 `-nosound`，加入 `-DreamSFXRequireAudio`，使缺少音频设备成为明确失败。测试在临时 Game 世界创建静音缓冲。编辑器未进入 PIE 时只推进 UI 声音，测试通过 UI 音频路径验证淡出的完成通知。若工程包含 `cistern.bed` 还会触发真实生成图并验证实时参数。提供 `-DreamSFXTestWave=`、`-DreamSFXTestPlayer=`、`-DreamSFXTestFilter=` 的已保存资产对象路径可运行 WaveControls，包括启动与运行中修改参数、还原默认值、错误回滚、干湿版本差异和循环隔离。
