#include "tts_report.h"
#include "tts_cx815s.h"
#include "uart/app_uart.h"

/* ---------------- GB2312/GBK 短语（两字节一汉字） ---------------- */
static const uint8_t P_TEMP[]   = {0xCE, 0xC2, 0xB6, 0xC8};             /* 温度 */
static const uint8_t P_HUM[]    = {0xCA, 0xAA, 0xB6, 0xC8};             /* 湿度 */
static const uint8_t P_PRESS[]  = {0xC6, 0xF8, 0xD1, 0xB9};             /* 气压 */
static const uint8_t P_INC[]    = {0xC7, 0xE3, 0xBD, 0xC7};             /* 倾角 */
static const uint8_t P_OVER[]   = {0xB3, 0xAC, 0xCF, 0xDE};             /* 超限 */
static const uint8_t P_WIND[]   = {0xB7, 0xE7, 0xCB, 0xD9};             /* 风速 */
static const uint8_t P_DU[]     = {0xB6, 0xC8};                         /* 度 */
static const uint8_t P_HPA[]    = {0xB0, 0xD9, 0xC5, 0xC1};             /* 百帕 */
static const uint8_t P_PERCENT[] = {0xB0, 0xD9, 0xB7, 0xD6, 0xD6, 0xAE}; /* 百分之 */
static const uint8_t P_MPS[]    = {0xC3, 0xD7, 0xC3, 0xBF, 0xC3, 0xEB}; /* 米每秒 */
static const uint8_t P_HX[]     = {0xBA, 0xE1, 0xCF, 0xF2};             /* 横向 */
static const uint8_t P_ZX[]     = {0xD7, 0xDD, 0xCF, 0xF2};             /* 纵向 */
static const uint8_t P_COMMA[]  = {0xA3, 0xAC};                         /* ， */
static const uint8_t P_DOT[]    = {0xB5, 0xE3};                         /* 点 */
static const uint8_t P_NEG[]    = {0xB8, 0xBA};                         /* 负 */
static const uint8_t P_THOU[]   = {0xC7, 0xA7};                         /* 千 */
static const uint8_t P_HUND[]   = {0xB0, 0xD9};                         /* 百 */
static const uint8_t P_TEN[]    = {0xCA, 0xAE};                         /* 十 */

/* 中文数字 0~9 */
static const uint8_t CN0[] = {0xC1, 0xE3};   /* 零 */
static const uint8_t CN1[] = {0xD2, 0xBB};   /* 一 */
static const uint8_t CN2[] = {0xB6, 0xFE};   /* 二 */
static const uint8_t CN3[] = {0xC8, 0xFD};   /* 三 */
static const uint8_t CN4[] = {0xCB, 0xC4};   /* 四 */
static const uint8_t CN5[] = {0xCE, 0xE5};   /* 五 */
static const uint8_t CN6[] = {0xC1, 0xF9};   /* 六 */
static const uint8_t CN7[] = {0xC6, 0xDF};   /* 七 */
static const uint8_t CN8[] = {0xB0, 0xCB};   /* 八 */
static const uint8_t CN9[] = {0xBE, 0xC5};   /* 九 */

static const uint8_t *const CN_DIGIT[10] =
{
    CN0, CN1, CN2, CN3, CN4, CN5, CN6, CN7, CN8, CN9
};
static const uint8_t *const CN_UNIT[3] = {P_THOU, P_HUND, P_TEN};
static const uint16_t       CN_DIV[3]  = {1000U, 100U, 10U};

#define RPT_BUF_SIZE    TTS_MAX_BYTES   /* 128 字节 */

#define RPT_EVENT_WEATHER   0x01U
#define RPT_EVENT_INC       0x02U
#define RPT_EVENT_WIND      0x04U

static uint8_t  s_pending;
static uint32_t s_lastTx;
static uint32_t s_retryTick;
static uint8_t  s_buf[RPT_BUF_SIZE];

static uint32_t s_weatherSeen;
static uint32_t s_incSeen;
static uint32_t s_windSeen;
static uint8_t  s_weatherReported;
static uint8_t  s_incReported;
static uint8_t  s_windReported;
static WeatherData_t s_weatherLast;
static IncData_t     s_incLast;
static WindData_t    s_windLast;

