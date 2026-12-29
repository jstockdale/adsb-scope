// ui_model.c - see ui_model.h.
#include "ui_model.h"
#include "ui_seqlock.h"

static _Atomic uint32_t s_clock_words[UI_SEQLOCK_WORDS(sizeof(ui_clock_snap_t))];
static ui_seqlock_t s_clock;
static _Atomic uint32_t s_status_words[UI_SEQLOCK_WORDS(sizeof(ui_status_snap_t))];
static ui_seqlock_t s_status;
static bool s_inited;

void ui_model_init(void)
{
    if (s_inited)
        return;
    ui_seqlock_init(&s_clock, s_clock_words, UI_SEQLOCK_WORDS(sizeof(ui_clock_snap_t)));
    ui_seqlock_init(&s_status, s_status_words, UI_SEQLOCK_WORDS(sizeof(ui_status_snap_t)));
    s_inited = true;
}

void ui_model_clock_publish(const ui_clock_snap_t *s)
{
    ui_seqlock_write(&s_clock, s, sizeof(*s));
}

bool ui_model_clock_read(ui_clock_snap_t *out, uint32_t *last_seq)
{
    return ui_seqlock_read(&s_clock, out, sizeof(*out), last_seq);
}

void ui_model_status_publish(const ui_status_snap_t *s)
{
    ui_seqlock_write(&s_status, s, sizeof(*s));
}

bool ui_model_status_read(ui_status_snap_t *out, uint32_t *last_seq)
{
    return ui_seqlock_read(&s_status, out, sizeof(*out), last_seq);
}
