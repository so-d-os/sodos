/* linux/sockios.h (SODOS) - numeros de ioctl de soquete usados pelo nICEr.
 * No SODOS esses ioctls falham (o chamador trata). Valores do Linux. */
#ifndef _LINUX_SOCKIOS_H
#define _LINUX_SOCKIOS_H

#ifndef SIOCGIFFLAGS
#define SIOCGIFFLAGS 0x8913
#endif
#define SIOCGIFADDR 0x8915
#define SIOCGIFMTU 0x8921
#define SIOCGIFINDEX 0x8933
#define SIOCETHTOOL 0x8946

#endif
