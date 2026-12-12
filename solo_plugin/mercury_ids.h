/* Solo plugin canonical IDs and shared metadata for Mercury (ABI v1).
 *
 * Copyright (C) 2026 Rhizomatica
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MERCURY_SOLO_IDS_H
#define MERCURY_SOLO_IDS_H

#include <stdint.h>

/* Reserved in solo/docs/plugin-registry.md (22=AX.25, 23=ARDOP, 24=Mercury, 25=Faro). */
#define MERCURY_SOLO_PHY_FAMILY   24u
#define MERCURY_SOLO_CODEBOOK_REV 1u

#define MERCURY_SOLO_CANONICAL_ID(submode, variant) \
    ((uint16_t)(((MERCURY_SOLO_PHY_FAMILY & 0x3Fu) << 10) | (((submode) & 0x3Fu) << 4) | ((variant) & 0x0Fu)))

#define MERCURY_SOLO_ID_DATAC16   MERCURY_SOLO_CANONICAL_ID(1u, 0u)  /* 0x6010: 14 B control OFDM */
#define MERCURY_SOLO_ID_DATAC3    MERCURY_SOLO_CANONICAL_ID(2u, 0u)  /* 0x6020: 126 B mid OFDM */
#define MERCURY_SOLO_ID_DATAC1    MERCURY_SOLO_CANONICAL_ID(3u, 0u)  /* 0x6030: 510 B fast OFDM */

#define MERCURY_SOLO_PHY_NAME      "mercury-ofdm-phy"
/* The ID Solo saves in settings and matches on; not a name for people. */
#define MERCURY_SOLO_PROTO_NAME    "mercury"
/* The name Solo's pages show.  The mode names start with it too. */
#define MERCURY_SOLO_DISPLAY_NAME  "MercuryV2"
#define MERCURY_SOLO_LICENSE       "GPL-3.0-or-later"

#endif /* MERCURY_SOLO_IDS_H */
