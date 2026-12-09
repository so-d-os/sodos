#include "shell.h"
#include "mm.h"
#include "serial.h"
#include "visual.h"
#include "wine.h"

const char* mod_pid_name(uint32_t pid);   /* module.c */

static void put_u32(uint32_t n) {
  char num[16];
  uint32_to_string(n, num, (int)sizeof(num));
  puts_k(num);
}

static void put_hex(uint32_t n) {
  static const char hex[] = "0123456789ABCDEF";
  int i;
  puts_k("0x");
  for (i = 7; i >= 0; i--)
    putc(hex[(n >> (i * 4)) & 0xF]);
}

static void put_hex64(uint64_t n) {
  static const char hex[] = "0123456789ABCDEF";
  int i;
  puts_k("0x");
  for (i = 15; i >= 0; i--)
    putc(hex[(n >> (i * 4)) & 0xF]);
}

static void put_mb(uint64_t n) {
  put_u32((uint32_t)(n >> 20));
  puts_k(" MB");
}

/* ---- cadeia de blocos (mm_check) ----
 * O TOP, o FREE e os alocadores andam de cabecalho em cabecalho. Um cabecalho
 * estragado (alguem escreveu alem do fim do bloco de antes) para o percurso:
 * a RAM dali ate o fim da area some ate o proximo boot. No mapa do TOP ela
 * aparece branca, como se fosse do kernel. */
static void put_dono(uint32_t owner) {
  char names[24][32];
  uint32_t pids[24];
  const char* nm = 0;
  int i, n;
  if (owner == 0) {
    puts_k("kernel");
    return;
  }
  if (WINE_SHARED_IS(owner)) {
    puts_k("WINE (memoria compartilhada)");
    return;
  }
  puts_k("pid ");
  put_u32(owner);
  n = win_task_list(names, pids, 24);
  for (i = 0; i < n && !nm; i++)
    if (pids[i] == owner) nm = names[i];
  if (!nm) {
    nm = mod_pid_name(owner);
    if (nm && strcmp(nm, "pid?") == 0) nm = 0;
  }
  puts_k(" (");
  puts_k(nm ? nm : "nao roda mais");
  puts_k(")");
}

static void put_hex8(uint8_t v) {
  static const char hex[] = "0123456789ABCDEF";
  putc(hex[v >> 4]);
  putc(hex[v & 0xF]);
}

static void serial_hex64(uint64_t v) {
  serial_hex32((uint32_t)(v >> 32));
  serial_hex32((uint32_t)v);
}

static void put_tam(uint64_t n) {
  if (n >= (1u << 20)) {
    put_mb(n);
  } else if (n >= 1024u) {
    put_u32((uint32_t)(n >> 10));
    puts_k(" KB");
  } else {
    put_u32((uint32_t)n);
    puts_k(" bytes");
  }
}

