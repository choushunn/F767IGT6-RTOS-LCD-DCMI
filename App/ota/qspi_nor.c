#include "ota/qspi_nor.h"
#include "ota/ota_layout.h"

#include <string.h>

#include "quadspi.h"

#define QSPI_CMD_WRITE_ENABLE       0x06U
#define QSPI_CMD_READ_STATUS        0x05U
#define QSPI_CMD_READ_JEDEC_ID      0x9FU
#define QSPI_CMD_READ_DATA          0x03U
#define QSPI_CMD_PAGE_PROGRAM       0x02U
#define QSPI_CMD_SECTOR_ERASE_4K    0x20U
#define QSPI_CMD_RESET_ENABLE       0x66U
#define QSPI_CMD_RESET_DEVICE       0x99U
#define QSPI_STATUS_WIP             0x01U
#define QSPI_TIMEOUT_SHORT_MS       100U
#define QSPI_TIMEOUT_PROGRAM_MS     1000U
#define QSPI_TIMEOUT_ERASE_MS       5000U

static uint32_t s_capacity;

static void QspiNor_FillCommand(QSPI_CommandTypeDef *command,
                                uint32_t instruction,
                                uint32_t address,
                                bool has_address,
                                uint32_t data_mode,
                                uint32_t length)
{
  (void)memset(command, 0, sizeof(*command));
  command->Instruction = instruction;
  command->InstructionMode = QSPI_INSTRUCTION_1_LINE;
  command->AddressMode = has_address ? QSPI_ADDRESS_1_LINE : QSPI_ADDRESS_NONE;
  command->AddressSize = QSPI_ADDRESS_24_BITS;
  command->Address = address;
  command->AlternateByteMode = QSPI_ALTERNATE_BYTES_NONE;
  command->DataMode = data_mode;
  command->NbData = length;
  command->DummyCycles = 0U;
  command->DdrMode = QSPI_DDR_MODE_DISABLE;
  command->DdrHoldHalfCycle = QSPI_DDR_HHC_ANALOG_DELAY;
  command->SIOOMode = QSPI_SIOO_INST_EVERY_CMD;
}

static bool QspiNor_SendCommand(uint32_t instruction)
{
  QSPI_CommandTypeDef command;

  QspiNor_FillCommand(&command, instruction, 0U, false, QSPI_DATA_NONE, 0U);
  return HAL_QSPI_Command(&hqspi, &command, QSPI_TIMEOUT_SHORT_MS) == HAL_OK;
}

static bool QspiNor_WriteEnable(void)
{
  return QspiNor_SendCommand(QSPI_CMD_WRITE_ENABLE);
}

static bool QspiNor_WaitReady(uint32_t timeout_ms)
{
  QSPI_CommandTypeDef command;
  QSPI_AutoPollingTypeDef polling;

  QspiNor_FillCommand(&command,
                      QSPI_CMD_READ_STATUS,
                      0U,
                      false,
                      QSPI_DATA_1_LINE,
                      1U);

  polling.Match = 0U;
  polling.Mask = QSPI_STATUS_WIP;
  polling.Interval = 0x10U;
  polling.StatusBytesSize = 1U;
  polling.MatchMode = QSPI_MATCH_MODE_AND;
  polling.AutomaticStop = QSPI_AUTOMATIC_STOP_ENABLE;

  return HAL_QSPI_AutoPolling(&hqspi, &command, &polling, timeout_ms) == HAL_OK;
}

bool QspiNor_Init(void)
{
  QSPI_CommandTypeDef command;
  uint8_t jedec_id[3];

  s_capacity = 0U;

  if (!QspiNor_SendCommand(QSPI_CMD_RESET_ENABLE) ||
      !QspiNor_SendCommand(QSPI_CMD_RESET_DEVICE))
  {
    return false;
  }
  HAL_Delay(1U);

  QspiNor_FillCommand(&command,
                      QSPI_CMD_READ_JEDEC_ID,
                      0U,
                      false,
                      QSPI_DATA_1_LINE,
                      sizeof(jedec_id));
  if ((HAL_QSPI_Command(&hqspi, &command, QSPI_TIMEOUT_SHORT_MS) != HAL_OK) ||
      (HAL_QSPI_Receive(&hqspi, jedec_id, QSPI_TIMEOUT_SHORT_MS) != HAL_OK))
  {
    return false;
  }

  if ((jedec_id[0] == 0x00U) || (jedec_id[0] == 0xFFU) ||
      (jedec_id[2] < 21U) || (jedec_id[2] > 25U))
  {
    return false;
  }

  s_capacity = 1UL << jedec_id[2];
  return s_capacity >= OTA_QSPI_REQUIRED_BYTES;
}

