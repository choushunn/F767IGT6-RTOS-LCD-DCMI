#include "log/app_log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "stm32f7xx_hal.h"

#define APP_LOG_RTT_BUFFER_SIZE 8192U
#define APP_LOG_MESSAGE_SIZE     192U
#define RTT_MODE_NO_BLOCK_SKIP  2U

typedef struct
{
  const char *name;
  char *buffer;
  uint32_t size;
  volatile uint32_t write_offset;
  volatile uint32_t read_offset;
  uint32_t flags;
} AppRttBuffer;

typedef struct
{
  char id[16];
  uint32_t max_up_buffers;
  uint32_t max_down_buffers;
  AppRttBuffer up[1];
  AppRttBuffer down[1];
} AppRttControlBlock;

static char s_rtt_buffer[APP_LOG_RTT_BUFFER_SIZE];
static char s_rtt_down_buffer[16];
static volatile uint32_t s_dropped_count;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((used, section(".SEGGER_RTT"), aligned(4)))
#endif
AppRttControlBlock _SEGGER_RTT =
{
  "SEGGER RTT",
  1U,
  1U,
  {
    {
      "Terminal",
      s_rtt_buffer,
      APP_LOG_RTT_BUFFER_SIZE,
      0U,
      0U,
      RTT_MODE_NO_BLOCK_SKIP
    }
  },
  {
    {
      "Terminal",
      s_rtt_down_buffer,
      sizeof(s_rtt_down_buffer),
      0U,
      0U,
      RTT_MODE_NO_BLOCK_SKIP
    }
  }
};

void AppLog_Write(const char *data, uint32_t length)
{
  AppRttBuffer *channel = &_SEGGER_RTT.up[0];
  uint32_t primask;
  uint32_t write_offset;
  uint32_t read_offset;
  uint32_t free_space;
  uint32_t first_part;

  if ((data == NULL) || (length == 0U) || (length >= channel->size))
  {
    return;
  }

  primask = __get_PRIMASK();
  __disable_irq();

  write_offset = channel->write_offset;
  read_offset = channel->read_offset;
  if ((write_offset >= channel->size) || (read_offset >= channel->size))
  {
    channel->write_offset = 0U;
    channel->read_offset = 0U;
    s_dropped_count++;
    __set_PRIMASK(primask);
    return;
  }

  if (read_offset > write_offset)
  {
    free_space = read_offset - write_offset - 1U;
  }
  else
  {
    free_space = channel->size - write_offset + read_offset - 1U;
  }

  if (length > free_space)
  {
    s_dropped_count++;
    __set_PRIMASK(primask);
    return;
  }

  first_part = channel->size - write_offset;
  if (first_part > length)
  {
    first_part = length;
  }

  (void)memcpy(&channel->buffer[write_offset], data, first_part);
  if (length > first_part)
  {
    (void)memcpy(channel->buffer, &data[first_part], length - first_part);
  }

  write_offset += length;
  if (write_offset >= channel->size)
  {
    write_offset -= channel->size;
  }

  __DMB();
  channel->write_offset = write_offset;
  __set_PRIMASK(primask);
}

void AppLog_Init(void)
{
  uint32_t primask = __get_PRIMASK();
  __disable_irq();

  _SEGGER_RTT.up[0].write_offset = 0U;
  _SEGGER_RTT.up[0].read_offset = 0U;
  _SEGGER_RTT.down[0].write_offset = 0U;
  _SEGGER_RTT.down[0].read_offset = 0U;
  s_dropped_count = 0U;

  __DMB();
  __set_PRIMASK(primask);
}

void AppLog_Printf(const char *format, ...)
{
  char message[APP_LOG_MESSAGE_SIZE];
  int length;
  va_list args;

  if (format == NULL)
  {
    return;
  }

  va_start(args, format);
  length = vsnprintf(message, sizeof(message), format, args);
  va_end(args);

  if (length <= 0)
  {
    return;
  }

  if ((uint32_t)length >= sizeof(message))
  {
    length = (int)sizeof(message) - 1;
  }

  AppLog_Write(message, (uint32_t)length);
}

uint32_t AppLog_GetDroppedCount(void)
{
  return s_dropped_count;
}
