#include "app_lvgl.h"

#include "app_config.h"
#include "camera/app_camera.h"
#include "display_config.h"
#include "sensor/app_sensor.h"
#include "sensor/tts_report.h"
#include "touch/touch_detect.h"
#include "uart/app_uart.h"

#include "FreeRTOS.h"
#include "task.h"

#include "lvgl.h"
#include "lv_port_disp.h"
#include "lv_port_indev.h"

LV_FONT_DECLARE(app_font_cn_14);
LV_FONT_DECLARE(app_font_cn_24);

#define APP_UI_W               DISPLAY_UI_W
#define APP_UI_H               DISPLAY_UI_H

#define UI_COLOR_BG            0x0B0E11
#define UI_COLOR_SURFACE       0x171C22
#define UI_COLOR_SURFACE_2     0x20262E
#define UI_COLOR_TEXT          0xE5E9EF
#define UI_COLOR_MUTED         0x87929F
#define UI_COLOR_SAFETY        0xF2C94C
#define UI_COLOR_OK            0x18C29C
#define UI_COLOR_DANGER        0xE34D59

/* UI-review flow only. Set to 0 when face-recognition results are connected. */
#define FACE_UI_DEMO_FLOW      1U
#define UNLOCK_SECONDS         30U

typedef enum
{
  FACE_UI_IDLE = 0,
  FACE_UI_PREVIEW,
  FACE_UI_PHOTO_READY,
  FACE_UI_SCANNING,
  FACE_UI_VERIFIED,
  FACE_UI_REJECTED,
  FACE_UI_EXPIRED
} FaceUiState_t;

typedef enum
{
  SAFETY_NORMAL = 0,
  SAFETY_WARNING,
  SAFETY_BLOCKED
} SafetyState_t;

static lv_obj_t *s_previewArea;
static lv_obj_t *s_adViewport;
static lv_obj_t *s_adTrack;
static lv_obj_t *s_statusBar;
static lv_obj_t *s_stateTitle;
static lv_obj_t *s_progressArc;
static lv_obj_t *s_progressValue;
static lv_obj_t *s_lockIcon;
static lv_obj_t *s_lockBody;
static lv_obj_t *s_lockShackle;
static lv_obj_t *s_lockKeyhole;
static lv_obj_t *s_unlockCountdown;
static lv_obj_t *s_interlockBadge;
static lv_obj_t *s_interlockDot;
static lv_obj_t *s_interlockLabel;
static lv_obj_t *s_windValue;
static lv_obj_t *s_tiltValue;
static lv_obj_t *s_weatherReadout;
static lv_obj_t *s_stepLabel[3];
static lv_obj_t *s_stepDot[3];
static lv_obj_t *s_stepLine[2];
static lv_obj_t *s_actionButton;
static lv_obj_t *s_actionLabel;
static lv_obj_t *s_retakeButton;
static lv_obj_t *s_retakeLabel;
static lv_obj_t *s_deviceError;

static lv_obj_t *s_splashRoot;
static lv_obj_t *s_splashBar;
static lv_obj_t *s_splashPct;
static lv_obj_t *s_splashHint;

static lv_timer_t *s_faceTimer;
static lv_timer_t *s_cameraTimer;
static lv_timer_t *s_unlockTimer;
static FaceUiState_t s_faceState = FACE_UI_IDLE;
static SafetyState_t s_safetyState = SAFETY_BLOCKED;
static uint8_t s_scanProgress;
static uint8_t s_unlockSeconds;

static lv_obj_t *create_label(lv_obj_t *parent,
                              const char *text,
                              const lv_font_t *font,
                              uint32_t color);
static void apply_face_state(FaceUiState_t state);
static void app_lvgl_ui_create(void);

static uint32_t app_lvgl_tick_get_ms(void)
{
  return (uint32_t)xTaskGetTickCount();
}

static void set_text_color(lv_obj_t *obj, uint32_t color)
{
  lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
}

static void set_action_button(const char *text,
                              uint32_t background,
                              uint32_t foreground,
                              uint8_t disabled)
{
  lv_label_set_text(s_actionLabel, text);
  lv_obj_set_style_bg_color(s_actionButton, lv_color_hex(background), 0);
  lv_obj_set_style_border_width(s_actionButton, 0, 0);
  set_text_color(s_actionLabel, foreground);

  if (disabled != 0U)
  {
    lv_obj_add_state(s_actionButton, LV_STATE_DISABLED);
  }
  else
  {
    lv_obj_remove_state(s_actionButton, LV_STATE_DISABLED);
  }
}

static void set_progress(uint8_t progress, uint32_t color, const char *text)
{
  s_scanProgress = progress;
  lv_arc_set_value(s_progressArc, (int32_t)progress);
  lv_obj_set_style_arc_color(s_progressArc,
                             lv_color_hex(color),
                             LV_PART_INDICATOR);
  lv_label_set_text(s_progressValue, text);
}

static void stop_unlock_timer(void)
{
  if (s_unlockTimer != NULL)
  {
    lv_timer_delete(s_unlockTimer);
    s_unlockTimer = NULL;
  }
}

static uint8_t safety_can_start(void)
{
#if APP_SAFETY_ALLOW_WITHOUT_HARDWARE
  return 1U;
#else
  return (s_safetyState == SAFETY_BLOCKED) ? 0U : 1U;
#endif
}

static void set_lock_visual(uint8_t unlocked, uint32_t color)
{
  lv_obj_set_style_bg_color(s_lockBody, lv_color_hex(color), 0);
  lv_obj_set_style_border_color(s_lockShackle, lv_color_hex(color), 0);
  lv_obj_set_style_bg_color(s_lockKeyhole, lv_color_hex(UI_COLOR_BG), 0);
  lv_obj_set_x(s_lockShackle, (unlocked != 0U) ? 22 : 13);
  lv_obj_set_y(s_lockShackle, (unlocked != 0U) ? 0 : 2);
}

static void update_interlock_badge(void)
{
  uint32_t color;
  const char *text;

  if (s_safetyState == SAFETY_BLOCKED)
  {
    color = UI_COLOR_DANGER;
    text = "联锁异常";
  }
  else if (s_safetyState == SAFETY_WARNING)
  {
    color = UI_COLOR_SAFETY;
    text = "联锁注意";
  }
  else
  {
    color = UI_COLOR_OK;
    text = "联锁正常";
  }

  lv_obj_set_style_bg_color(s_interlockDot, lv_color_hex(color), 0);
  set_text_color(s_interlockLabel, color);
  lv_label_set_text(s_interlockLabel, text);
}

