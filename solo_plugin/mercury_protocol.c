/* Solo Chameleon protocol plugin module for Mercury (entry symbol: solo_protocol_register).
 *
 * Wraps Mercury's full ARQ 2.0 + Carousel + FreeDV OFDM + MFSK engine
 * (MERCURY_HOST=daemon, host/mercury_host.h) behind Solo's pure-C
 * SoloProtocolVTable (ABI v1), running in-process with TCP listeners disabled
 * so Solo owns all radio audio, PTT, and TNC ports.
 *
 * Singleton note:
 *   Mercury's core engine holds process-global state (arq_conn, capture/playback
 *   rings). One instance per process (matching solo-host / solo-gui / solo-web)
 *   is enforced cleanly via an atomic active-instance guard.
 *
 * Copyright (C) 2026 Rhizomatica
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arq.h"
#include "arq_fsm.h"
#include "arq_protocol.h"
#include "cfg_utils.h"
#include "freedv_api.h"
#include "hermes_log.h"
#include "mercury_engine.h"
#include "mercury_host.h"
#include "mercury_ids.h"
#include "mercury_version.h"
#include "modem.h"
#include "modem_mfsk.h"
#include "modem_psk.h"
#include "mpsk.h"
#include "ofdm_internal.h"
#include "solo/end_reason.h"
#include "solo/mode_about_write.h"
#include "solo/notices.h"
#include "solo/protocol_plugin.h"
#include "tcp_interfaces.h"

#define MERCURY_PROTO_MAGIC    0x4D525052u /* 'MRPR' */
#define MERCURY_EVT_CAP        32
#define MERCURY_EVT_LINE_LEN   160
#define MERCURY_AUDIO_CHUNK    256
#define MERCURY_BCAST_HEARD_CAP 8
#define MERCURY_BCAST_SENT_CAP  16
#define MERCURY_BCAST_FRAME_MAX 512
#define MERCURY_BURST_CAP      32
#define MERCURY_NOTICE_CAP     16
#define MERCURY_DECODER_CAP    8
#define MERCURY_RATE_HZ        8000
#define MERCURY_MODE_POLL      (MERCURY_RATE_HZ / 2)  /* samples between looks at the mode */
/* What an end nobody here asked for came from, by the time since a frame was last decoded. The core gives a peer up
 * after 240 s, and its teardown of one gone quiet starts at 120 s (arq_fsm.c, ARQ_CAR_PEER_LOST_MS, _QUIET_MS). A peer
 * that hung up was heard saying so, at most its answer's keydown ago, 27 s at the floor. In between: not known. */
#define MERCURY_LOST_S         120.0
#define MERCURY_HEARD_S        30.0
/* The longest the core's own state may run ahead of its DISCONNECTED: the answer to a hang-up goes out first, 27 s at
 * the floor. A call that never began says nothing at all. */
#define MERCURY_ENDING_MAX     (60 * MERCURY_RATE_HZ)
#define MERCURY_CALL_END_MAX   (2 * MERCURY_RATE_HZ)
/* From a call's end to the session it starts, as Solo's audio counts it: a frame older than this was something else. */
#define MERCURY_CALL_AGE_MAX   (2 * MERCURY_RATE_HZ)

typedef struct {
    int    mode;
    double snr_db;
    uint8_t data[MERCURY_BCAST_FRAME_MAX];
    size_t len;
} MercuryBcastHeard;

/* A frame decoded in a session or a call, for Solo's `telemetry`. */
typedef struct {
    char   mode[32];
    double snr_db;
    bool   has_cfo;
    double cfo_hz;
    int    n_symbols;   /* the constellation, for a plot; none for MFSK */
    float  symbols[2 * MODEM_RX_SYMBOLS_MAX];
} MercuryBurst;

/* The speed level a decoder thread announced for the frame it is about to report. */
typedef struct {
    bool      used;
    pthread_t thread;
    unsigned  level;
} MercuryDecoder;

static atomic_bool g_mercury_active = false;

static const char kMercuryIconSvg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
    "<rect width='64' height='64' rx='12' fill='#1e293b'/>"
    "<circle cx='32' cy='32' r='22' fill='none' stroke='#38bdf8' stroke-width='3'/>"
    "<path d='M16 34 Q24 20 32 34 T48 34' fill='none' stroke='#7dd3fc' stroke-width='3.5' stroke-linecap='round'/>"
    "<text x='32' y='52' text-anchor='middle' font-family='sans-serif' font-size='11' font-weight='700' fill='#e0f2fe'>Hg</text>"
    "</svg>";

static const char kMercuryOptionsSchemaJson[] =
    "["
    "{\"key\":\"bandwidth_hz\",\"type\":\"enum\",\"values\":[\"500\",\"2300\",\"2750\"],\"default\":\"2300\",\"description\":\"Default MercuryV2 HF channel bandwidth in Hz\"}"
    "]";

typedef struct {
    uint32_t          magic;
    int               base_bw_hz;
    bool              listening;
    bool              probe_hit;
    bool              activated;
    bool              connect_pending;
    int               connect_pending_ticks;
    atomic_bool       ptt_on;
    char              my_call[CALLSIGN_MAX_SIZE];
    char              aliases[CALLSIGN_MAX_SECONDARY][CALLSIGN_MAX_SIZE];
    int               alias_count;
    char              peer_cache[CALLSIGN_MAX_SIZE];
    char              submode_cache[32];
    SoloProtocolLogFn host_log;
    void             *host_ctx;

    pthread_mutex_t   ev_lock;
    char              events[MERCURY_EVT_CAP][MERCURY_EVT_LINE_LEN];
    int               ev_head;
    int               ev_tail;
    int               ev_count;

    /* What Solo's event stream is told, all under ev_lock. The core says that a session ended, not why. */
    int               asked;        /* SOLO_END_CLIENT or _ABORT: how our side asked for the end; 0: it didn't */
    bool              calling;      /* a CONNECT of ours that isn't up yet */
    bool              up;
    bool              own_disc;     /* our own DISCONNECT went out */
    bool              leaving;      /* we aborted: no longer connected, whatever the core still has to send */
    int64_t           over_since;   /* the core has been done with it since then; -1: it isn't */
    bool              counting;     /* tx_base is this session's */
    int64_t           tx_base;      /* of the core's count of bytes taken to send, at the session's start */
    int64_t           tx_before;    /* acknowledged in earlier sessions */
    int64_t           tx_acked;     /* ... and in this one */
    bool              heard;        /* a frame was decoded since the CONNECT or the start */
    int64_t           samples;      /* heard so far: the clock */
    int64_t           heard_at;
    MercuryDecoder    decoders[MERCURY_DECODER_CAP];
    MercuryBurst      bursts[MERCURY_BURST_CAP];
    int               burst_head;
    int               burst_count;
    MercuryBurst      popped;
    MercuryBurst      stray;        /* the last frame heard outside a session: a call, if one of ours comes of it */
    bool              stray_held;
    int64_t           stray_at;
    bool              notices_on;
    SoloProtocolNotice notices[MERCURY_NOTICE_CAP];
    int               notice_head;
    int               notice_count;
    int               told_mode;    /* of my data, as last reported; -1: none in this session */
    int64_t           next_mode_look;
    SoloArrival       arrival;
    bool              just_read;    /* a frame was decoded since the last tick */

    pthread_mutex_t   bcast_lock;
    int               next_bcast_key;
    int64_t           next_bcast_id;
    int64_t           bcast_sent[MERCURY_BCAST_SENT_CAP];
    size_t            bcast_sent_count;
    MercuryBcastHeard bcast_heard[MERCURY_BCAST_HEARD_CAP];
    int               bcast_heard_head;
    int               bcast_heard_tail;
    int               bcast_heard_count;
} MercuryProtoState;

static inline int16_t dbl_to_i16(double s)
{
    double v = s * 32768.0;
    if (v >= 32767.0)
        return 32767;
    if (v <= -32768.0)
        return -32768;
    return (int16_t)lrint(v);
}

static void push_event_locked(MercuryProtoState *st, const char *line)
{
    if (st->ev_count >= MERCURY_EVT_CAP) {
        st->ev_head = (st->ev_head + 1) % MERCURY_EVT_CAP;
        --st->ev_count;
    }
    snprintf(st->events[st->ev_tail], MERCURY_EVT_LINE_LEN, "%s", line);
    st->ev_tail = (st->ev_tail + 1) % MERCURY_EVT_CAP;
    ++st->ev_count;
}

/* DISCONNECTED with the reason, as far as it shows from outside the core; without one where it doesn't
 * (solo/end_reason.h). Asked for by our side: that is why. A call that ended with nothing heard had no answer; if
 * something was heard, it may have been an answer in a version of the protocol the core doesn't take. A session: lost
 * after a long silence, the peer's doing if it was just heard. One exception the core doesn't show: it also ends a
 * session by itself if a block of data fails its check, with a DISCONNECT of its own, and looks the same when the peer's
 * application hangs up at the end that was called. The detail "presumed" marks an end with our own DISCONNECT. */
