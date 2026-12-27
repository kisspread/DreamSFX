# Testing a contribution · 贡献者测试指南

[Contributing](../../CONTRIBUTING.md) · [参与贡献](../../CONTRIBUTING.zh-CN.md) · [Independent review · 独立评审](review.md)

Run from the DreamSFX plugin root. Pick checks that exercise the behavior being changed. The first check needs only Python 3.9 or later. The remaining UE examples target PowerShell 7 and a built Win64 Editor with the plugin loaded.

从 DreamSFX 插件根目录执行。根据改动范围选择测试。第一项只需要 Python 3.9 或更新版本。UE 示例使用 PowerShell 7 和已构建的 Win64 编辑器。

## 1. Repository check · 文档和资源

```powershell
python -B Scripts/CheckDreamSFXDocs.py
git diff --check
```

Check local links and headings, fenced JSON examples, factory IDs, scenario references, module names, distribution entries and the tool manifest. No engine, network or test project is required.

这一步可发现链接失效、示例 JSON 错误、预设与目录不一致等问题。它不编译 DSL。新增文件暂存后再用 `git diff --cached --check` 检查空白错误。

## 2. Build and quick check · 构建与试听

Set `UE_ROOT` to the directory containing Engine and `$project` to the full path of a test project. Keep only one copy of each plugin. If C++ changed, rebuild the project's actual Editor target first.

将 `UE_ROOT` 设为包含 Engine 的目录，将 `$project` 设为测试工程的完整文件路径。可从已有的工程根目录执行 `$project = (Get-Item ./*.uproject).FullName`，再回到插件目录。改了 C++ 时先构建宿主的 Editor 目标。

Use the host's build script if it has one. Otherwise, set `$editorTarget` to the Editor target declared in the project's `Source/*Editor.Target.cs`. For example, DreamGroundDemo uses `DreamGroundDemoEditor`. With a UE source installation on Windows, the equivalent command is below.

优先使用宿主工程自带的构建入口。手动构建时，按工程的 `Source/*Editor.Target.cs` 设置 `$editorTarget`。例如 DreamGroundDemo 对应 `DreamGroundDemoEditor`。Windows 源码版引擎可以这样调用。

```powershell
$build = Join-Path $env:UE_ROOT 'Engine/Build/BatchFiles/Build.bat'
& $build $editorTarget Win64 Development "-Project=$project" -WaitMutex -NoHotReloadFromIDE
if ($LASTEXITCODE -ne 0) { throw 'Editor target build failed' }
```

After the build, run the factory check from the plugin root. 构建成功后，在插件根目录运行工厂库检查。

```powershell
pwsh -NoProfile -File ./Scripts/Test-DreamSFXQuick.ps1 -Project $project -EngineRoot $env:UE_ROOT
```

[The runner](../../Scripts/Test-DreamSFXQuick.ps1) checks all factory sources, then runs three [bundled scenarios](../../Resources/Scenarios/). It uses `-NoDreamMCP -nullrhi -nosound`. It compares the reported library size with the local preset count and checks actual audio files, signal metrics, backend agreement and absence of source or asset writes. It does not require DreamGroundDemo or a running MCP server.

脚本在同一个编辑器命令行进程里依次完成四项请求。报告在宿主的 `Saved/DreamSFX/Checks/<本次运行>/report.json`，试听文件位于报告的项目相对路径。即使进程退出码为 0，缺少结果或 WAV 也会判为失败。

| Case | Evidence · 证据 |
|---|---|
| Factory | `validated` matches the number of `.dsfx` files. 当前库为 83 项，包括文本实例。 |
| [confirm](../../Resources/Scenarios/confirm.json) | Two WAVs and `metaComparison.bitIdentical=true`. 原调与低音各有一份试听。 |
| [blast-cancel](../../Resources/Scenarios/blast-cancel.json) | `gatherBus` starts once and `firstCrack` never starts. 取消后主爆声部零次启动。 |
| [blast-impact](../../Resources/Scenarios/blast-impact.json) | `firstCrack` and `roar` each start once. 正常命中时两者各启动一次。 |

## 3. Focused automation · 按模块回归

The following selection needs no project sounds. Use a separate test session. Check the log for every requested test, any skipped branch and the final exit status. Test filters are registered in [Source](../../Source/).

以下用例无需项目声音。在独立测试会话中运行，检查每个测试名和最后的退出状态。需要扩大范围时，按下面的表格选择过滤器和资源。