static void format_fixed(char *buffer,
                         uint32_t size,
                         int32_t value,
                         uint8_t decimals)
{
  uint32_t magnitude = (value < 0) ? (uint32_t)(-value) : (uint32_t)value;
  uint32_t divisor = (decimals == 1U) ? 10U : 100U;
  uint32_t fraction = magnitude % divisor;

  if (decimals == 1U)
  {
    lv_snprintf(buffer,
                size,
                "%s%lu.%01lu",
                (value < 0) ? "-" : "",
                (unsigned long)(magnitude / divisor),
                (unsigned long)fraction);
  }
  else
  {
    lv_snprintf(buffer,
                size,
                "%s%lu.%02lu",
                (value < 0) ? "-" : "",
                (unsigned long)(magnitude / divisor),
                (unsigned long)fraction);
  }
}

static void format_hundredths_as_tenths(char *buffer,
                                        uint32_t size,
                                        int32_t value)
{
  int32_t rounded = (value >= 0) ? ((value + 5) / 10) : ((value - 5) / 10);

  format_fixed(buffer, size, rounded, 1U);
}

static void update_sensor_ui(void)
{
  AppSensorSnapshot_t data;
  char tempText[16];
  char humText[12];
  char windText[12];
  char tiltXBrief[12];
  char tiltYBrief[12];
  char summary[80];
  uint32_t color = UI_COLOR_OK;

  AppSensors_GetSnapshot(&data);

  if (data.weather.online != 0U)
  {
    format_fixed(tempText, sizeof(tempText), data.weather.temp_x10, 1U);
    lv_snprintf(humText,
                sizeof(humText),
                "%u.%u",
                (unsigned)(data.weather.hum_x10 / 10U),
                (unsigned)(data.weather.hum_x10 % 10U));
  }
  else
  {
    lv_snprintf(tempText, sizeof(tempText), "--");
    lv_snprintf(humText, sizeof(humText), "--.-");
  }

  if (data.wind.online != 0U)
  {
    format_fixed(windText, sizeof(windText), data.wind.speed_x10, 1U);
  }
  else
  {
    lv_snprintf(windText, sizeof(windText), "--");
  }

  if (data.inclinometer.online != 0U)
  {
    format_hundredths_as_tenths(tiltXBrief,
                                sizeof(tiltXBrief),
                                data.inclinometer.x100);
    format_hundredths_as_tenths(tiltYBrief,
                                sizeof(tiltYBrief),
                                data.inclinometer.y100);
  }
  else
  {
    lv_snprintf(tiltXBrief, sizeof(tiltXBrief), "--");
    lv_snprintf(tiltYBrief, sizeof(tiltYBrief), "--");
  }

  lv_label_set_text(s_windValue, windText);
  lv_label_set_text_fmt(s_tiltValue, "%s/%s", tiltXBrief, tiltYBrief);
  set_text_color(s_windValue,
                 (data.wind.online != 0U) ? UI_COLOR_OK : UI_COLOR_DANGER);
  set_text_color(s_tiltValue,
                 (data.inclinometer.online != 0U) ? UI_COLOR_OK : UI_COLOR_DANGER);

  if ((data.weather.online != 0U) &&
      (data.wind.online != 0U) &&
      (data.inclinometer.online != 0U) &&
      (data.tts_online != 0U))
  {
    lv_snprintf(summary,
                sizeof(summary),
                "T%s H%s W%s X%s Y%s TTS %s",
                tempText,
                humText,
                windText,
                tiltXBrief,
                tiltYBrief,
                (data.tts_online != 0U) ? "OK" : "--");
  }
  else
  {
    color = UI_COLOR_SAFETY;
    lv_snprintf(summary,
                sizeof(summary),
                "T%s H%s W%s X%s Y%s TTS %s",
                tempText,
                humText,
                windText,
                tiltXBrief,
                tiltYBrief,
                (data.tts_online != 0U) ? "OK" : "--");
  }
  lv_label_set_text(s_weatherReadout, summary);
  set_text_color(s_weatherReadout, color);

  if ((data.version == 0U) ||
      (data.inclinometer.online == 0U) ||
      (data.wind.online == 0U))
  {
    s_safetyState = SAFETY_BLOCKED;
  }
  else if ((data.inclinometer.x100 > TTS_ALARM_INC_X100) ||
           (data.inclinometer.x100 < -TTS_ALARM_INC_X100) ||
           (data.inclinometer.y100 > TTS_ALARM_INC_X100) ||
           (data.inclinometer.y100 < -TTS_ALARM_INC_X100))
  {
    s_safetyState = SAFETY_BLOCKED;
  }
  else if ((data.weather.online == 0U) || (data.tts_online == 0U))
  {
    s_safetyState = SAFETY_WARNING;
  }
  else
  {
    s_safetyState = SAFETY_NORMAL;
  }
  update_interlock_badge();
}

static void unlock_timer_cb(lv_timer_t *timer)
{
  char countdown[16];

  (void)timer;

  if (s_faceState != FACE_UI_VERIFIED)
  {
    stop_unlock_timer();
    return;
  }

  if (s_unlockSeconds > 0U)
  {
    s_unlockSeconds--;
  }

#if FACE_UI_DEMO_FLOW
  lv_snprintf(countdown,
              sizeof(countdown),
              "演示 00:%02u",
              (unsigned)s_unlockSeconds);
#else
  lv_snprintf(countdown,
              sizeof(countdown),
              "00:%02u",
              (unsigned)s_unlockSeconds);
#endif
  lv_label_set_text(s_unlockCountdown, countdown);
  lv_arc_set_value(s_progressArc,
                   (int32_t)(((uint32_t)s_unlockSeconds * 100U) / UNLOCK_SECONDS));

  if (s_unlockSeconds == 0U)
  {
    stop_unlock_timer();
    AppCamera_StopPreview();
    apply_face_state(FACE_UI_EXPIRED);
  }
}

static void start_unlock_session(void)
{
  stop_unlock_timer();
  s_unlockSeconds = UNLOCK_SECONDS;
  s_unlockTimer = lv_timer_create(unlock_timer_cb, 1000U, NULL);
}

static void update_flow_steps(uint8_t activeStep, uint32_t activeColor)
{
  uint8_t i;

  for (i = 0U; i < 3U; i++)
  {
    uint32_t color;

    if (i < activeStep)
    {
      color = UI_COLOR_OK;
    }
    else if (i == activeStep)
    {
      color = activeColor;
    }
    else
    {
      color = UI_COLOR_MUTED;
    }

    set_text_color(s_stepLabel[i], color);
    lv_obj_set_style_bg_color(s_stepDot[i], lv_color_hex(color), 0);
  }

  for (i = 0U; i < 2U; i++)
  {
    uint32_t color = (activeStep > i) ? UI_COLOR_OK : UI_COLOR_MUTED;
    lv_obj_set_style_bg_color(s_stepLine[i], lv_color_hex(color), 0);
  }
}

