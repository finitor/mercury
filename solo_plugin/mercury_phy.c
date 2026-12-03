/* Solo DataPhy plugin module for Mercury (entry symbol: solo_phy_register).
 *
 * Exposes three representative 8 kHz Mercury FreeDV OFDM data modes
 * (DATAC16 control, DATAC3 mid-rate, DATAC1 high-rate) behind Solo's pure-C
 * SoloPhyVTable (ABI v1) using Mercury's unmodified modem_backend_freedv.
 *
 * Wire fidelity:
 *   Every frame carries Mercury's exact big-endian CRC-16 (freedv_gen_crc16)
 *   with zero crc_mask, preamble_tx + rawdata_tx + postamble_tx at 8,000 Hz,
 *   identical on the air to standalone Mercury.
 *
 * Zero per-tick allocations:
 *   All FreeDV modem instances and scratch buffers are allocated once in init()
 *   and freed in destroy().
 *
 * Copyright (C) 2026 Rhizomatica
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freedv_api.h"
#include "mercury_ids.h"
#include "mercury_version.h"
#include "modem_backend.h"
#include "modem_freedv.h"
#include "solo/phy_plugin.h"

#define MERCURY_PHY_MAGIC           0x4D455243u /* 'MERC' */
#define MERCURY_PHY_N_MODES         3
#define MERCURY_PHY_TRAIL_SILENCE   2400u       /* 300 ms @ 8 kHz so burst demod flushes cleanly */
#define MERCURY_PHY_MAX_FRAME_BYTES 520u        /* DATAC1 = 510 + 2 CRC */
#define MERCURY_PHY_MAX_TX_SCRATCH  48000u

typedef struct {
    uint16_t    canonical_id;
    int         freedv_mode;
    uint8_t     min_cap;      /* Solo bandwidth cap: 0=500Hz, 1=1200Hz, 2=2400Hz */
    uint8_t     bulk_only;
    uint16_t    payload_bytes;
    const char *name;
} MercuryModeSpec;

static const MercuryModeSpec kMercuryModes[MERCURY_PHY_N_MODES] = {
    { MERCURY_SOLO_ID_DATAC16, FREEDV_MODE_DATAC16, 0u, 0u,  14u, "mercury-datac16" },
    { MERCURY_SOLO_ID_DATAC3,  FREEDV_MODE_DATAC3,  0u, 0u, 126u, "mercury-datac3"  },
    { MERCURY_SOLO_ID_DATAC1,  FREEDV_MODE_DATAC1,  2u, 0u, 510u, "mercury-datac1"  },
};

typedef struct {
    void    *ctx;
    int16_t *demod_in;
    int      demod_cap;
    int      demod_count;
    int      sync;
    float    snr_db;
    float    cfo_hz;
    uint8_t  rx_frame[MERCURY_PHY_MAX_FRAME_BYTES];
    size_t   rx_len;
    int      rx_ready;
} MercuryModeSlot;

typedef struct {
    MercuryModeSlot slots[MERCURY_PHY_N_MODES];
    int16_t         tx_scratch[MERCURY_PHY_MAX_TX_SCRATCH];
    uint8_t         tx_frame[MERCURY_PHY_MAX_FRAME_BYTES];
} MercuryPhyInstance;

typedef struct {
    uint32_t            magic;
    int                 cap;
    MercuryPhyInstance *inst;
} MercuryPhyState;

static MercuryPhyInstance *inst_of(void *state)
{
    MercuryPhyState *st = (MercuryPhyState *)state;
    return (st && st->magic == MERCURY_PHY_MAGIC) ? st->inst : NULL;
}

static const MercuryPhyInstance *const_inst_of(const void *state)
{
    const MercuryPhyState *st = (const MercuryPhyState *)state;
    return (st && st->magic == MERCURY_PHY_MAGIC) ? st->inst : NULL;
}

static int find_mode_index(uint16_t canonical_id)
{
    for (int i = 0; i < MERCURY_PHY_N_MODES; ++i) {
        if (kMercuryModes[i].canonical_id == canonical_id)
            return i;
    }
    return -1;
}

