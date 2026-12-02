/* netinet/ip.h (SODOS) - cabecalho IPv4 no formato BSD (struct ip) que o
 * usrsctp (netwerk/sctp/src) usa para montar e ler pacotes SCTP sobre IP.
 * Layout igual ao do glibc em x86 (little-endian). */
#ifndef _NETINET_IP_H
#define _NETINET_IP_H
#include <stdint.h>
#include <netinet/in.h>
#include <netinet/in_systm.h>

#define IPVERSION 4
#define IP_MAXPACKET 65535
#define IPDEFTTL 64

struct ip {
  unsigned int ip_hl : 4; /* tamanho do cabecalho (palavras de 32 bits) */
  unsigned int ip_v : 4;  /* versao */
  uint8_t ip_tos;
  uint16_t ip_len;
  uint16_t ip_id;
  uint16_t ip_off;
#define IP_RF 0x8000
#define IP_DF 0x4000
#define IP_MF 0x2000
#define IP_OFFMASK 0x1fff
  uint8_t ip_ttl;
  uint8_t ip_p;
  uint16_t ip_sum;
  struct in_addr ip_src, ip_dst;
};

/* o mesmo cabecalho com os nomes do Linux */
struct iphdr {
  unsigned int ihl : 4;
  unsigned int version : 4;
  uint8_t tos;
  uint16_t tot_len;
  uint16_t id;
  uint16_t frag_off;
  uint8_t ttl;
  uint8_t protocol;
  uint16_t check;
  uint32_t saddr;
  uint32_t daddr;
};

#define IPTOS_TOS_MASK 0x1E
#define IPTOS_LOWDELAY 0x10
#define IPTOS_THROUGHPUT 0x08
#define IPTOS_RELIABILITY 0x04
#define IPTOS_ECN_MASK 0x03
#define IPTOS_ECN_NOTECT 0x00
#define IPTOS_ECN_ECT1 0x01
#define IPTOS_ECN_ECT0 0x02
#define IPTOS_ECN_CE 0x03

#endif