static void apply_face_state(FaceUiState_t state)
{
  stop_unlock_timer();
  s_faceState = state;

  if (state == FACE_UI_IDLE)
  {
    lv_obj_set_hidden(s_adViewport, false);
    lv_obj_set_hidden(s_statusBar, false);
    lv_obj_set_hidden(s_interlockBadge, true);
    lv_port_disp_set_visible_area(0,
                                  0,
                                  (int32_t)APP_UI_W - 1,
                                  (int32_t)APP_UI_H - 1);
  }
  else
  {
    lv_obj_set_hidden(s_adViewport, true);
    lv_obj_set_hidden(s_statusBar, true);
    lv_obj_set_hidden(s_interlockBadge, false);
    update_interlock_badge();
    lv_port_disp_set_visible_area(0,
                                  (int32_t)DISPLAY_AD_BOTTOM,
                                  (int32_t)APP_UI_W - 1,
                                  (int32_t)APP_UI_H - 1);
  }

  lv_obj_set_hidden(s_lockIcon, true);
  lv_obj_set_hidden(s_unlockCountdown, true);
  lv_obj_set_hidden(s_progressValue, false);

  if (state == FACE_UI_PHOTO_READY)
  {
    lv_obj_set_pos(s_actionButton, 308, 888);
    lv_obj_set_size(s_actionButton, 248, 76);
    lv_obj_set_pos(s_retakeButton, 44, 888);
    lv_obj_set_size(s_retakeButton, 248, 76);
    lv_obj_set_hidden(s_retakeButton, false);
  }
  else
  {
    lv_obj_set_pos(s_actionButton, 44, 888);
    lv_obj_set_size(s_actionButton, 512, 76);
    lv_obj_set_hidden(s_retakeButton, true);
  }

  switch (state)
  {
    case FACE_UI_IDLE:
#if FACE_UI_DEMO_FLOW
      lv_label_set_text(s_stateTitle, "等待演示启动");
#else
      lv_label_set_text(s_stateTitle, "等待上机验证");
#endif
      set_text_color(s_stateTitle, UI_COLOR_TEXT);
      set_progress(0U, UI_COLOR_SAFETY, "0%");
      lv_obj_set_hidden(s_progressValue, true);
      set_lock_visual(0U, UI_COLOR_MUTED);
      lv_obj_set_hidden(s_lockIcon, false);
      update_flow_steps(0U, UI_COLOR_SAFETY);
#if FACE_UI_DEMO_FLOW
      set_action_button("开始演示",
#else
      set_action_button("开始上机",
#endif
                        UI_COLOR_SAFETY,
                        UI_COLOR_BG,
                        0U);
      break;

    case FACE_UI_PREVIEW:
      lv_label_set_text(s_stateTitle, "请正视摄像头");
      set_text_color(s_stateTitle, UI_COLOR_TEXT);
      set_progress(15U, UI_COLOR_SAFETY, "15%");
      update_flow_steps(1U, UI_COLOR_SAFETY);
#if FACE_UI_DEMO_FLOW
      set_action_button("演示拍摄",
#else
      set_action_button("开始拍照",
#endif
                        UI_COLOR_SAFETY,
                        UI_COLOR_BG,
                        0U);
      break;

    case FACE_UI_PHOTO_READY:
      lv_label_set_text(s_stateTitle, "确认抓拍");
      set_text_color(s_stateTitle, UI_COLOR_TEXT);
      set_progress(30U, UI_COLOR_SAFETY, "30%");
      update_flow_steps(2U, UI_COLOR_SAFETY);
#if FACE_UI_DEMO_FLOW
      set_action_button("演示验证",
#else
      set_action_button("开始验证",
#endif
                        UI_COLOR_SAFETY,
                        UI_COLOR_BG,
                        0U);
      break;

    case FACE_UI_SCANNING:
#if FACE_UI_DEMO_FLOW
      lv_label_set_text(s_stateTitle, "演示比对中");
#else
      lv_label_set_text(s_stateTitle, "身份比对");
#endif
      set_text_color(s_stateTitle, UI_COLOR_TEXT);
      update_flow_steps(3U, UI_COLOR_OK);
#if FACE_UI_DEMO_FLOW
      set_action_button("演示中",
#else
      set_action_button("验证中",
#endif
                        UI_COLOR_SURFACE_2,
                        UI_COLOR_MUTED,
                        1U);
      break;

    case FACE_UI_VERIFIED:
#if FACE_UI_DEMO_FLOW
      lv_label_set_text(s_stateTitle, "演示流程通过");
#else
      lv_label_set_text(s_stateTitle, "控制已解锁");
#endif
      set_text_color(s_stateTitle, UI_COLOR_OK);
      set_progress(100U, UI_COLOR_OK, "100%");
      lv_obj_set_hidden(s_progressValue, true);
      set_lock_visual(1U, UI_COLOR_OK);
      lv_obj_set_hidden(s_lockIcon, false);
      lv_obj_set_hidden(s_unlockCountdown, false);
      s_unlockSeconds = UNLOCK_SECONDS;
#if FACE_UI_DEMO_FLOW
      lv_label_set_text(s_unlockCountdown, "演示 00:30");
#else
      lv_label_set_text(s_unlockCountdown, "00:30");
#endif
      start_unlock_session();
      update_flow_steps(3U, UI_COLOR_OK);
#if FACE_UI_DEMO_FLOW
      set_action_button("结束演示",
#else
      set_action_button("结束控制",
#endif
                        UI_COLOR_SURFACE,
                        UI_COLOR_OK,
                        0U);
      lv_obj_set_style_border_width(s_actionButton, 2, 0);
      lv_obj_set_style_border_color(s_actionButton,
                                    lv_color_hex(UI_COLOR_OK),
                                    0);
      break;

    case FACE_UI_REJECTED:
    default:
      lv_label_set_text(s_stateTitle, "验证未通过");
      set_text_color(s_stateTitle, UI_COLOR_DANGER);
      lv_obj_set_style_arc_color(s_progressArc,
                                 lv_color_hex(UI_COLOR_DANGER),
                                 LV_PART_INDICATOR);
      lv_label_set_text(s_progressValue, "未通过");
      lv_obj_set_hidden(s_progressValue, true);
      set_lock_visual(0U, UI_COLOR_DANGER);
      lv_obj_set_hidden(s_lockIcon, false);
      update_flow_steps(1U, UI_COLOR_DANGER);
#if FACE_UI_DEMO_FLOW
      set_action_button("重新演示",
#else
      set_action_button("重新验证",
#endif
                        UI_COLOR_DANGER,
                        UI_COLOR_TEXT,
                        0U);
      break;

    case FACE_UI_EXPIRED:
#if FACE_UI_DEMO_FLOW
      lv_label_set_text(s_stateTitle, "演示结束");
#else
      lv_label_set_text(s_stateTitle, "授权已锁定");
#endif
      set_text_color(s_stateTitle, UI_COLOR_MUTED);
      set_progress(0U, UI_COLOR_MUTED, "0%");
      lv_obj_set_hidden(s_progressValue, true);
      set_lock_visual(0U, UI_COLOR_MUTED);
      lv_obj_set_hidden(s_lockIcon, false);
      update_flow_steps(0U, UI_COLOR_MUTED);
#if FACE_UI_DEMO_FLOW
      set_action_button("重新开始",
#else
      set_action_button("重新验证",
#endif
                        UI_COLOR_SURFACE,
                        UI_COLOR_TEXT,
                        0U);
      break;
  }
}

static void stop_face_timer(void)
{
  if (s_faceTimer != NULL)
  {
    lv_timer_delete(s_faceTimer);
    s_faceTimer = NULL;
  }
}

static void stop_camera_timer(void)
{
  if (s_cameraTimer != NULL)
  {
    lv_timer_delete(s_cameraTimer);
    s_cameraTimer = NULL;
  }
}

static void ui_camera_timer_cb(lv_timer_t *timer)
{
  (void)timer;
  AppCamera_PollFrame();
}

static void start_camera_timer(void)
{
  stop_camera_timer();
  s_cameraTimer = lv_timer_create(ui_camera_timer_cb,
                                  APP_CAMERA_REFRESH_MS,
                                  NULL);
}

static void finish_face_demo(void)
{
  AppCameraStats_t cam;

  AppCamera_GetStats(&cam);
  stop_face_timer();
  apply_face_state((cam.ready != 0U) ? FACE_UI_VERIFIED : FACE_UI_REJECTED);
}

static void face_scan_timer_cb(lv_timer_t *timer)
{
  char progressText[8];

  (void)timer;

  s_scanProgress = (uint8_t)(s_scanProgress + 2U);
  if (s_scanProgress >= 100U)
  {
    s_scanProgress = 100U;
  }

#if FACE_UI_DEMO_FLOW
  lv_label_set_text(s_stateTitle, "演示比对中");
#else
  if (s_scanProgress >= 55U)
  {
    lv_label_set_text(s_stateTitle, "上机授权");
  }
  else
  {
    lv_label_set_text(s_stateTitle, "身份比对");
  }
#endif

  lv_arc_set_value(s_progressArc, (int32_t)s_scanProgress);
  lv_snprintf(progressText, sizeof(progressText), "%u%%", (unsigned)s_scanProgress);
  lv_label_set_text(s_progressValue, progressText);

  if (s_scanProgress >= 100U)
  {
#if FACE_UI_DEMO_FLOW
    finish_face_demo();
#else
    /* Real integrations replace this state with the recognition result. */
    stop_face_timer();
#endif
  }
}

static void start_preview(void)
{
  if (safety_can_start() == 0U)
  {
    apply_face_state(FACE_UI_REJECTED);
    lv_label_set_text(s_stateTitle, "安全条件未满足");
    lv_label_set_text(s_deviceError, "请检查电源，风速和倾角");
    lv_obj_set_hidden(s_deviceError, false);
    return;
  }

  if (AppCamera_StartPreview() != 0U)
  {
    apply_face_state(FACE_UI_REJECTED);
    lv_label_set_text(s_stateTitle, "预览启动失败");
    lv_label_set_text(s_deviceError, "摄像头未就绪");
    lv_obj_set_hidden(s_deviceError, false);
    return;
  }

  apply_face_state(FACE_UI_PREVIEW);
  start_camera_timer();
}

static void start_photo_capture(void)
{
  AppCameraStats_t cam;

  AppCamera_GetStats(&cam);
  if (cam.frames == 0U)
  {
    lv_label_set_text(s_stateTitle, "请稍候");
    return;
  }

  stop_camera_timer();
  AppCamera_FreezePreview();
  stop_face_timer();
  apply_face_state(FACE_UI_PHOTO_READY);
}

static void start_face_scan(void)
{
  stop_face_timer();
  apply_face_state(FACE_UI_SCANNING);
  set_progress(30U, UI_COLOR_SAFETY, "30%");
  s_faceTimer = lv_timer_create(face_scan_timer_cb, 100, NULL);
}

static void action_button_cb(lv_event_t *event)
{
  (void)event;

  switch (s_faceState)
  {
    case FACE_UI_IDLE:
      start_preview();
      break;

    case FACE_UI_PREVIEW:
      start_photo_capture();
      break;

    case FACE_UI_PHOTO_READY:
      start_face_scan();
      break;

    case FACE_UI_REJECTED:
    case FACE_UI_EXPIRED:
      stop_camera_timer();
      AppCamera_StopPreview();
      stop_face_timer();
      apply_face_state(FACE_UI_IDLE);
      lv_obj_set_hidden(s_deviceError, true);
      break;

    case FACE_UI_VERIFIED:
      stop_camera_timer();
      AppCamera_StopPreview();
      stop_face_timer();
      apply_face_state(FACE_UI_EXPIRED);
      break;

    case FACE_UI_SCANNING:
    default:
      break;
  }
}

static void retake_button_cb(lv_event_t *event)
{
  (void)event;

  if (s_faceState == FACE_UI_PHOTO_READY)
  {
    start_preview();
  }
}

static void ui_status_timer_cb(lv_timer_t *timer)
{
  AppCameraStats_t cam;
  uint8_t cameraReady;
  uint8_t touchReady;

  (void)timer;

  update_sensor_ui();

  if ((APP_SAFETY_ALLOW_WITHOUT_HARDWARE == 0U) &&
      (s_safetyState == SAFETY_BLOCKED) &&
      (s_faceState != FACE_UI_IDLE) &&
      (s_faceState != FACE_UI_REJECTED))
  {
    stop_camera_timer();
    stop_face_timer();
    stop_unlock_timer();
    AppCamera_StopPreview();
    apply_face_state(FACE_UI_REJECTED);
    lv_label_set_text(s_stateTitle, "安全条件未满足");
    lv_label_set_text(s_deviceError, "请检查电源，风速和倾角");
    lv_obj_set_hidden(s_deviceError, false);
  }

  AppCamera_GetStats(&cam);
  cameraReady = (cam.ready != 0U) ? 1U : 0U;
  touchReady = (Touch_IsReady() != 0U) ? 1U : 0U;

  if ((cameraReady == 0U) || (touchReady == 0U))
  {
    if ((cameraReady == 0U) && (touchReady == 0U))
    {
      lv_label_set_text(s_deviceError, "设备异常");
    }
    else if (cameraReady == 0U)
    {
      lv_label_set_text(s_deviceError, "摄像头异常");
    }
    else
    {
      lv_label_set_text(s_deviceError, "触摸异常");
    }
    lv_obj_set_hidden(s_deviceError, false);
  }
  else
  {
    lv_obj_set_hidden(s_deviceError, true);
  }
}

static void create_hazard_strip(lv_obj_t *parent,
                                int32_t x,
                                int32_t y,
                                int32_t width)
{
  const int32_t block = 32;
  int32_t i;

  for (i = 0; i < (width / block); i++)
  {
    lv_obj_t *stripe = lv_obj_create(parent);
    lv_obj_set_pos(stripe, x + (i * block), y);
    lv_obj_set_size(stripe, block, 6);
    lv_obj_set_style_radius(stripe, 0, 0);
    lv_obj_set_style_border_width(stripe, 0, 0);
    lv_obj_set_style_bg_opa(stripe, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(
        stripe,
        lv_color_hex(((i & 1) == 0) ? UI_COLOR_BG : UI_COLOR_SAFETY),
        0);
  }
}

static void splash_timer_cb(lv_timer_t *timer)
{
  int32_t value = lv_bar_get_value(s_splashBar) + 4;

  if (value > 100)
  {
    value = 100;
  }
  lv_bar_set_value(s_splashBar, value, LV_ANIM_OFF);
  lv_label_set_text_fmt(s_splashPct, "%d%%", (int)value);

  if (s_splashHint != NULL)
  {
    if (value < 35)
    {
      lv_label_set_text(s_splashHint, "显示系统自检");
    }
    else if (value < 70)
    {
      lv_label_set_text(s_splashHint, "视觉采集自检");
    }
    else if (value < 95)
    {
      lv_label_set_text(s_splashHint, "安全联锁自检");
    }
    else
    {
      lv_label_set_text(s_splashHint, "准备授权");
    }
  }

  if (value >= 100)
  {
    lv_timer_delete(timer);
    s_splashRoot = NULL;
    s_splashBar = NULL;
    s_splashPct = NULL;
    s_splashHint = NULL;
    lv_obj_clean(lv_screen_active());
    app_lvgl_ui_create();
  }
}

static void app_lvgl_splash_create(void)
{
  lv_obj_t *scr;
  lv_obj_t *accent;
  lv_obj_t *brand;
  lv_obj_t *subtitle;

  scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(UI_COLOR_BG), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(scr, 0, 0);

  accent = lv_obj_create(scr);
  lv_obj_set_pos(accent, 68, 152);
  lv_obj_set_size(accent, 12, 588);
  lv_obj_set_style_radius(accent, 0, 0);
  lv_obj_set_style_border_width(accent, 0, 0);
  lv_obj_set_style_bg_color(accent, lv_color_hex(UI_COLOR_SAFETY), 0);

  s_splashRoot = lv_obj_create(scr);
  lv_obj_set_pos(s_splashRoot, 112, 128);
  lv_obj_set_size(s_splashRoot, 424, 736);
  lv_obj_set_style_bg_opa(s_splashRoot, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(s_splashRoot, 0, 0);
  lv_obj_set_style_pad_all(s_splashRoot, 0, 0);
  lv_obj_set_style_pad_row(s_splashRoot, 20, 0);
  lv_obj_set_flex_flow(s_splashRoot, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(s_splashRoot,
                        LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_START,
                        LV_FLEX_ALIGN_START);

  brand = create_label(s_splashRoot,
                       "人脸流程演示",
                       &app_font_cn_24,
                       UI_COLOR_SAFETY);
  lv_obj_set_style_pad_top(brand, 12, 0);
  subtitle = create_label(s_splashRoot,
                          "设备 A-01  |  安全联锁启动中",
                          &app_font_cn_14,
                          UI_COLOR_MUTED);
  lv_obj_set_style_pad_bottom(subtitle, 36, 0);

  s_splashBar = lv_bar_create(s_splashRoot);
  lv_obj_set_size(s_splashBar, 360, 12);
  lv_bar_set_range(s_splashBar, 0, 100);
  lv_bar_set_value(s_splashBar, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(s_splashBar, lv_color_hex(UI_COLOR_SURFACE_2), 0);
  lv_obj_set_style_bg_color(s_splashBar,
                            lv_color_hex(UI_COLOR_SAFETY),
                            LV_PART_INDICATOR);
  lv_obj_set_style_radius(s_splashBar, 0, 0);
  lv_obj_set_style_radius(s_splashBar, 0, LV_PART_INDICATOR);

  s_splashPct = create_label(s_splashRoot, "0%", &app_font_cn_24, UI_COLOR_TEXT);
  s_splashHint = create_label(s_splashRoot,
                              "显示系统自检",
                              &app_font_cn_14,
                              UI_COLOR_MUTED);

  create_hazard_strip(scr, 68, 824, 464);
  lv_timer_create(splash_timer_cb, 25, NULL);
}

static lv_obj_t *create_label(lv_obj_t *parent,
                              const char *text,
                              const lv_font_t *font,
                              uint32_t color)
{
  lv_obj_t *label = lv_label_create(parent);
  lv_label_set_text(label, text);
  lv_obj_set_style_text_font(label, font, 0);
  lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
  return label;
}

static lv_obj_t *create_dot(lv_obj_t *parent, int32_t x, int32_t y)
{
  lv_obj_t *dot = lv_obj_create(parent);

  lv_obj_set_pos(dot, x, y);
  lv_obj_set_size(dot, 10, 10);
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(dot, 0, 0);
  lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(dot, lv_color_hex(UI_COLOR_MUTED), 0);
  return dot;
}

static lv_obj_t *create_flow_line(lv_obj_t *parent,
                                  int32_t x,
                                  int32_t y,
                                  int32_t width)
{
  lv_obj_t *line = lv_obj_create(parent);

  lv_obj_set_pos(line, x, y);
  lv_obj_set_size(line, width, 2);
  lv_obj_set_style_radius(line, 0, 0);
  lv_obj_set_style_border_width(line, 0, 0);
  lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(line, lv_color_hex(UI_COLOR_MUTED), 0);
  return line;
}

static void create_lock_icon(lv_obj_t *scr)
{
  s_lockIcon = lv_obj_create(scr);
  lv_obj_set_pos(s_lockIcon, 276, 668);
  lv_obj_set_size(s_lockIcon, 48, 58);
  lv_obj_set_style_bg_opa(s_lockIcon, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(s_lockIcon, 0, 0);
  lv_obj_set_style_pad_all(s_lockIcon, 0, 0);
  lv_obj_set_clickable(s_lockIcon, false);

  s_lockShackle = lv_obj_create(s_lockIcon);
  lv_obj_set_pos(s_lockShackle, 13, 2);
  lv_obj_set_size(s_lockShackle, 26, 24);
  lv_obj_set_style_radius(s_lockShackle, 13, 0);
  lv_obj_set_style_border_width(s_lockShackle, 3, 0);
  lv_obj_set_style_border_color(s_lockShackle,
                                lv_color_hex(UI_COLOR_MUTED),
                                0);
  lv_obj_set_style_bg_opa(s_lockShackle, LV_OPA_TRANSP, 0);

  s_lockBody = lv_obj_create(s_lockIcon);
  lv_obj_set_pos(s_lockBody, 4, 20);
  lv_obj_set_size(s_lockBody, 40, 34);
  lv_obj_set_style_radius(s_lockBody, 6, 0);
  lv_obj_set_style_border_width(s_lockBody, 0, 0);
  lv_obj_set_style_bg_opa(s_lockBody, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(s_lockBody, lv_color_hex(UI_COLOR_MUTED), 0);

  s_lockKeyhole = lv_obj_create(s_lockBody);
  lv_obj_set_pos(s_lockKeyhole, 16, 9);
  lv_obj_set_size(s_lockKeyhole, 8, 13);
  lv_obj_set_style_radius(s_lockKeyhole, 4, 0);
  lv_obj_set_style_border_width(s_lockKeyhole, 0, 0);
  lv_obj_set_style_bg_opa(s_lockKeyhole, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(s_lockKeyhole, lv_color_hex(UI_COLOR_BG), 0);

  lv_obj_set_hidden(s_lockIcon, true);
}

static void create_interlock_badge(lv_obj_t *scr)
{
  s_interlockBadge = lv_obj_create(scr);
  lv_obj_set_pos(s_interlockBadge, 24, 556);
  lv_obj_set_size(s_interlockBadge, 176, 22);
  lv_obj_set_style_radius(s_interlockBadge, 4, 0);
  lv_obj_set_style_border_width(s_interlockBadge, 0, 0);
  lv_obj_set_style_bg_opa(s_interlockBadge, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(s_interlockBadge,
                            lv_color_hex(UI_COLOR_SURFACE),
                            0);
  lv_obj_set_style_pad_all(s_interlockBadge, 0, 0);
  lv_obj_set_clickable(s_interlockBadge, false);

  s_interlockDot = lv_obj_create(s_interlockBadge);
  lv_obj_set_pos(s_interlockDot, 8, 7);
  lv_obj_set_size(s_interlockDot, 8, 8);
  lv_obj_set_style_radius(s_interlockDot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(s_interlockDot, 0, 0);
  lv_obj_set_style_bg_opa(s_interlockDot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(s_interlockDot, lv_color_hex(UI_COLOR_OK), 0);

  s_interlockLabel = create_label(s_interlockBadge,
                                  "联锁正常",
                                  &app_font_cn_14,
                                  UI_COLOR_OK);
  lv_obj_set_pos(s_interlockLabel, 22, 0);
  lv_obj_set_hidden(s_interlockBadge, true);
}

static void create_sensor_readout(lv_obj_t *scr)
{
  lv_obj_t *box = lv_obj_create(scr);

  lv_obj_set_pos(box, 208, 556);
  lv_obj_set_size(box, 368, 22);
  lv_obj_set_style_radius(box, 4, 0);
  lv_obj_set_style_border_width(box, 0, 0);
  lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(box, lv_color_hex(UI_COLOR_SURFACE), 0);
  lv_obj_set_style_pad_all(box, 0, 0);
  lv_obj_set_clickable(box, false);

  s_weatherReadout = create_label(box,
                                  "T-- H-- W-- X-- Y-- TTS--",
                                  &lv_font_montserrat_14,
                                  UI_COLOR_MUTED);
  lv_obj_set_pos(s_weatherReadout, 7, 0);
  lv_obj_set_width(s_weatherReadout, 354);
}

static lv_obj_t *create_status_group(lv_obj_t *parent, int32_t x)
{
  lv_obj_t *group = lv_obj_create(parent);

  lv_obj_set_pos(group, x, 0);
  lv_obj_set_size(group, 120, (int32_t)DISPLAY_STATUS_H);
  lv_obj_set_style_radius(group, 0, 0);
  lv_obj_set_style_border_width(group, 0, 0);
  lv_obj_set_style_bg_opa(group, LV_OPA_TRANSP, 0);
  lv_obj_set_style_pad_all(group, 0, 0);
  lv_obj_set_scrollbar_mode(group, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_scroll_dir(group, LV_DIR_NONE);
  lv_obj_set_clickable(group, false);
  return group;
}

static void create_signal_status(lv_obj_t *group)
{
  const int32_t heights[4] = {6, 10, 14, 18};
  lv_obj_t *caption;
  uint8_t i;

  for (i = 0U; i < 4U; i++)
  {
    lv_obj_t *bar = lv_obj_create(group);

    lv_obj_set_pos(bar, 38 + ((int32_t)i * 7), 38 - heights[i]);
    lv_obj_set_size(bar, 4, heights[i]);
    lv_obj_set_style_radius(bar, 2, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(UI_COLOR_MUTED), 0);
  }

  caption = create_label(group, "4G", &lv_font_montserrat_14, UI_COLOR_MUTED);
  lv_obj_set_pos(caption, 66, 14);
}

static void create_gps_status(lv_obj_t *group)
{
  lv_obj_t *icon = create_label(group,
                                LV_SYMBOL_GPS,
                                &lv_font_montserrat_20,
                                UI_COLOR_MUTED);

  lv_obj_set_pos(icon, 0, 8);
  lv_obj_set_width(icon, 120);
  lv_obj_set_style_text_align(icon, LV_TEXT_ALIGN_CENTER, 0);
}

static void create_wind_status(lv_obj_t *group)
{
  const int32_t widths[3] = {28, 20, 24};
  const int32_t xs[3] = {18, 23, 20};
  uint8_t i;

  for (i = 0U; i < 3U; i++)
  {
    lv_obj_t *line = lv_obj_create(group);

    lv_obj_set_pos(line, xs[i], 10 + ((int32_t)i * 9));
    lv_obj_set_size(line, widths[i], 3);
    lv_obj_set_style_radius(line, 2, 0);
    lv_obj_set_style_border_width(line, 0, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(line, lv_color_hex(UI_COLOR_MUTED), 0);
  }

  s_windValue = create_label(group,
                             "--.-",
                             &lv_font_montserrat_14,
                             UI_COLOR_MUTED);
  lv_obj_set_pos(s_windValue, 58, 13);
  lv_obj_set_width(s_windValue, 52);
}

static void create_tilt_status(lv_obj_t *group)
{
  lv_obj_t *base = lv_obj_create(group);
  uint8_t i;

  lv_obj_set_pos(base, 18, 34);
  lv_obj_set_size(base, 30, 2);
  lv_obj_set_style_radius(base, 0, 0);
  lv_obj_set_style_border_width(base, 0, 0);
  lv_obj_set_style_bg_opa(base, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(base, lv_color_hex(UI_COLOR_MUTED), 0);

  for (i = 0U; i < 7U; i++)
  {
    lv_obj_t *point = lv_obj_create(group);

    lv_obj_set_pos(point, 20 + ((int32_t)i * 3), 29 - ((int32_t)i * 4));
    lv_obj_set_size(point, 4, 4);
    lv_obj_set_style_radius(point, 2, 0);
    lv_obj_set_style_border_width(point, 0, 0);
    lv_obj_set_style_bg_opa(point, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(point, lv_color_hex(UI_COLOR_MUTED), 0);
  }

  s_tiltValue = create_label(group,
                             "--/--",
                             &lv_font_montserrat_14,
                             UI_COLOR_MUTED);
  lv_obj_set_pos(s_tiltValue, 56, 13);
  lv_obj_set_width(s_tiltValue, 58);
}

static void create_power_status(lv_obj_t *group)
{
  lv_obj_t *body = lv_obj_create(group);
  lv_obj_t *terminal = lv_obj_create(group);

  lv_obj_set_pos(body, 42, 11);
  lv_obj_set_size(body, 36, 22);
  lv_obj_set_style_radius(body, 3, 0);
  lv_obj_set_style_border_width(body, 2, 0);
  lv_obj_set_style_border_color(body, lv_color_hex(UI_COLOR_MUTED), 0);
  lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);

  lv_obj_set_pos(terminal, 79, 18);
  lv_obj_set_size(terminal, 4, 8);
  lv_obj_set_style_radius(terminal, 1, 0);
  lv_obj_set_style_border_width(terminal, 0, 0);
  lv_obj_set_style_bg_opa(terminal, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(terminal, lv_color_hex(UI_COLOR_MUTED), 0);
}

static void create_status_bar(lv_obj_t *scr)
{
  lv_obj_t *bar;
  lv_obj_t *divider;

  s_statusBar = lv_obj_create(scr);
  bar = s_statusBar;
  lv_obj_set_pos(bar, 0, 0);
  lv_obj_set_size(bar, (int32_t)APP_UI_W, (int32_t)DISPLAY_STATUS_H);
  lv_obj_set_style_radius(bar, 0, 0);
  lv_obj_set_style_border_width(bar, 0, 0);
  lv_obj_set_style_bg_color(bar, lv_color_hex(UI_COLOR_SURFACE), 0);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(bar, 0, 0);
  lv_obj_set_scrollbar_mode(bar, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_scroll_dir(bar, LV_DIR_NONE);
  lv_obj_set_clickable(bar, false);

  create_signal_status(create_status_group(bar, 0));
  create_gps_status(create_status_group(bar, 120));
  create_wind_status(create_status_group(bar, 240));
  create_tilt_status(create_status_group(bar, 360));
  create_power_status(create_status_group(bar, 480));

  divider = create_flow_line(bar, 0, (int32_t)DISPLAY_STATUS_H - 1, (int32_t)APP_UI_W);
  lv_obj_set_style_bg_color(divider, lv_color_hex(UI_COLOR_SURFACE_2), 0);
}

static void ad_scroll_anim_cb(void *var, int32_t value)
{
  lv_obj_set_x((lv_obj_t *)var, value);
}

static void create_waiting_ad(lv_obj_t *scr)
{
  const uint32_t barColors[8] = {
    UI_COLOR_TEXT,
    UI_COLOR_SAFETY,
    0x2D9CDB,
    UI_COLOR_OK,
    0xBB6BD9,
    UI_COLOR_DANGER,
    0x2F80ED,
    UI_COLOR_BG
  };
  const int32_t barWidth = 100;
  uint8_t cycle;
  uint8_t colorIndex;
  lv_anim_t anim;

  s_adViewport = lv_obj_create(scr);
  lv_obj_set_pos(s_adViewport, (int32_t)DISPLAY_AD_X, (int32_t)DISPLAY_AD_Y);
  lv_obj_set_size(s_adViewport, (int32_t)DISPLAY_AD_W, (int32_t)DISPLAY_AD_H);
  lv_obj_set_style_radius(s_adViewport, 0, 0);
  lv_obj_set_style_border_width(s_adViewport, 0, 0);
  lv_obj_set_style_pad_all(s_adViewport, 0, 0);
  lv_obj_set_style_bg_color(s_adViewport, lv_color_hex(UI_COLOR_BG), 0);
  lv_obj_set_style_bg_opa(s_adViewport, LV_OPA_COVER, 0);
  lv_obj_set_scrollbar_mode(s_adViewport, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_scroll_dir(s_adViewport, LV_DIR_NONE);
  lv_obj_set_clickable(s_adViewport, false);

  s_adTrack = lv_obj_create(s_adViewport);
  lv_obj_set_pos(s_adTrack, 0, 0);
  lv_obj_set_size(s_adTrack, barWidth * 16, (int32_t)DISPLAY_AD_H);
  lv_obj_set_style_radius(s_adTrack, 0, 0);
  lv_obj_set_style_border_width(s_adTrack, 0, 0);
  lv_obj_set_style_pad_all(s_adTrack, 0, 0);
  lv_obj_set_style_bg_opa(s_adTrack, LV_OPA_TRANSP, 0);
  lv_obj_set_clickable(s_adTrack, false);

  for (cycle = 0U; cycle < 2U; cycle++)
  {
    for (colorIndex = 0U; colorIndex < 8U; colorIndex++)
    {
      int32_t index = ((int32_t)cycle * 8) + (int32_t)colorIndex;
      lv_obj_t *bar = lv_obj_create(s_adTrack);

      lv_obj_set_pos(bar, index * barWidth, 0);
      lv_obj_set_size(bar, barWidth, (int32_t)DISPLAY_AD_H);
      lv_obj_set_style_radius(bar, 0, 0);
      lv_obj_set_style_border_width(bar, 0, 0);
      lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(bar,
                                lv_color_hex(barColors[colorIndex]),
                                0);
    }
  }

  lv_anim_init(&anim);
  lv_anim_set_var(&anim, s_adTrack);
  lv_anim_set_values(&anim, 0, -(barWidth * 8));
  lv_anim_set_duration(&anim, 12000U);
  lv_anim_set_path_cb(&anim, lv_anim_path_linear);
  lv_anim_set_repeat_count(&anim, LV_ANIM_REPEAT_INFINITE);
  lv_anim_set_exec_cb(&anim, ad_scroll_anim_cb);
  (void)lv_anim_start(&anim);
}

static void create_flow_steps(lv_obj_t *scr)
{
#if FACE_UI_DEMO_FLOW
  const char *texts[3] = {"演示采集", "演示抓拍", "演示流程"};
#else
  const char *texts[3] = {"开始上机", "开始拍照", "开始验证"};
#endif
  const int32_t labelX[3] = {24, 224, 424};
  const int32_t dotX[3] = {99, 295, 491};
  uint8_t i;

  for (i = 0U; i < 3U; i++)
  {
    s_stepLabel[i] = create_label(scr,
                                  texts[i],
                                  &app_font_cn_14,
                                  UI_COLOR_MUTED);
    lv_obj_set_pos(s_stepLabel[i], labelX[i], 808);
    lv_obj_set_width(s_stepLabel[i], 152);
    lv_obj_set_style_text_align(s_stepLabel[i], LV_TEXT_ALIGN_CENTER, 0);

    s_stepDot[i] = create_dot(scr, dotX[i], 840);
  }

  s_stepLine[0] = create_flow_line(scr, 109, 844, 186);
  s_stepLine[1] = create_flow_line(scr, 305, 844, 186);
}

static void app_lvgl_ui_create(void)
{
  lv_obj_t *scr;
  lv_obj_t *arcLabel;

  scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(UI_COLOR_BG), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(scr, 0, 0);

  s_previewArea = lv_obj_create(scr);
  lv_obj_set_pos(s_previewArea, (int32_t)DISPLAY_PREVIEW_X, (int32_t)DISPLAY_PREVIEW_Y);
  lv_obj_set_size(s_previewArea,
                  (int32_t)DISPLAY_PREVIEW_W,
                  (int32_t)DISPLAY_PREVIEW_H);
  lv_obj_set_style_radius(s_previewArea, 10, 0);
  lv_obj_set_style_bg_color(s_previewArea, lv_color_hex(UI_COLOR_SURFACE), 0);
  lv_obj_set_style_bg_opa(s_previewArea, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(s_previewArea, 1, 0);
  lv_obj_set_style_border_color(s_previewArea,
                                lv_color_hex(UI_COLOR_SURFACE_2),
                                0);
  lv_obj_set_clickable(s_previewArea, false);

  create_waiting_ad(scr);
  create_status_bar(scr);
  create_interlock_badge(scr);
  create_sensor_readout(scr);

  s_stateTitle = create_label(scr,
                              "等待上机验证",
                              &app_font_cn_24,
                              UI_COLOR_TEXT);
  lv_obj_set_pos(s_stateTitle, 0, 584);
  lv_obj_set_width(s_stateTitle, APP_UI_W);
  lv_obj_set_style_text_align(s_stateTitle, LV_TEXT_ALIGN_CENTER, 0);

  s_progressArc = lv_arc_create(scr);
  lv_obj_set_pos(s_progressArc, 220, 624);
  lv_obj_set_size(s_progressArc, 160, 160);
  lv_arc_set_range(s_progressArc, 0, 100);
  lv_arc_set_bg_angles(s_progressArc, 0, 360);
  lv_arc_set_rotation(s_progressArc, 270);
  lv_arc_set_value(s_progressArc, 0);
  lv_obj_set_clickable(s_progressArc, false);
  lv_obj_set_style_arc_width(s_progressArc, 14, LV_PART_MAIN);
  lv_obj_set_style_arc_width(s_progressArc, 14, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(s_progressArc, true, LV_PART_MAIN);
  lv_obj_set_style_arc_rounded(s_progressArc, true, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(s_progressArc,
                             lv_color_hex(UI_COLOR_SURFACE_2),
                             LV_PART_MAIN);
  lv_obj_set_style_arc_color(s_progressArc,
                             lv_color_hex(UI_COLOR_SAFETY),
                             LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(s_progressArc, LV_OPA_TRANSP, LV_PART_KNOB);
  lv_obj_set_style_border_width(s_progressArc, 0, LV_PART_KNOB);

  s_progressValue = create_label(s_progressArc, "0%", &app_font_cn_24, UI_COLOR_TEXT);
  arcLabel = s_progressValue;
  lv_obj_center(arcLabel);

  create_lock_icon(scr);

  s_unlockCountdown = create_label(s_progressArc,
                                   "00:30",
                                   &lv_font_montserrat_14,
                                   UI_COLOR_OK);
  lv_obj_align(s_unlockCountdown, LV_ALIGN_CENTER, 0, 38);
  lv_obj_set_hidden(s_unlockCountdown, true);

  create_flow_steps(scr);

  s_deviceError = create_label(scr, "", &app_font_cn_14, UI_COLOR_DANGER);
  lv_obj_set_pos(s_deviceError, 44, 856);
  lv_obj_set_width(s_deviceError, 512);
  lv_obj_set_style_text_align(s_deviceError, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_hidden(s_deviceError, true);

  s_actionButton = lv_button_create(scr);
  lv_obj_set_pos(s_actionButton, 44, 888);
  lv_obj_set_size(s_actionButton, 512, 76);
  lv_obj_set_style_radius(s_actionButton, 8, 0);
  lv_obj_set_style_bg_color(s_actionButton, lv_color_hex(UI_COLOR_SAFETY), 0);
  lv_obj_set_style_bg_opa(s_actionButton, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(s_actionButton, 0, 0);
  lv_obj_set_style_shadow_width(s_actionButton, 0, 0);
  lv_obj_add_event_cb(s_actionButton, action_button_cb, LV_EVENT_CLICKED, NULL);

  s_actionLabel = create_label(s_actionButton,
                               "开始上机",
                               &app_font_cn_24,
                               UI_COLOR_BG);
  lv_obj_center(s_actionLabel);

  s_retakeButton = lv_button_create(scr);
  lv_obj_set_pos(s_retakeButton, 44, 888);
  lv_obj_set_size(s_retakeButton, 248, 76);
  lv_obj_set_style_radius(s_retakeButton, 8, 0);
  lv_obj_set_style_bg_color(s_retakeButton,
                            lv_color_hex(UI_COLOR_SURFACE),
                            0);
  lv_obj_set_style_bg_opa(s_retakeButton, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(s_retakeButton, 2, 0);
  lv_obj_set_style_border_color(s_retakeButton,
                                lv_color_hex(UI_COLOR_SAFETY),
                                0);
  lv_obj_set_style_shadow_width(s_retakeButton, 0, 0);
  lv_obj_add_event_cb(s_retakeButton, retake_button_cb, LV_EVENT_CLICKED, NULL);

  s_retakeLabel = create_label(s_retakeButton,
                               "重拍",
                               &app_font_cn_24,
                               UI_COLOR_SAFETY);
  lv_obj_center(s_retakeLabel);

  apply_face_state(FACE_UI_IDLE);
  lv_timer_create(ui_status_timer_cb, 500, NULL);

  /* 相机轮询只在 PREVIEW 状态启动；待机、冻结和结果状态不持续采集。 */
}

static void AppLvgl_Task(void *param)
{
  (void)param;

  lv_init();
  lv_tick_set_cb(app_lvgl_tick_get_ms);
  lv_port_disp_init();
  lv_port_indev_init();
  app_lvgl_splash_create();

  AppUart_Printf("[LVGL] portrait face-auth UI ready, %dx%d\r\n",
                 (int)APP_UI_W,
                 (int)APP_UI_H);

  for (;;)
  {
    lv_timer_handler();
    vTaskDelay(pdMS_TO_TICKS(APP_LVGL_PERIOD_MS));
  }
}

void AppLvgl_TaskCreate(void)
{
  BaseType_t ret = xTaskCreate(AppLvgl_Task,
                               "LVGL",
                               APP_LVGL_TASK_STACK_SIZE,
                               NULL,
                               APP_LVGL_TASK_PRIORITY,
                               NULL);
  if (ret != pdPASS)
  {
    AppUart_Printf("[LVGL] task create FAILED\r\n");
  }
}
