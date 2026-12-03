/* Solo plugin canonical IDs and shared metadata for Mercury (ABI v1).
 *
 * Copyright (C) 2026 Rhizomatica
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MERCURY_SOLO_IDS_H
#define MERCURY_SOLO_IDS_H

#include <stdint.h>

/* Reserved in solo/docs/plugin-registry.md (22=AX.25, 23=ARDOP, 25=Faro, 26=Mercury). */
#define MERCURY_SOLO_PHY_FAMILY   26u
#define MERCURY_SOLO_CODEBOOK_REV 1u

#define MERCURY_SOLO_CANONICAL_ID(submode, variant) \
    ((uint16_t)(((MERCURY_SOLO_PHY_FAMILY & 0x3Fu) << 10) | (((submode) & 0x3Fu) << 4) | ((variant) & 0x0Fu)))

#define MERCURY_SOLO_ID_DATAC16   MERCURY_SOLO_CANONICAL_ID(1u, 0u)  /* 0x6810: 14 B control OFDM */
#define MERCURY_SOLO_ID_DATAC3    MERCURY_SOLO_CANONICAL_ID(2u, 0u)  /* 0x6820: 126 B mid OFDM */
#define MERCURY_SOLO_ID_DATAC1    MERCURY_SOLO_CANONICAL_ID(3u, 0u)  /* 0x6830: 510 B fast OFDM */

#define MERCURY_SOLO_PHY_NAME      "mercury-ofdm-phy"
#define MERCURY_SOLO_PROTO_NAME    "mercury"
#define MERCURY_SOLO_DISPLAY_NAME  "Mercury"
#define MERCURY_SOLO_LICENSE       "GPL-3.0-or-later"

#endif /* MERCURY_SOLO_IDS_H */
