/* Why a session or a call ended: one list for every plugin, so that a client reads the same words whatever the modem.
 *
 * A plugin reports the end through take_event (protocol_plugin.h) with the line solo_end_line() writes:
 * `DISCONNECTED <reason> [detail]`. The detail is the plugin's own and free text: "no progress", "unconfirmed" (the other
 * station never acknowledged the close). Solo's `session` event carries the two as end_reason and end_detail. A word that
 * isn't on the list reaches clients as OTHER, with the plugin's text as the detail. If a wrapper can't know why a modem's
 * session ended, it sends `DISCONNECTED` alone instead of guessing.
 *
 * C and C++, nothing to link: a plugin outside this repository can copy this file beside protocol_plugin.h. */
#ifndef SOLO_END_REASON_H
#define SOLO_END_REASON_H

#include <stddef.h>
#include <stdio.h>

/* The words are part of the API: add at the end, before SOLO_END_COUNT, and never rename one. */
typedef enum SoloEndReason {
    SOLO_END_OTHER = 0,       /* none of these; the detail says */
    /* A session: */
    SOLO_END_CLIENT,          /* this station's client hung up, or gave up its call */
    SOLO_END_PEER,            /* the other station hung up */
    SOLO_END_IDLE,            /* nothing to send for too long */
    SOLO_END_ABORT,           /* dropped at once by this station */
    SOLO_END_LINK_LOST,       /* the other station stopped answering */
    SOLO_END_LINK_FAILED,     /* it is still heard, but the session can't go on */
    SOLO_END_PEER_RECONNECTED, /* it called again, and that session replaces this one */
    SOLO_END_PROTOCOL,        /* it sent something that breaks the protocol, undamaged */
    SOLO_END_OVERFLOW,        /* the client wrote more than the plugin can queue */
    SOLO_END_TIMEOUT,         /* the plugin never finished closing: from Solo alone, never a plugin */
    /* A call that didn't become a session: */
    SOLO_END_NO_ANSWER,
    SOLO_END_BUSY,            /* the other station is in a session */
    SOLO_END_NOT_LISTENING,   /* it isn't taking calls */
    SOLO_END_VERSION,         /* the two share no version of the protocol */
    SOLO_END_REFUSED,         /* turned down, by the other station or by the plugin here */
    SOLO_END_INCOMING_CALL,   /* another station called first: from Solo */
    SOLO_END_NOT_HEARING,     /* the system silenced the receive audio: from Solo */
    SOLO_END_NO_RADIO,        /* the link to the radio is gone: from Solo */
    SOLO_END_COUNT
} SoloEndReason;

static inline const char* solo_end_word(SoloEndReason reason) {
    switch (reason) {
        case SOLO_END_CLIENT: return "CLIENT";
        case SOLO_END_PEER: return "PEER";
        case SOLO_END_IDLE: return "IDLE";
        case SOLO_END_ABORT: return "ABORT";
        case SOLO_END_LINK_LOST: return "LINK_LOST";
        case SOLO_END_LINK_FAILED: return "LINK_FAILED";
        case SOLO_END_PEER_RECONNECTED: return "PEER_RECONNECTED";
        case SOLO_END_PROTOCOL: return "PROTOCOL";
        case SOLO_END_OVERFLOW: return "OVERFLOW";
        case SOLO_END_TIMEOUT: return "TIMEOUT";
        case SOLO_END_NO_ANSWER: return "NO_ANSWER";
        case SOLO_END_BUSY: return "BUSY";
        case SOLO_END_NOT_LISTENING: return "NOT_LISTENING";
        case SOLO_END_VERSION: return "VERSION";
        case SOLO_END_REFUSED: return "REFUSED";
        case SOLO_END_INCOMING_CALL: return "INCOMING_CALL";
        case SOLO_END_NOT_HEARING: return "NOT_HEARING";
        case SOLO_END_NO_RADIO: return "NO_RADIO";
        case SOLO_END_OTHER:
        case SOLO_END_COUNT: break;
    }
    return "OTHER";
}

/* Writes the whole line, cut to `cap` with its NUL. `detail` may be NULL or empty. */
static inline void solo_end_line(char* out, size_t cap, SoloEndReason reason, const char* detail) {
    const int more = detail != NULL && detail[0] != '\0';
    (void)snprintf(out, cap, "DISCONNECTED %s%s%s", solo_end_word(reason), more ? " " : "", more ? detail : "");
}

#endif /* SOLO_END_REASON_H */