static void chk_show(int area) {
  struct mm_chk c;
  int r = mm_check(area, &c), i;
  if (r == 0) return;
  if (r > 0) {
    puts_k("Cadeia de blocos inteira (");
    put_u32((uint32_t)c.blocks);
    puts_k(" blocos)\n");
    return;
  }
  puts_k("QUEBRA na cadeia de blocos em ");
  put_hex64(c.stop);
  puts_k(":\n  dali ate o fim (");
  put_hex64(c.end);
  puts_k("), ");
  put_tam(c.end - c.stop);
  puts_k(" fora de tudo:\n  nem livres, nem usados; so o reboot devolve.\n  cabecalho: ");
  if (c.bad_len < (int)sizeof(c.bad_raw)) {
    puts_k("cortado pelo fim da area\n");
  } else {
    puts_k("tamanho ");
    put_hex64(c.bad_size);
    puts_k(c.bad_size < sizeof(c.bad_raw) ? " (menor que o cabecalho)\n"
                                          : " (passa do fim da area)\n");
    puts_k("             livre ");
    put_u32(c.bad_free);
    puts_k(", dono ");
    put_u32(c.bad_owner);
    puts_k("\n");
  }
  puts_k("  bytes:");
  for (i = 0; i < c.bad_len; i++) {
    putc(' ');
    put_hex8(c.bad_raw[i]);
  }
  puts_k("  |");
  for (i = 0; i < c.bad_len; i++)
    putc(c.bad_raw[i] >= 32 && c.bad_raw[i] < 127 ? (char)c.bad_raw[i] : '.');
  puts_k("|\n");
  if (c.last) {
    puts_k("  bloco de antes: ");
    put_hex64(c.last);
    puts_k(", ");
    put_tam(c.last_size);
    if (c.last_free) {
      puts_k(", livre\n");
    } else {
      puts_k(", usado\n  dono: ");
      put_dono(c.last_owner);
      puts_k("\n  (se esse bloco escreveu alem do proprio fim, estragou o cabecalho)\n");
    }
  } else {
    puts_k("  a quebra e no primeiro bloco da area\n");
  }
  serial_puts("[mm] cadeia quebrada: area ");
  serial_hex32((uint32_t)area);
  serial_puts(" em ");
  serial_hex64(c.stop);
  serial_puts(", fora ");
  serial_hex32((uint32_t)((c.end - c.stop) >> 20));
  serial_puts(" MB, cabecalho ");
  serial_hex64(c.bad_size);
  serial_puts(" ");
  serial_hex32(c.bad_owner);
  serial_puts(", antes ");
  serial_hex64(c.last);
  serial_puts(" tam ");
  serial_hex64(c.last_size);
  serial_puts(c.last_free ? " livre\n" : " dono ");
  if (!c.last_free) {
    serial_hex32(c.last_owner);
    serial_puts("\n");
  }
}

/* "free teste": escreve e confere uma palavra de 64 bits a cada 4 KB do maior
 * bloco acima de 4 GB.  Valida mapeamento e RAM sem levar minutos. */
static int high_test(void) {
  uint64_t total, used, free_b, largest, n, i, bad = 0;
  volatile uint64_t* p;
  hm_stats(&total, &used, &free_b, &largest);
  if (largest <= 64u) {
    puts_k("Sem RAM livre acima de 4 GB.\n");
    return 1;
  }
  n = largest - 64u;
  p = (volatile uint64_t*)hmalloc(n);
  if (!p) {
    puts_k("hmalloc falhou.\n");
    return 1;
  }
  puts_k("Testando ");
  put_mb(n);
  puts_k(" em ");
  put_hex64((uint64_t)(uintptr_t)p);
  puts_k("...\n");
  n /= 8u;
  for (i = 0; i < n; i += 512u) p[i] = (uint64_t)(uintptr_t)&p[i] ^ 0x5A3CA55AC33C0FF0ULL;
  for (i = 0; i < n; i += 512u)
    if (p[i] != ((uint64_t)(uintptr_t)&p[i] ^ 0x5A3CA55AC33C0FF0ULL)) bad++;
  hfree((void*)p);
  if (bad) {
    puts_k("ERRO: ");
    put_u32((uint32_t)bad);
    puts_k(" paginas com valor errado.\n");
    return 1;
  }
  puts_k("OK.\n");
  return 0;
}

/* "free blocos": blocos usados do heap dos programas (endereco, KB, dono).
 * Mostra o que ficou preso depois que um programa terminou. */
static int blk_n;

static void blk_put(void* arg, int area, uint64_t addr, uint64_t size, int used, uint32_t owner) {
  (void)arg;
  if (area != 1 || !used) return;
  {
    char n[16];
    serial_puts("[blk] ");
    uint32_to_string((uint32_t)addr, n, (int)sizeof(n));
    serial_hex32((uint32_t)addr);
    serial_puts(" ");
    uint32_to_string((uint32_t)size, n, (int)sizeof(n));
    serial_puts(n);
    serial_puts(" ");
    uint32_to_string(owner, n, (int)sizeof(n));
    serial_puts(n);
    serial_puts("\n");
  }
  if (blk_n++ >= 60) return;
  put_hex((uint32_t)addr);
  puts_k("  ");
  put_u32((uint32_t)(size >> 10));
  puts_k(" KB  dono ");
  put_u32(owner);
  puts_k("\n");
}