static void end_line(char *out, size_t cap, const MercuryProtoState *st)
{
    const double silent_s = (double)(st->samples - st->heard_at) / MERCURY_RATE_HZ;
    if (st->asked)
        solo_end_line(out, cap, (SoloEndReason)st->asked, NULL);
    else if (!st->up && st->calling && !st->heard)
        solo_end_line(out, cap, SOLO_END_NO_ANSWER, NULL);
    else if (st->up && silent_s >= MERCURY_LOST_S)
        solo_end_line(out, cap, SOLO_END_LINK_LOST, NULL);
    else if (st->up && st->heard && silent_s <= MERCURY_HEARD_S)
        solo_end_line(out, cap, SOLO_END_PEER, st->own_disc ? "presumed" : NULL);
    else
        snprintf(out, cap, "DISCONNECTED");
}

static const char *mode_name_short(int mode);

/* The mode behind a BITRATE line's speed level (modem.c, bitrate_level_from_payload_mode). */
static int mode_of_level(unsigned level)
{
    switch (level) {
    case 1:   return FREEDV_MODE_DATAC1;
    case 3:   return FREEDV_MODE_DATAC3;
    case 4:   return FREEDV_MODE_DATAC4;
    case 15:  return FREEDV_MODE_DATAC15;
    case 17:  return FREEDV_MODE_DATAC17;
    case 25:  return FREEDV_MODE_QAM16C2;
    case 26:  return FREEDV_MODE_DATAC17W;
    case 27:  return FREEDV_MODE_QAM16C2W;
    case 28:  return FREEDV_MODE_DATAN1;
    case 29:  return FREEDV_MODE_QAM16N1;
    case 30:  return FREEDV_MODE_QAM16N2;
    case 31:  return FREEDV_MODE_QAM64C2;
    case 32:  return FREEDV_MODE_QAM64C2W;
    case 100: return MERCURY_MODE_MFSK;
    case 103: return MERCURY_MODE_MFSK_N32;
    case 104: return MERCURY_MODE_MFSK_W2;
    case 110: return MERCURY_MODE_PSK3;
    default:  return -1;
    }
}

/* A decoder says BITRATE, then SN, for each frame, both on its own thread; the transmitter's BITRATE lines come on
 * another. A frame of the control decoder has no BITRATE. */
static void note_bitrate(MercuryProtoState *st, unsigned level)
{
    const pthread_t me = pthread_self();
    MercuryDecoder *slot = NULL;
    for (int i = 0; i < MERCURY_DECODER_CAP; ++i) {
        MercuryDecoder *d = &st->decoders[i];
        if (d->used && pthread_equal(d->thread, me)) {
            slot = d;
            break;
        }
        if (!d->used && !slot)
            slot = d;
    }
    if (!slot)
        return;
    slot->used   = true;
    slot->thread = me;
    slot->level  = level;
}

static void push_burst_locked(MercuryProtoState *st, const MercuryBurst *b)
{
    if (st->burst_count >= MERCURY_BURST_CAP) {
        st->burst_head = (st->burst_head + 1) % MERCURY_BURST_CAP;
        --st->burst_count;
    }
    st->bursts[(st->burst_head + st->burst_count++) % MERCURY_BURST_CAP] = *b;
}

/* A session came up while Solo only listened: the frame just heard was the call that started it. Solo asks for it before it
 * hands us the radio. */
static void note_call(MercuryProtoState *st)
{
    pthread_mutex_lock(&st->ev_lock);
    if (st->stray_held && st->samples - st->stray_at <= MERCURY_CALL_AGE_MAX)
        push_burst_locked(st, &st->stray);
    st->stray_held = false;
    pthread_mutex_unlock(&st->ev_lock);
}

static void note_frame(MercuryProtoState *st, double snr_db, bool has_cfo, double cfo_hz)
{
    const char *mode = "MercuryV2-control";
    for (int i = 0; i < MERCURY_DECODER_CAP; ++i) {
        MercuryDecoder *d = &st->decoders[i];
        if (d->used && pthread_equal(d->thread, pthread_self())) {
            mode = mode_name_short(mode_of_level(d->level));
            d->used = false;
        }
    }
    st->heard     = true;
    st->heard_at  = st->samples;
    st->just_read = true;
    MercuryBurst *b = &st->stray;
    snprintf(b->mode, sizeof(b->mode), "%s", mode);
    b->snr_db  = snr_db;
    b->has_cfo = has_cfo;
    b->cfo_hz  = cfo_hz;
    b->n_symbols = modem_get_rx_symbols(b->symbols, MODEM_RX_SYMBOLS_MAX);  /* we are on the decoder's thread */
    st->stray_at   = st->samples;
    st->stray_held = !st->up && !st->calling;  /* not known to be for us */
    if (!st->stray_held)
        push_burst_locked(st, b);
}

/* The core counts a byte when it leaves the queue to be sent. Solo's `tx_bytes` are those the peer has acknowledged:
 * without the ones still in flight. What a lost or aborted session had in flight is dropped, not acknowledged. */
static void count_acked(MercuryProtoState *st)
{
    arq_runtime_snapshot_t snap;
    if (!arq_get_runtime_snapshot(&snap))
        return;
    const int64_t done = (int64_t)snap.tx_bytes - arq_fsm_tx_inflight_published();
    const bool connected = arq_is_link_connected();  /* after: the numbers are then the session's */
    pthread_mutex_lock(&st->ev_lock);
    if (st->up && !st->counting && connected) {
        st->counting  = true;
        st->tx_base   = done;
        st->tx_before += st->tx_acked;
        st->tx_acked  = 0;
    }
    const bool heard = (double)(st->samples - st->heard_at) / MERCURY_RATE_HZ <= MERCURY_HEARD_S;
    const bool drained = st->asked == SOLO_END_CLIENT && heard;  /* a hang-up waits until all is acknowledged */
    if (st->up && st->counting && !st->leaving && (connected || drained) && done - st->tx_base > st->tx_acked)
        st->tx_acked = done - st->tx_base;
    pthread_mutex_unlock(&st->ev_lock);
}

static SoloProtocolNotice *new_notice_locked(MercuryProtoState *st, uint32_t kind)
{
    if (st->notice_count >= MERCURY_NOTICE_CAP) {
        st->notice_head = (st->notice_head + 1) % MERCURY_NOTICE_CAP;
        --st->notice_count;
    }
    SoloProtocolNotice *n = &st->notices[(st->notice_head + st->notice_count++) % MERCURY_NOTICE_CAP];
    memset(n, 0, sizeof(*n));
    n->kind = kind;
    return n;
}

/* A frame coming in. The core shows this for its control frames and calls, not for data. Its 500 Hz MFSK listener is left
 * out, as the core itself does where it counts: it locks onto noise for a whole frame at a time (modem.c,
 * rx_inflight_call). */
static void note_arrival_locked(MercuryProtoState *st, const char *core_mode, double step_s)
{
    const char *mode = NULL;
    if (core_mode && strcmp(core_mode, "MFSK500") != 0)
        mode = strcmp(core_mode, "MFSK") == 0 ? "MercuryV2-mfsk" : "MercuryV2-control";
    const int edge = solo_arrival_step(&st->arrival, mode != NULL, mode, st->just_read, step_s);
    st->just_read = false;
    if (edge == 0)
        return;
    SoloProtocolNotice *n = new_notice_locked(st, SOLO_NOTICE_ARRIVAL);
    n->held     = st->arrival.on;
    n->waited_s = st->arrival.on ? 0.0 : st->arrival.duration_s;
    snprintf(n->to, sizeof(n->to), "%s", st->arrival.mode);
    if (!st->arrival.on && st->arrival.decoded)
        snprintf(n->reason, sizeof(n->reason), "decoded");
}

/* Each change of the mode my data goes out in. The core doesn't show why, so only the first has a reason. */
static void look_at_mode(MercuryProtoState *st)
{
    arq_runtime_snapshot_t snap;
    const bool ok = arq_get_runtime_snapshot(&snap);
    const bool leaving = arq_goodbye_progress() == 2;
    pthread_mutex_lock(&st->ev_lock);
    if (leaving)
        st->own_disc = true;
    const int mode = ok && snap.connected && snap.in_carousel ? snap.car_tx_mode : -1;
    if (st->up && st->notices_on && mode >= 0 && mode != st->told_mode) {
        SoloProtocolNotice *n = new_notice_locked(st, SOLO_NOTICE_MODE);
        if (st->told_mode >= 0)
            snprintf(n->from, sizeof(n->from), "%s", mode_name_short(st->told_mode));
        else
            snprintf(n->reason, sizeof(n->reason), "start");
        snprintf(n->to, sizeof(n->to), "%s", mode_name_short(mode));
        if (snap.car_peer_snr_valid) {  /* how the peer hears me */
            n->has    = SOLO_QUALITY_SNR;
            n->snr_db = snap.car_peer_snr_db;
        }
        st->told_mode = mode;
    }
    pthread_mutex_unlock(&st->ev_lock);
}

