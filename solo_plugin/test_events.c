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

int main(void)
{
    expect("CONNECTED N0AAA N0BBB 2300", "N0AAA", "CONNECTED N0BBB N0AAA 2300");         /* we called */
    expect("CONNECTED N0AAA N0BBB 2300", "N0BBB", "CONNECTED N0AAA N0BBB 2300");         /* they called */
    expect("CONNECTED N0AAA N0BBB-7 500", "N0BBB", "CONNECTED N0AAA N0BBB-7 500");       /* they called an alias */
    expect("CONNECTED N0AAA-12 N0BBB 500", "N0AAA", "CONNECTED N0AAA-12 N0BBB 500");     /* same call, another SSID */
    expect("CONNECTED", "N0AAA", "CONNECTED");
    return failures ? 1 : 0;
}
