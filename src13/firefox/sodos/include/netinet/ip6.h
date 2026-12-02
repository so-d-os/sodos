/* netinet/ip6.h (SODOS) - cabecalho IPv6 (struct ip6_hdr) como no glibc.
 * Usado pelo usrsctp (netwerk/sctp/src). */
#ifndef _NETINET_IP6_H
#define _NETINET_IP6_H
#include <stdint.h>
#include <netinet/in.h>

struct ip6_hdr {
  union {
    struct ip6_hdrctl {
      uint32_t ip6_un1_flow; /* 4 bits versao, 8 de classe, 20 de fluxo */
      uint16_t ip6_un1_plen; /* tamanho do conteudo */
      uint8_t ip6_un1_nxt;   /* proximo cabecalho */
      uint8_t ip6_un1_hlim;  /* limite de saltos */
    } ip6_un1;
    uint8_t ip6_un2_vfc; /* 4 bits versao, 4 de classe */
  } ip6_ctlun;
  struct in6_addr ip6_src;
  struct in6_addr ip6_dst;
};

#define ip6_vfc ip6_ctlun.ip6_un2_vfc
#define ip6_flow ip6_ctlun.ip6_un1.ip6_un1_flow
#define ip6_plen ip6_ctlun.ip6_un1.ip6_un1_plen
#define ip6_nxt ip6_ctlun.ip6_un1.ip6_un1_nxt
#define ip6_hlim ip6_ctlun.ip6_un1.ip6_un1_hlim
#define ip6_hops ip6_ctlun.ip6_un1.ip6_un1_hlim

#endif