/* The host's clock, and now and then the mode. */
static void tick(MercuryProtoState *st, size_t n_samples)
{
    const bool active = st->connect_pending || arq_session_active();
    const char *arriving = NULL;
    if (atomic_load(&st->ptt_on) || !modem_rx_frame_in_flight(&arriving, NULL))
        arriving = NULL;
    pthread_mutex_lock(&st->ev_lock);
    st->samples += (int64_t)n_samples;
    if (st->notices_on)
        note_arrival_locked(st, arriving, (double)n_samples / MERCURY_RATE_HZ);
    if (active)
        st->over_since = -1;
    else if (st->over_since < 0)
        st->over_since = st->samples;
    else if (st->samples - st->over_since > (st->up ? MERCURY_ENDING_MAX : MERCURY_CALL_END_MAX))
        st->up = st->calling = false;  /* the core won't say any more */
    if (!active)
        st->leaving = false;
    const bool look = st->up && st->samples >= st->next_mode_look;
    if (look)
        st->next_mode_look = st->samples + MERCURY_MODE_POLL;
    pthread_mutex_unlock(&st->ev_lock);
    if (look) {
        look_at_mode(st);
        count_acked(st);
    }
}

/* Our side ends what is under way, if anything is. */
static void ask_end(MercuryProtoState *st, SoloEndReason how)
{
    const bool active = st->connect_pending || arq_session_active();
    pthread_mutex_lock(&st->ev_lock);
    if (active || st->calling || st->up)
        st->asked = (int)how;
    st->leaving = active && how == SOLO_END_ABORT;
    pthread_mutex_unlock(&st->ev_lock);
}

/* Mercury's TNC reports "CONNECTED <caller> <callee> <bw>". Solo takes the peer
 * from the first word, whichever side called (solo/protocol_plugin.h,
 * take_event), so when this station called, the two calls change places. */
static void connected_peer_first(char *line, size_t cap, const char *my_call)
{
    char caller[CALLSIGN_MAX_SIZE], callee[CALLSIGN_MAX_SIZE];
    int  bw = 0;
    char fmt[48];
    snprintf(fmt, sizeof(fmt), "CONNECTED %%%ds %%%ds %%d", CALLSIGN_MAX_SIZE - 1, CALLSIGN_MAX_SIZE - 1);
    if (sscanf(line, fmt, caller, callee, &bw) == 3 && strcmp(caller, my_call) == 0)
        snprintf(line, cap, "CONNECTED %s %s %d", callee, caller, bw);
}

static void on_mercury_tnc_event(const char *raw_line, void *user)
{
    MercuryProtoState *st = (MercuryProtoState *)user;
    if (!st || !raw_line)
        return;

    char clean[MERCURY_EVT_LINE_LEN];
    snprintf(clean, sizeof(clean), "%s", raw_line);
    size_t len = strlen(clean);
    while (len > 0u && (clean[len - 1u] == '\r' || clean[len - 1u] == '\n'))
        clean[--len] = '\0';
    if (len == 0u)
        return;

    if (strncmp(clean, "CONNECTED ", 10) == 0 ||
        strcmp(clean, "DISCONNECTED") == 0 ||
        strncmp(clean, "DISCONNECTED ", 13) == 0) {
        if (clean[0] == 'C') {
            /* tnc_send_connected() has released the lock this takes. */
            char my_call[CALLSIGN_MAX_SIZE], src[CALLSIGN_MAX_SIZE], dst[CALLSIGN_MAX_SIZE];
            arq_conn_get_calls(my_call, src, dst, CALLSIGN_MAX_SIZE);
            connected_peer_first(clean, sizeof(clean), my_call);
        }
        pthread_mutex_lock(&st->ev_lock);
        if (clean[0] == 'C') {
            st->up        = true;
            st->calling   = false;
            st->own_disc  = false;
            st->told_mode = -1;
            st->counting  = false;
            st->leaving   = false;
            st->heard     = true;  /* its answer, or its call */
            st->heard_at  = st->samples;
        } else {
            end_line(clean, sizeof(clean), st);
            st->up = st->calling = st->heard = false;
            st->asked = 0;
        }
        push_event_locked(st, clean);
        pthread_mutex_unlock(&st->ev_lock);
        return;
    }

    unsigned level = 0u;
    double   snr   = 0.0;
    if (sscanf(clean, "BITRATE (%u)", &level) == 1) {
        pthread_mutex_lock(&st->ev_lock);
        note_bitrate(st, level);
        pthread_mutex_unlock(&st->ev_lock);
    } else if (sscanf(clean, "SN %lf", &snr) == 1) {
        float    hz  = 0.0f;
        uint64_t age = 0u;
        const bool has_cfo = modem_get_rx_freq_offset(&hz, &age) && age < 1000u;
        pthread_mutex_lock(&st->ev_lock);
        note_frame(st, snr, has_cfo, (double)hz);
        pthread_mutex_unlock(&st->ev_lock);
    }
}

static int on_mercury_ptt(bool tx, void *user)
{
    MercuryProtoState *st = (MercuryProtoState *)user;
    if (st)
        atomic_store(&st->ptt_on, tx);
    return 0;
}

static void on_mercury_bcast_frame(const uint8_t *frame, size_t len, int mode, float snr, void *user)
{
    MercuryProtoState *st = (MercuryProtoState *)user;
    if (!st || !frame || len == 0u)
        return;
    pthread_mutex_lock(&st->bcast_lock);
    if (st->bcast_heard_count >= MERCURY_BCAST_HEARD_CAP) {
        st->bcast_heard_head = (st->bcast_heard_head + 1) % MERCURY_BCAST_HEARD_CAP;
        --st->bcast_heard_count;
    }
    MercuryBcastHeard *h = &st->bcast_heard[st->bcast_heard_tail];
    h->mode   = mode;
    h->snr_db = (double)snr;
    h->len    = (len > MERCURY_BCAST_FRAME_MAX) ? MERCURY_BCAST_FRAME_MAX : len;
    memcpy(h->data, frame, h->len);
    st->bcast_heard_tail = (st->bcast_heard_tail + 1) % MERCURY_BCAST_HEARD_CAP;
    ++st->bcast_heard_count;
    pthread_mutex_unlock(&st->bcast_lock);
}

static int parse_bw_hz(int hz)
{
    if (hz == ARQ_BANDWIDTH_NARROW_HZ ||
        hz == ARQ_BANDWIDTH_FULL_HZ ||
        hz == ARQ_BANDWIDTH_TACTICAL_HZ)
        return hz;
    return 0;
}

static void apply_bw_cmd(int bw_hz)
{
    char cmd[32];
    snprintf(cmd, sizeof(cmd), "BW%d", bw_hz);
    (void)mercury_host_tnc_command(cmd);
}

static void sync_calls(MercuryProtoState *st, const char *call,
                       const char *const *aliases, size_t n_aliases)
{
    if (!st || !call || call[0] == '\0')
        return;

    char upper_main[CALLSIGN_MAX_SIZE];
    size_t w = 0u;
    for (size_t i = 0u; call[i] != '\0' && w + 1u < sizeof(upper_main); ++i) {
        if (!isspace((unsigned char)call[i]))
            upper_main[w++] = (char)toupper((unsigned char)call[i]);
    }
    upper_main[w] = '\0';
    if (upper_main[0] == '\0')
        return;

    int new_count = 0;
    char new_aliases[CALLSIGN_MAX_SECONDARY][CALLSIGN_MAX_SIZE];
    memset(new_aliases, 0, sizeof(new_aliases));
    for (size_t i = 0u; aliases && i < n_aliases && new_count < CALLSIGN_MAX_SECONDARY; ++i) {
        if (!aliases[i] || aliases[i][0] == '\0')
            continue;
        size_t aw = 0u;
        for (size_t j = 0u; aliases[i][j] != '\0' && aw + 1u < CALLSIGN_MAX_SIZE; ++j) {
            if (!isspace((unsigned char)aliases[i][j]))
                new_aliases[new_count][aw++] = (char)toupper((unsigned char)aliases[i][j]);
        }
        new_aliases[new_count][aw] = '\0';
        if (new_aliases[new_count][0] != '\0')
            ++new_count;
    }

    bool same = (strcmp(st->my_call, upper_main) == 0 && st->alias_count == new_count);
    for (int i = 0; same && i < new_count; ++i) {
        if (strcmp(st->aliases[i], new_aliases[i]) != 0)
            same = false;
    }
    if (same)
        return;

    snprintf(st->my_call, sizeof(st->my_call), "%s", upper_main);
    st->alias_count = new_count;
    for (int i = 0; i < new_count; ++i)
        snprintf(st->aliases[i], CALLSIGN_MAX_SIZE, "%s", new_aliases[i]);

    char cmd[256];
    int pos = snprintf(cmd, sizeof(cmd), "MYCALL %s", st->my_call);
    for (int i = 0; i < st->alias_count && pos > 0 && (size_t)pos < sizeof(cmd) - 2u; ++i) {
        pos += snprintf(cmd + pos, sizeof(cmd) - (size_t)pos, " %s", st->aliases[i]);
    }
    (void)mercury_host_tnc_command(cmd);
}

