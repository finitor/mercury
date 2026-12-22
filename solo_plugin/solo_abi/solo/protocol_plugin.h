/* Pure-C ABI for runtime-loadable and statically-linked Chameleon protocol plugins
 * (docs/chameleon-design.md, docs/plugin-ax25-implementation.md §4 Phase 3).
 *
 * Design rules:
 * - Strict C11/C++20 compatible ABI: no C++ STL types, exceptions, RTTI, or vtables.
 * - Zero heap allocations on the 10 ms audio tick: caller owns the state buffer.
 * - Protocol plugins may resolve loaded DataPhy plugins via host->lookup_phy(), read
 *   their validated MDL JSON manifest via host->mdl_json, and emit structured log
 *   messages via host->log().
 * - The host makes a plugin's calls one at a time: none starts before the last has returned, so none comes during step(),
 *   and the take_*() calls follow step(), probe_idle() or a command. They may come from different threads (init() and the
 *   first options before the one that steps has started, destroy() after it has ended), so keep no thread-local state. A
 *   plugin that starts threads of its own must guard what they share with these calls, its queues among it, and have
 *   ended them when destroy() returns. The callbacks in SoloProtocolHost are for use inside a call only.
 * - ABI version remains 1u during prerelease; `struct_size` allows future additive
 *   trailing fields to be detected safely without breaking existing plugins.
 */
#ifndef SOLO_PROTOCOL_PLUGIN_H
#define SOLO_PROTOCOL_PLUGIN_H

#include <stddef.h>
#include <stdint.h>

#include "solo/phy_plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SOLO_PROTOCOL_ABI_VERSION 1u
#define SOLO_PROTOCOL_PLUGIN_ENTRY "solo_protocol_register"

/* Capability bitmask flags for SoloProtocolVTable::capabilities. */
#define SOLO_PROTO_CAP_ARQ           (1ULL << 0)  /* Connected ARQ sessions */
#define SOLO_PROTO_CAP_BROADCAST     (1ULL << 1)  /* Connectionless / KISS broadcast */
#define SOLO_PROTO_CAP_CONSTELLATION (1ULL << 2)  /* Emits eq_syms / tone_shares telemetry */
#define SOLO_PROTO_CAP_MULTI_BW      (1ULL << 3)  /* Supports multiple bandwidth caps */
#define SOLO_PROTO_CAP_CHAT          (1ULL << 4)  /* Interactive chat mode */
#define SOLO_PROTO_CAP_IDLE_PROBE    (1ULL << 5)  /* CRC-gated Chameleon idle watch */
#define SOLO_PROTO_CAP_PREVIEW       (1ULL << 6)  /* Live mid-burst constellation previews */
#define SOLO_PROTO_CAP_PING          (1ULL << 7)  /* Pings a station and answers pings; requires the `ping` table */
/* Sessions on this protocol are no place for files: too slow, or able to carry text only. The host's own clients
 * (the Chat tab's File button and drag and drop in solo-web, solo-app and the phone page) don't offer to send a file
 * over them, and GET /api/v1/protocol reports "no_file_transfer" so that other clients can do the same. It restricts
 * no one: a client on the data port may still write any bytes, and the plugin decides what to do with any it can't
 * send. Additive in ABI v1: a plugin without the bit keeps file transfer, as before. */
#define SOLO_PROTO_CAP_NO_FILE_TRANSFER (1ULL << 8)
/* The plugin listens before it transmits: connect()'s first frame, or a submitted broadcast, waits inside the plugin
 * until the channel is free, for a bounded time. Without the bit the host does it: it calls connect() or submit() only
 * once the channel has been quiet for 2.5 s, or after 60 s, and the plugin should then key at once. A plugin that sets a
 * bit and doesn't listen transmits over other stations. If the station stops hearing the radio while such a call waits,
 * the host takes it back with abort() and calls connect() again later. The host always listens before ping->send().
 * Additive in ABI v1. */
#define SOLO_PROTO_CAP_LISTENS_CALL      (1ULL << 9)
#define SOLO_PROTO_CAP_LISTENS_BROADCAST (1ULL << 10)
/* The only broadcast this protocol has is a CQ that carries the sender's callsign and no text. The host then refuses a
 * CQ with text instead of sending it without, its own clients offer to connect to a CQ's station and not to reply to the
 * group, and GET /api/v1/protocol reports "cq_callsign_only". Additive in ABI v1: without the bit, CQs carry text. */
#define SOLO_PROTO_CAP_CQ_CALLSIGN_ONLY  (1ULL << 11)
/* A show of hands: many stations answer one question at once, each on a channel of its own (docs/hands.md). Requires the
 * `hands` table and `broadcast`. It is there for client programs that ask for it; Solo's own chat doesn't use it. Additive
 * in ABI v1. */
#define SOLO_PROTO_CAP_HANDS             (1ULL << 12)