```powershell
$editor = Join-Path $env:UE_ROOT 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
$names = 'DreamSFX.Runtime.LiveControls', 'DreamSFX.Agent.Verification.Metrics', 'DreamSFX.MCP.Schema'
$tests = $names -join '+'
$folder = Join-Path (Split-Path $project) 'Saved/DreamSFX/Checks'
New-Item -ItemType Directory -Path $folder -Force | Out-Null
$log = Join-Path $folder ("automation-" + [guid]::NewGuid().ToString('N') + ".log")
& $editor $project "-ExecCmds=Automation RunTests $tests;Quit" "-abslog=$log" `
    '-TestExit=Automation Test Queue Empty' -unattended -nullrhi -nosound -nop4 -NoDreamMCP
if ($LASTEXITCODE -ne 0) { throw "UE automation failed. See $log" }
$passed = Select-String -LiteralPath $log -SimpleMatch 'Test Completed. Result={Success}'
foreach ($name in $names) {
    if (!($passed.Line -like "*Path={$name}*")) { throw "Missing success for $name. See $log" }
}
$passed.Line
Write-Output $log
```

| Area · 范围 | Focus · 检查方法 |
|---|---|
| Compiler and DSP · 编译与合成 | `DreamSFX.DSL.Diagnostics`, `DreamSFX.Agent.Render.VoiceSpans`, `DreamSFX.Agent.Verification.Interleave`, `DreamSFX.V2.SignalPath.NativeBlockCapture`. Compare frame counts, samples and end behavior. |
| Runtime · 运行时 | `DreamSFX.Runtime.PlaybackLifecycle` for handle isolation. For `DreamSFX.Runtime.PlaybackDevice` omit `-nosound`, use `-muteaudio -DreamSFXRequireAudio` and check the device was available. |
| Graph refresh · 资产更新 | `DreamSFX.Agent.AssetRefresh` only exercises persistence with `-DreamSFXRefreshProbe`. Use a test project. It creates a temporary graph, saves a manual filter, checks compatible and refused updates, then checks ownership before cleanup. |
| Wave Player · 录音播放器 | `DreamSFX.Agent.Verification.WavePlayer` and `DreamSFX.Runtime.WaveControls` need saved fixture paths. See [verification](../Verification.md) and [playback](../Playback.md). |
| Cues · 多层组合 | `DreamSFX.Runtime.CueContracts` checks structure. With the demo installed, pass `-DreamSFXTestCue=/Game/DreamSFX/Cues/DA_demo_dwater.DA_demo_dwater` for `DreamSFX.Runtime.CueDevice`. |
| Editor · 编辑器 | `DreamSFX.Editor.V2AuditionTransport` needs an audio device and `"-DreamSFXV2Fixtures=$((Resolve-Path ./Resources/Presets).Path)"`. `DreamSFX.V2.CutoverPerformance` expects saved benchmark graphs in the host. |
| MCP · 工具协议 | Run `DreamSFX.MCP` and the [real-client test](../MCP.md#复验本机接线). The Node test starts its own host and writes temporary fixtures. Use a closed test project and a built dream-mcp checkout. |
| Performance · 性能 | [Profile equivalent signals](../Profiling.md). For a native recording comparison in a commandlet use `-AllowCommandletAudio -muteaudio` without `-nosound`. Report first block and steady state separately. |
| Game and Cook · 游戏与打包 | Start PIE with audio enabled. Verify an actual mix and a stop or budget change. Cook the root asset, inspect its dependency list and smoke-test the game if runtime dependencies changed. |

## 4. Interpreting results · 判断覆盖范围

The optional water scenarios use `library=project`. [Cistern](../../Resources/Scenarios/cistern-bed.json) and [Tide](../../Resources/Scenarios/tide-wake.json) require matching project definitions. A standalone plugin installation has no game map or saved benchmark library. A raw count for `DreamSFX.` can include fixture-dependent tests and engine-generated checks.

水池和潮汐测试要在已有对应定义的工程里运行。完整测试列表会随宿主与引擎变化。查看实际执行的用例、报告中的失败区间和跳过记录。编译通过、组件在播放、生成器有信号、主混音有信号分别是不同层次的证据。资产 Cook 成功也只证明这批资产进入了 Cook，打包游戏实际启动另行记录。

For the review, share a short sanitized excerpt. Do not attach the full Saved directory or endpoint discovery files. 提交评审时只贴必要的脱敏结果，保留原始报告供本机复核。
