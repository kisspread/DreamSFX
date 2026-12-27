---
name: Design proposal · 设计提案
about: Discuss a sound, API, language or workflow change · 讨论声音、接口、语言或工作流程的改动
title: "[Proposal] "
---

## Problem · 场景

What should a player hear, or what should an author or agent be able to do? Where does the current workflow fall short?
玩家应该听到什么，或创作者与 Agent 想完成什么？现有做法的局限在哪里？

## Smallest example · 最小示例

Show a short `.dsfx`, request, Cue or Blueprint call. Is this project-specific or useful across projects?
给出最小源码、请求、组合或蓝图调用。说明哪些部分属于项目，哪些值得在插件复用。

## Behavior and compatibility · 行为与兼容

Describe inputs and units, timing, owner and stop behavior, existing asset migration and recovery on failure. Mention CPU, memory and Cook impact where relevant.
说明参数和单位、时序、归属与停止条件、旧资产迁移和失败后的处理。适用时写明 CPU、内存和 Cook 影响。

## Acceptance · 怎样验证

Give one expected case and one boundary or failure case, including what to measure or listen for.
给出正常场景和边界或失败场景各一个，写明要测什么、听什么。
