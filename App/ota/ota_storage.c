#include "ota/ota_storage.h"

#include <string.h>

#include "ota/ota_crc.h"
#include "ota/ota_layout.h"
#include "ota/qspi_nor.h"

#define OTA_MANIFEST_MAGIC          0x4D41544FU
#define OTA_MANIFEST_VERSION        1U
#define OTA_MANIFEST_BYTES          32U
#define OTA_MANIFEST_CRC_OFFSET     28U

static uint32_t s_active_manifest_address;
static uint32_t s_capacity;
static bool s_initialized;

static void OtaStorage_PutU32(uint8_t *destination, uint32_t value)
{
  destination[0] = (uint8_t)value;
  destination[1] = (uint8_t)(value >> 8U);
  destination[2] = (uint8_t)(value >> 16U);
  destination[3] = (uint8_t)(value >> 24U);
}

static uint32_t OtaStorage_GetU32(const uint8_t *source)
{
  return (uint32_t)source[0] |
         ((uint32_t)source[1] << 8U) |
         ((uint32_t)source[2] << 16U) |
         ((uint32_t)source[3] << 24U);
}

static bool OtaStorage_ReadManifestAt(uint32_t address, OtaManifest_t *manifest)
{
  uint8_t raw[OTA_MANIFEST_BYTES];

  if (!QspiNor_Read(address, raw, sizeof(raw)) ||
      (OtaStorage_GetU32(&raw[0]) != OTA_MANIFEST_MAGIC) ||
      (OtaStorage_GetU32(&raw[4]) != OTA_MANIFEST_VERSION) ||
      (OtaStorage_GetU32(&raw[28]) != OtaCrc32(raw, OTA_MANIFEST_CRC_OFFSET)))
  {
    return false;
  }

  manifest->sequence = OtaStorage_GetU32(&raw[8]);
  manifest->state = (OtaState_t)OtaStorage_GetU32(&raw[12]);
  manifest->image_size = OtaStorage_GetU32(&raw[16]);
  manifest->image_crc = OtaStorage_GetU32(&raw[20]);
  manifest->backup_crc = OtaStorage_GetU32(&raw[24]);

  if ((manifest->state > OTA_STATE_FAILED) ||
      (manifest->image_size > OTA_APP_SIZE_BYTES))
  {
    return false;
  }

  return true;
}

bool OtaStorage_Init(void)
{
  OtaManifest_t manifest_a;
  OtaManifest_t manifest_b;
  bool valid_a;
  bool valid_b;

  s_initialized = false;
  s_active_manifest_address = 0U;
  s_capacity = 0U;

  if (!QspiNor_Init())
  {
    return false;
  }

  s_capacity = QspiNor_GetCapacity();
  if (s_capacity < OTA_QSPI_REQUIRED_BYTES)
  {
    return false;
  }

  valid_a = OtaStorage_ReadManifestAt(OTA_QSPI_META_A_ADDR, &manifest_a);
  valid_b = OtaStorage_ReadManifestAt(OTA_QSPI_META_B_ADDR, &manifest_b);

  if (valid_a && valid_b)
  {
    s_active_manifest_address =
      ((int32_t)(manifest_b.sequence - manifest_a.sequence) > 0) ?
        OTA_QSPI_META_B_ADDR : OTA_QSPI_META_A_ADDR;
  }
  else if (valid_a)
  {
    s_active_manifest_address = OTA_QSPI_META_A_ADDR;
  }
  else if (valid_b)
  {
    s_active_manifest_address = OTA_QSPI_META_B_ADDR;
  }

  s_initialized = true;
  return true;
}

bool OtaStorage_LoadManifest(OtaManifest_t *manifest)
{
  if (!s_initialized || (manifest == NULL))
  {
    return false;
  }

  if (s_active_manifest_address == OTA_QSPI_META_A_ADDR)
  {
    return OtaStorage_ReadManifestAt(OTA_QSPI_META_A_ADDR, manifest);
  }

  if (s_active_manifest_address == OTA_QSPI_META_B_ADDR)
  {
    return OtaStorage_ReadManifestAt(OTA_QSPI_META_B_ADDR, manifest);
  }

  return false;
}

bool OtaStorage_SaveManifest(const OtaManifest_t *manifest)
{
  uint8_t raw[OTA_MANIFEST_BYTES];
  uint8_t verify[OTA_MANIFEST_BYTES];
  uint32_t target_address;
  OtaManifest_t parsed;

  if (!s_initialized || (manifest == NULL) ||
      (manifest->state > OTA_STATE_FAILED) ||
      (manifest->image_size > OTA_APP_SIZE_BYTES))
  {
    return false;
  }

  if (s_active_manifest_address == OTA_QSPI_META_A_ADDR)
  {
    target_address = OTA_QSPI_META_B_ADDR;
  }
  else
  {
    target_address = OTA_QSPI_META_A_ADDR;
  }

  (void)memset(raw, 0xFF, sizeof(raw));
  OtaStorage_PutU32(&raw[0], OTA_MANIFEST_MAGIC);
  OtaStorage_PutU32(&raw[4], OTA_MANIFEST_VERSION);
  OtaStorage_PutU32(&raw[8], manifest->sequence);
  OtaStorage_PutU32(&raw[12], (uint32_t)manifest->state);
  OtaStorage_PutU32(&raw[16], manifest->image_size);
  OtaStorage_PutU32(&raw[20], manifest->image_crc);
  OtaStorage_PutU32(&raw[24], manifest->backup_crc);
  OtaStorage_PutU32(&raw[28], OtaCrc32(raw, OTA_MANIFEST_CRC_OFFSET));

  if (!QspiNor_Erase4K(target_address) ||
      !QspiNor_Program(target_address, raw, sizeof(raw)) ||
      !QspiNor_Read(target_address, verify, sizeof(verify)) ||
      (memcmp(raw, verify, sizeof(raw)) != 0) ||
      !OtaStorage_ReadManifestAt(target_address, &parsed))
  {
    return false;
  }

  s_active_manifest_address = target_address;
  return true;
}

