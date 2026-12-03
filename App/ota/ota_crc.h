#ifndef OTA_CRC_H
#define OTA_CRC_H

#include <stdint.h>

uint32_t OtaCrc32Begin(void);
uint32_t OtaCrc32Update(uint32_t state, const uint8_t *data, uint32_t length);
uint32_t OtaCrc32End(uint32_t state);
uint32_t OtaCrc32(const uint8_t *data, uint32_t length);
uint16_t OtaCrc16Ccitt(const uint8_t *data, uint32_t length);

#endif