/* "free velocidade": mesma escrita+leitura de 64 MB na RAM baixa (heap dos
 * programas) e acima de 4 GB. Se a alta estiver uncached (MTRR do firmware),
 * ela sai dezenas de vezes mais lenta. Mostra tambem o que o boot achou. */
static uint64_t rd_tsc(void) {
  uint32_t lo, hi;
  __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
  return ((uint64_t)hi << 32) | lo;
}

static uint64_t mem_pass(volatile uint64_t* p, uint64_t n) {
  uint64_t t0 = rd_tsc(), i, sum = 0;
  for (i = 0; i < n; i++) p[i] = i;
  for (i = 0; i < n; i++) sum += p[i];
  if (sum == 1) puts_k(" ");
  return rd_tsc() - t0;
}

static int speed_test(void) {
  const uint64_t bytes = 64ull << 20;
  volatile uint64_t* lo = (volatile uint64_t*)umalloc((uint32_t)bytes);
  volatile uint64_t* hi = (volatile uint64_t*)hmalloc(bytes);
  uint64_t cl = 0, ch = 0, wb, uc, other;
  int fixed;
  mm_mtrr_info(&wb, &uc, &other, &fixed);
  if (!wb && !uc && !other) puts_k("MTRR nao lido (VM ou CPU sem MTRR).\n");
  else {
  puts_k("MTRR no boot: RAM alta WB ");
  put_mb(wb);
  puts_k(", UC ");
  put_mb(uc);
  puts_k(", outros ");
  put_mb(other);
  puts_k(fixed ? " (TOM2 corrigido para WB)\n" : "\n");
  }
  if (lo) {
    (void)mem_pass(lo, bytes / 8u);
    cl = mem_pass(lo, bytes / 8u);
    ufree((void*)lo);
  }
  if (hi) {
    (void)mem_pass(hi, bytes / 8u);
    ch = mem_pass(hi, bytes / 8u);
    hfree((void*)hi);
  }
  puts_k("64 MB escrita+leitura (ciclos/MB): baixa ");
  put_u32((uint32_t)(cl / 64u));
  puts_k("  alta ");
  put_u32((uint32_t)(ch / 64u));
  puts_k("\n");
  if (cl && ch) {
    uint32_t r = (uint32_t)(ch * 10u / cl);
    puts_k("alta/baixa = ");
    put_u32(r / 10u);
    puts_k(".");
    put_u32(r % 10u);
    puts_k(r > 30u ? "x  <- RAM alta LENTA (cache errado)\n" : "x  (ok)\n");
  }
  return 0;
}

/* "free donos PID": o que o dono PID (0 = kernel) ocupa na arena baixa,
 * agrupado por tamanho de bloco, com o comeco de um bloco de cada tamanho.
 * Um percurso so da cadeia (a "free blocos" escreve cada bloco na serial e
 * para o WIN). Para achar quem enche a arena baixa (02/12/2026: ~1 GB dos
 * processos do Claude). */
#define DN_SZ 512
static struct {
  uint32_t size, n;
  uint64_t bytes, last;
} dn_t[DN_SZ];
static uint32_t dn_pid, dn_n, dn_outros, dn_al64;
static uint64_t dn_bytes, dn_outros_b;

static void dn_walk(void* arg, int area, uint64_t addr, uint64_t size, int used, uint32_t owner) {
  uint32_t i;
  (void)arg;
  if (area != 1 || !used || owner != dn_pid) return;
  dn_n++;
  dn_bytes += size;
  if (((addr + 16u) & 0xFFFFu) == 0) dn_al64++;
  for (i = 0; i < DN_SZ && dn_t[i].n; i++)
    if (dn_t[i].size == (uint32_t)size) break;
  if (i == DN_SZ) {
    dn_outros++;
    dn_outros_b += size;
    return;
  }
  dn_t[i].size = (uint32_t)size;
  dn_t[i].n++;
  dn_t[i].bytes += size;
  dn_t[i].last = addr;
}