/* Structured log severity levels passed to SoloProtocolHost::log(). */
enum SoloLogLevel {
    SOLO_LOG_DEBUG = 0,
    SOLO_LOG_INFO = 1,
    SOLO_LOG_WARNING = 2,
    SOLO_LOG_ERROR = 3
};

enum SoloProtocolSessionState {
    SOLO_PROTO_STATE_IDLE = 0,
    SOLO_PROTO_STATE_LISTEN = 1,
    SOLO_PROTO_STATE_CONNECTING = 2,
    SOLO_PROTO_STATE_CONNECTED = 3,
    SOLO_PROTO_STATE_DISCONNECTING = 4,
    SOLO_PROTO_STATE_CLOSED = 5
};

typedef struct SoloProtocolProbeResult {
    int crc_verified;        /* 1 iff a complete frame/header passed CRC/FCS verification */
    int addressed_to_me;     /* 1 iff the verified frame calls my_call or one of aliases */
    char peer_call[24];      /* NUL-terminated remote caller callsign if decoded */
} SoloProtocolProbeResult;

typedef struct SoloProtocolBurstInfo {
    char mode[32];            /* NUL-terminated submode name, e.g. "ardop-4fsk-500-100" */
    int n_cw;                 /* total codewords/frames in burst */
    int decoded;              /* decoded codewords */
    int failed;               /* failed codewords */
    int lost;                 /* 1 if burst was lost */
    int has_snr;              /* 1 if snr_db is valid */
    double snr_db;
    double cfo_hz;
    double* tone_shares_out;  /* optional caller-owned flat [tone_rows * tone_cols] */
    size_t tone_shares_cap;   /* capacity in doubles */
    size_t tone_rows;
    size_t tone_cols;
    float* eq_syms_out;       /* optional caller-owned interleaved [re, im] floats */
    size_t eq_syms_cap;       /* capacity in complex symbols (2 * eq_syms_cap floats) */
    size_t eq_syms_count;     /* output: number of complex IQ symbols written */
} SoloProtocolBurstInfo;

/* More about the burst take_rx_burst() popped last. The host sets struct_size to its own sizeof before the call; a plugin
 * writes no field that would end beyond it. */
typedef struct SoloProtocolBurstDetail {
    uint32_t struct_size;
    int overheard;            /* 1: between two other stations. 0: for this station, or for everybody (a broadcast) */
    char note[64];            /* NUL-terminated: who sent it to whom and what it is, as far as known, unless `mode` already
                               * says so: "K6ABC>W1AW CALL". Shown after the mode. May be empty */
    uint8_t* data_out;        /* caller-owned */
    size_t data_cap;
    size_t data_len;          /* output: bytes of an overheard burst's contents written, as many as fit */

    /* How well the burst was received, for the station's `telemetry` event. Only if struct_size reaches past repaired_cw:
     * a host built before these fields gives a smaller one (SOLO_BURST_DETAIL_MIN_SIZE). */
    uint32_t has;             /* output: SOLO_QUALITY_* bits of the fields that are filled in */
    double mer_db;            /* modulation error ratio: how tight the constellation is */
    double fade_db;           /* how much the signal's strength varied, 0 when steady */
    double cfo_hz;            /* the sender's frequency, above (+) or below ours */
    int repaired_cw;          /* codewords that decoded only with an earlier copy's help */
} SoloProtocolBurstDetail;

/* The struct_size a plugin must be given to fill in SoloProtocolBurstDetail at all: up to data_len. */
#define SOLO_BURST_DETAIL_MIN_SIZE (offsetof(SoloProtocolBurstDetail, data_len) + sizeof(size_t))

/* What is filled in: SoloProtocolBurstDetail::has (MER, FADE, CFO, REPAIRED) and SoloProtocolNotice::has (all but REPAIRED). */
#define SOLO_QUALITY_SNR      (1u << 0)
#define SOLO_QUALITY_MER      (1u << 1)
#define SOLO_QUALITY_FADE     (1u << 2)
#define SOLO_QUALITY_SPREAD   (1u << 3)
#define SOLO_QUALITY_CFO      (1u << 4)
#define SOLO_QUALITY_REPAIRED (1u << 5)

enum SoloProtocolNoticeKind {
    SOLO_NOTICE_MODE = 1,     /* the mode this station sends its data in changed: from, to, reason, and the reading behind it */
    SOLO_NOTICE_AIR = 2,      /* what the receiver makes of the channel, about once a second: levels, busy, and the reading */
    SOLO_NOTICE_NO_REPLY = 3, /* a burst of this station's in a session got no reply in time: to (its mode), silent_s, limit_s */
    SOLO_NOTICE_HOLD = 4,     /* something waits for a clear channel (held 1), or no longer does (held 0): reason, waited_s.
                               * Only for waits of the plugin's own: Solo reports what it holds back before handing it over */
    SOLO_NOTICE_ARRIVAL = 5,  /* the receiver recognised a signal of this protocol that is still coming in (held 1), or that
                               * one is over (held 0): to, reason, waited_s. notices.h keeps track. Also from
                               * probe_idle(). Report the end of each one you reported */
    SOLO_NOTICE_REFUSED = 6   /* this station turned a caller down: from, reason. Once for each call heard, whether or
                               * not the caller was told. In probe_idle() report each call to this station as "NOT_LISTENING":
                               * Solo leaves it out if it takes the call */
};

