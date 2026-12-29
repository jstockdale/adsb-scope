// ondemand_task.c - see ondemand_task.h.
#include "ondemand_task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

static const char *TAG = "ondemand";

void od_task_init(od_task_t *t)
{
    if (t->wake == NULL)
        t->wake = xSemaphoreCreateBinaryStatic(&t->wake_buf);
}

bool od_task_request(od_task_t *t)
{
    taskENTER_CRITICAL(&t->mux);
    bool create = od_request(&t->st);
    taskEXIT_CRITICAL(&t->mux);

    if (!create) {
        // A task exists: wake it in case it is lingering. A give that no one
        // takes is harmless; the next take just polls once more.
        xSemaphoreGive(t->wake);
        return true;
    }

    TaskHandle_t h = NULL;
    if (xTaskCreateWithCaps(t->fn, t->name, t->stack, t, t->prio, &h, MALLOC_CAP_SPIRAM) != pdPASS) {
        taskENTER_CRITICAL(&t->mux);
        od_create_failed(&t->st);
        taskEXIT_CRITICAL(&t->mux);
        ESP_LOGE(TAG, "%s: could not create the task (%lu-byte stack in PSRAM)",
                 t->name, (unsigned long)t->stack);
        return false;
    }
    taskENTER_CRITICAL(&t->mux);
    t->created++;
    taskEXIT_CRITICAL(&t->mux);
    return true;
}

void od_task_cancel(od_task_t *t)
{
    taskENTER_CRITICAL(&t->mux);
    od_cancel(&t->st);
    taskEXIT_CRITICAL(&t->mux);
    xSemaphoreGive(t->wake);   // a lingering task ends sooner; harmless otherwise
}

bool od_task_alive(od_task_t *t)
{
    taskENTER_CRITICAL(&t->mux);
    bool alive = t->st.alive;
    taskEXIT_CRITICAL(&t->mux);
    return alive;
}

bool od_task_next(od_task_t *t)
{
    bool may_exit = !t->consume || t->linger_ms == 0;
    for (;;) {
        taskENTER_CRITICAL(&t->mux);
        od_step_t step = od_poll(&t->st, t->consume, may_exit);
        taskEXIT_CRITICAL(&t->mux);

        if (step == OD_RUN)
            return true;
        if (step == OD_EXIT)
            return false;
        // OD_WAIT: linger. A request during the wait gives the semaphore;
        // a quiet linger ends with may_exit, and the next poll decides.
        if (xSemaphoreTake(t->wake, pdMS_TO_TICKS(t->linger_ms)) != pdTRUE)
            may_exit = true;
    }
}

// Room the helper task below needs: its TCB and a configMINIMAL_STACK_SIZE
// stack, in internal RAM, with some to spare.
#define OD_END_INTERNAL_MIN 6144

void od_task_end(void)
{
    // A WithCaps task deleting itself: IDF 5.4 creates a short-lived helper
    // task (internal RAM) to free the PSRAM stack and the TCB, and aborts if
    // it cannot. Internal RAM dips during boot and TLS set-up, so wait for
    // room. The state already says no task exists, so a request meanwhile
    // creates a new one; this one runs nothing more.
    while (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < OD_END_INTERNAL_MIN)
        vTaskDelay(pdMS_TO_TICKS(500));
    vTaskDeleteWithCaps(NULL);
    for (;;)
        vTaskDelay(portMAX_DELAY);
}
