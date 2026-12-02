/* netinet/udp.h (SODOS) - cabecalho UDP com os nomes BSD (uh_*) e Linux
 * (source/dest/len/check), como no glibc. Usado pelo usrsctp (SCTP sobre
 * UDP). */
#ifndef _NETINET_UDP_H
#define _NETINET_UDP_H
#include <stdint.h>

struct udphdr {
  union {
    struct {
      uint16_t uh_sport;
      uint16_t uh_dport;
      uint16_t uh_ulen;
      uint16_t uh_sum;
    };
    struct {
      uint16_t source;
      uint16_t dest;
      uint16_t len;
      uint16_t check;
    };
  };
};

#define SOL_UDP 17

#endif
