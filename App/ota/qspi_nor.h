#ifndef QSPI_NOR_H
#define QSPI_NOR_H

#include <stdbool.h>
#include <stdint.h>

bool QspiNor_Init(void);
uint32_t QspiNor_GetCapacity(void);
bool QspiNor_Read(uint32_t address, uint8_t *data, uint32_t length);
bool QspiNor_Program(uint32_t address, const uint8_t *data, uint32_t length);
bool QspiNor_Erase4K(uint32_t address);
bool QspiNor_EraseRange(uint32_t address, uint32_t length);

#endif
