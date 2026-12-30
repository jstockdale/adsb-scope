// ui_model.c - see ui_model.h.
#include "ui_model.h"
#include "ui_seqlock.h"
#include "ui_tbuf.h"

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

static _Atomic uint32_t s_clock_words[UI_SEQLOCK_WORDS(sizeof(ui_clock_snap_t))];
static ui_seqlock_t s_clock;
static _Atomic uint32_t s_status_words[UI_SEQLOCK_WORDS(sizeof(ui_status_snap_t))];
static ui_seqlock_t s_status;
static _Atomic uint32_t s_goes_words[UI_SEQLOCK_WORDS(sizeof(ui_goes_snap_t))];
static ui_seqlock_t s_goes;
static EXT_RAM_BSS_ATTR ui_adsb_snap_t s_adsb_slots[3];
static ui_tbuf_t s_adsb;
static EXT_RAM_BSS_ATTR ui_meshy_snap_t s_meshy_slots[3];
static ui_tbuf_t s_meshy;
static bool s_inited;

void ui_model_init(void)
{
    if (s_inited)
        return;
    ui_seqlock_init(&s_clock, s_clock_words, UI_SEQLOCK_WORDS(sizeof(ui_clock_snap_t)));
    ui_seqlock_init(&s_status, s_status_words, UI_SEQLOCK_WORDS(sizeof(ui_status_snap_t)));
    ui_seqlock_init(&s_goes, s_goes_words, UI_SEQLOCK_WORDS(sizeof(ui_goes_snap_t)));
    ui_tbuf_init(&s_adsb, &s_adsb_slots[0], &s_adsb_slots[1], &s_adsb_slots[2],
                 sizeof(ui_adsb_snap_t));
    ui_tbuf_init(&s_meshy, &s_meshy_slots[0], &s_meshy_slots[1], &s_meshy_slots[2],
                 sizeof(ui_meshy_snap_t));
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

ui_adsb_snap_t *ui_model_adsb_write_slot(void)
{
    if (!s_inited)
        return NULL;
    return (ui_adsb_snap_t *)ui_tbuf_write_slot(&s_adsb);
}

void ui_model_adsb_publish(void)
{
    if (!s_inited)
        return;
    ui_tbuf_publish(&s_adsb);
}

const ui_adsb_snap_t *ui_model_adsb_read(bool *fresh)
{
    if (!s_inited) {
        if (fresh)
            *fresh = false;
        return NULL;
    }
    return (const ui_adsb_snap_t *)ui_tbuf_read(&s_adsb, fresh);
}

ui_meshy_snap_t *ui_model_meshy_write_slot(void)
{
    if (!s_inited)
        return NULL;
    return (ui_meshy_snap_t *)ui_tbuf_write_slot(&s_meshy);
}

void ui_model_meshy_publish(void)
{
    if (!s_inited)
        return;
    ui_tbuf_publish(&s_meshy);
}

const ui_meshy_snap_t *ui_model_meshy_read(bool *fresh)
{
    if (!s_inited) {
        if (fresh)
            *fresh = false;
        return NULL;
    }
    return (const ui_meshy_snap_t *)ui_tbuf_read(&s_meshy, fresh);
}

void ui_model_goes_publish(const ui_goes_snap_t *s)
{
    if (!s_inited || !s)
        return;
    ui_seqlock_write(&s_goes, s, sizeof(*s));
}

bool ui_model_goes_read(ui_goes_snap_t *out, uint32_t *last_seq)
{
    if (!s_inited || !out || !last_seq)
        return false;
    return ui_seqlock_read(&s_goes, out, sizeof(*out), last_seq);
}
