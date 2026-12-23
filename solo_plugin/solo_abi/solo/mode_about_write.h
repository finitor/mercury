/* Filling in a SoloModeAbout (mode_about.h, about_mode) and answering about_part, for a protocol or voice plugin written in
 * C (docs/how-to-build-a-plugin.md, "Describing your modes").
 *
 * C and C++, nothing to link: a plugin outside this repository can copy this file beside mode_about.h. */
#ifndef SOLO_MODE_ABOUT_WRITE_H
#define SOLO_MODE_ABOUT_WRITE_H

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "solo/mode_about.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The part `key` for `layer` (enum SoloAboutLayer). A key too long for the field is not written. */
static inline void solo_about_part_key(SoloModeAbout* out, unsigned layer, const char* key) {
    if (!out || !key || layer >= SOLO_ABOUT_LAYERS || strlen(key) >= SOLO_ABOUT_KEY_LEN) return;
    memcpy(out->parts[layer], key, strlen(key) + 1u);
}

/* One fact, "key=value\n", its value printf-formatted. Whole lines only: a line that doesn't fit in facts_out is left out,
 * as one cut in two would give the host a wrong value. */
static inline void solo_about_fact(SoloModeAbout* out, const char* key, const char* fmt, ...) {
    if (!out || !out->facts_out || !key || !fmt) return;
    char line[128];
    int n = snprintf(line, sizeof(line), "%s=", key);
    if (n <= 0 || (size_t)n >= sizeof(line)) return;
    va_list ap;
    va_start(ap, fmt);
    const int v = vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
    va_end(ap);
    if (v < 0 || (size_t)(n + v) + 1u >= sizeof(line)) return;
    n += v;
    line[n++] = '\n';
    if (out->facts_len + (size_t)n > out->facts_cap) return;
    memcpy(out->facts_out + out->facts_len, line, (size_t)n);
    out->facts_len += (size_t)n;
}

typedef struct SoloAboutText {
    const char* key;
    const char* text;
} SoloAboutText;

/* about_part() from a table of `n` parts: copies the text of `key` into out (NUL-terminated, cut to cap) and returns its
 * length, or 0 for a key not in the table. */
static inline size_t solo_about_part_text(const SoloAboutText* parts, size_t n, const char* key, char* out, size_t cap) {
    if (!parts || !key || !out || cap == 0u) return 0u;
    for (size_t i = 0u; i < n; ++i) {
        if (strcmp(parts[i].key, key) != 0) continue;
        size_t len = strlen(parts[i].text);
        if (len > cap - 1u) len = cap - 1u;
        memcpy(out, parts[i].text, len);
        out[len] = '\0';
        return len;
    }
    return 0u;
}

#ifdef __cplusplus
}
#endif

#endif /* SOLO_MODE_ABOUT_WRITE_H */