static uint32_t mercury_codebook_hash(void)
{
    uint32_t h = 0x811C9DC5u;
    for (int i = 0; i < MERCURY_PHY_N_MODES; ++i) {
        const uint16_t id = kMercuryModes[i].canonical_id;
        const uint16_t pb = kMercuryModes[i].payload_bytes;
        const uint16_t fm = (uint16_t)kMercuryModes[i].freedv_mode;
        h = (h ^ (id & 0xFFu)) * 0x01000193u;
        h = (h ^ (id >> 8)) * 0x01000193u;
        h = (h ^ (pb & 0xFFu)) * 0x01000193u;
        h = (h ^ (pb >> 8)) * 0x01000193u;
        h = (h ^ (fm & 0xFFu)) * 0x01000193u;
    }
    return h;
}

static size_t mercury_phy_describe_modes(SoloPhyModeDesc *out, size_t max_out)
{
    size_t n = 0u;
    for (int i = 0; i < MERCURY_PHY_N_MODES && n < max_out; ++i) {
        SoloPhyModeDesc *d = &out[n++];
        memset(d, 0, sizeof(*d));
        d->canonical_id  = kMercuryModes[i].canonical_id;
        d->min_cap       = kMercuryModes[i].min_cap;
        d->bulk_only     = kMercuryModes[i].bulk_only;
        d->payload_bytes = kMercuryModes[i].payload_bytes;
        d->max_cw        = 1u;
        snprintf(d->name, sizeof(d->name), "%s", kMercuryModes[i].name);
    }
    return n;
}

static size_t mercury_phy_describe_codebooks(SoloPhyCodebookDesc *out, size_t max_out)
{
    if (!out || max_out == 0u)
        return 0u;
    memset(out, 0, sizeof(*out));
    out->phy_family    = (uint8_t)MERCURY_SOLO_PHY_FAMILY;
    out->codebook_rev  = (uint8_t)MERCURY_SOLO_CODEBOOK_REV;
    out->codebook_hash = mercury_codebook_hash();
    return 1u;
}

static size_t mercury_phy_state_size(void)
{
    return sizeof(MercuryPhyState);
}

static void free_instance(MercuryPhyInstance *inst)
{
    if (!inst)
        return;
    const modem_backend_t *be = &modem_backend_freedv;
    for (int i = 0; i < MERCURY_PHY_N_MODES; ++i) {
        if (inst->slots[i].ctx)
            be->close(inst->slots[i].ctx);
        free(inst->slots[i].demod_in);
    }
    free(inst);
}

static int mercury_phy_init(void *state, size_t state_bytes, int cap)
{
    if (!state || state_bytes < sizeof(MercuryPhyState))
        return -1;
    MercuryPhyState *st = (MercuryPhyState *)state;
    if (st->magic == MERCURY_PHY_MAGIC && st->inst) {
        free_instance(st->inst);
        st->inst = NULL;
    }
    st->magic = 0u;

    MercuryPhyInstance *inst = (MercuryPhyInstance *)calloc(1u, sizeof(*inst));
    if (!inst)
        return -2;

    const modem_backend_t *be = &modem_backend_freedv;
    for (int i = 0; i < MERCURY_PHY_N_MODES; ++i) {
        void *ctx = be->open(kMercuryModes[i].freedv_mode);
        if (!ctx) {
            free_instance(inst);
            return -3;
        }
        be->configure(ctx, 1, 0);
        if (be->set_harq)
            be->set_harq(ctx, 0);
        if (be->set_crc_seed)
            be->set_crc_seed(ctx, 0u, 1);

        int max_rx = be->n_max_rx_samples(ctx);
        if (max_rx < 1024)
            max_rx = 1024;
        /* Leave room for incoming 80-sample ticks without overflowing. */
        int cap_rx = max_rx + 512;
        int16_t *buf = (int16_t *)calloc((size_t)cap_rx, sizeof(int16_t));
        if (!buf) {
            be->close(ctx);
            free_instance(inst);
            return -4;
        }
        inst->slots[i].ctx = ctx;
        inst->slots[i].demod_in = buf;
        inst->slots[i].demod_cap = cap_rx;
    }

    st->inst  = inst;
    st->cap   = cap;
    st->magic = MERCURY_PHY_MAGIC;
    return 0;
}

