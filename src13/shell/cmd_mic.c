#include "shell.h"
#include "mic.h"
#include "mm.h"

/* MIC                 estado: ligado ou nao, aparelho, gravando, nivel
 * MIC /L              lista os microfones (o * e o de SET MIC=n)
 * MIC TESTE [s]       grava s segundos (3) e mostra o nivel a cada 1/4 s
 * MIC VOL [0..100]    le ou muda o volume do microfone
 * Ligar e desligar e com SET MIC=1 / SET MIC=0 (docs/MIC.md). */

static int same(const char* a, const char* b) {
  while (*a && *b) {
    char x = *a++, y = *b++;
    if (x >= 'a' && x <= 'z') x = (char)(x - 32);
    if (y >= 'a' && y <= 'z') y = (char)(y - 32);
    if (x != y) return 0;
  }
  return *a == 0 && *b == 0;
}

static int num(const char* s, int def) {
  int v = 0, any = 0;
  while (s && *s >= '0' && *s <= '9') {
    v = v * 10 + (*s++ - '0');
    any = 1;
    if (v > 100000) break;
  }
  return any ? v : def;
}

static void put_num(int v) {
  char t[12];
  int i = 0;
  if (v < 0) {
    putc('-');
    v = -v;
  }
  do t[i++] = (char)('0' + v % 10); while ((v /= 10) && i < 11);
  while (i) putc(t[--i]);
}

static const char* open_err(int r) {
  switch (r) {
    case -2: return "outro programa esta com o microfone";
    case -3: return "o aparelho recusou (veja D:\\LOG\\SERIAL.LOG, linhas [xhci] microfone)";
    case -4: return "MIC desligado: SET MIC=1";
    case -5: return "nenhum microfone (MIC /L)";
  }
  return "erro";
}

#define TRATE 16000
#define TSTEP (TRATE / 4)

static int teste(int secs) {
  int16_t* b;
  int r, i, got = 0, k, pk, total = 0;
  if (secs < 1) secs = 1;
  if (secs > 30) secs = 30;
  r = k_mic_open(TRATE, 1, 16);
  if (r != 0) {
    puts_k("Sem microfone: ");
    puts_k(open_err(r));
    puts_k("\n");
    return 1;
  }
  b = (int16_t*)umalloc_owned(TSTEP * 2, 0);
  if (!b) {
    k_mic_close();
    return 1;
  }
  puts_k("Fale no microfone... (nivel a cada 1/4 s)\n");
  for (i = 0; i < secs * 4; i++) {
    int n = 0;
    pk = 0;
    while (n < TSTEP) {
      got = mic_read(b, (TSTEP - n) * 2, 1000);
      if (got <= 0) break;
      for (k = 0; k < got / 2; k++) {
        int v = b[k] < 0 ? -b[k] : b[k];
        if (v > pk) pk = v;
      }
      n += got / 2;
    }
    total += n;
    if (n < TSTEP) {
      puts_k(got < 0 ? "O microfone parou.\n" : "Nada chegou do microfone em 1 s.\n");
      break;
    }
    pk = pk * 100 / 32768;
    put_num(pk);
    puts_k("%\t|");
    for (k = 0; k < pk / 2; k++) putc('#');
    puts_k("\n");
  }
  k_mic_close();
  ufree(b);
  puts_k("Amostras: ");
  put_num(total);
  puts_k(" (esperado ");
  put_num(secs * TRATE);
  puts_k(")\n");
  return 0;
}

int cmd_mic(int argc, char** argv) {
  char* out;
  int list = 0;
  if (argc >= 2 && (same(argv[1], "teste") || same(argv[1], "test")))
    return teste(num(argc >= 3 ? argv[2] : 0, 3));
  if (argc >= 2 && (same(argv[1], "vol") || same(argv[1], "volume"))) {
    int v = k_mic_volume(argc >= 3 ? num(argv[2], -1) : -1);
    if (v < 0) {
      puts_k("Sem volume: MIC desligado, ninguem gravando, ou o aparelho nao tem controle de volume.\n");
      return 1;
    }
    puts_k("Volume do microfone ");
    put_num(v);
    puts_k("%\n");
    return 0;
  }
  if (argc >= 2 && (same(argv[1], "/l") || same(argv[1], "-l") || same(argv[1], "lista") || same(argv[1], "list")))
    list = 1;
  else if (argc >= 2) {
    puts_k("Uso: MIC | MIC /L | MIC TESTE [s] | MIC VOL [0..100]\n"
           "Liga: SET MIC=1 (o 1o de MIC /L; SET MIC=2 o 2o...)   Desliga: SET MIC=0\n");
    return 1;
  }
  out = (char*)umalloc_owned(4096, 0);
  if (!out) return 1;
  k_mic_info(out, 4096, list);
  puts_k(out);
  ufree(out);
  return 0;
}
