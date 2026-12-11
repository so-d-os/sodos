/*
 * nt.c - O que o libuv (Node.js dentro do Electron) pede direto a ntdll para
 * arquivos: NtQueryInformationFile (fs.stat usa FileAllInformation),
 * NtQueryVolumeInformationFile (numero do volume, tipo de dispositivo) e
 * NtQueryDirectoryFile (fs.readdir). Montados sobre GetFileInformationByHandle
 * e FindFirstFile, com os layouts exatos das estruturas do Windows (x64).
 */
#include <so.h>
#include <string.h>
#include "wine_int.h"

#define STATUS_SUCCESS_ 0
#define STATUS_INVALID_HANDLE_ ((long)0xC0000008)
#define STATUS_INVALID_INFO_CLASS_ ((long)0xC0000003)
#define STATUS_INFO_LENGTH_MISMATCH_ ((long)0xC0000004)
#define STATUS_BUFFER_OVERFLOW_ ((long)0x80000005)
#define STATUS_NO_MORE_FILES_ ((long)0x80000006)
#define STATUS_NO_SUCH_FILE_ ((long)0xC000000F)
#define VOLUME_SERIAL 0x50D05000u

struct iosb {
  uintptr_t status;
  uintptr_t info;
};
struct by_handle_info {
  DWORD attrs;
  uint64_t ctime, atime, mtime;
  DWORD serial, size_high, size_low, nlinks, idx_high, idx_low;
} __attribute__((packed));

int wpipe_getmode(HANDLE h, DWORD* v); /* pipe.c */
int wpipe_setmode(HANDLE h, const DWORD* v);

static int handle_info(HANDLE h, struct by_handle_info* bi) {
  typedef BOOL(WINAPI * gfi)(HANDLE, struct by_handle_info*);
  gfi f = (gfi)builtin_lookup("GetFileInformationByHandle");
  return f && f(h, bi);
}
static int64_t handle_pos(HANDLE h) {
  typedef BOOL(WINAPI * sfp)(HANDLE, int64_t, int64_t*, DWORD);
  sfp f = (sfp)builtin_lookup("SetFilePointerEx");
  int64_t cur = 0;
  if (f) f(h, 0, &cur, 1);
  return cur;
}
static void done(struct iosb* io, long st, uintptr_t n) {
  if (io) {
    io->status = (uintptr_t)(intptr_t)st;
    io->info = n;
  }
}

/* FILE_BASIC_INFORMATION (40) */
static void put_basic(uint8_t* o, const struct by_handle_info* bi) {
  memset(o, 0, 40);
  memcpy(o, &bi->ctime, 8);
  memcpy(o + 8, &bi->atime, 8);
  memcpy(o + 16, &bi->mtime, 8);
  memcpy(o + 24, &bi->mtime, 8);
  memcpy(o + 32, &bi->attrs, 4);
}
/* FILE_STANDARD_INFORMATION (24) */
static void put_standard(uint8_t* o, const struct by_handle_info* bi) {
  uint64_t size = ((uint64_t)bi->size_high << 32) | bi->size_low, alloc = (size + 4095) & ~4095ull;
  memset(o, 0, 24);
  memcpy(o, &alloc, 8);
  memcpy(o + 8, &size, 8);
  *(DWORD*)(o + 16) = bi->nlinks ? bi->nlinks : 1;
  o[20] = 0;                         /* DeletePending */
  o[21] = (bi->attrs & 0x10) != 0;   /* Directory */
}

