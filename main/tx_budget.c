#include "tx_budget.h"

#define HOUR_US 3600000000LL

static int64_t cap_us(const tx_budget_t *b) { return (int64_t)b->hour_ms * 1000 / 2; }

static void update(tx_budget_t *b, int64_t now)
{
    const int64_t dt = now > b->seen_us ? now - b->seen_us : 0;
    b->seen_us = now;
    if (b->on) b->spent_us += dt;
    /* 64 bits : au plus une heure compte, le seau est vide bien avant. */
    b->spent_us -= (dt > HOUR_US ? HOUR_US : dt) * cap_us(b) / HOUR_US;
    if (b->spent_us < 0) b->spent_us = 0;
}

void tx_budget_init(tx_budget_t *b, uint32_t max_ms, uint32_t hour_ms, int64_t now_us)
{
    *b = (tx_budget_t){ .max_ms = max_ms, .hour_ms = hour_ms, .seen_us = now_us };
}

bool tx_budget_ready(tx_budget_t *b, int64_t now_us, uint32_t *wait_s)
{
    update(b, now_us);
    if (b->on) return true;
    const int64_t over = b->spent_us + (int64_t)b->max_ms * 1000 - cap_us(b);
    if (over > 0) {
        if (wait_s) *wait_s = (uint32_t)((over * HOUR_US / cap_us(b) + 999999) / 1000000);
        return false;
    }
    return true;
}

bool tx_budget_start(tx_budget_t *b, int64_t now_us, uint32_t *wait_s)
{
    if (b->on) { update(b, now_us); return true; }   /* deja en emission : le depart ne bouge pas, sinon on la prolongerait sans fin */
    if (!tx_budget_ready(b, now_us, wait_s)) return false;
    b->on = true; b->started_us = now_us;
    return true;
}

void tx_budget_stop(tx_budget_t *b, int64_t now_us) { update(b, now_us); b->on = false; }

bool tx_budget_expired(tx_budget_t *b, int64_t now_us)
{
    return b->on && now_us - b->started_us >= (int64_t)b->max_ms * 1000;
}
