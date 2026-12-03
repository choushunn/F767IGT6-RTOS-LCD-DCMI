#include "ota/ota_crc.h"

uint32_t OtaCrc32Begin(void)
{
  return 0xFFFFFFFFU;
}

uint32_t OtaCrc32Update(uint32_t state, const uint8_t *data, uint32_t length)
{
  uint32_t i;
  uint32_t bit;

  for (i = 0U; i < length; i++)
  {
    state ^= data[i];
    for (bit = 0U; bit < 8U; bit++)
    {
      if ((state & 1U) != 0U)
      {
        state = (state >> 1U) ^ 0xEDB88320U;
      }
      else
      {
        state >>= 1U;
      }
    }
  }

  return state;
}

uint32_t OtaCrc32End(uint32_t state)
{
  return state ^ 0xFFFFFFFFU;
}

uint32_t OtaCrc32(const uint8_t *data, uint32_t length)
{
  return OtaCrc32End(OtaCrc32Update(OtaCrc32Begin(), data, length));
}

uint16_t OtaCrc16Ccitt(const uint8_t *data, uint32_t length)
{
  uint16_t crc = 0xFFFFU;
  uint32_t i;
  uint32_t bit;

  for (i = 0U; i < length; i++)
  {
    crc ^= (uint16_t)((uint16_t)data[i] << 8U);
    for (bit = 0U; bit < 8U; bit++)
    {
      if ((crc & 0x8000U) != 0U)
      {
        crc = (uint16_t)((crc << 1U) ^ 0x1021U);
      }
      else
      {
        crc = (uint16_t)(crc << 1U);
      }
    }
  }

  return crc;
}