long WINAPI wNtQueryInformationFile(HANDLE h, struct iosb* io, void* buf, DWORD len, int cls) {
  struct by_handle_info bi;
  uint8_t* o = (uint8_t*)buf;
  {
    int pm = wpipe_mode(h);
    if (pm >= 0 && wine_debug >= 2) wlogx("NtQueryInformationFile em pipe, classe ", (uint32_t)cls);
    if (pm >= 0) { /* pipe: so o que o libuv pede no stdio herdado */
      switch (cls) {
        case 16: /* FileModeInformation */
          if (len < 4) return STATUS_INFO_LENGTH_MISMATCH_;
          *(DWORD*)o = (DWORD)pm;
          done(io, 0, 4);
          return 0;
        case 8: /* FileAccessInformation: ler e escrever */
          if (len < 4) return STATUS_INFO_LENGTH_MISMATCH_;
          *(DWORD*)o = 0x0012019Fu;
          done(io, 0, 4);
          return 0;
        case 5: /* FileStandardInformation */
          if (len < 24) return STATUS_INFO_LENGTH_MISMATCH_;
          memset(o, 0, 24);
          *(DWORD*)(o + 16) = 1;
          done(io, 0, 24);
          return 0;
        case 23: /* FilePipeInformation */
          if (len < 8) return STATUS_INFO_LENGTH_MISMATCH_;
          wpipe_getmode(h, (DWORD*)o);
          done(io, 0, 8);
          return 0;
      }
      done(io, STATUS_INVALID_INFO_CLASS_, 0);
      return STATUS_INVALID_INFO_CLASS_;
    }
  }
  if (!handle_info(h, &bi)) {
    done(io, STATUS_INVALID_HANDLE_, 0);
    return STATUS_INVALID_HANDLE_;
  }
  switch (cls) {
    case 4: /* FileBasicInformation */
      if (len < 40) return STATUS_INFO_LENGTH_MISMATCH_;
      put_basic(o, &bi);
      done(io, 0, 40);
      return 0;
    case 5: /* FileStandardInformation */
      if (len < 24) return STATUS_INFO_LENGTH_MISMATCH_;
      put_standard(o, &bi);
      done(io, 0, 24);
      return 0;
    case 6: /* FileInternalInformation */
      if (len < 8) return STATUS_INFO_LENGTH_MISMATCH_;
      *(uint64_t*)o = ((uint64_t)bi.idx_high << 32) | bi.idx_low;
      done(io, 0, 8);
      return 0;
    case 8: { /* FileAccessInformation */
      struct wobj* f = wh_get(h, OBJ_FILE);
      if (len < 4) return STATUS_INFO_LENGTH_MISMATCH_;
      *(DWORD*)o = f && f->acc ? f->acc : (f && f->writable ? 0x0012019Fu : 0x00120089u);
      done(io, 0, 4);
      return 0;
    }
    case 59: /* FileIdInformation: numero do volume e FILE_ID_128 */
      if (len < 24) return STATUS_INFO_LENGTH_MISMATCH_;
      memset(o, 0, 24);
      *(uint64_t*)o = VOLUME_SERIAL;
      *(uint64_t*)(o + 8) = ((uint64_t)bi.idx_high << 32) | bi.idx_low;
      done(io, 0, 24);
      return 0;
    case 68:   /* FileStatInformation (72) */
    case 77: { /* FileStatBasicInformation (104) */
      DWORD need = cls == 68 ? 72 : 104;
      uint64_t size = ((uint64_t)bi.size_high << 32) | bi.size_low, alloc = (size + 4095) & ~4095ull;
      uint64_t id = ((uint64_t)bi.idx_high << 32) | bi.idx_low;
      if (len < need) return STATUS_INFO_LENGTH_MISMATCH_;
      memset(o, 0, need);
      *(uint64_t*)o = id;
      memcpy(o + 8, &bi.ctime, 8);
      memcpy(o + 16, &bi.atime, 8);
      memcpy(o + 24, &bi.mtime, 8);
      memcpy(o + 32, &bi.mtime, 8);
      if (!(bi.attrs & 0x10)) {
        memcpy(o + 40, &alloc, 8);
        memcpy(o + 48, &size, 8);
      }
      *(DWORD*)(o + 56) = bi.attrs;
      *(DWORD*)(o + 64) = bi.nlinks ? bi.nlinks : 1;
      *(DWORD*)(o + 68) = cls == 68 ? 0x001F01FFu : 7; /* EffectiveAccess / FILE_DEVICE_DISK */
      if (cls == 77) {
        *(uint64_t*)(o + 80) = VOLUME_SERIAL;
        *(uint64_t*)(o + 88) = id;
      }
      done(io, 0, need);
      return 0;
    }
    case 14: /* FilePositionInformation */
      if (len < 8) return STATUS_INFO_LENGTH_MISMATCH_;
      *(int64_t*)o = handle_pos(h);
      done(io, 0, 8);
      return 0;
    case 16: /* FileModeInformation */
    case 17: /* FileAlignmentInformation */
      if (len < 4) return STATUS_INFO_LENGTH_MISMATCH_;
      *(DWORD*)o = 0;
      done(io, 0, 4);
      return 0;
    case 18: { /* FileAllInformation: basic, standard, internal, ea, access, position, mode, alignment, nome */
      if (len < 104) return STATUS_INFO_LENGTH_MISMATCH_;
      memset(o, 0, len);
      put_basic(o, &bi);
      put_standard(o + 40, &bi);
      *(uint64_t*)(o + 64) = ((uint64_t)bi.idx_high << 32) | bi.idx_low;
      *(DWORD*)(o + 72) = 0;          /* EaSize */
      *(DWORD*)(o + 76) = 0x1F01FF;   /* AccessFlags */
      *(int64_t*)(o + 80) = handle_pos(h);
      *(DWORD*)(o + 88) = 0;          /* Mode */
      *(DWORD*)(o + 92) = 0;          /* AlignmentRequirement */
      *(DWORD*)(o + 96) = 0;          /* FileNameLength: o nome nao e devolvido */
      done(io, STATUS_BUFFER_OVERFLOW_, 104);
      return STATUS_BUFFER_OVERFLOW_; /* aviso (como o Windows sem espaco para o nome) */
    }
    case 35: /* FileAttributeTagInformation */
      if (len < 8) return STATUS_INFO_LENGTH_MISMATCH_;
      *(DWORD*)o = bi.attrs;
      *(DWORD*)(o + 4) = 0;
      done(io, 0, 8);
      return 0;
    case 34: /* FileNetworkOpenInformation (56) */
      if (len < 56) return STATUS_INFO_LENGTH_MISMATCH_;
      memset(o, 0, 56);
      memcpy(o, &bi.ctime, 8);
      memcpy(o + 8, &bi.atime, 8);
      memcpy(o + 16, &bi.mtime, 8);
      memcpy(o + 24, &bi.mtime, 8);
      {
        uint64_t size = ((uint64_t)bi.size_high << 32) | bi.size_low, alloc = (size + 4095) & ~4095ull;
        memcpy(o + 32, &alloc, 8);
        memcpy(o + 40, &size, 8);
      }
      *(DWORD*)(o + 48) = bi.attrs;
      done(io, 0, 56);
      return 0;
  }
  done(io, STATUS_INVALID_INFO_CLASS_, 0);
  return STATUS_INVALID_INFO_CLASS_;
}

