/* netinet/in_systm.h (SODOS) - tipos "de rede" antigos do BSD que o
 * usrsctp (netwerk/sctp/src, DataChannel do WebRTC) inclui. */
#ifndef _NETINET_IN_SYSTM_H
#define _NETINET_IN_SYSTM_H
#include <stdint.h>

typedef uint16_t n_short; /* em ordem de rede */
typedef uint32_t n_long;  /* em ordem de rede */
typedef uint32_t n_time;  /* ms desde 00:00 UTC, ordem de rede */

#endif