/* Something a plugin noticed or decided, for the station's event stream. The host sets struct_size to its own sizeof and
 * the rest to 0 before the call; a plugin writes no field that would end beyond it. */
typedef struct SoloProtocolNotice {
    uint32_t struct_size;
    uint32_t kind;            /* SoloProtocolNoticeKind; the host ignores one it doesn't know */
    uint32_t has;             /* SOLO_QUALITY_* bits of the readings that are filled in */
    char from[32];            /* MODE: NUL-terminated; empty at a session's start. REFUSED: the caller */
    char to[32];              /* MODE; NO_REPLY: the mode of the burst; ARRIVAL: the mode, empty while it isn't known */
    char reason[24];          /* MODE: "start"; "signal" (good enough for a faster one); "weak" (read, but too
                               * poorly for the old one to go on); "asked" (by the other station);
                               * "followed" (its data came in that mode); "failed" (most of a burst didn't decode);
                               * "no_reply"; or one of the plugin's own.
                               * HOLD: what waits, "call", "data" or "broadcast".
                               * ARRIVAL, over: "decoded" if something in it was read, or empty.
                               * REFUSED: a word of end_reason.h's list: "BUSY", "NOT_LISTENING", "VERSION", "REFUSED" */
    double snr_db, mer_db, fade_db, spread_hz, cfo_hz;
    double level, floor;      /* AIR: the audio's mean square now, and the noise's */
    int energy_busy;          /* AIR: something is on the channel, whatever it is */
    int channel_busy;         /* AIR: as the channel_busy() call says */
    double silent_s, limit_s; /* NO_REPLY: since the other station was last heard, and how long that may get before the session ends */
    int held;                 /* HOLD. Report a wait once it has lasted about a second, and the end of each one you reported.
                               * ARRIVAL: 1 as it begins, 0 once it is over */
    double waited_s;          /* HOLD: so far. ARRIVAL: how long it lasted, once it is over */
} SoloProtocolNotice;

/* A signal in the receiver's passband that looks like this protocol's, wherever in it. The host sets struct_size to its own
 * sizeof before the call; a plugin writes no field that would end beyond it. */
typedef struct SoloProtocolSpot {
    uint32_t struct_size;
    double centre_hz;         /* the audio frequency of its middle */
    double width_hz;
    double offset_hz;         /* how far up the dial has to go for the plugin to decode it: 0 when it can where it is */
    double ago_s;             /* how much audio has come in since its middle: which dial frequency it was heard on */
    double confidence;        /* 0 to 1 */
    char what[32];            /* NUL-terminated: "call or reply", "data". Shown after the plugin's display name. May be empty */
} SoloProtocolSpot;

/* Caller-owned buffer for popping one received connectionless/KISS broadcast burst. */
typedef struct SoloProtocolHeardBurst {
    int has_key;              /* 1 if group key was decoded, 0 if MISSED */
    int key;                  /* group key when has_key == 1 */
    char call[24];            /* NUL-terminated sender callsign, or "" if absent */
    char submode[32];         /* NUL-terminated submode name */
    int n_cw;
    int lost;                 /* frames lost in burst */
    int has_snr;
    double snr_db;
    uint8_t* frame_data_out;  /* caller-owned contiguous buffer for concatenated frames */
    size_t frame_data_cap;
    size_t* frame_lens_out;   /* caller-owned array of per-frame byte lengths */
    size_t frame_lens_cap;
    size_t n_frames;          /* output: number of frames written */
} SoloProtocolHeardBurst;