long WINAPI wNtQueryVolumeInformationFile(HANDLE h, struct iosb* io, void* buf, DWORD len, int cls) {
  uint8_t* o = (uint8_t*)buf;
  unsigned total = 0, freeb = 0;
  switch (cls) {
    case 1: /* FileFsVolumeInformation: tempo, serial, tam. do rotulo, objetos, rotulo */
      if (len < 24) return STATUS_INFO_LENGTH_MISMATCH_;
      memset(o, 0, 24);
      *(DWORD*)(o + 8) = VOLUME_SERIAL;
      done(io, 0, 18);
      return 0;
    case 3: /* FileFsSizeInformation (24) */
    case 7: /* FileFsFullSizeInformation (32) */
      if (len < (cls == 3 ? 24u : 32u)) return STATUS_INFO_LENGTH_MISMATCH_;
      k_meminfo(&total, &freeb);
      memset(o, 0, cls == 3 ? 24 : 32);
      *(uint64_t*)o = 4u << 20;           /* unidades de alocacao: 16 GB / 4 KB */
      *(uint64_t*)(o + 8) = 2u << 20;
      if (cls == 7) *(uint64_t*)(o + 16) = 2u << 20;
      *(DWORD*)(o + (cls == 3 ? 16 : 24)) = 8;   /* setores por unidade */
      *(DWORD*)(o + (cls == 3 ? 20 : 28)) = 512; /* bytes por setor */
      done(io, 0, cls == 3 ? 24 : 32);
      return 0;
    case 4: /* FileFsDeviceInformation: FILE_DEVICE_DISK */
      if (len < 8) return STATUS_INFO_LENGTH_MISMATCH_;
      *(DWORD*)o = 7;
      /* pipe = FILE_DEVICE_NAMED_PIPE, console = FILE_DEVICE_CONSOLE: o Bun
       * decide por aqui como ler o stdin (com "disco" ele nunca lia o pipe
       * do Claude Desktop) */
      if (wpipe_mode(h) >= 0) *(DWORD*)o = 0x11;
      else if ((uintptr_t)h == 0x10 || (uintptr_t)h == 0x14 || (uintptr_t)h == 0x18) *(DWORD*)o = 0x50;
      if (wine_debug >= 2 && *(DWORD*)o != 7) wlogx("NtQueryVolumeInformationFile: tipo do dispositivo ", *(DWORD*)o);
      *(DWORD*)(o + 4) = 0;
      done(io, 0, 8);
      return 0;
    case 5: { /* FileFsAttributeInformation: atributos, nome max, tamanho e nome do FS */
      static const wchar16 nm[] = {'F', 'A', 'T', '3', '2'};
      if (len < 12 + sizeof(nm)) return STATUS_INFO_LENGTH_MISMATCH_;
      *(DWORD*)o = 0x3;   /* CASE_PRESERVED_NAMES | CASE_SENSITIVE_SEARCH(nao) | UNICODE_ON_DISK */
      *(DWORD*)(o + 4) = 255;
      *(DWORD*)(o + 8) = sizeof(nm);
      memcpy(o + 12, nm, sizeof(nm));
      done(io, 0, 12 + sizeof(nm));
      return 0;
    }
  }
  done(io, STATUS_INVALID_INFO_CLASS_, 0);
  return STATUS_INVALID_INFO_CLASS_;
}

