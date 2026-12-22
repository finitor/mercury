/* The CONNECTED event as Solo reads it: the peer's call comes first, whichever
 * side called (solo/protocol_plugin.h, take_event).  Includes the plugin's
 * source to reach its static functions.
 *
 * Usage: test_events   (make -C solo_plugin check) */
#include "mercury_protocol.c"

#include "modem_freedv.h"
#include "modem_psk.h"

static int failures = 0;

static void expect(const char *from_tnc, const char *my_call, const char *want)
{
    char line[MERCURY_EVT_LINE_LEN];
    snprintf(line, sizeof(line), "%s", from_tnc);
    connected_peer_first(line, sizeof(line), my_call);
    const int ok = strcmp(line, want) == 0;
    printf("%s: \"%s\" at %s gives \"%s\"\n", ok ? "ok" : "FAIL", from_tnc, my_call, line);
    if (!ok)
        failures++;
}

/* Why a session or a call ended, from what the wrapper knows. */
static void expect_end(const char *what, MercuryProtoState st, double silent_s, const char *want)
{
    char line[MERCURY_EVT_LINE_LEN];
    st.heard_at = 1000;
    st.samples  = st.heard_at + (int64_t)(silent_s * MERCURY_RATE_HZ);
    end_line(line, sizeof(line), &st);
    const int ok = strcmp(line, want) == 0;
    printf("%s: %s gives \"%s\"\n", ok ? "ok" : "FAIL", what, line);
    if (!ok)
        failures++;
}

static void ends(void)
{
    const MercuryProtoState up = {.up = true, .heard = true}, calling = {.calling = true};
    MercuryProtoState st = up;
    expect_end("the peer just heard", st, 2.0, "DISCONNECTED PEER");
    st.own_disc = true;
    expect_end("... and our own DISCONNECT, unasked", st, 2.0, "DISCONNECTED PEER presumed");
    expect_end("a long silence", st, 240.0, "DISCONNECTED LINK_LOST");
    expect_end("a silence in between", st, 80.0, "DISCONNECTED");
    st.asked = SOLO_END_CLIENT;
    expect_end("a hang-up here", st, 240.0, "DISCONNECTED CLIENT");
    st.asked = SOLO_END_ABORT;
    expect_end("an abort here", st, 2.0, "DISCONNECTED ABORT");
    expect_end("a call nobody answers", calling, 60.0, "DISCONNECTED NO_ANSWER");
    st = calling;
    st.heard = true;
    expect_end("a call, with something heard", st, 5.0, "DISCONNECTED");
    st.asked = SOLO_END_CLIENT;
    expect_end("a call given up", st, 5.0, "DISCONNECTED CLIENT");
    expect_end("a call for us that came to nothing", (MercuryProtoState){.heard = true}, 5.0, "DISCONNECTED");
}

/* A frame coming in, from the core's lock to its end. */
static void expect_notice(const char *what, MercuryProtoState *st, int held, const char *mode, const char *reason)
{
    SoloProtocolNotice n = {.struct_size = sizeof(n)};
    const int ok = mercury_proto_take_notice(st, &n) == 1 && n.kind == SOLO_NOTICE_ARRIVAL && n.held == held &&
                   strcmp(n.to, mode) == 0 && strcmp(n.reason, reason) == 0;
    printf("%s: %s: held %d, \"%s\", \"%s\", %.1f s\n", ok ? "ok" : "FAIL", what, n.held, n.to, n.reason, n.waited_s);
    if (!ok)
        failures++;
}

static void arrivals(void)
{
    static MercuryProtoState st = {.magic = MERCURY_PROTO_MAGIC, .notices_on = true};
    pthread_mutex_init(&st.ev_lock, NULL);
    for (int i = 0; i < 100; ++i)
        note_arrival_locked(&st, "MFSK500", 0.1);
    for (int i = 0; i < 20; ++i)
        note_arrival_locked(&st, "DATAC16", 0.1);
    expect_notice("a control frame begins, the 500 Hz listener's locks left out", &st, 1, "MercuryV2-control", "");
    note_frame(&st, 5.0, false, 0.0);
    for (int i = 0; i < 5; ++i)
        note_arrival_locked(&st, NULL, 0.1);
    expect_notice("... and ends, read", &st, 0, "MercuryV2-control", "decoded");
    for (int i = 0; i < 5; ++i)
        note_arrival_locked(&st, "MFSK", 0.1);
    for (int i = 0; i < 5; ++i)
        note_arrival_locked(&st, NULL, 0.1);
    expect_notice("a call in MFSK", &st, 1, "MercuryV2-mfsk", "");
    expect_notice("... that came to nothing", &st, 0, "MercuryV2-mfsk", "");
    if (st.notice_count != 0) {
        printf("FAIL: %d notices too many\n", st.notice_count);
        failures++;
    }
}

