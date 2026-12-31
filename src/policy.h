/*
 * policy.h: when the updater may be stopped or started. No I/O, so test/policy_test.c can run it.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef UPDATE_BLOCK_POLICY_H
#define UPDATE_BLOCK_POLICY_H

#include <string.h>

/* The updater reports idle only once it knows that no update has to continue; on the first boot
 * after one it reports continue, upgrading and success instead. Its check of the other chips ends
 * 4 s after idle (five boots of a Goggles N3, 01.00.1500 and 01.00.0900). */
#define UB_IDLE_S 5      /* idle this long before it is stopped */
#define UB_SETTLE_S 30   /* the same after an update was seen */
#define UB_RETRY_S 5     /* time init gets to act on the switch */
#define UB_TRIES 3

typedef enum { UB_NONE, UB_STOP, UB_START } ub_action;
typedef enum { UB_ALLOWED, UB_BLOCKED, UB_WAITING, UB_BUSY, UB_UNKNOWN, UB_FAILED } ub_state;

typedef struct {
    int block;              /* the setting */
    long now;               /* seconds since power-on */
    const char *service;    /* init.svc.dji_upgrade */
    const char *enabled;    /* dji.upgrade_service */
    const char *status;     /* dji.prop.upgrade_status */
    const char *device;     /* dji.prop.device_upgrade_status, may be unset */
    int taken;              /* another program answers at the updater's bus address */
} ub_input;

typedef struct {
    int block, tries, updated;
    long idle_since, acted;  /* -1: not */
} ub_memory;

static inline void ub_reset(ub_memory *m, int block) {
    *m = (ub_memory){ .block = block, .idle_since = -1, .acted = -1 };
}

/* Counted with the setting off too, so that turning it on acts at once. */
static inline ub_state ub_watch_idle(ub_memory *m, const ub_input *in) {
    ub_state state = UB_WAITING;
    if (strcmp(in->service, "running") || !*in->status) state = UB_UNKNOWN;
    else if (strcmp(in->status, "idle") || (*in->device && strcmp(in->device, "idle"))) state = UB_BUSY;
    if (state == UB_BUSY) m->updated = 1;
    if (state != UB_WAITING) m->idle_since = -1;
    else if (m->idle_since < 0) m->idle_since = in->now;
    return state;
}

static inline ub_action ub_try(ub_memory *m, long now, ub_action action, ub_state *state) {
    if (m->acted >= 0 && now - m->acted < UB_RETRY_S) return UB_NONE;
    if (m->tries >= UB_TRIES) {
        *state = UB_FAILED;
        return UB_NONE;
    }
    m->tries++;
    m->acted = now;
    return action;
}

static inline ub_action ub_step(ub_memory *m, const ub_input *in, ub_state *state) {
    ub_state updater = ub_watch_idle(m, in);
    if (m->block != in->block) {
        m->block = in->block;
        m->tries = 0;
        m->acted = -1;
    }
    int stopped = !strcmp(in->service, "stopped");
    int running = !strcmp(in->service, "running");

    if (!in->block) {
        *state = stopped ? UB_WAITING : running ? UB_ALLOWED : UB_UNKNOWN;
        /* Only undo the switch: a service that stopped by itself is not ours to start. */
        if (stopped && !in->taken && !strcmp(in->enabled, "0")) return ub_try(m, in->now, UB_START, state);
        if (running) m->tries = 0;
        return UB_NONE;
    }
    if (stopped) {
        ub_reset(m, in->block);
        *state = UB_BLOCKED;
        return UB_NONE;
    }
    *state = updater;
    if (updater != UB_WAITING) return UB_NONE;
    if (in->now - m->idle_since < (m->updated ? UB_SETTLE_S : UB_IDLE_S)) return UB_NONE;
    return ub_try(m, in->now, UB_STOP, state);
}

#endif