uint32_t QspiNor_GetCapacity(void)
{
  return s_capacity;
}

bool QspiNor_Read(uint32_t address, uint8_t *data, uint32_t length)
{
  QSPI_CommandTypeDef command;

  if ((data == NULL) || (length == 0U) ||
      (address > s_capacity) || (length > (s_capacity - address)))
  {
    return false;
  }

  QspiNor_FillCommand(&command,
                      QSPI_CMD_READ_DATA,
                      address,
                      true,
                      QSPI_DATA_1_LINE,
                      length);
  return (HAL_QSPI_Command(&hqspi, &command, QSPI_TIMEOUT_SHORT_MS) == HAL_OK) &&
         (HAL_QSPI_Receive(&hqspi, data, QSPI_TIMEOUT_SHORT_MS) == HAL_OK);
}

bool QspiNor_Program(uint32_t address, const uint8_t *data, uint32_t length)
{
  uint32_t remaining = length;

  if ((data == NULL) || (length == 0U) ||
      (address > s_capacity) || (length > (s_capacity - address)))
  {
    return false;
  }

  while (remaining > 0U)
  {
    QSPI_CommandTypeDef command;
    uint32_t page_offset = address % OTA_QSPI_PAGE_SIZE;
    uint32_t page_room = OTA_QSPI_PAGE_SIZE - page_offset;
    uint32_t chunk = (remaining < page_room) ? remaining : page_room;

    if (!QspiNor_WriteEnable())
    {
      return false;
    }

    QspiNor_FillCommand(&command,
                        QSPI_CMD_PAGE_PROGRAM,
                        address,
                        true,
                        QSPI_DATA_1_LINE,
                        chunk);
    if ((HAL_QSPI_Command(&hqspi, &command, QSPI_TIMEOUT_SHORT_MS) != HAL_OK) ||
        (HAL_QSPI_Transmit(&hqspi, (uint8_t *)data, QSPI_TIMEOUT_PROGRAM_MS) != HAL_OK) ||
        !QspiNor_WaitReady(QSPI_TIMEOUT_PROGRAM_MS))
    {
      return false;
    }

    address += chunk;
    data += chunk;
    remaining -= chunk;
  }

  return true;
}

bool QspiNor_Erase4K(uint32_t address)
{
  QSPI_CommandTypeDef command;

  if (((address % OTA_QSPI_ERASE_SIZE) != 0U) ||
      (address > s_capacity) ||
      (OTA_QSPI_ERASE_SIZE > (s_capacity - address)))
  {
    return false;
  }

  if (!QspiNor_WriteEnable())
  {
    return false;
  }

  QspiNor_FillCommand(&command,
                      QSPI_CMD_SECTOR_ERASE_4K,
                      address,
                      true,
                      QSPI_DATA_NONE,
                      0U);

  return (HAL_QSPI_Command(&hqspi, &command, QSPI_TIMEOUT_SHORT_MS) == HAL_OK) &&
         QspiNor_WaitReady(QSPI_TIMEOUT_ERASE_MS);
}

bool QspiNor_EraseRange(uint32_t address, uint32_t length)
{
  uint32_t end;

  if ((length == 0U) ||
      ((address % OTA_QSPI_ERASE_SIZE) != 0U) ||
      ((length % OTA_QSPI_ERASE_SIZE) != 0U) ||
      (address > s_capacity) ||
      (length > (s_capacity - address)))
  {
    return false;
  }

  end = address + length;
  while (address < end)
  {
    if (!QspiNor_Erase4K(address))
    {
      return false;
    }
    address += OTA_QSPI_ERASE_SIZE;
  }

  return true;
}
