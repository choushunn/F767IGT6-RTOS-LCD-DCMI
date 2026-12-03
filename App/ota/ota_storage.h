#ifndef OTA_STORAGE_H
#define OTA_STORAGE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum
{
  OTA_STATE_EMPTY = 0U,
  OTA_STATE_RECEIVING = 1U,
  OTA_STATE_READY = 2U,
  OTA_STATE_BACKING_UP = 3U,
  OTA_STATE_BACKUP_READY = 4U,
  OTA_STATE_INSTALLING = 5U,
  OTA_STATE_TRIAL = 6U,
  OTA_STATE_CONFIRMED = 7U,
  OTA_STATE_ROLLBACK = 8U,
  OTA_STATE_FAILED = 9U
} OtaState_t;

typedef struct
{
  uint32_t sequence;
  OtaState_t state;
  uint32_t image_size;
  uint32_t image_crc;
  uint32_t backup_crc;
} OtaManifest_t;

bool OtaStorage_Init(void);
bool OtaStorage_LoadManifest(OtaManifest_t *manifest);
bool OtaStorage_SaveManifest(const OtaManifest_t *manifest);
bool OtaStorage_SetState(OtaState_t state);
bool OtaStorage_BeginUpload(uint32_t image_size, uint32_t image_crc);
bool OtaStorage_WriteCandidate(uint32_t offset, const uint8_t *data, uint32_t length);
bool OtaStorage_ReadCandidate(uint32_t offset, uint8_t *data, uint32_t length);
bool OtaStorage_EraseBackup(void);
bool OtaStorage_WriteBackup(uint32_t offset, const uint8_t *data, uint32_t length);
bool OtaStorage_ReadBackup(uint32_t offset, uint8_t *data, uint32_t length);
bool OtaStorage_CalculateCrc(bool backup, uint32_t length, uint32_t *crc);

#endif