static const char *mode_name_short(int mode)
{
    switch (mode) {
    case FREEDV_MODE_DATAC16:   return "MercuryV2-datac16";
    case FREEDV_MODE_DATAC15:   return "MercuryV2-datac15";
    case FREEDV_MODE_DATAC4:    return "MercuryV2-datac4";
    case FREEDV_MODE_DATAC3:    return "MercuryV2-datac3";
    case FREEDV_MODE_DATAC1:    return "MercuryV2-datac1";
    case FREEDV_MODE_DATAC17:   return "MercuryV2-datac17";
    case FREEDV_MODE_QAM16C2:   return "MercuryV2-qam16c2";
    case FREEDV_MODE_DATAC17W:  return "MercuryV2-datac17w";
    case FREEDV_MODE_QAM16C2W:  return "MercuryV2-qam16c2w";
    case FREEDV_MODE_DATAN1:    return "MercuryV2-datan1";
    case FREEDV_MODE_QAM16N1:   return "MercuryV2-qam16n1";
    case FREEDV_MODE_QAM16N2:   return "MercuryV2-qam16n2";
    case MERCURY_MODE_MFSK:     return "MercuryV2-mfsk";
    case MERCURY_MODE_MFSK_N32: return "MercuryV2-mfsk500";
    case MERCURY_MODE_MFSK_W2:  return "MercuryV2-mfsk2k";
    case FREEDV_MODE_QAM64C2:   return "MercuryV2-qam64c2";
    case FREEDV_MODE_QAM64C2W:  return "MercuryV2-qam64c2w";
    case MERCURY_MODE_PSK3:     return "MercuryV2-psk3";
    case MERCURY_MODE_PSKC:     return "MercuryV2-pskc";
    default:                    return MERCURY_SOLO_DISPLAY_NAME;
    }
}

/* --- SoloProtocolVTable callbacks --- */

static size_t mercury_proto_state_size(void)
{
    return sizeof(MercuryProtoState);
}

static int mercury_proto_init(void *state, size_t state_bytes, const SoloProtocolHost *host)
{
    if (!state || state_bytes < sizeof(MercuryProtoState))
        return -1;

    bool expected = false;
    if (!atomic_compare_exchange_strong(&g_mercury_active, &expected, true))
        return -2; /* Mercury core is process-singleton */

    MercuryProtoState *st = (MercuryProtoState *)state;
    memset(st, 0, sizeof(*st));
    st->magic      = MERCURY_PROTO_MAGIC;
    st->base_bw_hz = ARQ_BANDWIDTH_FULL_HZ;
    st->told_mode  = -1;
    st->over_since = -1;
    st->host_log   = host ? host->log : NULL;
    st->host_ctx   = host ? host->ctx : NULL;
    pthread_mutex_init(&st->ev_lock, NULL);
    pthread_mutex_init(&st->bcast_lock, NULL);

    mercury_host_radio_ops radio_ops;
    memset(&radio_ops, 0, sizeof(radio_ops));
    radio_ops.key  = on_mercury_ptt;
    radio_ops.user = st;
    mercury_host_set_radio(&radio_ops);
    mercury_host_set_ui(NULL);
    tnc_set_host_event_cb(on_mercury_tnc_event, st);

    mercury_config cfg;
    cfg_set_defaults(&cfg);
    cfg.ui_enabled         = false;
    cfg.waterfall_enabled  = false;
    cfg.store_enabled      = false;
    cfg.busy_detect        = false;
    cfg.arq_tcp_base_port  = -1; /* Solo owns TCP ports */
    cfg.broadcast_tcp_port = -1;
    cfg.tx_delay_ms        = 0;  /* Solo's Transmitter owns PTT delay */
    cfg.verbose            = false;
    cfg.trace              = false;

    if (mercury_engine_init(&cfg, NULL, NULL, false, FREEDV_MODE_DATAC3, 0) != 0) {
        arq_shutdown();  /* the engine may have failed after arq_init(): see destroy */
        tnc_set_host_event_cb(NULL, NULL);
        mercury_host_set_radio(NULL);
        pthread_mutex_destroy(&st->bcast_lock);
        pthread_mutex_destroy(&st->ev_lock);
        st->magic = 0u;
        atomic_store(&g_mercury_active, false);
        return -3;
    }

    mercury_host_bcast_rx_ops bcast_ops;
    memset(&bcast_ops, 0, sizeof(bcast_ops));
    bcast_ops.on_frame = on_mercury_bcast_frame;
    bcast_ops.user     = st;
    (void)mercury_host_set_bcast_rx(&bcast_ops);

    apply_bw_cmd(st->base_bw_hz);
    return 0;
}

static void mercury_proto_destroy(void *state)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return;

    (void)mercury_host_set_bcast_rx(NULL);
    mercury_host_tnc_release();
    tnc_set_host_event_cb(NULL, NULL);
    mercury_request_shutdown();
    mercury_shutdown();
    /* The engine's teardown leaves the ARQ event loop and its two bridge
     * threads running (it never calls arq_shutdown(); a standalone Mercury
     * exits next anyway).  Here the host goes on, may init us again (arq_init()
     * would start a second set over the same globals) and dlclose()s this
     * module, after which those threads run in unmapped code: SIGSEGV in Solo's
     * rig_service and tci tests.  After the engine, so its goodbye still has ARQ. */
    arq_shutdown();
    mercury_host_set_radio(NULL);
    pthread_mutex_destroy(&st->bcast_lock);
    pthread_mutex_destroy(&st->ev_lock);
    st->magic = 0u;
    atomic_store(&g_mercury_active, false);
}

static void mercury_proto_reset_idle_probe(void *state)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return;
    st->probe_hit = false;
}

static void mercury_proto_probe_idle(void *state, const double *rx_8k, size_t n_samples,
                                     const char *my_call, const char *const *aliases,
                                     size_t n_aliases, SoloProtocolProbeResult *out)
{
    if (out)
        memset(out, 0, sizeof(*out));
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !rx_8k || n_samples == 0u)
        return;

    st->activated = false;
    sync_calls(st, my_call, aliases, n_aliases);
    if (!st->listening) {
        st->listening = true;
        (void)mercury_host_tnc_command("LISTEN ON");
    }

    tick(st, n_samples);
    int16_t rx_i16[MERCURY_AUDIO_CHUNK];
    for (size_t pos = 0u; pos < n_samples; pos += MERCURY_AUDIO_CHUNK) {
        size_t m = n_samples - pos;
        if (m > MERCURY_AUDIO_CHUNK)
            m = MERCURY_AUDIO_CHUNK;
        for (size_t i = 0u; i < m; ++i)
            rx_i16[i] = dbl_to_i16(rx_8k[pos + i]);
        (void)mercury_host_audio_exchange(rx_i16, NULL, m);
    }

    if (arq_session_active()) {
        st->probe_hit = true;
        note_call(st);
        if (out) {
            out->crc_verified    = 1;
            out->addressed_to_me = 1;
            char my[CALLSIGN_MAX_SIZE], src[CALLSIGN_MAX_SIZE], dst[CALLSIGN_MAX_SIZE];
            arq_conn_get_calls(my, src, dst, sizeof(my));
            const char *peer = (src[0] && strcmp(src, my) != 0) ? src : dst;
            snprintf(out->peer_call, sizeof(out->peer_call), "%s", peer ? peer : "");
        }
    }
}

static void mercury_proto_activate_from_idle(void *state, const double *recent_rx_8k,
                                             size_t n_samples)
{
    (void)recent_rx_8k;
    (void)n_samples;
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return;
    /* Mercury's RX workers already processed probe_idle audio and decoded the CALL. */
    st->activated = true;
    st->probe_hit = false;
}

static void mercury_proto_step(void *state, const double *rx_8k, size_t n_samples, double *tx_8k)
{
    if (!tx_8k)
        return;
    for (size_t i = 0u; i < n_samples; ++i)
        tx_8k[i] = 0.0;
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || n_samples == 0u)
        return;

    st->activated = true;
    st->probe_hit = false;
    if (st->connect_pending) {
        if (arq_session_active() || --st->connect_pending_ticks <= 0)
            st->connect_pending = false;
    }

    tick(st, n_samples);
    int16_t rx_i16[MERCURY_AUDIO_CHUNK];
    int16_t tx_i16[MERCURY_AUDIO_CHUNK];
    for (size_t pos = 0u; pos < n_samples; pos += MERCURY_AUDIO_CHUNK) {
        size_t m = n_samples - pos;
        if (m > MERCURY_AUDIO_CHUNK)
            m = MERCURY_AUDIO_CHUNK;
        if (rx_8k) {
            for (size_t i = 0u; i < m; ++i)
                rx_i16[i] = dbl_to_i16(rx_8k[pos + i]);
        }
        (void)mercury_host_audio_exchange(rx_8k ? rx_i16 : NULL, tx_i16, m);
        for (size_t i = 0u; i < m; ++i)
            tx_8k[pos + i] = (double)tx_i16[i] / 32768.0;
    }
}

static void mercury_proto_set_call(void *state, const char *call,
                                   const char *const *aliases, size_t n_aliases)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return;
    sync_calls(st, call, aliases, n_aliases);
}