static void mercury_phy_reset(void *state)
{
    MercuryPhyInstance *inst = inst_of(state);
    if (!inst)
        return;
    const modem_backend_t *be = &modem_backend_freedv;
    for (int i = 0; i < MERCURY_PHY_N_MODES; ++i) {
        MercuryModeSlot *s = &inst->slots[i];
        if (s->ctx) {
            if (be->unsync)
                be->unsync(s->ctx);
            if (be->harq_reset)
                be->harq_reset(s->ctx);
            /* Flush one silent search step so ofdm->nin / freedv->nin return
             * to nominal samplesperframe with zero heap allocation. */
            int nin = be->nin(s->ctx);
            if (nin >= 0 && nin <= s->demod_cap) {
                memset(s->demod_in, 0, (size_t)nin * sizeof(int16_t));
                uint8_t dummy[MERCURY_PHY_MAX_FRAME_BYTES];
                (void)be->rawdata_rx(s->ctx, dummy, s->demod_in);
            }
            if (be->unsync)
                be->unsync(s->ctx);
        }
        s->demod_count = 0;
        s->sync = 0;
        s->snr_db = 0.0f;
        s->cfo_hz = 0.0f;
        s->rx_len = 0u;
        s->rx_ready = 0;
    }
}

static void mercury_phy_destroy(void *state)
{
    MercuryPhyState *st = (MercuryPhyState *)state;
    if (!st || st->magic != MERCURY_PHY_MAGIC)
        return;
    free_instance(st->inst);
    st->inst  = NULL;
    st->magic = 0u;
}

static size_t mercury_phy_encode_burst(void *state, uint16_t canonical_id,
                                       const uint8_t *payload, size_t payload_len,
                                       int cap, double *audio_out, size_t audio_cap)
{
    (void)cap;
    MercuryPhyInstance *inst = inst_of(state);
    const int idx = find_mode_index(canonical_id);
    if (!inst || idx < 0 || !audio_out || (!payload && payload_len > 0u))
        return 0u;

    const MercuryModeSpec *spec = &kMercuryModes[idx];
    const size_t body = spec->payload_bytes;
    if (payload_len > body || body + 2u > sizeof(inst->tx_frame))
        return 0u;

    memset(inst->tx_frame, 0, body);
    if (payload_len > 0u)
        memcpy(inst->tx_frame, payload, payload_len);
    const uint16_t crc16 = freedv_gen_crc16(inst->tx_frame, (int)body);
    inst->tx_frame[body]     = (uint8_t)(crc16 >> 8);
    inst->tx_frame[body + 1] = (uint8_t)(crc16 & 0xFFu);

    const modem_backend_t *be = &modem_backend_freedv;
    void *ctx = inst->slots[idx].ctx;
    size_t out_pos = 0u;

    int n = be->preamble_tx(ctx, inst->tx_scratch);
    if (n < 0 || out_pos + (size_t)n > audio_cap)
        return 0u;
    for (int i = 0; i < n; ++i)
        audio_out[out_pos++] = (double)inst->tx_scratch[i] / 32768.0;

    n = be->rawdata_tx(ctx, inst->tx_scratch, inst->tx_frame);
    if (n < 0 || out_pos + (size_t)n > audio_cap)
        return 0u;
    for (int i = 0; i < n; ++i)
        audio_out[out_pos++] = (double)inst->tx_scratch[i] / 32768.0;

    n = be->postamble_tx(ctx, inst->tx_scratch);
    if (n < 0 || out_pos + (size_t)n > audio_cap)
        return 0u;
    for (int i = 0; i < n; ++i)
        audio_out[out_pos++] = (double)inst->tx_scratch[i] / 32768.0;

    const size_t trail = (out_pos + MERCURY_PHY_TRAIL_SILENCE <= audio_cap)
                             ? MERCURY_PHY_TRAIL_SILENCE
                             : (audio_cap - out_pos);
    for (size_t i = 0u; i < trail; ++i)
        audio_out[out_pos++] = 0.0;

    return out_pos;
}

static inline int16_t dbl_to_i16(double s)
{
    double v = s * 32768.0;
    if (v >= 32767.0)
        return 32767;
    if (v <= -32768.0)
        return -32768;
    return (int16_t)lrint(v);
}

