/* A mode's description: what a plugin's about_mode() fills in, for the pages to show when someone taps a mode, its plot or
 * a protocol's name. Shared by protocol plugins (protocol_plugin.h) and voice plugins (voice_plugin.h); how to write one:
 * docs/how-to-build-a-plugin.md, "Describing your modes". C and C++, nothing to link. */
#ifndef SOLO_MODE_ABOUT_H
#define SOLO_MODE_ABOUT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The host puts a description together from parts, at most one a layer, shown in this order, and the mode's facts. */
enum SoloAboutLayer {
    SOLO_ABOUT_PROTOCOL = 0,   /* the protocol as a whole */
    SOLO_ABOUT_FAMILY = 1,     /* how the signal is built */
    SOLO_ABOUT_MODULATION = 2, /* what one symbol carries, and what its plot looks like */
    SOLO_ABOUT_CODE = 3,       /* the error correction */
    SOLO_ABOUT_ROLE = 4        /* where the mode sits among the protocol's others */
};
#define SOLO_ABOUT_LAYERS 5u
#define SOLO_ABOUT_KEY_LEN 32u

/* The host sets struct_size to its own sizeof, the parts to "" and facts_len to 0; a plugin writes no field that ends past
 * struct_size. */
typedef struct SoloModeAbout {
    uint32_t struct_size;
    char parts[SOLO_ABOUT_LAYERS][SOLO_ABOUT_KEY_LEN]; /* output: a key for about_part() a layer, NUL-terminated; "" for none */
    char* facts_out;                                   /* caller-owned: "key=value" lines, as many as fit */
    size_t facts_cap;
    size_t facts_len;                                  /* output: bytes written */
} SoloModeAbout;

#ifdef __cplusplus
}
#endif

#endif /* SOLO_MODE_ABOUT_H */