static int donos(uint32_t pid) {
  uint32_t i, j, k;
  for (i = 0; i < DN_SZ; i++) dn_t[i].size = dn_t[i].n = 0, dn_t[i].bytes = dn_t[i].last = 0;
  dn_pid = pid;
  dn_n = dn_outros = dn_al64 = 0;
  dn_bytes = dn_outros_b = 0;
  mm_walk(dn_walk, 0);
  puts_k("Dono ");
  put_u32(pid);
  puts_k(pid ? " " : " (kernel)");
  if (pid) put_dono(pid);
  puts_k(": ");
  put_u32(dn_n);
  puts_k(" blocos, ");
  put_u32((uint32_t)(dn_bytes >> 10));
  puts_k(" KB na arena baixa; ");
  put_u32(dn_al64);
  puts_k(" alinhados em 64 KB\n");
  /* do que ocupa mais para o que ocupa menos (12 tamanhos) */
  for (k = 0; k < 12; k++) {
    uint32_t best = DN_SZ;
    for (i = 0; i < DN_SZ; i++)
      if (dn_t[i].n && (best == DN_SZ || dn_t[i].bytes > dn_t[best].bytes)) best = i;
    if (best == DN_SZ) break;
    put_u32(dn_t[best].n);
    puts_k(" x ");
    put_u32(dn_t[best].size);
    puts_k(" B = ");
    put_u32((uint32_t)(dn_t[best].bytes >> 10));
    puts_k(" KB  ultimo ");
    put_hex((uint32_t)dn_t[best].last);
    puts_k(":");
    {
      const uint8_t* p = (const uint8_t*)(uintptr_t)dn_t[best].last + 16;
      for (j = 0; j < 16; j++) {
        putc(' ');
        put_hex8(p[j]);
      }
      puts_k("  ");
      for (j = 0; j < 32; j++) putc(p[j] >= 32 && p[j] < 127 ? (char)p[j] : '.');
    }
    puts_k("\n");
    dn_t[best].n = 0;
  }
  if (dn_outros) {
    puts_k("outros tamanhos: ");
    put_u32(dn_outros);
    puts_k(" blocos, ");
    put_u32((uint32_t)(dn_outros_b >> 10));
    puts_k(" KB\n");
  }
  return 0;
}

/* ---- resumo da memoria no log serial (KILL WINE, FREE RESUMO) ----
 * Uma linha com os totais (arena baixa, acima de 4 GB, heap do kernel, vmem)
 * e uma por dono, do que ocupa mais para o que ocupa menos. Vai para o
 * SERIAL.LOG: o que ficou preso depois de um KILL WINE sobrevive ao reboot.
 * Dono 0 = kernel e drivers (os "Buffers" do TOP; os blocos do vmem, a
 * memoria virtual dos EXEs do Windows, tambem sao do kernel). */
#define RS_SZ 96
#define RS_TOP 16
static struct {
  uint32_t owner, used, n1, n2;
  uint64_t b1, b2;       /* bytes na arena baixa / acima de 4 GB */
} rs_t[RS_SZ];
static uint32_t rs_resto_n;
static uint64_t rs_resto_b;
void vmem_stats(uint64_t* reserved, uint64_t* committed);   /* kernel/vmem.c */
void wine_pid_name(uint32_t pid, const char* path);

static void rs_walk(void* arg, int area, uint64_t addr, uint64_t size, int used, uint32_t owner) {
  uint32_t i;
  (void)arg;
  (void)addr;
  if (area == 0 || !used) return;
  for (i = 0; i < RS_SZ && rs_t[i].used; i++)
    if (rs_t[i].owner == owner) break;
  if (i == RS_SZ) {
    rs_resto_n++;
    rs_resto_b += size;
    return;
  }
  rs_t[i].used = 1;
  rs_t[i].owner = owner;
  if (area == 1) rs_t[i].n1++, rs_t[i].b1 += size;
  else rs_t[i].n2++, rs_t[i].b2 += size;
}

static void rs_dec(uint64_t v) {
  char num[16];
  uint32_to_string(v > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)v, num, (int)sizeof(num));
  serial_puts(num);
}

