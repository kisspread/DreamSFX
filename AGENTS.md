# DreamSFX contributor and agent guide

[中文贡献说明](CONTRIBUTING.zh-CN.md) · [Contributing](CONTRIBUTING.md) · [Repository map](Docs/getting-started/project-layout.md) · [Testing](Docs/contributing/testing.md)

## Choose the right repository

DreamSFX is a UE 5.8 plugin. Before editing, locate the copy the host actually loads. It may be in the engine's Marketplace directory or the project's Plugins directory. Keep one active copy. Build the host's Editor target with the matching engine and let UBT produce the module manifests.

- Project sounds go in the host's `DSFX/`. Keep simulation, camera and gameplay mappings in the host.
- Reusable sounds go in [Resources/Presets](Resources/Presets/), with descriptions and authoring intent in [AgentCatalog.json](Resources/AgentCatalog.json).
- Work on the synthesizer dependency in its own EightBitMetaSound repository. Work on cross-plugin routing and client transport in dream-mcp.
- The plugin owns its `dream_sfx` [manifest](Resources/DreamMCP.json), endpoint and commandlets. Keep the action contract and user-facing examples together.

## Author and diagnose

Read the [language guide](Docs/Language.md) and [agent workflow](Docs/Agent.zh-CN.md). Query `find` and `describe` before inventing an ID or input. Check the library, input ranges and any audition expressions. A generated `idle` state is not a playback recommendation.

Use `check` for compilation, `render` for listening and `verify` for expected behavior. A safe first example is `{"action":"verify","args":{"preset":"confirm"}}`. Only request asset creation when the task calls for it. Keep authoring sources and existing graph edits safe. Use [the review exercise](Docs/contributing/review.md) to verify the failure path as well.

## Maintain the plugin

- Keep real-time rendering free of new allocations, synchronous loads, locks and UObject operations. Preserve per-instance state, timing and reproducible seeds.
- Preserve public Blueprint and C++ entry points, diagnostic meanings, asset IDs and the distinction between one-shot, live and loop modes. Explain compatibility and migration when changing them.
- Add a focused regression test. Compare steady cost only after checking signal equivalence. For scene claims, capture the appropriate mix. A commandlet run cannot establish PIE audibility.
- Review source and documentation changes with `python -B Scripts/CheckDreamSFXDocs.py`. With a built test host, run `pwsh -NoProfile -File ./Scripts/Test-DreamSFXQuick.ps1 -Project $project` and the checks relevant to the changed subsystem. Read actual results and record skips.
- Keep credentials, local workspace paths, Saved, caches and bulk media out of commits. Credit third-party materials. Keep publishing and pushing separate from local development.

## 共享安装与联调

在已有引擎级安装的机器上，先核实正在运行的插件路径，再到对应独立仓库修改。不要把同名插件复制进示例工程。Cistern 和 Tide 的水声输入、组合资产和 PIE 脚本在 DreamGroundDemo 宿主中。插件基础验证可在任何满足依赖的已构建测试工程进行。改动跨仓库时分别检查 Git 状态，保留其他人的工作，并在交付时标明实际验证过的版本和未覆盖项。
