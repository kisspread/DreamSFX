# Contributing to DreamSFX

[简体中文](CONTRIBUTING.zh-CN.md) · [Manual](Docs/index.md) · [Repository map](Docs/getting-started/project-layout.md) · [Testing](Docs/contributing/testing.md) · [Review checklist](Docs/contributing/review.md)

Code, sound presets, reproducible failures and documentation fixes are welcome. The most useful contribution lets a second person hear the problem and verify the change with the same input.

## Pick a starting point

| Change | Where to start | Useful evidence |
|---|---|---|
| Bug fix | Reduce it to one sound and one request. Send a focused fix directly or file a [bug report](.github/ISSUE_TEMPLATE/bug_report.md). | The same assertion before and after the fix, plus a nearby case that still works |
| Preset or timbre | Start with a related [factory sound](Resources/Presets/) and update its [catalog entry](Resources/AgentCatalog.json). | A short A/B with a fixed seed and inputs, listening cues and source credits |
| Syntax, API or playback semantics | Consider a [design proposal](.github/ISSUE_TEMPLATE/proposal.md) before committing to a design. | A minimal call, what currently gets in the way, failure behavior and a migration path |
| Documentation | Follow the instructions from the [home page](README.md). A correction can go straight to review. | Where the reader got stuck and what they should now see |

For example, a water sound might continue after the valve closes. Record the input change and the interval in which the sound should decay. Calling Stop before the measurement would hide the defect. The [cistern scenario](Resources/Scenarios/cistern-bed.json) checks the release before Stop. Running it requires the example project's sound definition.

## From checkout to the first check

1. With a shared engine installation, find the plugin the editor actually loads and work in that repository. See [Quick start](README.md#quick-start) for a new installation. Use UE 5.8, MetaSound and [EightBitMetaSound](https://github.com/kisspread/EightBitMetaSound). Keep one active copy of DreamSFX per project.
2. Work on a focused branch. [Rebuild the host's Editor target](Docs/contributing/testing.md) after changing plugin C++. Documentation edits can start with the static check alone.
3. Run these commands from the plugin root. The second command needs an already built Win64 host. Set `$project` to the full path of its `.uproject` file and `UE_ROOT` to the directory containing Engine.

```powershell
python -B Scripts/CheckDreamSFXDocs.py
pwsh -NoProfile -File ./Scripts/Test-DreamSFXQuick.ps1 -Project $project
```

The quick check uses only bundled sounds and writes audition files and reports under the host's Saved directory. For changes involving recordings, game worlds, endpoints or cooking, choose the relevant [additional tests](Docs/contributing/testing.md). List any checks you could not run.

## Behaviors to protect

- **Real-time audio.** Keep compilation, asset loading, file I/O and UObject work in the appropriate preparation phase. Use preallocated storage in the render loop. Avoid allocations, blocking locks, logging and synchronous loads. Keep mutable DSP state local to each playback.
- **Sounds and assets.** Preserve IDs, input units and defaults, public Blueprint nodes, module names and package paths. Explain the migration when a change affects these contracts. Test that compatible updates preserve user wiring and a rejected edit leaves the previous asset usable.
- **Language and tools.** Preserve diagnostic meanings. Test the code and available source location for invalid input. When changing `dream_sfx`, check the [manifest](Resources/DreamMCP.json), validation, commandlet and returned data together. Document the affected files for write actions.
- **Scene ownership.** Shared synthesis, asset creation and playback belong here. Camera logic, simulation data and gameplay mappings belong in the host. Keep project-specific sounds in the project's `DSFX/` library.

## Send it for review

- Use a behavioral title, for example `fix(runtime): ignore a stale stop after voice reuse`. Separate unrelated formatting or bulk asset saves from the fix.
- Use the [pull request template](.github/PULL_REQUEST_TEMPLATE.md) for motivation, reproduction, actual results, limitations and user impact. Update both language entry points, the relevant guide and the [changelog](CHANGELOG.md) when behavior changes.
- AI assistance is welcome. Say what was assisted, what you inspected and which checks actually ran. Include the tool and model when available. Keep private conversations out of the patch.
- Share only material you can redistribute. Credit recordings, algorithms, presets and test data, and retain [third-party notices](ThirdPartyNotices.md). Remove accounts, workstation paths, tokens and private project data. Avoid full logs, generated caches and bulk renders. In particular, `Saved/DreamMCP/sfx.json` contains local credentials.