/* 倾角预警状态 */
static uint8_t  s_alarmCnt;
static uint8_t  s_alarm;
static uint32_t s_alarmTick;
static uint8_t  s_nextEvent;

/* ---------------- 文本拼装 ---------------- */

static void put2(uint16_t *n, const uint8_t *p)
{
    if ((uint16_t)(*n + 2U) <= RPT_BUF_SIZE)
    {
        s_buf[*n]        = p[0];
        s_buf[*n + 1U]   = p[1];
        *n = (uint16_t)(*n + 2U);
    }
}

static void put_digit(uint16_t *n, uint8_t d)
{
    put2(n, CN_DIGIT[d % 10U]);
}

/* 0~9999 转中文：一千零一 / 一百一十 / 十 / 九百八十二 */
static void put_uint(uint16_t *n, uint16_t v)
{
    uint8_t i;
    uint8_t started = 0U;
    uint8_t zero_pending = 0U;

    if (v > 9999U)
    {
        v = 9999U;
    }
    if (v == 0U)
    {
        put2(n, CN0);
        return;
    }

    for (i = 0U; i < 3U; i++)
    {
        uint8_t d = (uint8_t)((v / CN_DIV[i]) % 10U);

        if (d == 0U)
        {
            if (started != 0U)
            {
                zero_pending = 1U;
            }
        }
        else
        {
            if (zero_pending != 0U)
            {
                put2(n, CN0);
                zero_pending = 0U;
            }
            /* 十位且为 1 且前面没有更高位时，省略"一"：10 -> 十 */
            if (!((i == 2U) && (d == 1U) && (started == 0U)))
            {
                put_digit(n, d);
            }
            put2(n, CN_UNIT[i]);
            started = 1U;
        }
    }

    {
        uint8_t g = (uint8_t)(v % 10U);
        if (g != 0U)
        {
            if (zero_pending != 0U)
            {
                put2(n, CN0);
            }
            put_digit(n, g);
        }
    }
}

/* 1 位小数：入参单位 0.1（如 248 -> 二十四点八） */
static void put_dec1(uint16_t *n, int32_t v_x10)
{
    uint32_t a;

    if (v_x10 < 0)
    {
        put2(n, P_NEG);
        a = (uint32_t)(-v_x10);
    }
    else
    {
        a = (uint32_t)v_x10;
    }
    put_uint(n, (uint16_t)(a / 10U));
    put2(n, P_DOT);
    put_digit(n, (uint8_t)(a % 10U));
}

/* 2 位小数：入参单位 0.01（如 123 -> 一点二三） */
static void put_dec2(uint16_t *n, int32_t v_x100)
{
    uint32_t a;

    if (v_x100 < 0)
    {
        put2(n, P_NEG);
        a = (uint32_t)(-v_x100);
    }
    else
    {
        a = (uint32_t)v_x100;
    }
    put_uint(n, (uint16_t)(a / 100U));
    put2(n, P_DOT);
    put_digit(n, (uint8_t)((a / 10U) % 10U));
    put_digit(n, (uint8_t)(a % 10U));
}

static void build_weather(const WeatherData_t *w, uint16_t *len)
{
    *len = 0U;
    put2(len, P_TEMP);
    put_dec1(len, w->temp_x10);
    put2(len, P_DU);
    put2(len, P_COMMA);
    put2(len, P_HUM);
    put2(len, P_PERCENT);
    put_dec1(len, w->hum_x10);
    put2(len, P_COMMA);
    put2(len, P_PRESS);
    put_dec1(len, w->press_x10);
    put2(len, P_HPA);
}

static void build_inclination(const IncData_t *inc, uint16_t *len)
{
    *len = 0U;
    put2(len, P_INC);
    put2(len, P_HX);
    put_dec2(len, inc->x100);
    put2(len, P_DU);
    put2(len, P_COMMA);
    put2(len, P_ZX);
    put_dec2(len, inc->y100);
    put2(len, P_DU);
}

