#include "main.h"
#include "quadspi.h"

#include <string.h>

#include "ota/ota_crc.h"
#include "ota/ota_layout.h"
#include "ota/ota_storage.h"
#include "stm32f7xx_hal_flash.h"
#include "stm32f7xx_hal_flash_ex.h"

#define BOOT_COPY_BUFFER_SIZE 256U

static bool Bootloader_IsVectorValid(const uint8_t *vector)
{
  uint32_t stack_pointer;
  uint32_t reset_handler;

  stack_pointer = (uint32_t)vector[0] |
                  ((uint32_t)vector[1] << 8U) |
                  ((uint32_t)vector[2] << 16U) |
                  ((uint32_t)vector[3] << 24U);
  reset_handler = (uint32_t)vector[4] |
                  ((uint32_t)vector[5] << 8U) |
                  ((uint32_t)vector[6] << 16U) |
                  ((uint32_t)vector[7] << 24U);

  return (stack_pointer >= 0x20000000U) &&
         (stack_pointer <= 0x20080000U) &&
         ((stack_pointer & 0x7U) == 0U) &&
         ((reset_handler & 1U) != 0U) &&
         ((reset_handler & ~1U) >= OTA_APP_BASE_ADDR) &&
         ((reset_handler & ~1U) < (OTA_APP_BASE_ADDR + OTA_APP_SIZE_BYTES));
}

static bool Bootloader_IsApplicationValid(void)
{
  return Bootloader_IsVectorValid((const uint8_t *)OTA_APP_BASE_ADDR);
}

static bool Bootloader_EraseApplication(void)
{
  FLASH_EraseInitTypeDef erase = {0};
  uint32_t sector_error = 0U;

  erase.TypeErase = FLASH_TYPEERASE_SECTORS;
  erase.Banks = FLASH_BANK_1;
  erase.Sector = OTA_APP_FIRST_FLASH_SECTOR;
  erase.NbSectors = OTA_APP_FLASH_SECTOR_COUNT;
  erase.VoltageRange = FLASH_VOLTAGE_RANGE_3;

  return HAL_FLASHEx_Erase(&erase, &sector_error) == HAL_OK;
}

static bool Bootloader_ProgramWord(uint32_t address, uint32_t value)
{
  return HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD,
                           address,
                           (uint64_t)value) == HAL_OK;
}

static bool Bootloader_CopyActiveToBackup(uint32_t *backup_crc)
{
  const uint8_t *source = (const uint8_t *)OTA_APP_BASE_ADDR;
  uint8_t buffer[BOOT_COPY_BUFFER_SIZE];
  uint32_t state = OtaCrc32Begin();
  uint32_t offset;

  if (!Bootloader_IsApplicationValid() ||
      !OtaStorage_EraseBackup())
  {
    return false;
  }

  for (offset = 0U; offset < OTA_APP_SIZE_BYTES; offset += sizeof(buffer))
  {
    (void)memcpy(buffer, &source[offset], sizeof(buffer));
    if (!OtaStorage_WriteBackup(offset, buffer, sizeof(buffer)))
    {
      return false;
    }
    state = OtaCrc32Update(state, buffer, sizeof(buffer));
  }

  *backup_crc = OtaCrc32End(state);

  {
    uint32_t readback_crc;
    if (!OtaStorage_CalculateCrc(true, OTA_APP_SIZE_BYTES, &readback_crc) ||
        (readback_crc != *backup_crc))
    {
      return false;
    }
  }

  return true;
}

