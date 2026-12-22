// Host-test stub for freertos/FreeRTOS.h
#pragma once

#include <stdint.h>

typedef int TickType_t;
typedef int BaseType_t;
typedef unsigned int UBaseType_t;

#define pdMS_TO_TICKS(ms) (ms)
#define portTICK_PERIOD_MS 1
#define portMAX_DELAY 0x7fffffff
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1

#define BIT0 0x00000001
#define BIT1 0x00000002
#define BIT2 0x00000004

// The heap hook tests inject failures synchronously.
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL_SAFE(mux) ((void) (mux))
#define portEXIT_CRITICAL_SAFE(mux) ((void) (mux))
