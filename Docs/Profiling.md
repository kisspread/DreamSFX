# 给声效选择播放路径

比较同一段输出。先冻结一组输入、采样率和版本，把它烘焙成 **未裁切** 的 SoundWave。随后将同一组输入和返回的 wavePath 一起交给 profile。它用普通 DreamSFX MetaSound 和原生 Wave Player 的实际生成器做对照。测量在编辑器进程里离线进行，不含设备缓冲、总线效果、距离衰减、物理计算和渲染线程。

## 在项目中复测

下面的 PowerShell 7 示例会**创建或复用**一份名为 `profile` 的确认音录音。它会生成 Saved 里的试听和测量文件，以及 Content/DreamSFX/Baked 下的一份资产。先设置 UE_ROOT，指向含 Engine 的目录。在项目根目录运行。最后一步的脚本来自 DreamSFX 插件，按实际安装位置调整。

```powershell
$editor = Join-Path $env:UE_ROOT 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
$project = (Get-Item ./*.uproject).FullName
$run = Join-Path $PWD ('Saved/DreamSFX/Bench-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $run | Out-Null
$id = 'benchmark.sine_confirm_soft'
$library = 'factory'
function Invoke-DreamSFXMeasurement($name, $request) {
    $request | ConvertTo-Json -Depth 12 | Set-Content "$run/$name.in.json" -Encoding utf8
    & $editor $project -run=DreamSFXAgent "-Request=$run/$name.in.json" `
        "-Report=$run/$name.json" -AllowCommandletAudio -muteaudio -nullrhi -unattended -nop4 -NoDreamMCP
    if ($LASTEXITCODE) { throw "See $run/$name.json" }
}
Invoke-DreamSFXMeasurement 'bake' @{action='bake';args=@{id=$id;library=$library;variant='profile'}}
$wave = (Get-Content -Raw "$run/bake.json" | ConvertFrom-Json).data.wavePath
$test = @{action='profile';args=@{id=$id;library=$library;wave=$wave}}
Invoke-DreamSFXMeasurement 'profile' @{requests=@($test) * 11}
$script = Join-Path $env:UE_ROOT 'Engine/Plugins/Marketplace/DreamSFX/Scripts/SummarizeProfiles.py'
python $script "$run/summary.json" "$run/profile.json"
```

建议在低干扰环境独立运行。不要用每帧游戏线程开销混合这些结果。比较多个声音时，可以传多份报告给汇总脚本。相同 ID 的请求必须对应同一声音版本、库和录音。脚本跳过各声音的第一遍作为预热，至少需要三遍正式数据。若尾块不完整，累计时间只计首块和完整稳态块。

## 如何读数据

| 字段 | 依据 |
|---|---|
| `render.metaComparison` | Core 与程序化 MetaSound 的帧级一致性 |
| `wavePlayer.signalDelta` | 与 PCM16 播放器的误差、最大误差所在帧、尾帧误差和超限帧数 |
| `wavePlayer.pcm16Equivalent` | 仅在帧数及误差满足条件时为 true。整段比较还会核验录音长度、生成器完成和额外尾块 |
| `setupMs`、`prepareMs` | 图准备、流块预取等开销。不能代表全部冷盘读取或端到端延迟 |
| `firstBlockUs` | 实际生成音频的第一块，不计等待异步构图的空块 |
| `steadyBlocks`、`meanUs`、`p50Us`、`p95Us` | 除首块与尾部不完整块外的回调统计 |
| `realtimeRatio` | 该声源单次回调平均耗时占对应音频时长的比例 |
| `proceduralOverWave` | 相同音频时长下两条路径的稳态成本比。只在信号符合条件且测量足够长时提供 |

profile 会临时保留录音的数据块，测量结束即释放自己的引用。未提供 wave 时仍然能看程序化耗时和预计 PCM 字节数。想测实际启动、流式缓存未命中、虚拟化、场景播放体验时，应另外在目标设备测试。用编辑器首次调用结果推算移动平台收益是不可靠的。

## 一组本机观察

Win64、源码版 UE 5.8.4、Development Editor，48 kHz、立体声、480 帧一块。每个声音 1 次预热和 10 次正式测量。表中耗时为每遍稳态回调均值的中位数，倍率为各遍比值的中位数。三个声音的 33 次测量均通过 PCM16 信号检查。水池和潮汐声音来自 DreamGroundDemo 项目。这里只测固定的作者试听轨迹。

| 声音 | 时长 | 实时合成 | Wave Player | 稳态成本比 | PCM 大小 |
|---|---:|---:|---:|---:|---:|
| 菜单确认 | 0.16 s | 10.17 μs | 2.66 μs | 3.81× | 30 KiB |
| 水池底声 | 3 s | 20.33 μs | 2.66 μs | 7.81× | 562.5 KiB |
| 潮汐 | 8 s | 421.46 μs | 2.60 μs | 162.78× | 1.46 MiB |

确认音第一次运行的首块，程序图约 55 μs，录音约 289 μs。这个案例里，单次播放的首块成本足以抵消不少稳态优势。潮汐的差距很大，但录音无法再用八个输入重新合成水波。近场保留响应能力，远处用可循环的环境层，通常更符合交互需求。以上测量不能折算成整机帧率提升。