static void mercury_proto_listen(void *state, int on)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return;
    st->listening = (on != 0);
    pthread_mutex_lock(&st->ev_lock);
    const bool calling = st->calling;
    pthread_mutex_unlock(&st->ev_lock);
    if (!st->listening && calling)
        ask_end(st, SOLO_END_ABORT);  /* LISTEN OFF drops a call too (arq_fsm.c, fsm_calling) */
    (void)mercury_host_tnc_command(st->listening ? "LISTEN ON" : "LISTEN OFF");
}

static void mercury_proto_connect(void *state, const char *peer, int cap, int tries)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !peer || peer[0] == '\0')
        return;

    int bw = (cap >= 0 && cap <= 1) ? ARQ_BANDWIDTH_NARROW_HZ : st->base_bw_hz;
    apply_bw_cmd(bw);
    if (tries > 0) {
        char rcmd[32];
        snprintf(rcmd, sizeof(rcmd), "RETRIES %d", tries);
        (void)mercury_host_tnc_command(rcmd);
    }
    const char *src = st->my_call[0] ? st->my_call : "NOCALL";
    char ccmd[96];
    snprintf(ccmd, sizeof(ccmd), "CONNECT %s %s", src, peer);
    pthread_mutex_lock(&st->ev_lock);
    st->asked   = 0;
    st->calling = true;
    st->up      = false;
    st->leaving = false;
    st->heard   = false;
    st->over_since = -1;
    pthread_mutex_unlock(&st->ev_lock);
    st->connect_pending = true;
    st->connect_pending_ticks = 200; /* 2 s guard while ARQ thread dequeues CONNECT */
    (void)mercury_host_tnc_command(ccmd);
}

static void mercury_proto_disconnect(void *state)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return;
    ask_end(st, SOLO_END_CLIENT);
    st->connect_pending = false;
    (void)mercury_host_tnc_command("DISCONNECT");
}

static void mercury_proto_abort(void *state)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return;
    ask_end(st, SOLO_END_ABORT);
    st->connect_pending = false;
    (void)mercury_host_tnc_command("ABORT");
}

static void mercury_proto_write(void *state, const uint8_t *data, size_t len)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !data || len == 0u)
        return;
    size_t pos = 0u;
    while (pos < len) {
        size_t chunk = len - pos;
        if (chunk > 128u)
            chunk = 128u;
        if (arq_submit_tcp_payload(data + pos, chunk) != 0)
            break;
        pos += chunk;
    }
}

static size_t mercury_proto_read(void *state, uint8_t *out, size_t cap)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !out || cap == 0u)
        return 0u;
    return mercury_host_arq_read(out, cap);
}

static int mercury_proto_session_state(const void *state)
{
    const MercuryProtoState *st = (const MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return SOLO_PROTO_STATE_IDLE;

    const int  goodbye   = arq_goodbye_progress();
    const bool connected = arq_is_link_connected();
    MercuryProtoState *const mut = (MercuryProtoState *)state;
    pthread_mutex_lock(&mut->ev_lock);
    const bool leaving = st->leaving;
    /* The core is done before it says DISCONNECTED: after its last burst. Solo takes the reason with the state, so the
     * session ends here only once the line has been taken. */
    bool untold = st->up || st->calling;
    for (int i = 0; i < st->ev_count; ++i)
        untold |= strncmp(st->events[(st->ev_head + i) % MERCURY_EVT_CAP], "DISCONNECTED", 12) == 0;
    pthread_mutex_unlock(&mut->ev_lock);

    if (connected && !leaving)
        return SOLO_PROTO_STATE_CONNECTED;
    if (goodbye != 0 || leaving)
        return SOLO_PROTO_STATE_DISCONNECTING;
    /* Not arq_call_in_progress(): it says yes whenever the event loop holds the lock, and Solo then took a call to be
     * coming in, and dropped its own. */
    if (st->connect_pending || arq_session_active())
        return SOLO_PROTO_STATE_CONNECTING;
    if (untold)
        return SOLO_PROTO_STATE_DISCONNECTING;
    /* When morphed/stepped by ProtocolDispatcher, returning IDLE once the
     * session ends lets Solo auto-unmorph back to idle watch. */
    if (st->activated)
        return SOLO_PROTO_STATE_IDLE;
    return st->listening ? SOLO_PROTO_STATE_LISTEN : SOLO_PROTO_STATE_IDLE;
}

static const char *mercury_proto_peer(const void *state)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return "";
    char my[CALLSIGN_MAX_SIZE], src[CALLSIGN_MAX_SIZE], dst[CALLSIGN_MAX_SIZE];
    arq_conn_get_calls(my, src, dst, sizeof(my));
    const char *peer = "";
    if (src[0] && strcmp(src, my) != 0)
        peer = src;
    else if (dst[0] && strcmp(dst, my) != 0)
        peer = dst;
    snprintf(st->peer_cache, sizeof(st->peer_cache), "%s", peer);
    return st->peer_cache;
}

static const char *mercury_proto_tx_submode(const void *state)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return NULL;
    arq_runtime_snapshot_t snap;
    if (!arq_get_runtime_snapshot(&snap) || !snap.connected)
        return NULL;
    int m = (snap.car_tx_mode >= 0) ? snap.car_tx_mode : snap.payload_mode;
    snprintf(st->submode_cache, sizeof(st->submode_cache), "%s", mode_name_short(m));
    return st->submode_cache;
}

static int mercury_proto_channel_busy(const void *state)
{
    const MercuryProtoState *st = (const MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return 0;
    return (modem_channel_busy() || arq_channel_heard()) ? 1 : 0;
}

static int64_t mercury_proto_buffered_bytes(const void *state)
{
    const MercuryProtoState *st = (const MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return 0;
    int b = arq_buffer_bytes_nowait();
    return b > 0 ? (int64_t)b : 0;
}

static int64_t mercury_proto_tx_bytes(const void *state)
{
    const MercuryProtoState *st = (const MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return 0;
    MercuryProtoState *const mut = (MercuryProtoState *)state;
    count_acked(mut);
    pthread_mutex_lock(&mut->ev_lock);
    const int64_t n = st->tx_before + st->tx_acked;
    pthread_mutex_unlock(&mut->ev_lock);
    return n;
}

static int64_t mercury_proto_rx_bytes(const void *state)
{
    const MercuryProtoState *st = (const MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return 0;
    arq_runtime_snapshot_t snap;
    return arq_get_runtime_snapshot(&snap) ? (int64_t)snap.rx_bytes : 0;
}

static size_t mercury_proto_take_event(void *state, char *out, size_t cap)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !out || cap == 0u)
        return 0u;
    pthread_mutex_lock(&st->ev_lock);
    if (st->ev_count == 0) {
        pthread_mutex_unlock(&st->ev_lock);
        return 0u;
    }
    const char *src = st->events[st->ev_head];
    size_t n = strlen(src);
    if (n >= cap)
        n = cap - 1u;
    memcpy(out, src, n);
    out[n] = '\0';
    st->ev_head = (st->ev_head + 1) % MERCURY_EVT_CAP;
    --st->ev_count;
    pthread_mutex_unlock(&st->ev_lock);
    return n;
}

static int mercury_proto_session_snr(const void *state, double *snr_out)
{
    const MercuryProtoState *st = (const MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !snr_out)
        return 0;
    if (!arq_is_link_connected())
        return 0;
    *snr_out = (double)tnc_get_last_snr();
    return 1;
}

static int mercury_proto_take_rx_burst(void *state, SoloProtocolBurstInfo *out)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !out)
        return 0;
    pthread_mutex_lock(&st->ev_lock);
    const bool any = st->burst_count > 0;
    if (any) {
        st->popped     = st->bursts[st->burst_head];
        st->burst_head = (st->burst_head + 1) % MERCURY_BURST_CAP;
        --st->burst_count;
    }
    pthread_mutex_unlock(&st->ev_lock);
    if (!any)
        return 0;
    snprintf(out->mode, sizeof(out->mode), "%s", st->popped.mode);
    out->n_cw      = 1;
    out->decoded   = 1;  /* the core says nothing of one that didn't */
    out->failed    = 0;
    out->lost      = 0;
    out->has_snr   = 1;
    out->snr_db    = st->popped.snr_db;
    out->cfo_hz    = st->popped.has_cfo ? st->popped.cfo_hz : 0.0;
    out->tone_rows = out->tone_cols = 0u;
    out->eq_syms_count = 0u;
    if (out->eq_syms_out && (size_t)st->popped.n_symbols <= out->eq_syms_cap) {
        out->eq_syms_count = (size_t)st->popped.n_symbols;
        memcpy(out->eq_syms_out, st->popped.symbols, out->eq_syms_count * 2u * sizeof(float));
    }
    return 1;
}