static void rs_dono(uint32_t owner) {
  char names[24][32];
  uint32_t pids[24];
  const char* nm = 0;
  int i, n;
  if (owner == 0) {
    serial_puts("kernel e drivers");
    return;
  }
  if (WINE_SHARED_IS(owner)) {
    serial_puts("WINE (memoria compartilhada)");
    return;
  }
  serial_puts("pid ");
  rs_dec(owner);
  n = win_task_list(names, pids, 24);
  for (i = 0; i < n && !nm; i++)
    if (pids[i] == owner) nm = names[i];
  if (!nm) {
    nm = mod_pid_name(owner);
    if (nm && strcmp(nm, "pid?") == 0) nm = 0;
  }
  serial_puts(" (");
  serial_puts(nm ? nm : "nao roda mais");
  serial_puts(")");
}

void mem_resumo_serial(const char* quando) {
  uint32_t total, used, free_b, largest, i, k;
  uint64_t ht = 0, hu = 0, hf = 0, hl = 0, vr = 0, vc = 0;
  for (i = 0; i < RS_SZ; i++) rs_t[i].used = rs_t[i].owner = rs_t[i].n1 = rs_t[i].n2 = 0, rs_t[i].b1 = rs_t[i].b2 = 0;
  rs_resto_n = 0;
  rs_resto_b = 0;
  serial_puts("[mem] ===== ");
  serial_puts(quando ? quando : "resumo");
  serial_puts(" =====\n[mem] arena baixa: livre ");
  um_stats(&total, &used, &free_b, &largest);
  rs_dec(free_b >> 20);
  serial_puts(" MB de ");
  rs_dec(total >> 20);
  serial_puts(", maior bloco ");
  rs_dec(largest >> 20);
  serial_puts(" MB | acima de 4 GB: livre ");
  hm_stats(&ht, &hu, &hf, &hl);
  rs_dec(hf >> 20);
  serial_puts(" MB de ");
  rs_dec(ht >> 20);
  serial_puts(", maior bloco ");
  rs_dec(hl >> 20);
  serial_puts(" MB | heap do kernel: usado ");
  mm_stats(&total, &used, &free_b, &largest);
  rs_dec(used >> 10);
  serial_puts(" KB de ");
  rs_dec(total >> 10);
  serial_puts("\n[mem] vmem (memoria virtual dos EXEs do Windows): reservado ");
  vmem_stats(&vr, &vc);
  rs_dec(vr >> 20);
  serial_puts(" MB, com RAM ");
  rs_dec(vc >> 20);
  serial_puts(" MB\n");
  mm_walk(rs_walk, 0);
  for (k = 0; k < RS_TOP; k++) {
    uint32_t best = RS_SZ;
    for (i = 0; i < RS_SZ; i++)
      if (rs_t[i].used == 1 && (best == RS_SZ || rs_t[i].b1 + rs_t[i].b2 > rs_t[best].b1 + rs_t[best].b2)) best = i;
    if (best == RS_SZ) break;
    serial_puts("[mem] ");
    rs_dono(rs_t[best].owner);
    serial_puts(": baixa ");
    rs_dec(rs_t[best].b1 >> 10);
    serial_puts(" KB em ");
    rs_dec(rs_t[best].n1);
    serial_puts(" blocos, acima de 4 GB ");
    rs_dec(rs_t[best].b2 >> 20);
    serial_puts(" MB em ");
    rs_dec(rs_t[best].n2);
    serial_puts(" blocos\n");
    rs_t[best].used = 2;
  }
  {
    uint32_t n = rs_resto_n ? 1u : 0u;
    uint64_t b = rs_resto_b;
    for (i = 0; i < RS_SZ; i++)
      if (rs_t[i].used == 1) n++, b += rs_t[i].b1 + rs_t[i].b2;
    if (n) {
      serial_puts("[mem] outros donos (");
      rs_dec(n);
      serial_puts(rs_resto_n ? " ou mais): " : "): ");
      rs_dec(b >> 10);
      serial_puts(" KB\n");
    }
  }
}

