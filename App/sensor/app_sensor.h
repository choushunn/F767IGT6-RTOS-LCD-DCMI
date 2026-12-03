#ifndef APP_SENSOR_H
#define APP_SENSOR_H

#include <stdint.h>

#include "anemometer.h"
#include "inclinometer.h"
#include "weather.h"

typedef struct
{
  WeatherData_t weather;
  IncData_t inclinometer;
  WindData_t wind;
  uint8_t tts_online;
  uint32_t version;
} AppSensorSnapshot_t;

void AppSensors_TaskCreate(void);
void AppSensors_GetSnapshot(AppSensorSnapshot_t *snapshot);

#endif /* APP_SENSOR_H */
