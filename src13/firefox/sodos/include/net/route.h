/* net/route.h (SODOS) - so o que o nICEr (WebRTC) inclui no Linux; o
 * SODOS nao tem tabela de rotas para o programa consultar. */
#ifndef _NET_ROUTE_H
#define _NET_ROUTE_H
#include <sys/socket.h>
#include <netinet/in.h>

#define RTF_UP 0x0001
#define RTF_GATEWAY 0x0002
#define RTF_HOST 0x0004

#endif
