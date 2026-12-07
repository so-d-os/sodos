/* SODOS: uname fixo */
#ifndef HB_SODOS_UTSNAME_H
#define HB_SODOS_UTSNAME_H
#include <string.h>
struct utsname {
  char sysname[32], nodename[32], release[32], version[32], machine[32];
};
static int uname(struct utsname* u) {
  strcpy(u->sysname, "SODOS"); strcpy(u->nodename, "sodos");
  strcpy(u->release, "1.0"); strcpy(u->version, ""); strcpy(u->machine, "i386");
  return 0;
}
#endif
