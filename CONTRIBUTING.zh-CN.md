# 参与 DreamSFX 开发

[English](CONTRIBUTING.md) · [中文手册](Docs/zh-CN/index.md) · [目录与归属](Docs/getting-started/project-layout.md) · [测试方法](Docs/contributing/testing.md) · [评审清单](Docs/contributing/review.md)

欢迎贡献代码、声音预设、复现用例和文档。提交时请附上最小的输入示例，让评审者能复现问题、听出差别，再用相同的条件验证修复。

## 不同改动需要哪些材料

| 你想改什么 | 从哪里开始 | 提交时最有用的证据 |
|---|---|---|
| 修复一个错误 | 先用最小的声音和请求复现。可直接提交修复，也可先写[问题报告](.github/ISSUE_TEMPLATE/bug_report.md) | 修复前后的同一条断言，以及相邻行为仍正常的结果 |
| 改善音色或增加预设 | 从 [Resources/Presets](Resources/Presets/) 里找相近的定义，补上[检索信息](Resources/AgentCatalog.json) | 固定 seed 和参数，给出短 A/B、应该听哪一段以及素材来源 |
| 增加语法、公开接口或改变播放行为 | 建议先用[设计提案](.github/ISSUE_TEMPLATE/proposal.md)讨论一个实际场景 | 最小调用、现有方式的局限、失败行为、旧项目怎样迁移 |
| 改善说明 | 从[中文首页](README.zh-CN.md)按文档操作一遍 | 读者在哪里卡住、改完后看到的输出。纯文档修正可以直接送审 |

例如，要修复“水池关阀后一直有声音”，先记录关阀时间和流量，再标出应该安静的时间段。把检查窗口放在 Stop 之前，才能验证声音是否自然衰减。[水池场景](Resources/Scenarios/cistern-bed.json) 展示了这个区别，运行它需要示例工程的声音定义。

## 准备开发环境

1. 已有共享安装时，先确认编辑器实际加载的插件路径，在该 Git 仓库上开发。新安装见[快速上手](README.zh-CN.md#快速上手)。需要 UE 5.8、MetaSound 和 [EightBitMetaSound](https://github.com/kisspread/EightBitMetaSound)。同一工程只使用一份 DreamSFX。
2. 建议在独立分支上一次解决一个问题。改插件 C++ 后，按[测试指南](Docs/contributing/testing.md)构建宿主的 Editor 目标。只改文档时可以先跑下面的静态检查。
3. 从插件根目录执行。第二条命令使用本机已经构建的 Win64 测试工程，`$project` 为完整的 `.uproject` 文件名，`UE_ROOT` 指向包含 Engine 的目录。

```powershell
python -B Scripts/CheckDreamSFXDocs.py
pwsh -NoProfile -File ./Scripts/Test-DreamSFXQuick.ps1 -Project $project
```

快速验证只使用插件自带的声音，试听和报告保存在宿主的 Saved 下。改动涉及录音、游戏世界、网络端点或 Cook 时，再按[改动范围选择测试](Docs/contributing/testing.md)。没有运行的项目请在评审里写清楚。

## 代码兼容与实时音频

- **实时音频**　把编译、资源加载和文件访问放到渲染循环之外。在游戏线程处理 UObject。渲染循环使用预分配的存储，避免分配、阻塞锁、日志和同步加载。不要让不同播放实例共用可变的 DSP 状态。
- **声音和资产**　保留已有 ID、参数的单位和默认值、公开蓝图节点、模块名和包路径。若确实需要改变它们，说明迁移路径。检查兼容更新能否保留手工效果，失败后原资产应仍可使用。
- **语言和工具**　诊断码保持原有含义。错误用例应核对诊断码和报告中可用的行列位置。改动 `dream_sfx` 请求时同时核对[清单](Resources/DreamMCP.json)、校验器、命令行和返回结果。给会写文件的动作标明影响范围。
- **场景归属**　通用合成、资产生成和播放服务放插件。特定关卡的镜头、物理量和玩法映射放宿主。项目专用的声音放在宿主的 `DSFX/` 中。

## 发起评审

- 提交标题描述行为，例如 `fix(runtime): ignore a stale stop after voice reuse`。将无关格式化、批量资产重存和功能改动分开。
- 在[拉取请求模板](.github/PULL_REQUEST_TEMPLATE.md)里说明动机、复现步骤、实际结果、局限和用户可见变化。涉及接口或工作流程时，同步修改两种语言的入口、相关手册和[变更记录](CHANGELOG.md)。
- 可以使用 AI 辅助。请说明工具参与了什么、你检查了哪些改动，以及哪些验证实际运行过。可提供工具和模型名称，不需要附带私有对话。
- 仅提交有权分享的素材。说明录音、算法、预设和测试数据的来源，保留[第三方声明](ThirdPartyNotices.md)。不要把本机账号、绝对路径、令牌、工程私有内容、整份日志、构建缓存或批量试听文件放进补丁。特别注意 `Saved/DreamMCP/sfx.json` 含本机凭据。
