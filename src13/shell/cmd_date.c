/* cmd_date.c - DATE e TIME: mostram ou acertam o relogio (RTC).
 *
 *   date                 mostra a data          (date /t: o mesmo)
 *   date 05/12/2026      acerta (DD/MM/AAAA; tambem DD-MM-AAAA, DD.MM.AA
 *                        e AAAA-MM-DD)
 *   time                 mostra a hora          (time /t: o mesmo)
 *   time 14:30[:05]      acerta (HH:MM ou HH:MM:SS, 24 h)
 *
 * O RTC e o mesmo relogio que o resto do SODOS le (k_date/k_time), sem fuso. */
#include "shell.h"

int rtc_date(void);
int rtc_time(void);
int rtc_set_date(int y, int m, int d);
int rtc_set_time(int h, int m, int s);

static void put2(char* b, int* n, int v) {
  b[(*n)++] = (char)('0' + v / 10 % 10);
  b[(*n)++] = (char)('0' + v % 10);
}

static int is_show(int argc, char** argv) {
  return argc < 2 || ((argv[1][0] == '/' || argv[1][0] == '-') &&
                      (argv[1][1] == 't' || argv[1][1] == 'T') && !argv[1][2]);
}

static int is_help(int argc, char** argv) {
  return argc > 1 && argv[1][0] == '/' && argv[1][1] == '?';
}

/* Le ate 3 numeros separados por um dos caracteres de seps. Devolve quantos. */
static int read_nums(const char* p, const char* seps, int* v, int* digits) {
  int k = 0;
  while (k < 3) {
    int x = 0, nd = 0;
    while (*p >= '0' && *p <= '9' && nd < 5) {
      x = x * 10 + (*p++ - '0');
      nd++;
    }
    if (!nd) return -1;
    v[k] = x;
    digits[k] = nd;
    k++;
    if (!*p) return k;
    {
      const char* s = seps;
      while (*s && *s != *p) s++;
      if (!*s) return -1;
    }
    p++;
  }
  return *p ? -1 : k;
}

static int days_in(int y, int m) {
  static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
  return dm[m - 1];
}

static void show_date(void) {
  static const char* const wd[] = {"dom", "seg", "ter", "qua", "qui", "sex", "sab"};
  static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  char b[48];
  int n = 0, d = rtc_date(), y, m, dd, yy, w;
  const char* s;
  if (d <= 0) {
    puts_k("DATE: o relogio (RTC) nao deu uma data valida\n");
    return;
  }
  y = d / 10000;
  m = d / 100 % 100;
  dd = d % 100;
  yy = m < 3 ? y - 1 : y;
  w = (yy + yy / 4 - yy / 100 + yy / 400 + t[m - 1] + dd) % 7;
  for (s = "Data atual: "; *s; s++) b[n++] = *s;
  for (s = wd[w]; *s; s++) b[n++] = *s;
  b[n++] = ' ';
  put2(b, &n, dd);
  b[n++] = '/';
  put2(b, &n, m);
  b[n++] = '/';
  put2(b, &n, y / 100);
  put2(b, &n, y);
  b[n++] = '\n';
  b[n] = 0;
  puts_k(b);
}

static void show_time(void) {
  char b[32];
  int n = 0, t = rtc_time();
  const char* s;
  if (t < 0) {
    puts_k("TIME: o relogio (RTC) nao deu uma hora valida\n");
    return;
  }
  for (s = "Hora atual: "; *s; s++) b[n++] = *s;
  put2(b, &n, t / 10000);
  b[n++] = ':';
  put2(b, &n, t / 100 % 100);
  b[n++] = ':';
  put2(b, &n, t % 100);
  b[n++] = '\n';
  b[n] = 0;
  puts_k(b);
}

int cmd_date(int argc, char** argv) {
  int v[3], nd[3], y, m, d;
  if (is_help(argc, argv)) {
    puts_k("Uso: DATE            mostra a data\n"
           "     DATE DD/MM/AAAA acerta a data (tambem DD-MM-AAAA ou AAAA-MM-DD)\n");
    return 0;
  }
  if (is_show(argc, argv)) {
    show_date();
    return 0;
  }
  if (argc > 2 || read_nums(argv[1], "/-.", v, nd) != 3) {
    puts_k("DATE: data invalida. Use DD/MM/AAAA (ex.: date 05/12/2026)\n");
    return 1;
  }
  if (nd[0] == 4) {   /* AAAA-MM-DD */
    y = v[0];
    m = v[1];
    d = v[2];
  } else {
    d = v[0];
    m = v[1];
    y = v[2];
    if (nd[2] <= 2) y += 2000;
  }
  if (m < 1 || m > 12 || d < 1 || y < 1900 || y > 2199 || d > days_in(y, m)) {
    puts_k("DATE: data invalida. Use DD/MM/AAAA (ex.: date 05/12/2026)\n");
    return 1;
  }
  if (rtc_set_date(y, m, d) != 0) {
    puts_k("DATE: o relogio deste PC nao guarda esse seculo\n");
    return 1;
  }
  show_date();
  return 0;
}

int cmd_time(int argc, char** argv) {
  int v[3] = {0, 0, 0}, nd[3], k;
  if (is_help(argc, argv)) {
    puts_k("Uso: TIME            mostra a hora\n"
           "     TIME HH:MM[:SS] acerta a hora (24 h)\n");
    return 0;
  }
  if (is_show(argc, argv)) {
    show_time();
    return 0;
  }
  k = argc > 2 ? -1 : read_nums(argv[1], ":.", v, nd);
  if (k < 2 || v[0] > 23 || v[1] > 59 || v[2] > 59) {
    puts_k("TIME: hora invalida. Use HH:MM ou HH:MM:SS (ex.: time 14:30)\n");
    return 1;
  }
  if (k == 2) v[2] = 0;
  rtc_set_time(v[0], v[1], v[2]);
  show_time();
  return 0;
}
