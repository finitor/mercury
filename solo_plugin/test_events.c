/* The CONNECTED event as Solo reads it: the peer's call comes first, whichever
 * side called (solo/protocol_plugin.h, take_event).  Includes the plugin's
 * source to reach its static functions.
 *
 * Usage: test_events   (make -C solo_plugin check) */
#include "mercury_protocol.c"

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

int main(void)
{
    ends();
    expect("CONNECTED N0AAA N0BBB 2300", "N0AAA", "CONNECTED N0BBB N0AAA 2300");         /* we called */
    expect("CONNECTED N0AAA N0BBB 2300", "N0BBB", "CONNECTED N0AAA N0BBB 2300");         /* they called */
    expect("CONNECTED N0AAA N0BBB-7 500", "N0BBB", "CONNECTED N0AAA N0BBB-7 500");       /* they called an alias */
    expect("CONNECTED N0AAA-12 N0BBB 500", "N0AAA", "CONNECTED N0AAA-12 N0BBB 500");     /* same call, another SSID */
    expect("CONNECTED", "N0AAA", "CONNECTED");
    return failures ? 1 : 0;
}
