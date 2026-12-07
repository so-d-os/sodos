/* SODOS: apoio para o Harbour (a libc nao tem este header) */
#ifndef HB_SODOS_SYS_STATVFS_H
#define HB_SODOS_SYS_STATVFS_H
struct statvfs {
  unsigned long f_bsize, f_frsize;
  unsigned long long f_blocks, f_bfree, f_bavail, f_files, f_ffree, f_favail;
  unsigned long f_fsid, f_flag, f_namemax;
};
int statvfs(const char* path, struct statvfs* st);
#endif