bool OtaStorage_SetState(OtaState_t state)
{
  OtaManifest_t manifest;

  if (!OtaStorage_LoadManifest(&manifest))
  {
    (void)memset(&manifest, 0, sizeof(manifest));
  }

  manifest.sequence++;
  manifest.state = state;
  return OtaStorage_SaveManifest(&manifest);
}

bool OtaStorage_BeginUpload(uint32_t image_size, uint32_t image_crc)
{
  OtaManifest_t manifest;
  uint32_t erase_length;

  if (!s_initialized || (image_size == 0U) ||
      (image_size > OTA_APP_SIZE_BYTES))
  {
    return false;
  }

  (void)memset(&manifest, 0, sizeof(manifest));
  if (OtaStorage_LoadManifest(&manifest))
  {
    manifest.sequence++;
  }
  manifest.state = OTA_STATE_RECEIVING;
  manifest.image_size = image_size;
  manifest.image_crc = image_crc;
  manifest.backup_crc = 0U;

  if (!OtaStorage_SaveManifest(&manifest))
  {
    return false;
  }

  erase_length = (image_size + OTA_QSPI_ERASE_SIZE - 1U) &
                 ~(OTA_QSPI_ERASE_SIZE - 1U);
  return QspiNor_EraseRange(OTA_QSPI_STAGE_ADDR, erase_length);
}

bool OtaStorage_WriteCandidate(uint32_t offset, const uint8_t *data, uint32_t length)
{
  OtaManifest_t manifest;

  if (!OtaStorage_LoadManifest(&manifest) ||
      (manifest.state != OTA_STATE_RECEIVING) ||
      (offset > manifest.image_size) ||
      (length > (manifest.image_size - offset)))
  {
    return false;
  }

  return QspiNor_Program(OTA_QSPI_STAGE_ADDR + offset, data, length);
}

bool OtaStorage_ReadCandidate(uint32_t offset, uint8_t *data, uint32_t length)
{
  if (!s_initialized || (offset > OTA_APP_SIZE_BYTES) ||
      (length > (OTA_APP_SIZE_BYTES - offset)))
  {
    return false;
  }

  return QspiNor_Read(OTA_QSPI_STAGE_ADDR + offset, data, length);
}

bool OtaStorage_EraseBackup(void)
{
  return s_initialized &&
         QspiNor_EraseRange(OTA_QSPI_BACKUP_ADDR, OTA_APP_SIZE_BYTES);
}

bool OtaStorage_WriteBackup(uint32_t offset, const uint8_t *data, uint32_t length)
{
  if (!s_initialized || (offset > OTA_APP_SIZE_BYTES) ||
      (length > (OTA_APP_SIZE_BYTES - offset)))
  {
    return false;
  }

  return QspiNor_Program(OTA_QSPI_BACKUP_ADDR + offset, data, length);
}

bool OtaStorage_ReadBackup(uint32_t offset, uint8_t *data, uint32_t length)
{
  if (!s_initialized || (offset > OTA_APP_SIZE_BYTES) ||
      (length > (OTA_APP_SIZE_BYTES - offset)))
  {
    return false;
  }

  return QspiNor_Read(OTA_QSPI_BACKUP_ADDR + offset, data, length);
}

bool OtaStorage_CalculateCrc(bool backup, uint32_t length, uint32_t *crc)
{
  uint8_t buffer[OTA_QSPI_PAGE_SIZE];
  uint32_t state = OtaCrc32Begin();
  uint32_t offset = 0U;

  if (!s_initialized || (crc == NULL) || (length > OTA_APP_SIZE_BYTES))
  {
    return false;
  }

  while (offset < length)
  {
    uint32_t chunk = length - offset;
    if (chunk > sizeof(buffer))
    {
      chunk = sizeof(buffer);
    }

    if (backup)
    {
      if (!OtaStorage_ReadBackup(offset, buffer, chunk))
      {
        return false;
      }
    }
    else if (!OtaStorage_ReadCandidate(offset, buffer, chunk))
    {
      return false;
    }

    state = OtaCrc32Update(state, buffer, chunk);
    offset += chunk;
  }

  *crc = OtaCrc32End(state);
  return true;
}