static void mercury_phy_feed_rx(void *state, const double *rx_8k, size_t n_samples)
{
    MercuryPhyInstance *inst = inst_of(state);
    if (!inst || !rx_8k || n_samples == 0u)
        return;

    const modem_backend_t *be = &modem_backend_freedv;

    for (int m = 0; m < MERCURY_PHY_N_MODES; ++m) {
        MercuryModeSlot *s = &inst->slots[m];
        size_t fed = 0u;
        int guard = 0;
        while (guard++ < 32) {
            int space = s->demod_cap - s->demod_count;
            if (space > 0 && fed < n_samples) {
                size_t take = n_samples - fed;
                if (take > (size_t)space)
                    take = (size_t)space;
                for (size_t i = 0u; i < take; ++i)
                    s->demod_in[s->demod_count + (int)i] = dbl_to_i16(rx_8k[fed + i]);
                s->demod_count += (int)take;
                fed += take;
            }

            int nin = be->nin(s->ctx);
            if (nin < 0 || nin > s->demod_count) {
                if (fed >= n_samples)
                    break;
                continue;
            }

            uint8_t tmp[MERCURY_PHY_MAX_FRAME_BYTES];
            int nb = be->rawdata_rx(s->ctx, tmp, s->demod_in);
            if (nin > 0) {
                s->demod_count -= nin;
                if (s->demod_count > 0) {
                    memmove(s->demod_in, s->demod_in + nin,
                            (size_t)s->demod_count * sizeof(int16_t));
                }
            }

            be->get_stats(s->ctx, &s->sync, &s->snr_db);
            if (nb > 2) {
                const size_t body = (size_t)(nb - 2);
                if (body <= sizeof(s->rx_frame)) {
                    memcpy(s->rx_frame, tmp, body);
                    s->rx_len = body;
                    s->rx_ready = 1;
                    float foff = 0.0f;
                    if (be->get_freq_offset && be->get_freq_offset(s->ctx, &foff))
                        s->cfo_hz = foff;
                }
            }
            if (fed >= n_samples && nin == 0 && nb == 0)
                break;
        }
    }
}

static int mercury_phy_poll_rx(void *state, SoloPhyRxResult *out)
{
    MercuryPhyInstance *inst = inst_of(state);
    if (!inst || !out)
        return 0;
    out->ready = 0;
    out->payload_len = 0u;
    out->tone_rows = 0u;
    out->tone_cols = 0u;

    for (int m = 0; m < MERCURY_PHY_N_MODES; ++m) {
        MercuryModeSlot *s = &inst->slots[m];
        if (!s->rx_ready)
            continue;
        s->rx_ready = 0;
        if (!out->payload_out || out->payload_cap < s->rx_len)
            continue;
        memcpy(out->payload_out, s->rx_frame, s->rx_len);
        out->ready        = 1;
        out->canonical_id = kMercuryModes[m].canonical_id;
        out->n_cw         = 1;
        out->decoded_cw   = 1;
        out->snr_db       = (double)s->snr_db;
        out->mer_db       = (double)s->snr_db;
        out->fade_db      = 0.0;
        out->spread_hz    = 0.0;
        out->cfo_hz       = (double)s->cfo_hz;
        out->payload_len  = s->rx_len;
        return 1;
    }
    return 0;
}

static int mercury_phy_preamble_active(const void *state)
{
    const MercuryPhyInstance *inst = const_inst_of(state);
    if (!inst)
        return 0;
    for (int m = 0; m < MERCURY_PHY_N_MODES; ++m) {
        if (inst->slots[m].sync)
            return 1;
    }
    return 0;
}

static const SoloPhyVTable kMercuryPhyVTable = {
    SOLO_PHY_ABI_VERSION,
    (uint32_t)sizeof(SoloPhyVTable),
    MERCURY_SOLO_PHY_NAME,
    MERCURY_VERSION,
    MERCURY_SOLO_LICENSE,
    mercury_phy_describe_modes,
    mercury_phy_describe_codebooks,
    mercury_phy_state_size,
    mercury_phy_init,
    mercury_phy_reset,
    mercury_phy_destroy,
    mercury_phy_encode_burst,
    mercury_phy_feed_rx,
    mercury_phy_poll_rx,
    mercury_phy_preamble_active,
};

#if defined(_WIN32)
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
const SoloPhyVTable *solo_phy_register(uint32_t host_abi_version)
{
    if (host_abi_version != SOLO_PHY_ABI_VERSION)
        return NULL;
    return &kMercuryPhyVTable;
}