static void build_wind(const WindData_t *wind, uint16_t *len)
{
    *len = 0U;
    put2(len, P_WIND);
    put_dec1(len, wind->speed_x10);
    put2(len, P_MPS);
}

/* 倾角是否超限：任一轴绝对值 > 阈值 */
static uint8_t inc_over(const IncData_t *inc)
{
    int32_t ax = (int32_t)inc->x100;
    int32_t ay = (int32_t)inc->y100;

    if (ax < 0) { ax = -ax; }
    if (ay < 0) { ay = -ay; }

    return (uint8_t)(((ax > TTS_ALARM_INC_X100) ||
                      (ay > TTS_ALARM_INC_X100)) ? 1U : 0U);
}

/* 预警文本："倾角超限，横向八点三度，纵向负零点二度" */
static void build_alarm(const IncData_t *inc, uint16_t *len)
{
    *len = 0U;
    put2(len, P_INC);
    put2(len, P_OVER);
    put2(len, P_COMMA);
    put2(len, P_HX);
    put_dec2(len, inc->x100);
    put2(len, P_DU);
    put2(len, P_COMMA);
    put2(len, P_ZX);
    put_dec2(len, inc->y100);
    put2(len, P_DU);
}

static void queue_event(uint8_t event, const char *name)
{
    if ((s_pending & event) == 0U)
    {
        AppUart_Printf("[tts] queue %s\r\n", name);
    }
    s_pending |= event;
}

static void observe_weather(const WeatherData_t *w)
{
    if ((w == 0) || (w->seq == s_weatherSeen))
    {
        return;
    }
    s_weatherSeen = w->seq;

    if (w->online == 0U)
    {
        s_weatherReported = 0U;
        s_pending &= (uint8_t)~RPT_EVENT_WEATHER;
        return;
    }

    if ((s_weatherReported == 0U) ||
        (w->temp_x10 != s_weatherLast.temp_x10) ||
        (w->hum_x10 != s_weatherLast.hum_x10) ||
        (w->press_x10 != s_weatherLast.press_x10))
    {
        queue_event(RPT_EVENT_WEATHER, "weather");
    }
}

static void observe_inclination(const IncData_t *inc)
{
    if ((inc == 0) || (inc->seq == s_incSeen))
    {
        return;
    }
    s_incSeen = inc->seq;

    if (inc->online == 0U)
    {
        s_incReported = 0U;
        s_alarmCnt = 0U;
        s_pending &= (uint8_t)~RPT_EVENT_INC;
        return;
    }

    if (inc_over(inc) != 0U)
    {
        if (s_alarmCnt < TTS_ALARM_CONFIRM)
        {
            s_alarmCnt++;
        }
    }
    else
    {
        s_alarmCnt = 0U;
    }

    if ((s_incReported == 0U) ||
        (inc->x100 != s_incLast.x100) ||
        (inc->y100 != s_incLast.y100))
    {
        queue_event(RPT_EVENT_INC, "inclination");
    }
}

static void observe_wind(const WindData_t *wind)
{
    if ((wind == 0) || (wind->seq == s_windSeen))
    {
        return;
    }
    s_windSeen = wind->seq;

    if (wind->online == 0U)
    {
        s_windReported = 0U;
        s_pending &= (uint8_t)~RPT_EVENT_WIND;
        return;
    }

    if ((s_windReported == 0U) ||
        (wind->speed_x10 != s_windLast.speed_x10))
    {
        queue_event(RPT_EVENT_WIND, "wind");
    }
}

static uint8_t tts_can_send(uint32_t now)
{
    uint8_t busy = 0U;

    if ((uint32_t)(now - s_retryTick) < TTS_RETRY_MS)
    {
        return 0U;
    }

    if ((Tts_IsBusy(&busy) != 0) || (busy != 0U))
    {
        s_retryTick = now;
        return 0U;
    }

    return 1U;
}

