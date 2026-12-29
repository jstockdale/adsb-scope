// test_ondemand.c - the on-demand task rules (main/examples/adsb_receiver/ondemand.h).
//
// The firmware runs each call under a spinlock, so any interleaving of the
// calls is possible but no call is torn. The tests here are the plain cases,
// then a random walk over every interleaving of requesters, cancels, the task
// and its creation, checking at every step:
//   - want implies alive (a waiting job always has a task to run it);
//   - at most one task exists, and alive says whether one does;
//   - a one-shot request is either run or withdrawn before its task ends,
//     and a switched task ends only when switched off.
#include <stdio.h>
#include <stdlib.h>
#include "ondemand.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void plain_cases(void)
{
    od_state_t s = { false, false };

    // First request creates; a second one while alive does not.
    CHECK(od_request(&s), "first request must create");
    CHECK(s.want && s.alive, "want and alive after the first request");
    CHECK(!od_request(&s), "a request while alive must not create");

    // One-shot: the job is taken once, then the task lingers, then ends.
    CHECK(od_poll(&s, true, false) == OD_RUN, "job runs");
    CHECK(!s.want, "job taken");
    CHECK(od_poll(&s, true, false) == OD_WAIT, "lingers with no job");
    CHECK(s.alive, "alive while lingering");
    CHECK(od_poll(&s, true, true) == OD_EXIT, "ends after the linger");
    CHECK(!s.alive && !s.want, "gone");

    // A request after the end creates a new task.
    CHECK(od_request(&s), "request after the end creates again");

    // A request during the linger is run by the same task.
    CHECK(od_poll(&s, true, false) == OD_RUN, "job runs");
    CHECK(!od_request(&s), "request while lingering: no new task");
    CHECK(od_poll(&s, true, false) == OD_RUN, "the lingering task runs it");
    CHECK(od_poll(&s, true, true) == OD_EXIT, "then ends");

    // Withdrawn before it was taken: the task ends without running it.
    CHECK(od_request(&s), "create");
    od_cancel(&s);
    CHECK(od_poll(&s, true, true) == OD_EXIT, "withdrawn job: task ends");

    // Switched: runs pass after pass while on, ends once off.
    s = (od_state_t){ false, false };
    CHECK(od_request(&s), "switch on creates");
    for (int i = 0; i < 5; i++)
        CHECK(od_poll(&s, false, true) == OD_RUN, "pass %d while on", i);
    CHECK(s.want, "switched task keeps want");
    od_cancel(&s);
    CHECK(od_poll(&s, false, true) == OD_EXIT, "ends once off");

    // Off then on again before the task saw it: it keeps running.
    CHECK(od_request(&s), "on");
    od_cancel(&s);
    CHECK(!od_request(&s), "on again while still alive: no new task");
    CHECK(od_poll(&s, false, true) == OD_RUN, "keeps running");

    // Creation failed: nothing alive, nothing waiting, the next request retries.
    s = (od_state_t){ false, false };
    CHECK(od_request(&s), "create");
    od_create_failed(&s);
    CHECK(!s.alive && !s.want, "failed create leaves nothing behind");
    CHECK(od_request(&s), "next request creates again");
}

// One random walk. Actors: requester (request), canceller (cancel), the
// creator (a create that od_request asked for, which may fail), and the task
// (poll; it exists once created).
static void walk(unsigned seed, bool consume, int steps)
{
    srand(seed);
    od_state_t s = { false, false };
    int pending_create = 0;   // od_request said create; not yet done
    int tasks = 0;            // created and not yet ended
    bool unserved = false;    // one-shot: a request not yet run or withdrawn
    bool lingering = false;   // the task is in its linger (may_exit false)

    for (int i = 0; i < steps; i++) {
        int a = rand() % 6;
        if (a == 0 || a == 1) {
            if (od_request(&s))
                pending_create++;
            unserved = true;
        } else if (a == 2) {
            od_cancel(&s);
            unserved = false;
        } else if (a == 3 && pending_create) {
            pending_create--;
            if (rand() % 8 == 0) {
                od_create_failed(&s);
                unserved = false;
            } else {
                tasks++;
                lingering = false;
            }
        } else if (a >= 4 && tasks) {
            bool may_exit = !consume || !lingering || rand() % 3 == 0;
            od_step_t st = od_poll(&s, consume, may_exit);
            if (st == OD_RUN) {
                if (consume)
                    unserved = false;
                lingering = true;
            } else if (st == OD_EXIT) {
                CHECK(!consume ? !s.want : !unserved,
                      "seed %u step %d: task ended with work waiting", seed, i);
                tasks--;
            }
        }
        CHECK(!s.want || s.alive, "seed %u step %d: want without alive", seed, i);
        CHECK(tasks + pending_create <= 1, "seed %u step %d: %d tasks", seed, i, tasks + pending_create);
        CHECK(s.alive == (tasks + pending_create == 1),
              "seed %u step %d: alive %d but %d tasks", seed, i, s.alive, tasks + pending_create);
        if (consume && unserved)
            CHECK(s.want, "seed %u step %d: an unrun request is not waiting", seed, i);
    }
}

int main(void)
{
    plain_cases();
    for (unsigned seed = 1; seed <= 2000; seed++) {
        walk(seed, true, 200);
        walk(seed, false, 200);
    }
    printf("test_ondemand: %d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
