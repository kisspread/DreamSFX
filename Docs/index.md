# DreamSFX manual

[中文手册](zh-CN/index.md) · [Home](../README.md) · [Contributing](../CONTRIBUTING.md) · [Changelog](../CHANGELOG.md)

## Hear a known sound first

After [installation](../README.md#quick-start), open **Window → DreamSFX Sounds → Factory presets → UI**. Double-click the confirmation sound. Compare it with the [reference WAV](Audio/soft-confirm.wav) and read its [source definition](../Resources/Presets/UI/sine-confirm-soft.dsfx).

With Dream MCP, send this to `dream_sfx`. With a built editor, the [quick check](contributing/testing.md) runs the same case without a server.

```json
{"action":"verify","args":{"preset":"confirm"}}
```

At 48 kHz, the current reference ends after 7,680 frames (160 ms). Listen to the original and the lower take. The backend comparison tests the same performance through two render paths. The A/B pair deliberately changes pitch.

## Choose a workflow

| Task | Start here | Next check |
|---|---|---|
| Write or adapt a sound | [Project files](getting-started/project-layout.md) · [Language](Language.md) | Check the ID, inputs and dependencies before building |
| Choose a sound with an agent | [Authoring workflow](Agent.zh-CN.md) · [MCP actions](MCP.md) | Compare candidates with the same inputs and gain |
| Create a playable asset | [Asset paths](getting-started/project-layout.md) · [Bake or wrap](Agent.zh-CN.md) | Use a live graph for changing game inputs or a SoundWave for a fixed take |
| Drive it from gameplay | [Playback and Blueprint](Playback.md) · [Layered cues](Cues.md) | Test concurrent instances, owner cleanup and budget changes |
| Check a reported defect | [Scenarios](Verification.md) · [Common diagnostics](diagnostics/index.md) | Start with the first failed window and the recorded inputs |
| Decide whether to bake | [Profiling](Profiling.md) | Check signal equivalence, first block, steady cost and memory |
| Change the plugin | [Testing](contributing/testing.md) · [Independent review](contributing/review.md) | Report what ran, what failed and what still needs a game world |

The repository map, testing and review guides include English and Chinese. The detailed authoring, tool and audio guides are currently in Simplified Chinese. [Third-party notices](../ThirdPartyNotices.md) document the bundled components.