/* A frame heard outside a session is reported only once it turns out to have been a call to us. */
static void call_heard(void)
{
    static MercuryProtoState st = {.magic = MERCURY_PROTO_MAGIC};
    pthread_mutex_init(&st.ev_lock, NULL);
    note_call(&st);
    const bool none = st.burst_count == 0;
    note_frame(&st, 7.0, false, 0.0);
    const bool kept = st.burst_count == 0;
    st.samples += MERCURY_RATE_HZ / 10;
    note_call(&st);
    note_call(&st);
    const bool told = st.burst_count == 1 && st.bursts[0].snr_db == 7.0;
    note_frame(&st, 8.0, false, 0.0);
    st.samples += MERCURY_CALL_AGE_MAX + 1;
    note_call(&st);
    const bool stale = st.burst_count == 1;
    st.up = true;
    note_frame(&st, 9.0, false, 0.0);
    note_call(&st);
    const bool session = st.burst_count == 2;
    const int ok = none && kept && told && stale && session;
    printf("%s: the call's own frame: nothing yet %d, kept back %d, told once %d, not an old one %d, one in a session once %d\n",
           ok ? "ok" : "FAIL", none, kept, told, stale, session);
    if (!ok)
        failures++;
}

/* A frame's points, from the demodulator to Solo: on its mode's grid, whose levels are unit x (1, 3 ...). */
static void constellation(const char *what, const modem_backend_t *be, int mode, double unit)
{
    void *tx = be->open(mode), *rx = be->open(mode);
    be->configure(tx, 1, 0);
    be->configure(rx, 1, 0);
    const int bytes = be->bits_per_frame(tx) / 8, room = 4 * be->n_tx_samples(tx) + 32000;
    int16_t *air = calloc((size_t)room, sizeof(*air));
    uint8_t *frame = calloc((size_t)bytes, 1u), *got = calloc((size_t)bytes + 64u, 1u);
    for (int i = 0; i < bytes - 2; ++i)
        frame[i] = (uint8_t)(i * 37 + 11);
    const uint16_t crc = freedv_gen_crc16(frame, bytes - 2);
    frame[bytes - 2] = (uint8_t)(crc >> 8);
    frame[bytes - 1] = (uint8_t)crc;
    int n = 4000;
    n += be->preamble_tx(tx, air + n);
    n += be->rawdata_tx(tx, air + n, frame);
    n += be->postamble_tx(tx, air + n);
    int count = 0;
    static float iq[2 * MODEM_RX_SYMBOLS_MAX];
    for (int at = 0, nin; count == 0 && at + (nin = be->nin(rx)) <= room && (nin > 0 || at == 0); at += nin)
        if (be->rawdata_rx(rx, got, air + at) > 0)
            count = be->rx_symbols(rx, iq, MODEM_RX_SYMBOLS_MAX);
    /* 1 when every point sits on the grid, 0 when they are anywhere: Mercury clips its 16QAM hard, which smears it. */
    double grid = 0.0;
    for (int i = 0; i < 2 * count; ++i)
        grid -= cos(acos(-1.0) * iq[i] / unit) / (2 * count);
    const int ok = count > 100 && grid > 0.15;
    printf("%s: %s: %d points, %.2f on the grid\n", ok ? "ok" : "FAIL", what, count, grid);
    if (!ok)
        failures++;
    be->close(tx);
    be->close(rx);
    free(air);
    free(frame);
    free(got);
}

int main(void)
{
    constellation("QPSK", &modem_backend_freedv, FREEDV_MODE_DATAC1, sqrt(0.5));
    constellation("16QAM", &modem_backend_freedv, FREEDV_MODE_QAM16C2, sqrt(0.1));
    constellation("64QAM", &modem_backend_freedv, FREEDV_MODE_QAM64C2, sqrt(1.0 / 42.0));
    constellation("the short control frame", &modem_backend_psk, MERCURY_MODE_PSKC, sqrt(0.5));
    constellation("PSK3", &modem_backend_psk, MERCURY_MODE_PSK3, sqrt(0.5));
    call_heard();
    ends();
    arrivals();
    expect("CONNECTED N0AAA N0BBB 2300", "N0AAA", "CONNECTED N0BBB N0AAA 2300");         /* we called */
    expect("CONNECTED N0AAA N0BBB 2300", "N0BBB", "CONNECTED N0AAA N0BBB 2300");         /* they called */
    expect("CONNECTED N0AAA N0BBB-7 500", "N0BBB", "CONNECTED N0AAA N0BBB-7 500");       /* they called an alias */
    expect("CONNECTED N0AAA-12 N0BBB 500", "N0AAA", "CONNECTED N0AAA-12 N0BBB 500");     /* same call, another SSID */
    expect("CONNECTED", "N0AAA", "CONNECTED");
    return failures ? 1 : 0;
}
