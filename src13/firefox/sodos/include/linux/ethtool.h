/* linux/ethtool.h (SODOS) - so o struct ethtool_cmd e o ETHTOOL_GSET que o
 * nICEr (addrs-netlink.cpp) usa para estimar a velocidade da rede cabeada. No
 * SODOS o ioctl SIOCETHTOOL falha e a interface fica como "desconhecida".
 * Layout igual ao do Linux. */
#ifndef _LINUX_ETHTOOL_H
#define _LINUX_ETHTOOL_H
#include <stdint.h>

#define ETHTOOL_GSET 0x00000001

struct ethtool_cmd {
  uint32_t cmd;
  uint32_t supported;
  uint32_t advertising;
  uint16_t speed;
  uint8_t duplex;
  uint8_t port;
  uint8_t phy_address;
  uint8_t transceiver;
  uint8_t autoneg;
  uint8_t mdio_support;
  uint32_t maxtxpkt;
  uint32_t maxrxpkt;
  uint16_t speed_hi;
  uint8_t eth_tp_mdix;
  uint8_t eth_tp_mdix_ctrl;
  uint32_t lp_advertising;
  uint32_t reserved[2];
};

#endif
