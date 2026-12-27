# DreamSFX

[简体中文](README.zh-CN.md) · [Manual](Docs/index.md) · [Quick start](#quick-start) · [Factory presets](Resources/Presets/) · [Contributing](CONTRIBUTING.md) · [Changelog](CHANGELOG.md)

**Sound effects for Unreal Engine 5.8 and coding agents. Author procedural audio in text, integrate recordings and verify how each sound responds in game.**

A `.dsfx` file can describe a two-note menu chime, a piano and music-box duet, or a spell that swells as a player holds a button. Write the notes, signal paths and rules in a text editor, audition them in Unreal, then build a stereo MetaSound Source. A Blueprint can play it and drive the inputs you named in the file.

## Listen to four sound recreations

**A plays the Codex Sound reference. B plays DreamSFX.** Each pair is loudness-matched. Start with the gate and listen between the latch and the final impact.

https://github.com/user-attachments/assets/46282fdc-46a2-40a4-a2d2-9eee9ab4676c

| Start | Play the pair | What to listen for | DreamSFX source |
| --- | --- | --- | --- |
| 0:00 | [Iron gate](Docs/Audio/README.md#iron-gate) | The latch and impact line up closely. The reference has a heavier rolling sound as the gate rises. | [gate.dsfx](Docs/Audio/Foley/gate.dsfx) |
| 0:14.5 | [Engine start](Docs/Audio/README.md#engine-start) | Both rev twice. The synthesized engine runs more smoothly as it settles into idle. | [motor.dsfx](Docs/Audio/Foley/motor.dsfx) |
| 0:25.9 | [Coin drop](Docs/Audio/README.md#coin-drop) | The first metallic ping is close. Listen for softer contact on the last few bounces in B. | [coin.dsfx](Docs/Audio/Foley/coin.dsfx) |
| 0:32.6 | [Air valve](Docs/Audio/README.md#air-valve) | Try to hear the narrow whistle just before the hiss cuts off. | [vent.dsfx](Docs/Audio/Foley/vent.dsfx) |

We measured timing, resonances and energy across frequency bands, then tuned each recipe by ear. DreamSFX generates B from oscillators, seeded noise, filters and envelopes without loading the reference audio. At 48 kHz, DreamSFX Core and UE MetaSound produced identical samples for each recipe.

## Three factory presets

https://github.com/user-attachments/assets/dd77bea1-dd25-407f-92fb-3a4d468d9048

| Start | Play the preset | Try this in the code | Source |
| --- | --- | --- | --- |
| 0:00 | [Treasure chest](Docs/Audio/README.md#treasure-chest) | Follow the high sparks over the sustained chord. | [chestOpen.dsfx](Resources/Presets/Small%20Magic/World/chestOpen.dsfx) |
| 0:04.5 | [Fireball](Docs/Audio/README.md#fireball) | Change `distance` to hear how far the blast travels before it reaches you. | [fireball.dsfx](Resources/Presets/Small%20Magic/Magic/fireball.dsfx) |
| 0:12.2 | [Time stop](Docs/Audio/README.md#time-stop) | Change `rewind` to reshape the reverse pulses. | [timeStop.dsfx](Resources/Presets/Small%20Magic/Time/timeStop.dsfx) |

## Start with a reproducible audition

Send this request to the `dream_sfx` tool, or save it as JSON and pass it to `UnrealEditor-Cmd <project> -run=DreamSFXAgent -Request=<input.json> -Report=<result.json>`. It compares direct and native MetaSound output, renders two takes of the menu sound and reports signal measurements. The audition only writes to Saved.

```json
{"action":"verify","args":{"preset":"confirm"}}
```

Use `find`, `describe` and `check` before editing. Use `build` for a controllable graph or `bake` for a fixed SoundWave. Existing project recordings can use `wrap` for an editable Wave Player. The optional world subsystem manages playback handles and preloads. A cue can combine recordings with live layers, variations, macro controls and a voice budget.

[Agent workflow](Docs/Agent.zh-CN.md) · [MCP setup](Docs/MCP.md) · [DSL reference](Docs/Language.md) · [Scenarios](Docs/Verification.md) · [Runtime API](Docs/Playback.md) · [Layered cues](Docs/Cues.md) (Chinese)

## Drive a sound at runtime

Assign a generated DreamSFX MetaSound Source to an Audio Component with Auto Activate off. In Blueprint, call **Drive DreamSFX** with an array of named values, the authored state such as `idle`, and **Start If Stopped** enabled. A named state sustains playback beyond the preview duration. Leave State empty on later calls to keep the current state. Use Fade Out or Stop when the emitter ends.

For C++, depend on `DreamSFXRuntime` and include [DreamSFXLive.h](Source/DreamSFXRuntime/Public/DreamSFXLive.h). Call `UDreamSFXLive::Drive` on the game thread. The function clamps inputs to the graph's declared ranges and rejects a batch containing an unknown state, unknown name, duplicate or non-finite value. Use `target` curves in the sound program to smooth updates. Aggregate particle activity per emitter and send one batch per update.

Use **Group DreamSFX Particle Events** or [UDreamSFXField::Group](Source/DreamSFXRuntime/Public/DreamSFXField.h) to reduce world-space events into a bounded set of sound sources. Supply energy in joules over a window in seconds, world position in cm, speed in cm/s, kind, material and optional fill or event rate. Close sources retain spatial cells and material identity. At 40% of the listening radius cells coarsen, at 70% they merge into a bed, and at the radius they drop out. The host selects nearby devices first, then reuses audio components for the returned zones. The default budget is five zones over 32 metres.

## What a sound looks like

[Listen to the menu chime · WAV](Docs/Audio/soft-confirm.wav) · [Open its source](Resources/Presets/UI/sine-confirm-soft.dsfx)

```text
sound benchmark.sine_confirm_soft
preview .125 s
tail .09 s
input transposeBy range -12 12 default 0
patch bell { tone=voice.sine(gainDb=-26,voiceLimit=4) }
track chime uses bell {
  tempo 180; velocity .7; gate .7; transpose transposeBy
  C5/32 G5/16
}
output chime.tone
```

The chime plays C5 then G5 on a sine voice. Change `G5` to `E5` for a smaller upward step. To keep the interval and shift both notes, set `transposeBy` on the Audio Component. The same named input can be saved in a text instance for another menu.

## Quick start

If DreamSFX and EightBitMetaSound are already installed in a shared engine, enable them in your project, build its Editor target and continue at step 2. Check the [installation and project layout](Docs/getting-started/project-layout.md) before cloning a second copy.

1. From the root of your UE 5.8 project (the folder containing its `.uproject` file), clone DreamSFX and its synth dependency into sibling folders under `Plugins/`.

   ```sh
   git clone https://github.com/kisspread/DreamSFX.git Plugins/DreamSFX
   git clone https://github.com/kisspread/EightBitMetaSound.git Plugins/EightBitMetaSound
   ```

   EightBitMetaSound supplies the DSP for retro pulse, noise and one-shot sounds. Build your project's Editor target, open it in Unreal Editor and check that **DreamSFX** is enabled under **Edit → Plugins**.

2. Open **Window → DreamSFX Sounds → Factory presets**. Under **UI**, double-click the confirmation sound to hear it and see its waveform. **Preview volume** adjusts your listening level.
3. For a lower variation, select the sound, enter an instance name and click **Create project instance**. Enable the `transposeBy` override, set it to `-5`, then click **Save instance**. To write a new sound, put a UTF-8 `.dsfx` file with its own sound ID under the project's `DSFX/` directory and select **Project sounds**.
4. Click **Build MetaSound asset**. The Source appears under `Content/DreamSFX/Graphs/`. Assign it to an Audio Component and call **Play**. Its canvas shows one **DreamSFX Graph Player** connected to the exposed controls, stereo outputs and completion trigger. Edit the instruments and signal paths in the source text.

## Sounds to try

| Sound | What to listen for | Source |
| --- | --- | --- |
| Retro square wave | `dutyCycle` changes the width of each pulse and the timbre of the note. | [Retro square](Resources/Presets/Retro/retro-square.dsfx) |
| Piano and music box | Both tracks play the same phrase. The piano enters half a second later, seven semitones lower, in a 3.2-second hall. The music box has its own 1.2-second room. | [Lantern duet](Resources/Presets/MusicBox/lantern-duet.dsfx) |
| Day into dusk | Move `worldZ` to crossfade the two pads, or change `airSpeed` to hear the flight wind build. The wind preset is a two-line instance that solos one layer. | [Tour](Resources/Presets/Duskward/Scenes/tour.dsfx) · [Wind instance](Resources/Presets/Duskward/Layers/wind.dsfx) |
| Charged spell | Follow the runes through the fall, shock wave, impact and ringing ears. The 19-second audition drives the same inputs that gameplay can supply. | [Full spell](Resources/Presets/Magic/blastFull.dsfx) |

## Authoring with AI and the command line

Give an AI a sound brief and the nearest factory preset. For this chime, try “keep the first note, lower the second to E5, and leave the volume alone.” Review the change in the `.dsfx` diff. The `DreamSFXGraphAssets` commandlet can compile the result, render a listening WAV and return diagnostics with a file, code and, when available, line and column.

In PowerShell, set `UE_ROOT` to your Unreal Engine installation directory (the folder containing `Engine/`). Run this from the folder containing your `.uproject` to validate and render the chime.

```powershell
$editor = Join-Path $env:UE_ROOT 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
$project = (Get-Item ./*.uproject).FullName
$plugin = Join-Path $PWD 'Plugins/DreamSFX'
if (!(Test-Path -LiteralPath "$plugin/DreamSFX.uplugin")) {
    $plugin = Join-Path $env:UE_ROOT 'Engine/Plugins/Marketplace/DreamSFX'
}
$presets = (Resolve-Path -LiteralPath "$plugin/Resources/Presets").Path
$out = Join-Path $PWD ('Saved/DreamSFX/ReadmeAudition/' + [guid]::NewGuid().ToString('N'))
& $editor $project -run=DreamSFXGraphAssets "-SourceDir=$presets" `
    '-Id=benchmark.sine_confirm_soft' -ValidateOnly "-RenderDir=$out" `
    "-Report=$out/report.json" -unattended -nullrhi -nosound -nop4 -NoDreamMCP
if ($LASTEXITCODE -ne 0) { throw "DreamSFX failed. See $out/report.json" }
Write-Output $out
```

Open the WAV in the directory printed by the command. The JSON report includes the input ranges, duration, peak, RMS and clipped-sample count. The audition is rendered by DreamSFXCore at 48 kHz in stereo. Omit `-ValidateOnly` to also write the MetaSound asset, or omit `-Id` to process the whole source directory.

## Inside the plugin

| Module | Role |
| --- | --- |
| [DreamSFXCore](Source/DreamSFXCore/) | Compiles the DSL, schedules notes and rules, and renders stereo audio. |
| [DreamSFXRuntime](Source/DreamSFXRuntime/) | Manages compiled graphs, live inputs, playback handles, cues and particle grouping. |
| [DreamSFXMetaSound](Source/DreamSFXMetaSound/) | Implements Graph Player and connects UE triggers and parameters to the running sound. |
| [DreamSFXEditor](Source/DreamSFXEditor/) | Provides the workbench, asset builders, commandlets, scenario checks and Dream MCP endpoint. |

DreamSFX **2.0.0 beta** has been built and tested on **Win64 with UE 5.8**.

## Contributing

For a sound bug, share the shortest input timeline that reproduces it. For a preset, tell reviewers when to listen and what should change. For playback changes, explain what happens to existing sounds and saved MetaSound wiring.

[Contribution guide](CONTRIBUTING.md) · [Repository map](Docs/getting-started/project-layout.md) · [Testing](Docs/contributing/testing.md) · [Independent review](Docs/contributing/review.md) · [Agent instructions](AGENTS.md)

[Command-line audition](#authoring-with-ai-and-the-command-line) · [Common diagnostics](Docs/diagnostics/index.md) · [Third-party notices](ThirdPartyNotices.md)
