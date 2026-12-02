/* sys/types.h (SODOS, port do Firefox) - o da libc e, como no glibc, o
 * struct timeval no escopo global.
 *
 * No glibc o <sys/types.h> traz o <sys/select.h>, e com ele o struct
 * timeval; quase todo arquivo ja o tem antes do proprio codigo. O WebRTC
 * conta com isso: o nICEr (stun_client_ctx.h, ice_component.h...) e o
 * nricemediastream.h usam "struct timeval" sem incluir <sys/time.h>, e
 * dentro de namespace mozilla isso declarava um mozilla::timeval
 * incompleto (campos de tipo incompleto, ou "timeval is ambiguous" num
 * build unificado). */
#include_next <sys/types.h>

#ifndef _SODOS_SYS_TYPES_TIMEVAL
#define _SODOS_SYS_TYPES_TIMEVAL
#include <sys/time.h>
#endif
