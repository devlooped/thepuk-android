#pragma once
#include "FreeRTOS.h"

// Binary semaphore = queue of length 1 with zero-size items.
#define xSemaphoreCreateBinary() xQueueCreate(1, 0)
#define xSemaphoreGive(s) xQueueSend((s), nullptr, 0)
#define xSemaphoreTake(s, wait) xQueueReceive((s), nullptr, (wait))
#define vSemaphoreDelete(s) vQueueDelete(s)
