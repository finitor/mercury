/* Help for a plugin's take_notice (protocol_plugin.h): a queue of notices, and SOLO_NOTICE_ARRIVAL, which turns a receiver's
 * lock, asked after every step, into one notice when a signal begins and one when it is over, the same way in every plugin.
 *
 * C and C++, nothing to link: a plugin outside this repository can copy this file beside protocol_plugin.h. */
#ifndef SOLO_NOTICES_H
#define SOLO_NOTICES_H

#include <stdio.h>
#include <string.h>

#include "solo/end_reason.h"
#include "solo/protocol_plugin.h"

#define SOLO_NOTICES_MOST 16 /* Solo takes them after every step */

typedef struct SoloNoticeQueue {
    int on; /* option "notices": somebody listens */
    unsigned head, count;
    SoloProtocolNotice items[SOLO_NOTICES_MOST];
} SoloNoticeQueue;

/* `value`: of the option. */
static inline void solo_notices_listen(SoloNoticeQueue* q, const char* value) {
    q->on = value[0] == '1' && value[1] == '\0';
    if (!q->on) q->count = 0u;
}

static inline void solo_notices_push(SoloNoticeQueue* q, const SoloProtocolNotice* n) {
    if (!q->on) return;
    if (q->count == SOLO_NOTICES_MOST) { /* the oldest goes */
        q->head = (q->head + 1u) % SOLO_NOTICES_MOST;
        --q->count;
    }
    q->items[(q->head + q->count++) % SOLO_NOTICES_MOST] = *n;
}

/* take_notice itself. */
static inline int solo_notices_take(SoloNoticeQueue* q, SoloProtocolNotice* out) {
    const uint32_t size = out->struct_size;
    if (size < sizeof *out || q->count == 0u) return 0;
    *out = q->items[q->head];
    out->struct_size = size;
    q->head = (q->head + 1u) % SOLO_NOTICES_MOST;
    --q->count;
    return 1;
}

/* SOLO_NOTICE_REFUSED. `caller` may be empty. */
static inline void solo_notices_refused(SoloNoticeQueue* q, const char* caller, SoloEndReason reason) {
    SoloProtocolNotice n;
    memset(&n, 0, sizeof n);
    n.kind = SOLO_NOTICE_REFUSED;
    snprintf(n.from, sizeof n.from, "%s", caller);
    snprintf(n.reason, sizeof n.reason, "%s", solo_end_word(reason));
    solo_notices_push(q, &n);
}

/* SOLO_NOTICE_MODE. `from`: empty at a session's start. `reason`: empty if it isn't known. */
static inline void solo_notices_mode(SoloNoticeQueue* q, const char* from, const char* to, const char* reason) {
    SoloProtocolNotice n;
    memset(&n, 0, sizeof n);
    n.kind = SOLO_NOTICE_MODE;
    snprintf(n.from, sizeof n.from, "%s", from);
    snprintf(n.to, sizeof n.to, "%s", to);
    snprintf(n.reason, sizeof n.reason, "%s", reason);
    solo_notices_push(q, &n);
}

/* SOLO_NOTICE_NO_REPLY. `mode`: of the burst. `left_s`: until the session ends, if nothing is heard until then. */
static inline void solo_notices_no_reply(SoloNoticeQueue* q, const char* mode, double silent_s, double left_s) {
    SoloProtocolNotice n;
    memset(&n, 0, sizeof n);
    n.kind = SOLO_NOTICE_NO_REPLY;
    snprintf(n.to, sizeof n.to, "%s", mode);
    n.silent_s = silent_s;
    n.limit_s = silent_s + left_s;
    solo_notices_push(q, &n);
}

/* SOLO_NOTICE_HOLD. `what` waits. Not for waits under about a second, and the end only of one that was reported. */
static inline void solo_notices_hold(SoloNoticeQueue* q, const char* what, int held, double waited_s) {
    SoloProtocolNotice n;
    memset(&n, 0, sizeof n);
    n.kind = SOLO_NOTICE_HOLD;
    snprintf(n.reason, sizeof n.reason, "%s", what);
    n.held = held;
    n.waited_s = waited_s;
    solo_notices_push(q, &n);
}

/* A lock let go for no longer than this is the same signal: a detector on its threshold, or the next frame of a burst. */
#define SOLO_ARRIVAL_GAP_S 0.3
/* A lock this short isn't a signal: a receiver that wasn't fed while this station sent can show its last one for a step. */
#define SOLO_ARRIVAL_MIN_S 0.025

typedef struct SoloArrival {
    int on;            /* one is coming in */
    int decoded;       /* something in it was read */
    char mode[32];     /* empty until known */
    double duration_s; /* since it was recognised, up to the last lock */
    double gap_s;      /* since the last lock */
    double lock_s;     /* before it counts: so far */
} SoloArrival;

/* After each step of `step_s` seconds, also those in which this station sends (then `locked` is 0).
 * `mode`: as the receiver knows it so far, or NULL. `decoded`: something was read in this step.
 * Returns 1 if a signal began, -1 if one is over, 0 otherwise. */
static inline int solo_arrival_step(SoloArrival* a, int locked, const char* mode, int decoded, double step_s) {
    const int begins = !a->on;
    if (begins) {
        a->lock_s = locked ? a->lock_s + step_s : 0.0;
        if (a->lock_s < SOLO_ARRIVAL_MIN_S) return 0;
        memset(a, 0, sizeof *a);
        a->on = 1;
    } else {
        a->gap_s += step_s;
        if (locked) {
            a->duration_s += a->gap_s;
            a->gap_s = 0.0;
        }
    }
    if (mode != NULL && mode[0] != '\0') snprintf(a->mode, sizeof a->mode, "%s", mode);
    if (decoded) a->decoded = 1;
    if (begins) return 1;
    if (a->gap_s <= SOLO_ARRIVAL_GAP_S) return 0;
    a->on = 0;
    return -1;
}

/* The same, and the notice of it. */
static inline void solo_notices_arrival(SoloNoticeQueue* q, SoloArrival* a, int locked, const char* mode, int decoded,
                                        double step_s) {
    SoloProtocolNotice n;
    if (solo_arrival_step(a, locked, mode, decoded, step_s) == 0) return;
    memset(&n, 0, sizeof n);
    n.kind = SOLO_NOTICE_ARRIVAL;
    n.held = a->on;
    n.waited_s = a->on ? 0.0 : a->duration_s;
    snprintf(n.to, sizeof n.to, "%s", a->mode);
    snprintf(n.reason, sizeof n.reason, "%s", !a->on && a->decoded ? "decoded" : "");
    solo_notices_push(q, &n);
}

#endif /* SOLO_NOTICES_H */
