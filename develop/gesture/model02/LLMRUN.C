/* llmrun.c - LLMRUN.EXE: roda o LLAMA.EXE com um pedido em arquivo e grava a
 * resposta em outro. O MODEL02 abre este programa num Command proprio (pelo
 * "command" do WIN) para a janela dele continuar viva enquanto o modelo pensa.
 *
 *   LLMRUN pedido.txt resposta.txt
 *
 * pedido.txt: 1a linha = caminho do modelo (.GGU), 2a = mensagem de sistema,
 * o resto = a pergunta. A resposta vai primeiro para resposta.tmp e depois e
 * renomeada (quem espera nunca le um arquivo pela metade). Linhas do LLAMA
 * que nao sao a resposta ("carregando", "modelo:", "[N tokens...]") vao para
 * o fim, depois de uma linha "--". O LLAMA e procurado em D:\SODOS\BIN e no
 * PATH. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>

#define OUT_MAX 32768

static char* read_all(const char* path) {
  FILE* f = fopen(path, "rb");
  long n;
  char* s;
  if (!f) return 0;
  fseek(f, 0, SEEK_END);
  n = ftell(f);
  fseek(f, 0, SEEK_SET);
  s = (char*)malloc((size_t)n + 1);
  if (!s) {
    fclose(f);
    return 0;
  }
  n = (long)fread(s, 1, (size_t)n, f);
  s[n] = 0;
  fclose(f);
  return s;
}

/* corta a primeira linha de *p (sem \r\n) e avanca *p */
static char* take_line(char** p) {
  char* s = *p;
  char* e = s;
  while (*e && *e != '\n') e++;
  if (*e) {
    *e = 0;
    *p = e + 1;
  } else {
    *p = e;
  }
  if (e > s && e[-1] == '\r') e[-1] = 0;
  return s;
}

/* troca aspas e quebras de linha: o LLAMA junta argumentos que comecam com " */
static void clean_arg(char* s) {
  for (; *s; s++) {
    if (*s == '"') *s = '\'';
    if (*s == '\r') *s = ' ';
  }
}

static int starts(const char* s, const char* p) { return strncmp(s, p, strlen(p)) == 0; }

int main(int argc, char** argv) {
  char *req, *p, *model, *sys, *ask, *out, *ans, *info;
  char* av[16];
  unsigned long long av64[17];
  char tmp[260];
  const char* exe = "D:\\SODOS\\BIN\\LLAMA.EXE";
  int n = 0, len = 0, rc, i, na = 0, ni = 0;
  unsigned t0 = k_ms();
  FILE* f;
  /* Pelo k_win_launch_arg (MODEL02) a linha pode chegar num argumento so:
   * separa no espaco. Sem argumentos: os arquivos padrao do MODEL02. */
  if (argc == 2 && strchr(argv[1], ' ')) {
    static char* av2[5];
    char* s = argv[1];
    av2[0] = argv[0];
    argc = 1;
    while (*s && argc < 4) {
      while (*s == ' ') *s++ = 0;
      if (!*s) break;
      av2[argc++] = s;
      while (*s && *s != ' ') s++;
    }
    av2[argc] = 0;
    argv = av2;
  }
  if (argc < 2 || argv[1][0] == 0) {
    static char* av3[4];
    av3[0] = argv[0];
    av3[1] = "D:\\TEMP\\MODEL02\\PED.TXT";
    av3[2] = "D:\\TEMP\\MODEL02\\RESP.TXT";
    av3[3] = 0;
    argv = av3;
    argc = 3;
  }
  if (argc < 3) {
    printf("uso: LLMRUN pedido.txt resposta.txt\n");
    return 1;
  }
  req = read_all(argv[1]);
  if (!req) {
    printf("LLMRUN: nao li %s\n", argv[1]);
    return 1;
  }
  p = req;
  model = take_line(&p);
  sys = take_line(&p);
  ask = p;
  clean_arg(sys);
  clean_arg(ask);
  f = fopen(exe, "rb");
  if (f) fclose(f);
  else exe = "LLAMA.EXE";
  if (argc >= 4) exe = argv[3]; /* outro EXE no lugar do LLAMA (teste) */
  av[n++] = "LLAMA";
  av[n++] = model;
  av[n++] = "-t";
  av[n++] = "0.2";
  av[n++] = "-n";
  av[n++] = "60"; /* MODEL02: resposta curta */
  av[n++] = "-c";
  av[n++] = "512";
  av[n++] = "-sys";
  av[n++] = sys;
  av[n++] = "-p";
  av[n++] = ask;
  out = (char*)malloc(OUT_MAX);
  ans = (char*)malloc(OUT_MAX);
  info = (char*)malloc(OUT_MAX);
  if (!out || !ans || !info) return 1;
  printf("LLMRUN: perguntando ao modelo %s ...\n", model);
  out[0] = 0;
  /* O k_exec_capture le o argv com ponteiros de 8 bytes (ABI do gcc); no cc
   * do SODOS um char* tem 4. Com o av[] direto o kernel caiu (#GP em
   * kernel+0x8D73D, 28/11). O k_exec, ao contrario, quer 4 bytes. */
  for (i = 0; i < n; i++) av64[i] = (unsigned long long)(unsigned)av[i];
  av64[n] = 0;
  rc = k_exec_capture(exe, n, (char**)av64, out, OUT_MAX, &len);
  /* separa a resposta das linhas de servico do LLAMA */
  p = out;
  ans[0] = info[0] = 0;
  while (*p) {
    char* line = take_line(&p);
    int l = (int)strlen(line);
    int is_info = starts(line, "carregando ") || starts(line, "modelo: ") || starts(line, "llama: ") ||
                  (line[0] == '[' && strstr(line, "tok/s"));
    char* dst = is_info ? info : ans;
    int* k = is_info ? &ni : &na;
    if (*k + l + 2 >= OUT_MAX) continue;
    if (!is_info && na == 0 && l == 0) continue; /* linhas vazias no comeco */
    memcpy(dst + *k, line, (size_t)l);
    *k += l;
    dst[(*k)++] = '\n';
    dst[*k] = 0;
  }
  while (na > 0 && (ans[na - 1] == '\n' || ans[na - 1] == ' ')) ans[--na] = 0;
  snprintf(tmp, sizeof tmp, "%s", argv[2]);
  i = (int)strlen(tmp);
  if (i > 4 && tmp[i - 4] == '.') strcpy(tmp + i - 4, ".TMP");
  else strcat(tmp, ".TMP");
  f = fopen(tmp, "wb");
  if (!f) {
    printf("LLMRUN: nao gravei %s\n", tmp);
    return 1;
  }
  if (rc != 0 && na == 0) fprintf(f, "(o LLAMA falhou: codigo %d %s)\n", rc, k_last_error() ? k_last_error() : "");
  else fprintf(f, "%s\n", ans);
  fprintf(f, "--\n%s[LLMRUN %u ms, codigo %d]\n", info, k_ms() - t0, rc);
  fclose(f);
  remove(argv[2]);
  if (rename(tmp, argv[2]) != 0) printf("LLMRUN: nao renomeei %s\n", tmp);
  printf("LLMRUN: pronto em %u ms\n", k_ms() - t0);
  return 0;
}
