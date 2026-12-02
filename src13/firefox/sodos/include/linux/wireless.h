/* linux/wireless.h (SODOS) - so o struct iwreq e o SIOCGIWRATE que o nICEr
 * (addrs-netlink-wireless.cpp) usa para estimar a velocidade do Wi-Fi. No
 * SODOS o ioctl falha e a interface fica como "desconhecida". */
#ifndef _LINUX_WIRELESS_H
#define _LINUX_WIRELESS_H
#include <stdint.h>
#include <net/if.h>

#ifndef IFNAMSIZ
#define IFNAMSIZ 16
#endif

#define SIOCGIWNAME 0x8B01
#define SIOCGIWRATE 0x8B21

struct iw_param {
  int32_t value;
  uint8_t fixed;
  uint8_t disabled;
  uint16_t flags;
};

union iwreq_data {
  char name[IFNAMSIZ];
  struct iw_param bitrate;
};

/* No glibc o nome vem por macro (ifr_ifrn.ifrn_name); aqui e membro, como o
 * ifreq do net/if.h do port, para a macro nao quebrar o ifreq. */
struct iwreq {
  char ifr_name[IFNAMSIZ];
  union iwreq_data u;
};

#endif