static bool Bootloader_InstallCandidate(const OtaManifest_t *manifest)
{
  uint8_t buffer[BOOT_COPY_BUFFER_SIZE];
  uint32_t offset;
  uint32_t state;
  bool success = true;
  FLASH_EraseInitTypeDef erase = {0};
  uint32_t sector_error = 0U;

  if (!OtaStorage_CalculateCrc(false, manifest->image_size, &state) ||
      (state != manifest->image_crc))
  {
    return false;
  }

  if (!OtaStorage_ReadCandidate(0U, buffer, 8U) ||
      !Bootloader_IsVectorValid(buffer))
  {
    return false;
  }

  erase.TypeErase = FLASH_TYPEERASE_SECTORS;
  erase.Banks = FLASH_BANK_1;
  erase.Sector = OTA_APP_FIRST_FLASH_SECTOR;
  erase.NbSectors = OTA_APP_FLASH_SECTOR_COUNT;
  erase.VoltageRange = FLASH_VOLTAGE_RANGE_3;

  if (HAL_FLASH_Unlock() != HAL_OK)
  {
    return false;
  }

  if (HAL_FLASHEx_Erase(&erase, &sector_error) != HAL_OK)
  {
    success = false;
  }

  for (offset = 0U; success && (offset < manifest->image_size); offset += sizeof(buffer))
  {
    uint32_t chunk = manifest->image_size - offset;
    uint32_t word_offset;

    if (chunk > sizeof(buffer))
    {
      chunk = sizeof(buffer);
    }
    (void)memset(buffer, 0xFF, sizeof(buffer));
    if (!OtaStorage_ReadCandidate(offset, buffer, chunk))
    {
      success = false;
      break;
    }

    for (word_offset = 0U; word_offset < chunk; word_offset += sizeof(uint32_t))
    {
      uint32_t word = 0xFFFFFFFFU;
      uint32_t remaining = chunk - word_offset;
      uint32_t copy_length = (remaining < sizeof(word)) ? remaining : sizeof(word);
      (void)memcpy(&word, &buffer[word_offset], copy_length);

      if (!Bootloader_ProgramWord(OTA_APP_BASE_ADDR + offset + word_offset, word))
      {
        success = false;
        break;
      }
    }
  }

  (void)HAL_FLASH_Lock();
  if (!success)
  {
    return false;
  }

  state = OtaCrc32((const uint8_t *)OTA_APP_BASE_ADDR, manifest->image_size);
  return (state == manifest->image_crc) && Bootloader_IsApplicationValid();
}

static bool Bootloader_RestoreBackup(uint32_t expected_crc)
{
  uint8_t buffer[BOOT_COPY_BUFFER_SIZE];
  uint32_t readback_crc;
  uint32_t offset;
  bool success = true;

  if ((expected_crc == 0U) ||
      !OtaStorage_CalculateCrc(true, OTA_APP_SIZE_BYTES, &readback_crc) ||
      (readback_crc != expected_crc))
  {
    return false;
  }

  if (HAL_FLASH_Unlock() != HAL_OK)
  {
    return false;
  }

  if (!Bootloader_EraseApplication())
  {
    success = false;
  }

  for (offset = 0U; success && (offset < OTA_APP_SIZE_BYTES); offset += sizeof(buffer))
  {
    uint32_t word_offset;

    if (!OtaStorage_ReadBackup(offset, buffer, sizeof(buffer)))
    {
      success = false;
      break;
    }

    for (word_offset = 0U; word_offset < sizeof(buffer); word_offset += sizeof(uint32_t))
    {
      uint32_t word;
      (void)memcpy(&word, &buffer[word_offset], sizeof(word));
      if (!Bootloader_ProgramWord(OTA_APP_BASE_ADDR + offset + word_offset, word))
      {
        success = false;
        break;
      }
    }
  }

  (void)HAL_FLASH_Lock();
  if (!success)
  {
    return false;
  }

  return (OtaCrc32((const uint8_t *)OTA_APP_BASE_ADDR, OTA_APP_SIZE_BYTES) == expected_crc) &&
         Bootloader_IsApplicationValid();
}

static bool Bootloader_SaveState(OtaManifest_t *manifest, OtaState_t state)
{
  manifest->sequence++;
  manifest->state = state;
  return OtaStorage_SaveManifest(manifest);
}

static bool Bootloader_MakeBackup(OtaManifest_t *manifest)
{
  uint32_t backup_crc;

  if (!Bootloader_SaveState(manifest, OTA_STATE_BACKING_UP) ||
      !Bootloader_CopyActiveToBackup(&backup_crc))
  {
    return false;
  }

  manifest->backup_crc = backup_crc;
  return Bootloader_SaveState(manifest, OTA_STATE_BACKUP_READY);
}

static bool Bootloader_Install(OtaManifest_t *manifest)
{
  if (!Bootloader_SaveState(manifest, OTA_STATE_INSTALLING))
  {
    return false;
  }

  if (!Bootloader_InstallCandidate(manifest))
  {
    (void)Bootloader_SaveState(manifest, OTA_STATE_ROLLBACK);
    if (Bootloader_RestoreBackup(manifest->backup_crc))
    {
      (void)Bootloader_SaveState(manifest, OTA_STATE_FAILED);
      return true;
    }
    return false;
  }

  if (!Bootloader_SaveState(manifest, OTA_STATE_TRIAL))
  {
    (void)Bootloader_SaveState(manifest, OTA_STATE_ROLLBACK);
    if (Bootloader_RestoreBackup(manifest->backup_crc))
    {
      (void)Bootloader_SaveState(manifest, OTA_STATE_FAILED);
      return true;
    }
    return false;
  }

  return true;
}