/* ---------- NtQueryDirectoryFile ---------- */
struct find_w {
  DWORD attr;
  uint64_t ctime, atime, mtime;
  DWORD hi, lo, r0, r1;
  wchar16 name[260];
  wchar16 alt[14];
} __attribute__((packed));
struct dirscan {
  struct wobj* find; /* a busca (OBJ_FIND) com uma referencia, sem handle na tabela */
  int have, done;
  struct find_w fd;
};

int wfind_next(struct wobj* f, void* d); /* file.c */

/* A pasta fechou ou a varredura recomeca: solta a busca. O wfile_close so
 * soltava a struct, e cada pasta lida com NtQueryDirectoryFile (o readdir do
 * Bun, no Claude Code) perdia a listagem, 137 KB na arena baixa, e um handle:
 * uma busca de arquivos no repositorio levava ~150 MB por claude.exe, e com
 * 5 sessoes abertas a memoria do sistema acabava (09/12/2026). */
void wdirscan_close(struct wobj* d) {
  struct dirscan* ds = (struct dirscan*)d->p2;
  d->p2 = 0;
  if (!ds) return;
  if (ds->find) wobj_unref(ds->find);
  k_free(ds);
}

long WINAPI wNtQueryDirectoryFile(HANDLE h, HANDLE ev, void* apc, void* ctx, struct iosb* io, void* buf, DWORD len,
                                  int cls, BOOL single, void* mask, BOOL restart) {
  typedef HANDLE(WINAPI * ff_fn)(const wchar16*, struct find_w*);
  struct wobj* d = wh_get(h, OBJ_FILE);
  struct dirscan* ds;
  uint8_t* o = (uint8_t*)buf;
  DWORD used = 0, prev = 0;
  int count = 0;
  (void)ev; (void)apc; (void)ctx; (void)mask;
  /* ReturnSingleEntry e RestartScan sao BOOLEAN (1 byte): quem chama so
   * escreve o byte baixo da posicao na pilha. Lidos como BOOL de 4 bytes, o
   * lixo acima virava "recomece a varredura" em toda chamada e o readdir do
   * Bun (Claude Code) nunca chegava ao fim: um claude.exe parado listava a
   * mesma pasta ~170 vezes por segundo, com o BKL, e o resto do sistema
   * ficava sem CPU (notebook: "Starting session" para sempre, 8 CPUs a 100%). */
  single &= 0xFF;
  restart &= 0xFF;
  if (!d || !d->is_dir || !d->path) {
    done(io, STATUS_INVALID_HANDLE_, 0);
    return STATUS_INVALID_HANDLE_;
  }
  if (cls != 1 && cls != 2 && cls != 3 && cls != 37 && cls != 38) {
    done(io, STATUS_INVALID_INFO_CLASS_, 0);
    return STATUS_INVALID_INFO_CLASS_;
  }
  ds = (struct dirscan*)d->p2;
  if (ds && restart) {
    wdirscan_close(d);
    ds = 0;
  }
  if (!ds) {
    ff_fn ff = (ff_fn)builtin_lookup("FindFirstFileW");
    char pat[300];
    wchar16* w;
    ds = (struct dirscan*)wzalloc(sizeof(*ds));
    if (!ds) return (long)0xC0000017;
    strncpy(pat, d->path, sizeof(pat) - 3);
    pat[sizeof(pat) - 3] = 0;
    if (pat[0] && pat[strlen(pat) - 1] != '\\') strcat(pat, "\\");
    strcat(pat, "*");
    w = wdup8to16(pat);
    {
      HANDLE fh = (w && ff) ? ff(w, &ds->fd) : 0;
      ds->find = fh && fh != (HANDLE)(intptr_t)-1 ? wh_get(fh, OBJ_FIND) : 0;
      if (ds->find) {
        wlock();
        ds->find->refs++;
        wunlock();
        wh_close(fh);
        ds->have = 1;
      } else {
        ds->done = 1;
      }
    }
    k_free(w);
    d->p2 = ds;
  }
  for (;;) {
    DWORD nlen, hdr, rec;
    uint64_t size;
    if (!ds->have) {
      if (ds->done || !ds->find || !wfind_next(ds->find, &ds->fd)) {
        ds->done = 1;
        break;
      }
      ds->have = 1;
    }
    nlen = (DWORD)wstrlen16(ds->fd.name) * 2;
    /* cabecalhos: Directory 64, FullDirectory 68, BothDirectory 94, IdBoth 104, IdFull 80 */
    hdr = cls == 1 ? 64 : cls == 2 ? 68 : cls == 3 ? 94 : cls == 37 ? 104 : 80;
    rec = (hdr + nlen + 7) & ~7u;
    if (used + hdr + nlen > len) {
      if (!count) {
        done(io, STATUS_BUFFER_OVERFLOW_, 0);
        return STATUS_BUFFER_OVERFLOW_;
      }
      break;
    }
    memset(o + used, 0, hdr);
    size = ((uint64_t)ds->fd.hi << 32) | ds->fd.lo;
    *(uint64_t*)(o + used + 8) = ds->fd.ctime;
    *(uint64_t*)(o + used + 16) = ds->fd.atime;
    *(uint64_t*)(o + used + 24) = ds->fd.mtime;
    *(uint64_t*)(o + used + 32) = ds->fd.mtime;
    *(uint64_t*)(o + used + 40) = size;
    *(uint64_t*)(o + used + 48) = (size + 4095) & ~4095ull;
    *(DWORD*)(o + used + 56) = ds->fd.attr;
    *(DWORD*)(o + used + 60) = nlen;
    memcpy(o + used + hdr, ds->fd.name, nlen);
    if (count) *(DWORD*)(o + prev) = used - prev; /* NextEntryOffset do anterior */
    prev = used;
    used += rec;
    count++;
    ds->have = 0;
    if (single) break;
  }
  if (!count) {
    done(io, STATUS_NO_MORE_FILES_, 0);
    return STATUS_NO_MORE_FILES_;
  }
  done(io, 0, used);
  return 0;
}

