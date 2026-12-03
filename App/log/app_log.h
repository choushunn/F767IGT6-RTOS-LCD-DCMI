#ifndef APP_LOG_H
#define APP_LOG_H

#include <stdint.h>

void AppLog_Init(void);
void AppLog_Printf(const char *format, ...);
void AppLog_Write(const char *data, uint32_t length);
uint32_t AppLog_GetDroppedCount(void);

#endif