static void Bootloader_ProcessUpdate(void)
{
  OtaManifest_t manifest;

  if (!OtaStorage_Init() || !OtaStorage_LoadManifest(&manifest))
  {
    return;
  }

  if (manifest.state == OTA_STATE_READY)
  {
    uint32_t candidate_crc;
    uint8_t vector[8];

    if (!Bootloader_IsApplicationValid() ||
        !OtaStorage_CalculateCrc(false, manifest.image_size, &candidate_crc) ||
        (candidate_crc != manifest.image_crc) ||
        !OtaStorage_ReadCandidate(0U, vector, sizeof(vector)) ||
        !Bootloader_IsVectorValid(vector))
    {
      (void)Bootloader_SaveState(&manifest, OTA_STATE_FAILED);
      return;
    }

    if (!Bootloader_MakeBackup(&manifest))
    {
      return;
    }
  }
  else if (manifest.state == OTA_STATE_BACKING_UP)
  {
    if (!Bootloader_MakeBackup(&manifest))
    {
      return;
    }
  }
  else if (manifest.state == OTA_STATE_INSTALLING)
  {
    if (OtaCrc32((const uint8_t *)OTA_APP_BASE_ADDR, manifest.image_size) ==
          manifest.image_crc &&
        Bootloader_IsApplicationValid())
    {
      (void)Bootloader_SaveState(&manifest, OTA_STATE_TRIAL);
      return;
    }

    if (Bootloader_RestoreBackup(manifest.backup_crc))
    {
      (void)Bootloader_SaveState(&manifest, OTA_STATE_FAILED);
    }
    return;
  }
  else if ((manifest.state == OTA_STATE_ROLLBACK) ||
           (manifest.state == OTA_STATE_TRIAL))
  {
    if (Bootloader_RestoreBackup(manifest.backup_crc))
    {
      (void)Bootloader_SaveState(&manifest, OTA_STATE_FAILED);
    }
    return;
  }

  if (manifest.state == OTA_STATE_BACKUP_READY)
  {
    uint32_t backup_crc;
    if (!OtaStorage_CalculateCrc(true, OTA_APP_SIZE_BYTES, &backup_crc) ||
        (backup_crc != manifest.backup_crc))
    {
      (void)Bootloader_SaveState(&manifest, OTA_STATE_FAILED);
      return;
    }
    (void)Bootloader_Install(&manifest);
  }
}

static void Bootloader_JumpToApplication(void)
{
  uint32_t stack_pointer;
  uint32_t reset_handler;
  void (*application_reset)(void);

  if (!Bootloader_IsApplicationValid())
  {
    for (;;)
    {
      __WFI();
    }
  }

  stack_pointer = *(volatile uint32_t *)OTA_APP_BASE_ADDR;
  reset_handler = *(volatile uint32_t *)(OTA_APP_BASE_ADDR + 4U);
  application_reset = (void (*)(void))reset_handler;

  (void)HAL_QSPI_DeInit(&hqspi);
  /* Leave the application with the reset clock configuration before its C
   * runtime initializes SystemCoreClock and HAL configures the TIM7 tick. */
  if (HAL_RCC_DeInit() != HAL_OK)
  {
    Error_Handler();
  }
  __disable_irq();
  SysTick->CTRL = 0U;
  SysTick->LOAD = 0U;
  SysTick->VAL = 0U;
  SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
  for (uint32_t i = 0U; i < (sizeof(NVIC->ICER) / sizeof(NVIC->ICER[0])); i++)
  {
    NVIC->ICER[i] = 0xFFFFFFFFU;
    NVIC->ICPR[i] = 0xFFFFFFFFU;
  }

  SCB->VTOR = OTA_APP_BASE_ADDR;
  __DSB();
  __ISB();
  __set_CONTROL(0U);
  __set_MSP(stack_pointer);
  __DSB();
  __ISB();
  application_reset();

  for (;;)
  {
  }
}

void SystemClock_Config(void);

int main(void)
{
  HAL_Init();
  SystemClock_Config();
  MX_QUADSPI_Init();

  Bootloader_ProcessUpdate();
  Bootloader_JumpToApplication();
}

void Error_Handler(void)
{
  __disable_irq();
  for (;;)
  {
    __WFI();
  }
}
