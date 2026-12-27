---
name: Bug report · 问题报告
about: Reproduce a problem in a sound, tool, game or packaged build · 复现声音、工具、游戏或打包问题
title: "[Bug] "
---

## What changed? · 预期与实际

What should you hear or see? What happened instead? For audio, identify the channel and time range.
希望听到或看到什么？实际结果如何？声音问题请指出声道和时间段。

## Smallest reproduction · 最小复现

- Preset ID and library, or a shareable `.dsfx` and its base definition · 预设 ID 和库，或可分享的源码与母本
- Exact request or Blueprint steps · 完整请求或蓝图调用顺序
- Mode, state, seed, inputs and their timing · 播放模式、状态、种子、输入及时间点
- First bad version, if known · 首次出现问题的版本（如已知）

## Environment · 环境

Give the UE and plugin versions, platform, host type and sample rate. Say where the issue occurs, such as Core, MetaSound, Wave Player, PIE or a cooked build.
提供 UE 和插件版本、平台、宿主类型、采样率。说明在哪一层可以复现。

## Evidence · 证据

Include the diagnostic code, first failed window or a short log excerpt. Only attach audio you may share. Remove account names, absolute paths, private content and tokens. Never attach `Saved/DreamMCP/sfx.json`.
请附诊断码、首个失败窗口或简短日志。录音须可分享，删去账号、机器路径、私有内容和令牌。不要上传发现文件。
