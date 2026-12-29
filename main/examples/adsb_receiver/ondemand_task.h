// ondemand_task.h - FreeRTOS tasks that are created when there is work and
// end when there is none (plan S2c). The state rules are in ondemand.h.
//
// Use:
//   static void buzz_task(void *arg) {
//       od_task_t *t = (od_task_t *)arg;
//       while (od_task_next(t)) { ...one job or one pass... }
//       od_task_end();              // deletes the task; does not return
//   }
//   static od_task_t s_buzz = OD_TASK("buzz", buzz_task, 4096, 2, OD_ONE_SHOT, 3000);
//   od_task_init(&s_buzz);          // once, at boot
//   od_task_request(&s_buzz);       // from any task (not an ISR)
//
// A request wakes the task through a binary semaphore that lives as long as
// the od_task_t does, so a request never touches a task that is ending.
// Stacks are in PSRAM (xTaskCreateWithCaps), like the boot-time tasks were.
#ifndef ONDEMAND_TASK_H
#define ONDEMAND_TASK_H

#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "ondemand.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OD_ONE_SHOT true    // each request is a job the task takes
#define OD_SWITCHED false   // a request switches the task on, od_task_cancel off

typedef struct {
    const char *name;
    TaskFunction_t fn;        // gets the od_task_t * as its argument
    uint32_t stack;           // bytes, in PSRAM
    UBaseType_t prio;
    bool consume;             // OD_ONE_SHOT or OD_SWITCHED
    uint32_t linger_ms;       // one-shot: idle time before the task ends
    portMUX_TYPE mux;
    od_state_t st;
    SemaphoreHandle_t wake;
    StaticSemaphore_t wake_buf;
    uint32_t created;         // tasks created so far (console `tasks`, tests)
} od_task_t;

#define OD_TASK(name, fn, stack, prio, kind, linger_ms) \
    { (name), (fn), (stack), (prio), (kind), (linger_ms), \
      portMUX_INITIALIZER_UNLOCKED, { false, false }, NULL, {}, 0 }

void od_task_init(od_task_t *t);
// Ask for a job, or switch the task on. Creates the task if none exists.
// Returns false only if the task was needed and could not be created.
bool od_task_request(od_task_t *t);
// Switch the task off, or withdraw a job not yet taken.
void od_task_cancel(od_task_t *t);
// True while the task (or one being created) exists.
bool od_task_alive(od_task_t *t);
// For the task itself: true = do one more job or pass; false = end now.
bool od_task_next(od_task_t *t);
// For the task itself, after od_task_next() returned false. Does not return.
void od_task_end(void) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

#endif