static uint8_t select_pending_event(uint8_t *event_index)
{
    static const uint8_t events[3] = {
        RPT_EVENT_WEATHER, RPT_EVENT_INC, RPT_EVENT_WIND
    };
    uint8_t i;

    for (i = 0U; i < 3U; i++)
    {
        uint8_t index = (uint8_t)((s_nextEvent + i) % 3U);

        if ((s_pending & events[index]) != 0U)
        {
            *event_index = index;
            return events[index];
        }
    }

    return 0U;
}

/* ---------------- 对外接口 ---------------- */

void TtsReport_Init(void)
{
    uint32_t now = HAL_GetTick();

    s_pending         = 0U;
    s_lastTx          = now - TTS_REPORT_GAP_MS;
    s_retryTick       = now - TTS_RETRY_MS;
    s_weatherSeen     = 0U;
    s_incSeen         = 0U;
    s_windSeen        = 0U;
    s_weatherReported = 0U;
    s_incReported     = 0U;
    s_windReported    = 0U;
    s_alarmCnt        = 0U;
    s_alarm           = 0U;
    s_alarmTick       = 0U;
    s_nextEvent       = 0U;
}

void TtsReport_Tick(uint8_t tts_online,
                    const WeatherData_t *w,
                    const IncData_t *inc,
                    const WindData_t *wind)
{
    uint8_t  event = 0U;
    uint8_t  event_index = 0U;
    uint16_t len = 0U;
    uint32_t now;
    int      result;

    now = HAL_GetTick();

    /* 事件检测独立于 TTS 在线状态：离线期间的变化保留到恢复后播报。 */
    observe_weather(w);
    observe_inclination(inc);
    observe_wind(wind);

    if (tts_online == 0U)
    {
        return;
    }

    /* ---------- 预警优先：忙时等待，成功后才更新重播时刻 ---------- */
    if (s_alarmCnt >= TTS_ALARM_CONFIRM)
    {
        if (((s_alarm == 0U) || ((now - s_alarmTick) >= TTS_ALARM_PERIOD_MS)) &&
            (inc != 0) && (tts_can_send(now) != 0U))
        {
            build_alarm(inc, &len);
            AppUart_Printf("[tts] ALARM inc x=%d y=%d\r\n",
                           (int)inc->x100, (int)inc->y100);
            result = Tts_PlayText(s_buf, len);
            if (result == 0)
            {
                s_alarm = 1U;
                s_alarmTick = now;
                s_lastTx = now;
            }
            else
            {
                s_retryTick = now;
            }
        }
        return;
    }

    if (s_alarm != 0U)
    {
        s_alarm = 0U;
        AppUart_Printf("[tts] alarm cleared\r\n");
    }

    /* ---------- 普通事件队列 ---------- */
    if ((s_pending == 0U) ||
        ((now - s_lastTx) < TTS_REPORT_GAP_MS) ||
        (tts_can_send(now) == 0U))
    {
        return;
    }

    event = select_pending_event(&event_index);
    if (event == RPT_EVENT_WEATHER)
    {
        build_weather(w, &len);
        AppUart_Printf("[tts] report weather len=%u\r\n", (unsigned)len);
    }
    else if (event == RPT_EVENT_INC)
    {
        build_inclination(inc, &len);
        AppUart_Printf("[tts] report inclination len=%u\r\n", (unsigned)len);
    }
    else if (event == RPT_EVENT_WIND)
    {
        build_wind(wind, &len);
        AppUart_Printf("[tts] report wind len=%u\r\n", (unsigned)len);
    }
    else
    {
        return;
    }

    result = Tts_PlayText(s_buf, len);
    if (result != 0)
    {
        s_retryTick = now;
        return;
    }

    s_pending &= (uint8_t)~event;
    s_nextEvent = (uint8_t)((event_index + 1U) % 3U);
    s_lastTx = now;

    if ((event == RPT_EVENT_WEATHER) && (w != 0))
    {
        s_weatherLast = *w;
        s_weatherReported = 1U;
    }
    else if ((event == RPT_EVENT_INC) && (inc != 0))
    {
        s_incLast = *inc;
        s_incReported = 1U;
    }
    else if ((event == RPT_EVENT_WIND) && (wind != 0))
    {
        s_windLast = *wind;
        s_windReported = 1U;
    }
}
