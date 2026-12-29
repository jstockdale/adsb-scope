// ondemand.h - the state of a task that exists only while it has work.
//
// Pure C with no RTOS, so the harness can drive it (harness/test_ondemand.c).
// The firmware wraps it in ondemand_task.c, which holds a spinlock around
// every call here, creates the task when od_request() says so, and deletes it
// when od_poll() says OD_EXIT.
//
// Two kinds of task use it:
//   one-shot jobs (a buzz, a sound, a music session): each request is a job;
//     the task takes it (consume = true) and runs it, then may linger for
//     more before it ends.
//   switched tasks (a test page's live readout): a request switches the task
//     on and od_cancel() switches it off; the task runs while switched on
//     (consume = false).
//
// The rule that keeps a request from being lost: the task may end only when
// nothing is waiting, and a request made after that creates a new task. So
// want implies alive, at every step.
#ifndef ONDEMAND_H
#define ONDEMAND_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool want;   // a job is waiting, or the task is switched on
    bool alive;  // a task exists, or is being created
} od_state_t;

typedef enum {
    OD_RUN,      // do one more job (one-shot) or one more pass (switched)
    OD_WAIT,     // nothing to do yet; wait for a request or the end of the linger
    OD_EXIT,     // nothing to do; the task must end now (alive is already false)
} od_step_t;

// Someone asks for work. Returns true when no task exists: the caller must
// create one (alive is set already, so no one else will).
static inline bool od_request(od_state_t *s)
{
    s->want = true;
    if (s->alive)
        return false;
    s->alive = true;
    return true;
}

// A switched task is switched off, or a waiting job is withdrawn.
static inline void od_cancel(od_state_t *s)
{
    s->want = false;
}

// Creating the task failed: nothing will run, so the request is dropped too.
static inline void od_create_failed(od_state_t *s)
{
    s->alive = false;
    s->want = false;
}

// The task asks what to do next. consume: a one-shot task takes the job.
// may_exit: false while the task lingers for more work.
static inline od_step_t od_poll(od_state_t *s, bool consume, bool may_exit)
{
    if (s->want) {
        if (consume)
            s->want = false;
        return OD_RUN;
    }
    if (!may_exit)
        return OD_WAIT;
    s->alive = false;
    return OD_EXIT;
}

#ifdef __cplusplus
}
#endif

#endif
