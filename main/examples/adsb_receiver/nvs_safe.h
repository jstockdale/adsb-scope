/*
 * nvs_safe.h - run NVS (flash) work from any task.
 *
 * Writing flash - and reading it: esp_flash_read() does the same - disables
 * the cache through which PSRAM is reached. A task whose stack is in PSRAM
 * that writes or reads NVS trips ESP-IDF's
 * "esp_task_stack_is_sane_cache_disabled()" assert and restarts the
 * device. (A read NVS can answer from RAM - a key that does not exist - does
 * not touch flash, which is how the MeshCore identity's read passed until
 * the identity existed: the Meshy settings then restarted the device.) Even nvs_open(..., NVS_READWRITE) writes when the namespace is
 * new: that restarted coh4 to coh8 ~14 s into every boot (the console task).
 * Most application tasks here have PSRAM stacks (LVGL, Meshy, ...).
 *
 * nvs_safe_run(fn, arg) calls fn(arg) directly when the caller's stack is
 * in internal RAM, and otherwise in a short-lived task with an internal-RAM
 * stack, waiting for it to finish. fn must not touch the caller's stack
 * while it writes flash (pass globals, or copy what it needs first).
 */
#pragma once

#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_memory_utils.h"

typedef void (*nvs_safe_fn_t)(void *arg);

typedef struct {
    nvs_safe_fn_t fn;
    void *arg;
    SemaphoreHandle_t done;
} nvs_safe_job_t;

static inline void nvs_safe_task(void *p)
{
    nvs_safe_job_t *j = (nvs_safe_job_t *)p;
    nvs_safe_fn_t fn = j->fn;
    void *arg = j->arg;
    SemaphoreHandle_t done = j->done;
    fn(arg);
    xSemaphoreGive(done);
    vTaskDelete(NULL);
}

static inline bool nvs_safe_run(nvs_safe_fn_t fn, void *arg)
{
    int here;                                       // where this task's stack is
    if (esp_ptr_internal(&here)) {
        fn(arg);
        return true;
    }
    nvs_safe_job_t job = { fn, arg, xSemaphoreCreateBinary() };
    if (!job.done) {
        ESP_LOGE("NVS_SAFE", "no memory for a semaphore - NVS write skipped");
        return false;
    }
    // xTaskCreate takes the stack from internal RAM
    if (xTaskCreate(nvs_safe_task, "nvs_safe", 4096, &job, uxTaskPriorityGet(NULL), NULL) != pdPASS) {
        ESP_LOGE("NVS_SAFE", "no internal RAM for the NVS task - NVS write skipped");
        vSemaphoreDelete(job.done);
        return false;
    }
    xSemaphoreTake(job.done, portMAX_DELAY);
    vSemaphoreDelete(job.done);
    return true;
}
