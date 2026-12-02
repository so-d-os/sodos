/* netinet/tcp.h - opcoes TCP (TCP_NODELAY). */
#ifndef _NETINET_TCP_H
#define _NETINET_TCP_H

#ifdef __cplusplus
extern "C" {
#endif

#define TCP_NODELAY 1
#define TCP_MAXSEG 2
#define TCP_KEEPIDLE 4
#define TCP_KEEPINTVL 5
#define TCP_KEEPCNT 6
#define TCP_USER_TIMEOUT 18 /* libwebrtc; no SODOS o setsockopt falha */

#define SOL_TCP 6

#ifdef __cplusplus
}
#endif

#endif
