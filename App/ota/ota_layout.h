#ifndef OTA_LAYOUT_H
#define OTA_LAYOUT_H

#define OTA_BOOT_BASE_ADDR          0x08000000U
#define OTA_BOOT_SIZE_BYTES         0x00020000U
#define OTA_APP_BASE_ADDR           0x08020000U
#define OTA_APP_SIZE_BYTES          0x000E0000U
#define OTA_APP_FIRST_FLASH_SECTOR  4U
#define OTA_APP_FLASH_SECTOR_COUNT  4U

#define OTA_QSPI_META_A_ADDR        0x00000000U
#define OTA_QSPI_META_B_ADDR        0x00001000U
#define OTA_QSPI_ERASE_SIZE         0x00001000U
#define OTA_QSPI_PAGE_SIZE          0x00000100U
#define OTA_QSPI_STAGE_ADDR         0x00010000U
#define OTA_QSPI_BACKUP_ADDR        0x00100000U
#define OTA_QSPI_REQUIRED_BYTES     0x00200000U

#define OTA_FRAME_SYNC_0            0xA5U
#define OTA_FRAME_SYNC_1            0x5AU
#define OTA_PROTOCOL_VERSION        1U
#define OTA_FRAME_MAX_DATA          256U

#define OTA_FRAME_BEGIN             1U
#define OTA_FRAME_DATA              2U
#define OTA_FRAME_END               3U
#define OTA_FRAME_CANCEL            4U
#define OTA_FRAME_RESPONSE          0x80U

#define OTA_RESPONSE_OK             0U
#define OTA_RESPONSE_BAD_FRAME      1U
#define OTA_RESPONSE_BAD_STATE      2U
#define OTA_RESPONSE_BAD_SEQUENCE   3U
#define OTA_RESPONSE_FLASH_ERROR    4U
#define OTA_RESPONSE_BAD_IMAGE      5U
#define OTA_RESPONSE_BUSY           6U

#endif