static int mercury_proto_rx_burst_detail(void *state, SoloProtocolBurstDetail *out)
{
    const MercuryProtoState *st = (const MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !out || out->struct_size < SOLO_BURST_DETAIL_MIN_SIZE)
        return 0;
    out->overheard = 0;
    out->note[0]   = '\0';
    out->data_len  = 0u;
    if (out->struct_size >= offsetof(SoloProtocolBurstDetail, repaired_cw) + sizeof(out->repaired_cw)) {
        out->has    = st->popped.has_cfo ? SOLO_QUALITY_CFO : 0u;
        out->cfo_hz = st->popped.cfo_hz;
    }
    return 1;
}

static int mercury_proto_take_notice(void *state, SoloProtocolNotice *out)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !out || out->struct_size < sizeof(*out))
        return 0;
    const uint32_t size = out->struct_size;
    pthread_mutex_lock(&st->ev_lock);
    const bool any = st->notice_count > 0;
    if (any) {
        *out = st->notices[st->notice_head];
        st->notice_head = (st->notice_head + 1) % MERCURY_NOTICE_CAP;
        --st->notice_count;
    }
    pthread_mutex_unlock(&st->ev_lock);
    out->struct_size = size;
    return any ? 1 : 0;
}

static size_t mercury_proto_list_modes(const void *state, int bw_cap, char *out, size_t cap)
{
    (void)state;
    /* The control frames, then each bandwidth's ladder (LADDER_* in
     * datalink_arq/carousel.c), the 2300 and 2750 Hz ones together. */
    static const char kNarrow[] =
        "MercuryV2-datac16\nMercuryV2-mfsk500\nMercuryV2-datac15\nMercuryV2-datac4\n"
        "MercuryV2-datac3\nMercuryV2-datan1\nMercuryV2-qam16n1\nMercuryV2-qam16n2\n";
    static const char kWide[] =
        "MercuryV2-datac16\nMercuryV2-pskc\nMercuryV2-mfsk\nMercuryV2-mfsk2k\n"
        "MercuryV2-psk3\nMercuryV2-datac3\nMercuryV2-datac1\nMercuryV2-datac17\n"
        "MercuryV2-qam16c2\nMercuryV2-qam64c2\nMercuryV2-datac17w\nMercuryV2-qam16c2w\n"
        "MercuryV2-qam64c2w\n";
    const char *src = (bw_cap >= 0 && bw_cap <= 1) ? kNarrow : kWide;
    size_t len = strlen(src);
    if (!out || cap == 0u)
        return len;
    size_t n = (len < cap - 1u) ? len : (cap - 1u);
    memcpy(out, src, n);
    out[n] = '\0';
    return n;
}

static int mercury_proto_set_option(void *state, const char *key, const char *value)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !key || !value)
        return -1;
    if (strcmp(key, "notices") == 0) {  /* Solo's own: somebody listens to the events */
        pthread_mutex_lock(&st->ev_lock);
        st->notices_on = strcmp(value, "1") == 0;
        if (!st->notices_on)
            st->notice_count = 0;
        memset(&st->arrival, 0, sizeof(st->arrival));
        st->just_read = false;
        pthread_mutex_unlock(&st->ev_lock);
        return 0;
    }
    if (strcmp(key, "bandwidth_hz") == 0) {
        int hz = parse_bw_hz(atoi(value));
        if (!hz)
            return -1;
        st->base_bw_hz = hz;
        if (!arq_session_active())
            apply_bw_cmd(hz);
        return 0;
    }
    return -1;
}

static size_t mercury_proto_get_option(const void *state, const char *key, char *out, size_t cap)
{
    const MercuryProtoState *st = (const MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !key)
        return 0u;
    if (strcmp(key, "bandwidth_hz") == 0) {
        char buf[16];
        int w = snprintf(buf, sizeof(buf), "%d", st->base_bw_hz);
        if (w <= 0)
            return 0u;
        size_t len = (size_t)w;
        if (!out || cap == 0u)
            return len;
        size_t n = (len < cap - 1u) ? len : (cap - 1u);
        memcpy(out, buf, n);
        out[n] = '\0';
        return n;
    }
    return 0u;
}

static int mercury_bcast_open_group(void *state, const char *group, const char *from_call)
{
    (void)group;
    (void)from_call;
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC)
        return -1;
    return ++st->next_bcast_key;
}

static void mercury_bcast_close_group(void *state, int key)
{
    (void)state;
    (void)key;
}

static size_t mercury_bcast_burst_capacity(const void *state, const char *mode)
{
    (void)state;
    (void)mode;
    size_t max_b = mercury_host_bcast_chat_max();
    return max_b > 0u ? max_b : 120u;
}

static int64_t mercury_bcast_submit(void *state, int key, const char *mode,
                                    const uint8_t *const *frames, const size_t *frame_lens,
                                    size_t n_frames, int dup)
{
    (void)key;
    (void)mode;
    (void)dup;
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !frames || !frame_lens || n_frames == 0u)
        return -1;
    for (size_t i = 0u; i < n_frames; ++i) {
        if (!frames[i] || frame_lens[i] == 0u)
            continue;
        char text[1024];
        size_t n = frame_lens[i];
        if (n >= sizeof(text))
            n = sizeof(text) - 1u;
        memcpy(text, frames[i], n);
        text[n] = '\0';
        if (mercury_host_chat_send("bcast", text) != MERCURY_HOST_OK)
            return -2;
    }
    pthread_mutex_lock(&st->bcast_lock);
    int64_t id = ++st->next_bcast_id;
    if (st->bcast_sent_count < MERCURY_BCAST_SENT_CAP)
        st->bcast_sent[st->bcast_sent_count++] = id;
    pthread_mutex_unlock(&st->bcast_lock);
    return id;
}

static size_t mercury_bcast_take_sent(void *state, int64_t *ids_out, size_t cap)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !ids_out || cap == 0u)
        return 0u;
    pthread_mutex_lock(&st->bcast_lock);
    size_t n = (st->bcast_sent_count < cap) ? st->bcast_sent_count : cap;
    if (n > 0u) {
        memcpy(ids_out, st->bcast_sent, n * sizeof(int64_t));
        memmove(st->bcast_sent, st->bcast_sent + n, (st->bcast_sent_count - n) * sizeof(int64_t));
        st->bcast_sent_count -= n;
    }
    pthread_mutex_unlock(&st->bcast_lock);
    return n;
}

static int mercury_bcast_take_heard(void *state, SoloProtocolHeardBurst *out)
{
    MercuryProtoState *st = (MercuryProtoState *)state;
    if (!st || st->magic != MERCURY_PROTO_MAGIC || !out)
        return 0;
    pthread_mutex_lock(&st->bcast_lock);
    if (st->bcast_heard_count == 0) {
        pthread_mutex_unlock(&st->bcast_lock);
        return 0;
    }
    MercuryBcastHeard h = st->bcast_heard[st->bcast_heard_head];
    st->bcast_heard_head = (st->bcast_heard_head + 1) % MERCURY_BCAST_HEARD_CAP;
    --st->bcast_heard_count;
    pthread_mutex_unlock(&st->bcast_lock);

    out->has_key  = 0;
    out->key      = 0;
    out->call[0]  = '\0';
    snprintf(out->submode, sizeof(out->submode), "%s", mode_name_short(h.mode));
    out->n_cw     = 1;
    out->lost     = 0;
    out->has_snr  = 1;
    out->snr_db   = h.snr_db;
    out->n_frames = 0u;
    if (out->frame_data_out && out->frame_lens_out && out->frame_lens_cap >= 1u && out->frame_data_cap >= h.len) {
        memcpy(out->frame_data_out, h.data, h.len);
        out->frame_lens_out[0] = h.len;
        out->n_frames          = 1u;
    }
    return 1;
}

static void mercury_bcast_set_access(void *state, int persist, double slot_s)
{
    (void)state;
    (void)persist;
    (void)slot_s;
}

static const SoloProtocolBroadcastVTable kMercuryBcastVTable = {
    mercury_bcast_open_group,
    mercury_bcast_close_group,
    mercury_bcast_burst_capacity,
    mercury_bcast_submit,
    mercury_bcast_take_sent,
    mercury_bcast_take_heard,
    mercury_bcast_set_access,
};

/* --- What Mercury says about itself and its modes (about_mode, about_part) ---
 *
 * Solo shows these when someone taps a mode's name: a paragraph a layer, put together from the parts below, and the
 * mode's figures. The OFDM modes' geometry is read from codec2's own table (ofdm_init_mode), so it stays true to the
 * code; payloads, frame lengths, codes and measured thresholds are docs/MODES.md's ("Mode summary"), whose sweeps say
 * how each was measured. Keep them in step when a mode changes. */

typedef enum { MERCURY_KIND_OFDM, MERCURY_KIND_MFSK, MERCURY_KIND_PSK } MercuryKind;

typedef struct {
    int         mode;      /* FREEDV_MODE_* or MERCURY_MODE_* */
    MercuryKind kind;
    const char *ofdm;      /* codec2's name for ofdm_init_mode, OFDM modes only */
    int         payload;   /* bytes a frame, before the CRC (MODES.md) */
    double      frame_s;   /* a frame's length, without the preamble (MODES.md) */
    const char *code;      /* the code, as (coded bits, data bits) */
    const char *rate;
    const char *measured;  /* MODES.md's threshold, S/N in 3 kHz; Solo keeps a fact's value only to 48 bytes */
    const char *role;      /* role part */
    const char *rung;      /* where it sits on the ladders, for role-rung */
} MercuryAbout;