/* Optional sub-table for plugins supporting connectionless / KISS broadcast (e.g. Solo Core, AX.25 UI). */
typedef struct SoloProtocolBroadcastVTable {
    /* Map a group name (+ optional sender callsign) to an on-air key (>= 0), or < 0 on error. */
    int (*open_group)(void* state, const char* group, const char* from_call);
    void (*close_group)(void* state, int key);
    /* Max single-burst payload in bytes for `mode` (0 if unsupported). */
    size_t (*burst_capacity)(const void* state, const char* mode);
    /* Submit `n_frames` whole frames for `key` in `mode`. Returns burst_id >= 0, or < 0 on error. */
    int64_t (*submit)(void* state, int key, const char* mode,
                      const uint8_t* const* frames, const size_t* frame_lens,
                      size_t n_frames, int dup);
    /* Pop burst IDs that finished transmitting into `ids_out[0..cap)`. Returns count written. A burst is finished once
     * its last sample has been handed out, not when it is queued: KISS clients are told then (ACKMODE), and the next
     * burst is submitted. A burst that never will be (cut short by abort() or connect(), say) is popped once as its ID
     * negated, so a plugin that does this counts its IDs from 1. A plugin whose abort() keeps the bursts that haven't
     * begun, to send them later, gives those up on set_option("broadcasts", "0"): the host has reported them dropped, or
     * keeps them itself while the station can't hear the radio, to submit them again later. */
    size_t (*take_sent)(void* state, int64_t* ids_out, size_t cap);
    /* Pop one received broadcast burst into `out`. Returns 1 if popped, 0 if empty. */
    int (*take_heard)(void* state, SoloProtocolHeardBurst* out);
    /* Configure CSMA channel access parameters (KISS P persistence and SLOTTIME in seconds). */
    void (*set_access)(void* state, int persist, double slot_s);
} SoloProtocolBroadcastVTable;

/* How a ping ended, or that one was heard (SoloProtocolPingResult::outcome). */
enum SoloPingOutcome {
    SOLO_PING_ANSWERED = 0,      /* the station answered */
    SOLO_PING_NO_ANSWER = 1,     /* every try went unanswered */
    SOLO_PING_OLD_VERSION = 2,   /* it heard us, but runs a version without ping */
    SOLO_PING_BUSY = 3,          /* it heard us and is in a session */
    SOLO_PING_NOT_LISTENING = 4, /* it heard us and isn't accepting calls */
    SOLO_PING_ABORTED = 5,       /* ended here before an answer: abort(), connect(), or an incoming call */
    SOLO_PING_HEARD = 6          /* not a result of ours: `peer` pinged this station and is being answered */
};

/* One ping result. The host sets struct_size to its own sizeof before the call; a plugin writes no field that
 * ends past it, so fields can be added at the end. A plugin sets only the has_* flags of what it measured. */
typedef struct SoloProtocolPingResult {
    uint32_t struct_size;
    int outcome;             /* SoloPingOutcome */
    char peer[24];           /* NUL-terminated callsign of the other station */
    int tries;               /* pings sent, up to and including the one answered (0 for SOLO_PING_HEARD) */
    int has_snr_there;       /* 1 if snr_there_db is valid: how the other station heard us */
    double snr_there_db;     /* mean power in a 2500 Hz noise bandwidth */
    int snr_there_is_min;    /* 1 if the protocol could only say "at least" snr_there_db */
    int has_snr_here;        /* 1 if snr_here_db is valid: how we heard the other station */
    double snr_here_db;
    int has_offset;          /* 1 if offset_hz is valid: the other station's signal, above (+) or below ours */
    double offset_hz;
    int has_quality;         /* 1 if quality is valid: the protocol's own decode quality at the other station */
    int quality;             /* 0..100 */
} SoloProtocolPingResult;

/* Longest series one send() may ask for, and the longest a plugin may take to end one. */
#define SOLO_PING_MAX_TRIES 3
#define SOLO_PING_MAX_S 60

/* send() results. */
#define SOLO_PING_OK 0
#define SOLO_PING_ERR_BUSY (-1) /* a session, another ping or a transmission is under way */
#define SOLO_PING_ERR_CALL (-2) /* not a callsign this protocol can send */

/* Optional sub-table for plugins that can ping another station outside a session (SOLO_PROTO_CAP_PING).
 *
 * A ping is not a session: while one is under way, and while a heard one is answered, session_state() stays what it
 * was (LISTEN, IDLE or CLOSED), no event is emitted, and peer() is untouched.
 *
 * A heard ping to this station is answered only while the plugin is listening (listen(1), or activate_from_idle())
 * and answers are on, and at a bounded rate. Watched passively, probe_idle() reports such a ping like a call: it sets
 * addressed_to_me only if the plugin would answer it. The host then runs activate_from_idle(), where
 * session_state() must be LISTEN until the answer is out and IDLE after it, which hands the radio back. */
typedef struct SoloProtocolPingVTable {
    uint32_t struct_size;    /* sizeof(SoloProtocolPingVTable) */
    /* Ping `call` up to `tries` times (1..SOLO_PING_MAX_TRIES), stopping at the first answer. After SOLO_PING_OK
     * exactly one result other than SOLO_PING_HEARD follows, within SOLO_PING_MAX_S. */
    int (*send)(void* state, const char* call, int tries);
    /* Pop one result into `out`. Returns 1 if popped, 0 if empty. */
    int (*take_result)(void* state, SoloProtocolPingResult* out);
    /* Answer heard pings (1, the default) or stay silent (0). */
    void (*set_answer)(void* state, int on);
} SoloProtocolPingVTable;

