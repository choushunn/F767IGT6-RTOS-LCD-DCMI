# 吊篮控制解锁 UI Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 增加安全联锁门控、明确的开/闭锁结果页和 30 秒控制授权倒计时。

**Architecture:** 继续使用现有 LVGL 单任务状态机。待机页显示完整状态栏；验证页使用紧凑联锁徽标并通过窄 LTDC 窗口避免显示争用。授权倒计时由独立 LVGL 定时器驱动。

**Tech Stack:** STM32F767IGT6、LVGL v9、FreeRTOS、Keil AC6。

**Spec:** `Docs/superpowers/specs/2026-11-19-control-unlock-ui-design.md`

## Global Constraints

- 保留 `FACE_UI_DEMO_FLOW=1`，不得描述为真实安全检测。
- 风速、倾角、吊篮电源为阻断型联锁；4G、GPS 为通信状态。
- 验证成功后自动进入 30 秒解锁状态，不需要第四次确认点击。
- 进入相机后隐藏完整状态栏和轮播，恢复控制区窄窗口。
- 不自动调用 Keil；最终由用户按 F7 编译。

## Review Focus

- 联锁异常时不得允许开始拍照。
- 解锁倒计时结束后必须恢复锁定状态。
- “重拍”只能出现在确认抓拍状态。
- 状态栏只在等待页显示。
- 30 秒倒计时更新不能引发相机区域闪烁。

---

### Task 1: 安全联锁门控与紧凑徽标

**Files:**
- Modify: `App/lvgl/app_lvgl.c`

**Interfaces:**
- Produces: `SafetyState_t { SAFETY_NORMAL, SAFETY_WARNING, SAFETY_BLOCKED }`
- Produces: `safety_can_start(void) -> uint8_t`
- Produces: `s_interlockBadge`

- [x] **Step 1: 定义联锁状态和演示数据**

演示模式下电源、风速、倾角为正常；真实接入后改为读取传感器结果。

- [x] **Step 2: 在“开始上机”前检查联锁**

联锁阻断时进入拒绝状态，标题显示“安全条件未满足”，不得启动相机。

- [x] **Step 3: 增加验证页联锁徽标**

在状态标题上方显示绿色 `OK 联锁正常`；等待页隐藏该徽标。

### Task 2: 开锁结果与 30 秒倒计时

**Files:**
- Modify: `App/lvgl/app_lvgl.c`
- Modify: `README.md`
- Modify: `Docs/05.高空作业人脸授权UI.md`

**Interfaces:**
- Produces: `s_unlockTimer`
- Produces: `s_unlockSeconds`
- Produces: `unlock_timer_cb(lv_timer_t *timer)`

- [x] **Step 1: 增加锁图标**

在环形进度中央显示程序绘制的开锁/闭锁图形；普通进度时隐藏。

- [x] **Step 2: 实现解锁状态**

验证成功后显示“控制已解锁”，弧值按 30 秒递减，中央显示 `00:30` 至 `00:00`。

- [x] **Step 3: 实现超时锁定**

倒计时到零后停止定时器，显示“授权已锁定”、闭锁图标和“重新验证”按钮。

- [x] **Step 4: 实现主动结束控制**

解锁状态主按钮为“结束控制”；点击后恢复锁定并关闭相机图层。

- [x] **Step 5: 静态验证**

运行 `armclang -fsyntax-only` 和 `git diff --check`，期望无错误。
