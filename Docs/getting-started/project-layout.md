# Repository and project layout · 仓库与工程目录

[Manual](../index.md) · [中文手册](../zh-CN/index.md) · [Contributing](../../CONTRIBUTING.md) · [参与贡献](../../CONTRIBUTING.zh-CN.md)

## Which repository owns the change? · 修改应放在哪里

| Location | Responsibility · 职责 |
|---|---|
| [DreamSFXCore](../../Source/DreamSFXCore/) | Text parsing, scheduling and DSP. 处理 DSL、时钟与信号。实时渲染使用各自的实例状态。 |
| [DreamSFXRuntime](../../Source/DreamSFXRuntime/) | Compiled graph data, live input batches, spatial grouping, playback handles and cues. 管理游戏中的资产数据、输入、声音分区与生命周期。 |
| [DreamSFXMetaSound](../../Source/DreamSFXMetaSound/) | Graph Player, trigger timing, parameter transport and completion. 负责控制引脚、原生块与完成触发。 |
| [DreamSFXEditor](../../Source/DreamSFXEditor/) | Workbench, commandlets, asset builders, verification and Dream MCP. 负责编辑器交互、生成资产、验证和工具入口。 |
| [Resources](../../Resources/) | Factory presets, search metadata, bundled scenarios and the tool manifest. 可复用的预设、标签、场景和工具声明。 |
| [Scripts](../../Scripts/) · [Docs](../) | Reproducible checks and public guidance. 复验脚本和面向使用者的文档。 |
| [EightBitMetaSound](https://github.com/kisspread/EightBitMetaSound) | Separate synthesis dependency. 复古音色依赖的独立插件，在其自身仓库维护。 |
| [DreamComputeShaderDemo](https://github.com/kisspread/DreamComputeShaderDemo) | Optional host for Cistern and Tide. 关卡如何把流量、介质和镜头位置转换成声音输入，由宿主工程决定。 |

A change to the sound of one level usually belongs in that project. A new DSP node or a fix to stale playback handles belongs in DreamSFX. If a feature touches both, describe the two revisions separately.

只想改变某个关卡的听感时，通常只改项目。增加通用 DSP 节点、修复旧句柄误控新声音等问题，才需要改插件。跨仓库联调时分别记录插件和宿主版本。

## One active installation · 只保留一套生效的安装

For a project install, put DreamSFX and EightBitMetaSound next to each other in the project's Plugins directory. With a shared source engine they can instead live under `Engine/Plugins/Marketplace/`. Check the loaded path before editing. Build the host's Editor target with its matching engine and let UBT write the module manifests.

项目级安装时，两个插件放在工程 Plugins 下。共享引擎安装时，先检查引擎 Marketplace 中已有的仓库，修改加载的那一份。切换安装方式前核对插件来源，避免两个位置同时存在同名插件。用匹配的 UBT 构建宿主，保留生成的 BuildId。

## Consumer project · 使用方工程

```text
MyGame/
  MyGame.uproject
  DSFX/
    AgentCatalog.json
    Definitions/
    Instances/
    Waves/
    Cues/
  Content/DreamSFX/
    Graphs/
    Baked/
    Imported/
    Players/
    Cues/
  Saved/
    DreamMCP/
    DreamSFX/
```

| Editable input · 编辑对象 | Action | Result · 结果 |
|---|---|---|
| UTF-8 `.dsfx` under `DSFX/` | `build` | `/Game/DreamSFX/Graphs` · 带编译程序的 MetaSound |
| Existing definition · 已有母本 | `instance` | Text under `DSFX/Instances`, with the definition copied when necessary · 可编辑文本变体 |
| One finite performance · 固定一遍表演 | `bake` | `/Game/DreamSFX/Baked` · SoundWave，可选播放器 |
| `DSFX/Waves/*.wav` | `import` | `/Game/DreamSFX/Imported` · 导入的 SoundWave，保留源文件 |
| Existing SoundWave · 现有录音 | `wrap` | `/Game/DreamSFX/Players` · 可编辑 Wave Player |
| `DSFX/Cues/*.json` | `compose` | Validation by default. With `validateOnly=false`, creates a data asset in `/Game/DreamSFX/Cues` · 默认只校验 |

`AgentCatalog.json` is optional search metadata. Project `.dsfx` files may sit anywhere under DSFX. Keep each instance and its base definition in the same library. Refer to generated assets by the paths returned by the tool. Include the runtime assets via level references or explicit Cook configuration and check the cooked dependency list.

项目的 `AgentCatalog.json` 只影响检索和说明。声音源码可放在 DSFX 下的其他子目录，实例和母本要在同一库。使用工具返回的资产路径，避免猜测名称编码。依赖字符串动态加载时要显式确认 Cook 能找到根资产及其变体。

Commit editable sources and the assets needed by the game to the owning project. Keep generated binaries, intermediate files, bulk audition exports and `Saved/DreamMCP/sfx.json` local. The discovery file contains credentials.

可编辑输入和游戏需要的资产随所属工程提交。构建缓存、成批试听导出和含认证信息的发现文件留在本机。