/* What a SoloProtocolHandsRequest asks for. The fields each one reads are named beside them. */
enum SoloHandsOp {
    SOLO_HANDS_SEND = 0,     /* answer a question: a Hand in channels[0], delay_s after heard burst `ref` ended */
    SOLO_HANDS_LISTEN = 1,   /* open a window for answers, delay_s after our own burst that carries the frame tagged `ack` */
    SOLO_HANDS_OVERHEAR = 2, /* read the answers to another station's question, heard as burst `ref` */
    SOLO_HANDS_CALL = 3,     /* ask with a short burst made for it, and open the window after that */
    SOLO_HANDS_CANCEL = 4    /* drop a Hand that waits and any window. Always taken */
};

/* The host sets struct_size to its own sizeof; a plugin reads no field that ends past it, so fields can be added at the
 * end. The pointers are the host's, valid during the call only. */
typedef struct SoloProtocolHandsRequest {
    uint32_t struct_size;
    int op;              /* SoloHandsOp */
    int ref;             /* SEND, OVERHEAR: a SOLO_HANDS_EVT_REF's number */
    int tag;             /* SEND, LISTEN, CALL: the question's, 0..255. A Hand sent under another tag isn't read */
    double delay_s;      /* SEND, LISTEN, OVERHEAR, CALL */
    int bw_cap;          /* the channels must fit this width: 0=500, 1=1200, 2=2300 Hz */
    int wide;            /* 1: the protocol's wider channels, for fast fading */
    const int* channels; /* SEND: one. LISTEN, OVERHEAR: n_channels of them */
    size_t n_channels;   /* CALL: channels 0 to n_channels - 1, with `channels` NULL */
    uint64_t payload;    /* SEND: 63 bits */
    int ack;             /* LISTEN: the tag of a frame, 0..65535, as tag_frame() gives it. It may be submitted later */
    int client;          /* CALL: 0..65535, passed on to the programs that hear it */
    const char* form;    /* CALL: "FAST", "NORMAL" or "DUP" (sent twice) */
} SoloProtocolHandsRequest;

enum SoloHandsEventKind {
    SOLO_HANDS_EVT_REF = 0,     /* a burst was heard: ref, end_s, offset_hz, snr_db; lost: 1 if it couldn't be read */
    SOLO_HANDS_EVT_CALL = 1,    /* the burst before (`ref`) was a station's CALL: call, tag, delay_s, count, client, wide */
    SOLO_HANDS_EVT_CALLED = 2,  /* our own CALL is going out */
    SOLO_HANDS_EVT_SENT = 3,    /* our Hand is going out: channel */
    SOLO_HANDS_EVT_DROPPED = 4, /* our Hand didn't go, the radio was busy: channel */
    SOLO_HANDS_EVT_HAND = 5,    /* an answer: channel, payload, snr_db, dt_ms; tag if overheard */
    SOLO_HANDS_EVT_SHORT = 6,   /* the window's first dt_ms were missed */
    SOLO_HANDS_EVT_END = 7      /* the window is over; lost: 1 if it never opened, as its question didn't go out in time */
};

typedef struct SoloProtocolHandsEvent {
    uint32_t struct_size; /* set by the host to its own sizeof; a plugin writes no field that ends past it */
    int kind;             /* SoloHandsEventKind */
    int ref;
    int lost;
    double end_s;         /* on the plugin's clock: seconds of audio it has been given */
    double offset_hz;
    int has_snr;
    double snr_db;
    char call[24];
    int has_tag;
    int tag;
    double delay_s;
    int count;
    int client;
    int wide;
    int channel;
    uint64_t payload;
    double dt_ms;
} SoloProtocolHandsEvent;

/* Optional sub-table for plugins with a show of hands (SOLO_PROTO_CAP_HANDS). Only the protocol that owns broadcast is
 * asked. Times are counted in the audio the plugin is given, so when it hasn't been given all of it (another protocol had
 * the radio) the host cancels, and refuses requests with a `ref` from before. */
typedef struct SoloProtocolHandsVTable {
    uint32_t struct_size; /* sizeof(SoloProtocolHandsVTable) */
    /* 1 if taken; else 0, changing nothing, with the reason in `why` (NUL-terminated, at most `cap` bytes). After a LISTEN,
     * OVERHEAR or CALL exactly one SOLO_HANDS_EVT_END follows, a cancelled one's too; after a SEND one SENT or DROPPED,
     * but none once it is cancelled. The host has listened before a CALL; the plugin still waits while it hears a signal. */
    int (*request)(void* state, const SoloProtocolHandsRequest* req, char* why, size_t cap);
    /* Pop one event. Returns 1 if popped, 0 if empty. Bound the queue. */
    int (*take_event)(void* state, SoloProtocolHandsEvent* out);
    /* Frame `frame` (0, 1, ...) of the broadcast burst that broadcast->submit() has just returned `burst_id` for is the one
     * a client tagged `tag`: what a LISTEN's `ack` names. Called before the next step(). */
    void (*tag_frame)(void* state, int64_t burst_id, size_t frame, int tag);
} SoloProtocolHandsVTable;

