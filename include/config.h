/////////////////////////////////////////////////////////////////
// Pin assignments and build-time configuration                //
/////////////////////////////////////////////////////////////////

#pragma once

#ifndef config_h
#define config_h

#define RT1_PIN 36
#define RT2_IO 32
#define HEAT_PIN 14
#define MOTO_PIN 27
#define VCC_PIN 27
#define ZERO_PIN 25
#define BUZZ_PIN 12
#define HEAT2_PIN 33
#define START_PIN 16
#define STOP_PIN 4
#define INC_PIN 18
#define DEC_PIN 5

#define SIZE_PIN 13
#define MODE_PIN 2
#define AMAX 4095
#define PWM_CHANNEL 0

#define PWR_LED 25
#define RUN_LED 26
#define MYTZ TZ_America_Los_Angeles
#define HTTP_PORT 80

// WiFi credentials, OTA password and the SPIFFS editor login live in
// secrets.h, which is gitignored. Copy secrets.h.example to secrets.h
// and fill in your own values before building.
#include "secrets.h"

#endif