# Independent review · 独立评审

[English contribution guide](../../CONTRIBUTING.md) · [中文贡献指南](../../CONTRIBUTING.zh-CN.md) · [Testing · 测试](testing.md)

## Reproduce the claim · 复现改动

Start with the author's request in a test project. Change one input at a time. Write down the signal you expect, the point at which you observe it and what would falsify the claim. Use the existing factory library for this exercise.

先在测试工程重跑作者的请求，每次只改一个条件。记下期待听到的变化、测量位置和能证明判断有误的反例。下面的操作只使用工厂库。

**1. Positive case · 正例**

```json
{"action":"verify","args":{"preset":"confirm"}}
```

Check `ok`, `data.render.metaComparison.bitIdentical` and the two audio artifacts. The lower take should keep the same length. A matching pair of backends does not establish that the chime suits your game.

检查两条后端路径是否一致，试听原版和低音版，核对时长是否保持。后端一致性无法替代对音色是否适合场景的判断。

**2. Deliberately wrong expectation · 故意写错的预期**

```json
{
  "action": "verify",
  "args": {
    "library": "factory",
    "id": "benchmark.sine_confirm_soft",
    "expect": [{"ms": [0, 120], "silent": true}]
  }
}
```

This request claims the chime is silent while it is playing. Expect `ok=false`, `DSFX243`, a `data.render.firstFailedWindow` starting at frame 0 and an empty `writes` array. When run using the commandlet, this deliberate failure returns 1. If both requests pass, check whether the intended assertions ran.

这里故意要求提示音在发声时保持安静。正确行为是拒绝这条断言，报告从第 0 帧开始的失败区间，且没有项目写入。命令行返回 1 正是预期结果。两条请求如果都成功，应检查实际执行的断言。

## Choose evidence by risk · 根据风险复核

| Change · 改动 | What to verify · 应核对的证据 |
|---|---|
| Timbre · 音色 | Same seed and controls, audible difference at a named time, comparable playback gain. 固定种子与输入，指出听感差异出现的具体时间，避免把更响误当成更好。 |
| DSP · 信号处理 | Compare samples and the end frame at more than one block size. 检查不同块长下的起音、尾音、静音、异常样本与削波。 |
| Live playback · 实时播放 | Stop one of two instances, reuse its slot, then issue a late update. 停掉并复用其中一路，再提交旧句柄，另一路和新声音都不应受影响。 |
| Asset generation · 资产生成 | Check the second build, a saved manual edit and an incompatible change. 重建相同内容应复用，兼容更新保留接线，不兼容更新明确拒绝。 |
| Tooling · 工具 | Check success, rejection, cancellation and reported writes. 对照清单、命令行和真实客户端，核对失败后磁盘状态。 |
| Budget or optimization · 预算与优化 | Compare the same output with warm-up separated from steady state. 降低预算再恢复，检查听到的层、实际活动数和首块开销。 |

## Record the result · 记录结果

Include the revision, engine version, command or request, expected and observed result, and any missing coverage. Keep the contributor's run and the reviewer's run separate. If a test requires an asset or audio device and logs a skip, report the gap.

记录提交、引擎版本、命令或请求、预期与实际结果、未验证项。将原作者和复核者的结果分开写。没有指定资产或设备导致的跳过不能算作已测。