/* Bitmask flags for SoloProtocolTxChunk::flags. */
#define SOLO_TX_CHUNK_OPEN  (1u << 0)  /* First chunk of a streamed burst (Step::tx_burst + tx_open) */
#define SOLO_TX_CHUNK_END   (1u << 1)  /* Final chunk of a streamed burst (Step::tx_more + tx_end) */
#define SOLO_TX_CHUNK_ABORT (1u << 2)  /* Abort current TX immediately (Step::tx_abort) */
#define SOLO_TX_CHUNK_PTT   (1u << 3)  /* Plugin transmitter PTT is currently active */

/* Caller-owned buffer for popping one look-ahead TX chunk or abort notice from a protocol plugin. */
typedef struct SoloProtocolTxChunk {
    double* audio_out;        /* caller-owned 8 kHz sample buffer */
    size_t audio_cap;         /* capacity in doubles */
    size_t audio_len;         /* output: samples written (may be 0 for END/ABORT) */
    uint32_t flags;           /* SOLO_TX_CHUNK_* bitmask */
} SoloProtocolTxChunk;

typedef const SoloPhyVTable* (*SoloProtocolPhyLookupFn)(void* host_ctx, const char* mode_name);
typedef void (*SoloProtocolLogFn)(void* host_ctx, int level, const char* msg);

typedef struct SoloProtocolHost {
    void* ctx;                           /* opaque host pointer passed back to callbacks */
    SoloProtocolPhyLookupFn lookup_phy;  /* resolve a loaded DataPhy vtable by mode name */
    const char* mdl_json;                /* validated MDL JSON for this protocol, or NULL */
    SoloProtocolLogFn log;               /* optional (nullable) structured host logger */
} SoloProtocolHost;

/* What cut_tx() took back, [dropped_from, dropped_to), and what it left, [kept_from, kept_to): not yet acknowledged, and still
 * to be delivered. */
typedef struct SoloProtocolTxCut {
    uint32_t struct_size; /* sizeof(SoloProtocolTxCut), set by the host */
    int64_t dropped_from;
    int64_t dropped_to;
    int64_t kept_from;
    int64_t kept_to;
} SoloProtocolTxCut;