long wfile_setinfo(HANDLE h, int cls, const void* buf, DWORD len); /* file.c */
long WINAPI wNtSetInformationFile(HANDLE h, struct iosb* io, const void* buf, DWORD len, int cls) {
  long st;
  if (cls == 23 && buf && len >= 8 && wpipe_setmode(h, (const DWORD*)buf)) { /* FilePipeInformation */
    done(io, 0, 0);
    return 0;
  }
  st = wfile_setinfo(h, cls, buf, len);
  done(io, st, st == 0 ? len : 0);
  return st;
}

#define S(n) {#n, (void*)n}
const struct wine_sym nt_syms[] = {{"NtSetInformationFile", (void*)wNtSetInformationFile},
                                   {"ZwSetInformationFile", (void*)wNtSetInformationFile},{"NtQueryInformationFile", (void*)wNtQueryInformationFile},
                                   {"ZwQueryInformationFile", (void*)wNtQueryInformationFile},
                                   {"NtQueryVolumeInformationFile", (void*)wNtQueryVolumeInformationFile},
                                   {"ZwQueryVolumeInformationFile", (void*)wNtQueryVolumeInformationFile},
                                   {"NtQueryDirectoryFile", (void*)wNtQueryDirectoryFile},
                                   {"ZwQueryDirectoryFile", (void*)wNtQueryDirectoryFile},
                                   {0, 0}};