int cmd_free(int argc, char** argv) {
  if (argc > 1 && (strcmp(argv[1], "resumo") == 0 || strcmp(argv[1], "RESUMO") == 0)) {
    int serial_log_save(void);
    mem_resumo_serial("free resumo");
    (void)serial_log_save();
    puts_k("Resumo da memoria por dono gravado no log serial ([mem] no D:\\LOG\\SERIAL.LOG).\n");
    return 0;
  }
  if (argc > 1 && (strcmp(argv[1], "donos") == 0 || strcmp(argv[1], "DONOS") == 0)) {
    uint32_t pid = 0;
    const char* s = argc > 2 ? argv[2] : "0";
    while (*s >= '0' && *s <= '9') pid = pid * 10u + (uint32_t)(*s++ - '0');
    return donos(pid);
  }
  if (argc > 1 && (strcmp(argv[1], "blocos") == 0 || strcmp(argv[1], "BLOCOS") == 0)) {
    uint32_t t, u, f, big;
    blk_n = 0;
    mm_walk(blk_put, 0);
    if (blk_n > 60) {
      put_u32((uint32_t)(blk_n - 60));
      puts_k(" blocos a mais.\n");
    }
    um_stats(&t, &u, &f, &big);
    puts_k("Maior bloco livre ");
    put_u32(big >> 10);
    puts_k(" KB\n");
    return 0;
  }
  uint32_t total, used, free_b, largest;
  if (argc > 1 && (strcmp(argv[1], "velocidade") == 0 || strcmp(argv[1], "VELOCIDADE") == 0))
    return speed_test();
  if (argc > 1 && (strcmp(argv[1], "teste") == 0 || strcmp(argv[1], "TESTE") == 0))
    return high_test();
  mm_stats(&total, &used, &free_b, &largest);
  puts_k("Heap ");
  put_hex(mm_heap_start());
  puts_k("-");
  put_hex(mm_heap_end());
  puts_k("\n");
  if (!mm_ready()) {
    puts_k("Heap indisponivel: o kernel passou do inicio da area livre.\n");
    return 1;
  }
  puts_k("Total  ");
  put_u32(total);
  puts_k(" bytes\nUsado  ");
  put_u32(used);
  puts_k(" bytes\nLivre  ");
  put_u32(free_b);
  puts_k(" bytes\nMaior bloco livre  ");
  put_u32(largest);
  puts_k(" bytes\n");
  chk_show(0);
  if (um_ready()) {
    um_stats(&total, &used, &free_b, &largest);
    puts_k("\nHeap alto (programas) ");
    put_hex(um_start());
    puts_k("-");
    put_hex(um_end());
    puts_k("\nTotal  ");
    put_u32(total / 1024u);
    puts_k(" KB\nUsado  ");
    put_u32(used / 1024u);
    puts_k(" KB\nLivre  ");
    put_u32(free_b / 1024u);
    puts_k(" KB\n");
    chk_show(1);
  } else {
    puts_k("\nHeap alto indisponivel (pouca RAM).\n");
  }
  if (hm_ready()) {
    uint64_t t, u, f, big;
    uint32_t i;
    hm_stats(&t, &u, &f, &big);
    puts_k("\nAcima de 4 GB (kernel + programas 64 bits)\n");
    for (i = 0; i < hm_regions(); i++) {
      puts_k("  ");
      put_hex64(hm_region_start(i));
      puts_k("-");
      put_hex64(hm_region_end(i));
      puts_k("\n");
    }
    puts_k("Total  ");
    put_mb(t);
    puts_k("\nUsado  ");
    put_mb(u);
    puts_k("\nLivre  ");
    put_mb(f);
    {
      uint64_t q, uu, ram;
      hm_user_info(&q, &uu, &ram);
      puts_k("\nProgramas 64 bits (Firefox): ");
      put_mb(uu);
      puts_k(" de ");
      put_mb(q);
      puts_k(" (SET HIMEM=pct; RAM total ");
      put_mb(ram);
      puts_k(")");
    }
    puts_k("\n");
    for (i = 0; i < hm_regions(); i++) {
      if (hm_regions() > 1) {
        puts_k("Regiao ");
        put_u32(i);
        puts_k(": ");
      }
      chk_show(2 + (int)i);
    }
  }
  return 0;
}