static const MercuryAbout kMercuryAbout[] = {
    {FREEDV_MODE_DATAC16, MERCURY_KIND_OFDM, "datac16", 14, 3.08, "LDPC (640,128)", "1/5",
     "78 of 100 frames at -4 dB, poor fading", "role-control", NULL},
    {FREEDV_MODE_DATAC15, MERCURY_KIND_OFDM, "datac15", 30, 3.74, "LDPC (768,256)", "1/3",
     "81 of 100 frames at -4 dB, poor fading", "role-rung", "1 of the 500 Hz ladder"},
    {FREEDV_MODE_DATAC4, MERCURY_KIND_OFDM, "datac4", 54, 5.17, "LDPC (1472,448)", "about 1/3",
     "90 of 100 frames at -4 dB, poor fading", "role-rung", "2 of the 500 Hz ladder"},
    {FREEDV_MODE_DATAC3, MERCURY_KIND_OFDM, "datac3", 126, 3.19, "LDPC (2048,1024)", "1/2",
     "74 of 100 frames at 0 dB, poor fading", "role-rung", "3 of every ladder"},
    {FREEDV_MODE_DATAC1, MERCURY_KIND_OFDM, "datac1", 510, 4.18, "LDPC (8192,4096)", "1/2",
     "92 of 100 frames at 5 dB, poor fading", "role-rung", "4 of the 2300 and 2750 Hz ladders"},
    {FREEDV_MODE_DATAN1, MERCURY_KIND_OFDM, "datan1", 243, 4.15, "repeat-accumulate LDPC (3072,2048)", "2/3",
     "90% of frames at -1.7 dB, steady signal", "role-rung", "4 of the 500 Hz ladder"},
    {FREEDV_MODE_QAM16N1, MERCURY_KIND_OFDM, "qam16n1", 179, 2.25, "repeat-accumulate LDPC (3072,1536)", "1/2",
     "90% of frames at 4.4 dB, steady signal", "role-rung", "5 of the 500 Hz ladder"},
    {FREEDV_MODE_QAM16N2, MERCURY_KIND_OFDM, "qam16n2", 242, 2.25, "repeat-accumulate LDPC (3072,2048)", "2/3",
     "90% of frames at 5.9 dB, steady signal", "role-rung", "6, the top, of the 500 Hz ladder"},
    {FREEDV_MODE_DATAC17, MERCURY_KIND_OFDM, "datac17", 1184, 5.45, "LDPC (16200,9720), shortened", "3/5",
     "90% of frames at 2.8 dB, steady signal", "role-rung", "5 of the 2300 Hz ladder"},
    {FREEDV_MODE_QAM16C2, MERCURY_KIND_OFDM, "qam16c2", 1183, 2.85, "LDPC (16200,9720), shortened", "3/5",
     "90% of frames at 9.2 dB, steady signal", "role-rung", "6 of the 2300 Hz ladder"},
    {FREEDV_MODE_QAM64C2, MERCURY_KIND_OFDM, "qam64c2", 1192, 1.92, "LDPC (16200,10800), shortened", "2/3",
     "90% of frames at 14.0 dB, steady signal", "role-rung", "7, the top, of the 2300 Hz ladder"},
    {FREEDV_MODE_DATAC17W, MERCURY_KIND_OFDM, "datac17w", 1170, 4.50, "LDPC (16200,9720), shortened", "3/5",
     "90% of frames at 3.0 dB, steady signal", "role-rung", "5 of the 2750 Hz ladder"},
    {FREEDV_MODE_QAM16C2W, MERCURY_KIND_OFDM, "qam16c2w", 1169, 2.40, "LDPC (16200,9720), shortened", "3/5",
     "90% of frames at 10.0 dB, steady signal", "role-rung", "6 of the 2750 Hz ladder"},
    {FREEDV_MODE_QAM64C2W, MERCURY_KIND_OFDM, "qam64c2w", 1150, 1.60, "LDPC (16200,10800), shortened", "2/3",
     "90% of frames at 14.2 dB, steady signal", "role-rung", "7, the top, of the 2750 Hz ladder"},
    {MERCURY_MODE_MFSK, MERCURY_KIND_MFSK, NULL, 98, 13.5, "LDPC (1600,800)", "1/2",
     "90% of frames at -11.1 dB, steady signal", "role-floor", "0 of the 2300 and 2750 Hz ladders"},
    {MERCURY_MODE_MFSK_N32, MERCURY_KIND_MFSK, NULL, 98, 26.2, "LDPC (1600,800)", "1/2",
     "90% at -14.1 dB steady, -10.4 dB fading", "role-floor500", "0 of the 500 Hz ladder"},
    {MERCURY_MODE_MFSK_W2, MERCURY_KIND_MFSK, NULL, 98, 6.56, "LDPC (1600,800)", "1/2",
     "90% at -8 dB steady, -5 dB fading", "role-rung",
     "1 of the 2300 and 2750 Hz ladders"},
    {MERCURY_MODE_PSK3, MERCURY_KIND_PSK, NULL, 133, 3.86, "repeat-accumulate LDPC (2172,1080)", "1/2",
     "90% at -3.1 dB steady, +1.6 dB fading", "role-rung",
     "2 of the 2300 and 2750 Hz ladders"},
    {MERCURY_MODE_PSKC, MERCURY_KIND_PSK, NULL, 14, 1.42, "repeat-accumulate LDPC (648,128)", "1/5",
     "90% at -2 dB steady, +2 dB fading", "role-pskc", NULL},
};

/* The MFSK modes' tone spacing and symbol length (modem_mfsk.h): 32 tones each, 5 bits a symbol. */
#define MERCURY_MFSK_TONES 32
#define MERCURY_MFSK_BITS  5
/* The PSK modes' carriers and symbol rate (modem_psk.h, mpsk.h). */
#define MERCURY_PSK_CARRIERS 3
#define MERCURY_PSK_BAUD     (8000 / MPSK_SPS)
#define MERCURY_PSK_WIDTH_HZ 1300 /* MODES.md, "Occupied Hz" */

static const SoloAboutText kMercuryAboutText[] = {
    {"mercury",
     "MercuryV2 is an HF modem from the Rhizomatica project, for two-way sessions and broadcasts. In a session each side "
     "sends on a ladder of modes, from slow tones that get through well below the noise to 64-QAM, and moves up or down a "
     "rung by how many of its frames get through.\n\n"
     "A session runs in one of three bandwidths, chosen by the station that calls: 500 Hz, to fit behind a narrow filter; "
     "2300 Hz, the default; or 2750 Hz, for radios that pass 3 kHz. Every mode is centred on 1500 Hz, so one passband "
     "setting on the radio suits them all. Each frame ends in a 16-bit CRC, and only frames that pass it are delivered."},
    {"ofdm",
     "The signal is OFDM, one of the data modes of FreeDV's codec2 library or one made for Mercury on the same lines: "
     "{x-carriers} carriers {x-carrier_spacing} apart, centred on 1500 Hz, about {width_hz} Hz wide. Each carrier sends "
     "{baud} symbols a second, each starting with a guard of {x-guard} that soaks up the echoes of the path, and one "
     "symbol in every {x-pilot_every} is a known pilot, from which the receiver measures how the path has changed the "
     "signal. A burst starts with a preamble, by which the receiver finds it."},
    {"qpsk", "Each symbol is QPSK: one of four phases, carrying {bits_per_symbol} bits."},
    {"16qam",
     "Each symbol is 16-QAM: one of 16 points of phase and amplitude, carrying {bits_per_symbol} bits. It needs a "
     "stronger signal than QPSK, since its points lie closer together."},
    {"64qam",
     "Each symbol is 64-QAM: one of 64 points of phase and amplitude, carrying {bits_per_symbol} bits, for the "
     "strongest, steadiest signals."},
    {"mfsk",
     "This is Mercury's own weak-signal mode: {tones} tones {x-tone_spacing} apart, about {width_hz} Hz in all, one "
     "sounding at a time, {baud} a second, each carrying {bits_per_symbol} bits. The receiver only measures how much "
     "energy each tone has, never its phase, so fading that would defeat a coherent mode costs it little. A known run of "
     "tones at each end of a frame lets the receiver find it from either."},
    {"psk",
     "The signal is {x-carriers} carriers, at 900, 1500 and 2100 Hz, each sending {baud} symbols a second of "
     "differential QPSK: each symbol's {bits_per_symbol} bits are in how far its phase turned from the one before, so "
     "the receiver needs no measure of the path. There is no preamble: the receiver finds a frame from marker symbols "
     "within it. It fades more like the tone modes than the OFDM ones."},
    {"ldpc",
     "Its data is protected by a low-density parity-check code, {code}, at rate {code_rate}: each frame carries "
     "{payload_bytes} bytes and its CRC, and takes {x-frame}. The figure measured for it is Mercury's own: the "
     "signal-to-noise ratio, in 3 kHz, at which that share of its frames got through, on a steady signal or on a "
     "simulated fading path."},
    {"role-control",
     "Mercury sends its control frames in this mode: calls and their answers, the polls and acknowledgements of a "
     "session, and its goodbye. A peer that hears this station well gets the shorter PSK control frame instead."},
    {"role-pskc",
     "This is the short control frame, on the carriers of the PSK rung: a session sends it instead of its usual control "
     "frame to a peer that hears it at 3 dB or better, in less than half the time."},
    {"role-rung",
     "In a session it is rung {x-rung}. A session starts on the rung that the signal of the call supports, and moves up "
     "or down by how many of its frames get through."},
    {"role-floor",
     "It is rung {x-rung}, the floor: the mode a session falls back to when nothing faster gets through, and the one "
     "it sends its calls and control frames in when the signal is that weak."},
    {"role-floor500",
     "It is rung {x-rung}, the floor: the mode a session falls back to when nothing faster gets through, and the one "
     "it sends its calls and control frames in when the signal is that weak. A 2300 or 2750 Hz session that could "
     "connect only on these tones keeps them as its floor, under its own faster rungs."},
};