typedef struct SoloProtocolVTable {
    uint32_t abi_version;                /* MUST equal SOLO_PROTOCOL_ABI_VERSION (1u) */
    uint32_t struct_size;                /* MUST equal sizeof(SoloProtocolVTable) */
    const char* protocol_name;           /* canonical lowercase ID, e.g. "solo", "ax25", "ardop" */
    const char* display_name;            /* optional (nullable) human-readable name, e.g. "Solo Core" */
    const char* version;                 /* optional (nullable) semantic version string */
    const char* license;                 /* optional (nullable) SPDX license identifier */
    const char* description;             /* optional (nullable) 1-line summary for GUI/REST */
    const char* icon_svg;                /* optional (nullable) embedded UTF-8 SVG icon for GUI/web views */
    uint64_t capabilities;               /* SOLO_PROTO_CAP_* bitmask */
    const char* options_schema_json;     /* optional (nullable) JSON array describing set_option() keys */

    /* Size in bytes of per-instance state buffer allocated once by host at startup. */
    size_t (*state_size)(void);

    /* Initialize instance state inside caller-owned `state` buffer. Returns 0 on success. */
    int (*init)(void* state, size_t state_bytes, const SoloProtocolHost* host);

    /* Optional (nullable): release any heap allocations owned by `state` before unload. */
    void (*destroy)(void* state);

    /* Reset idle probe state when returning to multi-protocol watch. */
    void (*reset_idle_probe)(void* state);

    /* Cheap CRC-gated idle probe called every 10 ms (80 samples @ 8 kHz) while listening. */
    void (*probe_idle)(void* state, const double* rx_8k, size_t n_samples,
                       const char* my_call, const char* const* aliases, size_t n_aliases,
                       SoloProtocolProbeResult* out);

    /* Replay recent 8 kHz RX ring buffer (oldest sample first) upon winning idle probe. */
    void (*activate_from_idle)(void* state, const double* recent_rx_8k, size_t n_samples);

    /* Step 10 ms (80 samples @ 8 kHz) when active; writes `n_samples` TX samples to `tx_8k`. */
    void (*step)(void* state, const double* rx_8k, size_t n_samples, double* tx_8k);

    /* --- Session control & state inspection --- */
    void (*set_call)(void* state, const char* call, const char* const* aliases, size_t n_aliases);
    void (*listen)(void* state, int on);
    /* `tries`: how often to send the call before giving up, the first time included; 0 or less: the protocol's own number.
     * A protocol with a fixed number may ignore it. */
    void (*connect)(void* state, const char* peer, int cap, int tries);
    void (*disconnect)(void* state);
    void (*abort)(void* state);
    void (*write)(void* state, const uint8_t* data, size_t len);
    size_t (*read)(void* state, uint8_t* out, size_t cap);

    int (*session_state)(const void* state);
    const char* (*peer)(const void* state);
    const char* (*tx_submode)(const void* state); /* nullable */
    int (*channel_busy)(const void* state);
    int64_t (*buffered_bytes)(const void* state);
    /* This session's bytes, acknowledged by the peer and delivered here. Both start from 0 when a call or a session begins, and
     * the last session's stay readable until then. Bytes dropped unacknowledged (an abort) are not counted. */
    int64_t (*tx_bytes)(const void* state);
    int64_t (*rx_bytes)(const void* state);

    /* Pop one host event line into `out[0..cap)`. Returns bytes written (excluding NUL), or 0 if empty.
     * `CONNECTED <peer> ...` names the peer first, whichever side called: the host builds the client's
     * `CONNECTED <caller> <callee> <bw>` line from it (engine/solo_host/solo_host.cpp).
     * `DISCONNECTED <reason> [detail]` ends a session or a call: write it with solo_end_line() (end_reason.h), whose list
     * of reasons is the same for every plugin. `DISCONNECTED` alone if the plugin can't know why. */
    size_t (*take_event)(void* state, char* out, size_t cap);

    /* --- Optional telemetry, modes, tuning & broadcast --- */
    /* Optional (nullable): write current session SNR in dB to `*snr_out`. Returns 1 if available, 0 otherwise. */
    int (*session_snr)(const void* state, double* snr_out);

    /* Optional (nullable): pop one completed RX burst telemetry + tone-wheel/IQ matrix. Returns 1 if popped. */
    int (*take_rx_burst)(void* state, SoloProtocolBurstInfo* out);

    /* Optional (nullable): pop one live mid-burst constellation preview. Returns 1 if popped, 0 if empty. */
    int (*take_rx_preview)(void* state, SoloProtocolBurstInfo* out);

    /* Optional (nullable): write newline-separated supported mode names for `bw_cap` into `out[0..cap)`. */
    size_t (*list_modes)(const void* state, int bw_cap, char* out, size_t cap);

    /* Optional (nullable): set/get protocol-specific string key/value options. set_option returns 0 if it accepts the
     * key and value. Keys the host itself uses are in docs/how-to-build-a-plugin.md: among them `listen_cap`, the widest
     * session to agree to when called ("0" to "2", as connect()'s cap), and `session_cap` (get), the one agreed. */
    int (*set_option)(void* state, const char* key, const char* value);
    size_t (*get_option)(const void* state, const char* key, char* out, size_t cap);

    /* Optional (nullable): connectionless / KISS broadcast sub-table. */
    const SoloProtocolBroadcastVTable* broadcast;

    /* Optional (nullable, additive in ABI v1): pop one look-ahead TX chunk or abort notice.
     * When non-NULL and enabled (e.g. via set_option("stream_tx", "1")), the host drains
     * conditioned TX chunks ahead of real time instead of gathering 10 ms ticks from step().
     * Always sets SOLO_TX_CHUNK_PTT in out->flags when PTT is active, even when returning 0.
     * Returns 1 if a chunk or abort event was popped, 0 otherwise. */
    int (*take_tx_chunk)(void* state, SoloProtocolTxChunk* out);

    /* Optional (nullable, additive in ABI v1): ping sub-table. Must be set, with every call, if `capabilities` has
     * SOLO_PROTO_CAP_PING; not read otherwise. */
    const SoloProtocolPingVTable* ping;

    /* Optional (nullable, additive in ABI v1): say whose the burst popped last by take_rx_burst() was, and what it carried.
     * Called right after it, if at all. Returns 1 if `out` was filled in. The contents are for the station's monitor only:
     * give those of overheard bursts, with the mode's own compression undone where that is possible, and only bytes whose
     * check passed. Session data goes to read() and broadcasts to take_heard(), not here.
     *
     * Report what the plugin decodes anyway. If hearing other stations takes extra work (a receiver of its own, a second
     * decode), do it only while the operator asks: the host then sets the option "overhear" to "1", and to "0" when they
     * stop; it starts as "0". Keep that key out of options_schema_json, and answer get_option("overhear") with "1" or "0":
     * that a plugin answers is how the host knows to tell the operator that it costs extra. */
    int (*rx_burst_detail)(void* state, SoloProtocolBurstDetail* out);

    /* Optional (nullable, additive in ABI v1): pop one signal that looks like this protocol's, found anywhere in the audio
     * probe_idle() and step() were given, not only where the plugin decodes. Returns 1 if popped, 0 if empty. The signal
     * needn't be decodable, nor for this station. The host's band scan tunes to it and waits there for a decode.
     *
     * Look for them only while the host asks: it sets the option "spot" to "1" when a scan starts and to "0" when it ends;
     * it starts as "0". Keep that key out of options_schema_json. Keep it cheap, well under what decoding costs: look for
     * what marks the waveform (its tone grid, a preamble), don't decode at every offset. Report a signal once, when it ends
     * or within a few seconds, and prefer silence to a guess: each report stops a scan. Report nothing in a session. */
    int (*take_spot)(void* state, SoloProtocolSpot* out);

    /* Optional (nullable, additive in ABI v1): pop one notice for the station's event stream. Returns 1 if popped, 0 if
     * empty. The host asks after each step(), and passes on only the active protocol's.
     *
     * Queue them only while someone listens: the host then sets the option "notices" to "1", and to "0" when nobody does; it
     * starts as "0". Keep that key out of options_schema_json. Bound the queue, and drop AIR notices first. */
    int (*take_notice)(void* state, SoloProtocolNotice* out);

    /* Optional (nullable, additive in ABI v1): take back the end of what write() queued: everything from byte `upto` on, or,
     * for an `upto` below 0, everything that hasn't been sent. Returns 1 if it did, with what is left in *out; 0, changing
     * nothing, if any of it has gone out or nothing is left to take back. Bytes are counted as tx_bytes() counts them, and
     * what is written next continues from dropped_from.
     *
     * Never drop a byte any of which may have been sent, even if it has to be sent again: the other station may hold it.
     * What is kept is delivered as if the cut had never been asked for. While a call is being made, all of it can go.
     * solo_tx_cut() below decides and fills *out. Without this entry, a client is told that nothing can be cancelled. */
    int (*cut_tx)(void* state, int64_t upto, SoloProtocolTxCut* out);

    /* Optional (nullable, additive in ABI v1): whether broadcast->submit() would send the frame `data` whole in `mode`.
     * Returns 1 if so, else 0. Either way, *always_fits (nullable) gets the length up to which any frame fits: 0 if the mode
     * can't broadcast. `data` may be NULL with a `len` of 0, to ask only for that.
     *
     * Only for a protocol whose limit isn't burst_capacity(): one that spreads a long frame over several bursts, or that
     * compresses, so that a longer frame may fit. Without this entry a frame fits up to burst_capacity(). The host refuses a
     * frame that doesn't fit and tells the client why; submit() must still return -1 for one, and never cut it. */
    int (*bcast_fits)(const void* state, const char* mode, const uint8_t* data, size_t len, size_t* always_fits);

    /* Optional (nullable, additive in ABI v1): how wide a signal the plugin's mode `mode` is, Hz, as list_modes() names it;
     * 0 for a name that isn't one of its modes. The host shows it beside the mode of a session's last burst, and asks only
     * when that mode changes. */
    double (*mode_width_hz)(const void* state, const char* mode);

    /* Optional (additive in ABI v1): the show-of-hands table, read only with SOLO_PROTO_CAP_HANDS. */
    const SoloProtocolHandsVTable* hands;

    /* Optional (nullable, additive in ABI v1): what the plugin sends in place of `call`, this station's callsign or
     * another's. Returns a SoloCallFit (station_call.h, which has the rule every plugin follows): SOLO_CALL_WHOLE or
     * SOLO_CALL_SHORT with what is sent in `out`, or SOLO_CALL_REFUSED with the reason, for people. The host asks before it
     * calls or pings anyone, and shows the operator the callsign they have on this protocol. Without this entry every
     * callsign goes out whole.
     *
     * The plugin shortens by itself too: set_call(), connect(), probe_idle() and the rest get callsigns as they were typed,
     * and peer() and the CONNECTED event give them back so. It never transmits under a callsign it refuses. If a short one
     * leaves out more than a station number (solo_call_needs_id), the plugin also sends the full one, as text, at the end of
     * what it sends and at least every 10 minutes (docs/long-callsigns.md). */
    int (*fit_call)(const void* state, const char* call, char* out, size_t cap);
} SoloProtocolVTable;

/* cut_tx's answer, from three counts: `acked` as tx_bytes(), `unsent` where the bytes that have never been sent begin,
 * `end` past the last one queued. On 1 the plugin drops what it holds from out->dropped_from on. */
static inline int solo_tx_cut(SoloProtocolTxCut* out, int64_t upto, int64_t acked, int64_t unsent, int64_t end) {
    const int64_t from = (upto < 0) ? unsent : (upto < end) ? upto : end;
    if (!out || from < unsent || (upto < 0 && unsent >= end)) return 0;
    out->dropped_from = from;
    out->dropped_to = end;
    out->kept_from = acked;
    out->kept_to = from;
    return 1;
}

typedef const SoloProtocolVTable* (*SoloProtocolRegisterFn)(uint32_t host_abi_version);

#ifdef __cplusplus
}
#endif

#endif /* SOLO_PROTOCOL_PLUGIN_H */
