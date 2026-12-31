#pragma once

// The end of a task with its stack in PSRAM (xTaskCreatePinnedToCoreWithCaps). vTaskDeleteWithCaps(NULL) makes a task in internal RAM for
// that and ends the program if there is none left; the timer task is always there.
#ifdef vTaskDeleteWithCaps      // the simulation on a PC
#define psram_task_end() vTaskDeleteWithCaps(NULL)
#else
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "freertos/timers.h"

static inline void psram_task_reap(void *task, uint32_t unused)
{
    vTaskDeleteWithCaps(task);
}

static inline void psram_task_end(void)
{
    while (xTimerPendFunctionCall(psram_task_reap, xTaskGetCurrentTaskHandle(), 0, portMAX_DELAY) != pdPASS) vTaskDelay(1);
    while (true) vTaskSuspend(NULL);
}
#endif
