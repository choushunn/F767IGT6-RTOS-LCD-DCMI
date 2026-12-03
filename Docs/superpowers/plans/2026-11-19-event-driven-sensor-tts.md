# Event-Driven Sensor TTS Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Queue detailed sensor announcements on valid data changes and serialize them through CX-815S with throttling and tilt-alarm priority.

**Architecture:** Keep `TtsReport_Tick()` as the single scheduler entry. Detect sensor events from `seq` plus value changes, store a pending bitmask, query TTS busy state before sending, and emit at most one ordinary report per throttle window.

**Tech Stack:** STM32F767, FreeRTOS, HAL, Modbus RTU, CX-815S GB2312 speech protocol.

**Spec:** `Docs/superpowers/specs/2026-11-19-event-driven-sensor-tts-design.md`

## Global Constraints

- RS485 bus remains 9600-8-N-1.
- TTS remains Modbus address 5 after initialization.
- Sensor polling periods and Modbus slot configuration remain unchanged.
- Normal reports are not sent while TTS reports busy.
- Ordinary reports are separated by at least 15000 ms.
- Offline sensors are not announced.

## Review Focus

- Sensor readings changing every poll must not produce a new report more often than the throttle allows.
- A failed TTS busy/status query must leave the pending report queued.
- Tilt alarm must preempt normal queued messages.
- TTS going offline and returning must not replay stale sensor values as new changes.
- A report write failure must not clear pending state permanently.

---

### Task 1: Add silent TTS busy query

**Files:**
- Modify: `App/sensor/tts_cx815s.h`
- Modify: `App/sensor/tts_cx815s.c`
- Test: hardware serial and pyOCD verification

**Interfaces:**
- Produces: `int Tts_IsBusy(uint8_t *busy);`
- Returns: `0` when the coil read succeeds and `busy` is populated; negative on failure.
- Produces no UART status line.

- [x] **Step 1: Run the existing hardware failing check**

Run the firmware and observe `[tts] raw ... -> no reply` with all RS485 slots at `rx=0`. Expected: the TTS module is offline, so this task cannot yet pass the physical playback check.

- [x] **Step 2: Implement `Tts_IsBusy`**

Declare `int Tts_IsBusy(uint8_t *busy);` in `tts_cx815s.h`. In `tts_cx815s.c`, prefer the manual's `0x0000/3` status read and fall back to direct coil `0x0002/1`; derive busy from the corresponding bit and do not print.

- [x] **Step 3: Rebuild and verify linkage**

Run the Keil build manually. Expected: no unresolved symbol or type warning for `Tts_IsBusy`.

- [ ] **Step 4: Verify on hardware when TTS is connected**

Observe serial logs while a report is playing. Expected: repeated busy queries do not print status lines and normal queue sends wait until the coil reports idle.

### Task 2: Replace periodic rotation with event queue

**Files:**
- Modify: `App/sensor/tts_report.h`
- Modify: `App/sensor/tts_report.c`
- Test: hardware serial, TTS audible output

**Interfaces:**
- Consumes: `int Tts_IsBusy(uint8_t *busy);`
- Keeps: `void TtsReport_Init(void);`
- Keeps: `void TtsReport_Tick(uint8_t tts_online, const WeatherData_t *w, const IncData_t *inc, const WindData_t *wind);`
- Produces: pending-bit state internal to `tts_report.c`.

- [x] **Step 1: Add event thresholds and state**

Replace `TTS_REPORT_PERIOD_MS` with `TTS_REPORT_GAP_MS 15000U` and `TTS_RETRY_MS 2000U`. Add cached last-reported weather, inclination and wind values plus a three-bit pending mask.

- [x] **Step 2: Detect first-online and value-change events**

In `TtsReport_Tick`, compare each sensor's `seq` with its cached sequence. When online and either the sensor was previously offline or its values differ from the last reported snapshot, set its pending bit and update the cached snapshot.

- [x] **Step 3: Implement serialized send selection**

When TTS is online and the 8-second gap has elapsed, call `Tts_IsBusy`. If busy or the query fails, return without clearing pending bits. Otherwise choose alarm first, then weather, inclination and wind.

- [x] **Step 4: Preserve pending on failure**

Clear a pending bit only after `Tts_PlayText` returns zero. On failure, keep it pending, log the failure, and wait `TTS_RETRY_MS` before retrying.

- [x] **Step 5: Keep tilt alarm priority**

Retain the two-sample over-limit confirmation. If confirmed, send the existing detailed alarm text before normal pending events, subject to TTS busy state and alarm repeat period.

- [x] **Step 6: Build**

Run the Keil build manually. Expected: zero errors and no new warnings.

- [ ] **Step 7: Hardware acceptance**

With sensors and TTS connected, verify:

- TTS announces “系统启动” first.
- Each sensor's first valid reading is announced.
- Same values are not repeated inside the 8-second window.
- A value change queues a new detailed report.
- The next report is not sent while TTS is busy.
- A tilt over 8.00 degrees interrupts normal ordering with the detailed alarm.

### Task 3: Document verified behavior

**Files:**
- Modify: `Docs/06.RS485传感器与TTS任务.md`
- Modify: `README.md`

**Interfaces:**
- Consumes: the final constants and verified behavior from Task 2.

- [x] **Step 1: Update the RS485/TTS document**

Describe event triggering, 8-second throttling, busy-state gating, pending retry and tilt priority. Mark anything not yet observed on hardware as unverified.

- [x] **Step 2: Update README behavior**

Replace fixed 15-second rotation wording with the event-driven policy.

- [x] **Step 3: Run diff validation**

Run: `git diff --check -- App/sensor/tts_cx815s.c App/sensor/tts_cx815s.h App/sensor/tts_report.c App/sensor/tts_report.h Docs/06.RS485传感器与TTS任务.md README.md`

Expected: no output.