static const MercuryAbout *mercury_about_find(const char *mode)
{
    for (size_t i = 0; i < sizeof(kMercuryAbout) / sizeof(kMercuryAbout[0]); ++i)
        if (strcmp(mode, mode_name_short(kMercuryAbout[i].mode)) == 0)
            return &kMercuryAbout[i];
    return NULL;
}

static int mercury_proto_about_mode(const void *state, const char *mode, SoloModeAbout *out)
{
    (void)state;
    if (!mode || !out || out->struct_size < sizeof(SoloModeAbout))
        return 0;
    if (mode[0] == '\0') {
        /* The protocol paragraph only for the protocol itself: every mode would repeat it. */
        solo_about_part_key(out, SOLO_ABOUT_PROTOCOL, "mercury");
        solo_about_fact(out, "x-bandwidths", "500, 2300 and 2750 Hz");
        return 1;
    }
    const MercuryAbout *a = mercury_about_find(mode);
    if (!a)
        return 0;
    if (a->kind == MERCURY_KIND_OFDM) {
        struct OFDM_CONFIG c;
        char name[16];
        memset(&c, 0, sizeof(c));
        snprintf(name, sizeof(name), "%s", a->ofdm);
        ofdm_init_mode(name, &c);
        const double sym_s = c.ts + c.tcp;
        solo_about_part_key(out, SOLO_ABOUT_FAMILY, "ofdm");
        solo_about_part_key(out, SOLO_ABOUT_MODULATION, c.bps >= 6 ? "64qam" : c.bps == 4 ? "16qam" : "qpsk");
        solo_about_fact(out, "width_hz", "%.0f", c.nc / c.ts);
        solo_about_fact(out, "x-carriers", "%d", c.nc);
        solo_about_fact(out, "x-carrier_spacing", "%g Hz", 1.0 / c.ts);
        solo_about_fact(out, "baud", "%.4g", 1.0 / sym_s);
        solo_about_fact(out, "x-guard", "%.0f ms", c.tcp * 1000.0);
        solo_about_fact(out, "x-pilot_every", "%d", c.ns);
        solo_about_fact(out, "modulation", c.bps >= 6 ? "64-QAM" : c.bps == 4 ? "16-QAM" : "QPSK");
        solo_about_fact(out, "bits_per_symbol", "%d", c.bps);
    } else if (a->kind == MERCURY_KIND_MFSK) {
        /* 32 tones at 15.625 (500 Hz), 31.25 (1 kHz) or 62.5 Hz (2 kHz); 80, 40 or 20 ms symbols (modem_mfsk.h). */
        const double spacing = a->mode == MERCURY_MODE_MFSK_N32 ? 15.625 : a->mode == MERCURY_MODE_MFSK_W2 ? 62.5 : 31.25;
        const double sym_ms  = a->mode == MERCURY_MODE_MFSK_N32 ? 80.0 : a->mode == MERCURY_MODE_MFSK_W2 ? 20.0 : 40.0;
        solo_about_part_key(out, SOLO_ABOUT_FAMILY, "mfsk");
        solo_about_fact(out, "width_hz", "%.0f", spacing * MERCURY_MFSK_TONES);
        solo_about_fact(out, "tones", "%d", MERCURY_MFSK_TONES);
        solo_about_fact(out, "x-tone_spacing", "%g Hz", spacing);
        solo_about_fact(out, "baud", "%g", 1000.0 / sym_ms);
        solo_about_fact(out, "modulation", "%d-tone MFSK, non-coherent", MERCURY_MFSK_TONES);
        solo_about_fact(out, "bits_per_symbol", "%d", MERCURY_MFSK_BITS);
    } else {
        solo_about_part_key(out, SOLO_ABOUT_FAMILY, "psk");
        solo_about_fact(out, "width_hz", "%d", MERCURY_PSK_WIDTH_HZ);
        solo_about_fact(out, "x-carriers", "%d", MERCURY_PSK_CARRIERS);
        solo_about_fact(out, "baud", "%d", MERCURY_PSK_BAUD);
        solo_about_fact(out, "modulation", "differential QPSK");
        solo_about_fact(out, "bits_per_symbol", "2");
    }
    solo_about_part_key(out, SOLO_ABOUT_CODE, "ldpc");
    solo_about_fact(out, "code", "%s", a->code);
    solo_about_fact(out, "code_rate", "%s", a->rate);
    solo_about_fact(out, "payload_bytes", "%d", a->payload);
    solo_about_fact(out, "x-frame", "%.2f s", a->frame_s);
    solo_about_fact(out, "net_bps", "%.0f", a->payload * 8.0 / a->frame_s);
    solo_about_fact(out, "x-measured", "%s", a->measured);
    solo_about_part_key(out, SOLO_ABOUT_ROLE, a->role);
    if (a->rung)
        solo_about_fact(out, "x-rung", "%s", a->rung);
    return 1;
}

static size_t mercury_proto_about_part(const void *state, const char *key, const char *lang, char *out, size_t cap)
{
    (void)state;
    (void)lang;
    return solo_about_part_text(kMercuryAboutText, sizeof(kMercuryAboutText) / sizeof(kMercuryAboutText[0]), key, out,
                                cap);
}

static const SoloProtocolVTable kMercuryProtoVTable = {
    SOLO_PROTOCOL_ABI_VERSION,
    (uint32_t)sizeof(SoloProtocolVTable),
    MERCURY_SOLO_PROTO_NAME,
    MERCURY_SOLO_DISPLAY_NAME,
    MERCURY_VERSION,
    MERCURY_SOLO_LICENSE,
    "MercuryV2, Rhizomatica's HF OFDM/MFSK adaptive Carousel ARQ + broadcast modem (500/2300/2750 Hz)",
    kMercuryIconSvg,
    SOLO_PROTO_CAP_ARQ | SOLO_PROTO_CAP_BROADCAST | SOLO_PROTO_CAP_MULTI_BW | SOLO_PROTO_CAP_IDLE_PROBE |
        SOLO_PROTO_CAP_CONSTELLATION,
    kMercuryOptionsSchemaJson,
    mercury_proto_state_size,
    mercury_proto_init,
    mercury_proto_destroy,
    mercury_proto_reset_idle_probe,
    mercury_proto_probe_idle,
    mercury_proto_activate_from_idle,
    mercury_proto_step,
    mercury_proto_set_call,
    mercury_proto_listen,
    mercury_proto_connect,
    mercury_proto_disconnect,
    mercury_proto_abort,
    mercury_proto_write,
    mercury_proto_read,
    mercury_proto_session_state,
    mercury_proto_peer,
    mercury_proto_tx_submode,
    mercury_proto_channel_busy,
    mercury_proto_buffered_bytes,
    mercury_proto_tx_bytes,
    mercury_proto_rx_bytes,
    mercury_proto_take_event,
    mercury_proto_session_snr,
    mercury_proto_take_rx_burst,
    NULL, /* take_rx_preview */
    mercury_proto_list_modes,
    mercury_proto_set_option,
    mercury_proto_get_option,
    &kMercuryBcastVTable,
    NULL, /* take_tx_chunk */
    NULL, /* ping */
    mercury_proto_rx_burst_detail,
    NULL, /* take_spot */
    mercury_proto_take_notice,
    NULL, /* cut_tx */
    NULL, /* bcast_fits */
    NULL, /* mode_width_hz */
    NULL, /* hands */
    NULL, /* fit_call */
    NULL, /* take_note_levels */
    NULL, /* take_tx_burst */
    mercury_proto_about_mode,
    mercury_proto_about_part,
    "Mercury " MERCURY_VERSION " " MERCURY_UPSTREAM_COMMIT, /* upstream: the commit is the Makefile's */
};

SOLO_PLUGIN_EXPORT const SoloProtocolVTable *solo_protocol_register(uint32_t host_abi_version)
{
    if (host_abi_version != SOLO_PROTOCOL_ABI_VERSION)
        return NULL;
    return &kMercuryProtoVTable;
}
