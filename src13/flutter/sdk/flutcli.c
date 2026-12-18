/* flutcli.c - o comando "flutter" do SODOS (D:\FLUTTER\FLUTTER.EXE), na
 * pasta de um projeto Flutter (a que tem o pubspec.yaml):
 *
 *   FLUTTER pub get            pacotes do pub, remendos e registrant
 *   FLUTTER build [-t arq]     compila o app (lib/main.dart por padrao)
 *   FLUTTER run [-d sodos] [-t arq] [/SW] [--verbose]  compila e abre o app numa janela do WIN
 *   FLUTTER build web / run -d chrome / run -d web-server   o app para a web
 *   FLUTTER devices            sodos, chrome e web-server
 *   FLUTTER doctor             confere o SDK, a VM e o projeto
 *   FLUTTER version            versoes e pastas
 *
 * Antes de cada comando, o que ele precisa do SDK e conferido (g_partes) e o
 * que falta aparece com o que fazer. Na VM, o prepara-app.sh chama o
 * scripts/ambiente.sh, que refaz o que a VM perde a cada boot (o disco do
 * Linux em /mnt/linux, os links do /root, o PyYAML) e diz o que nao deu. O
 * build e o run sem pub get antes fazem o pub get completo sozinhos.
 *
 * Instalado em D:\FLUTTER e em D:\FLUTTER.EXE (stage-sdk.sh instala; a raiz
 * do D: entra na busca de comandos, como o GIT.EXE e o CC.EXE), o "flutter"
 * do prompt acha este sem PATH. Opcoes do flutter_tools que nao
 * valem aqui (--release, --debug...) sao ignoradas: o app e sempre AOT.
 *
 * O "pub get" nao roda no SODOS (sem o flutter_tools): vai para a VM do WSL
 * (WSL exec, precisa de SET WSL=1), que roda o D:\FLUTTER\scripts\
 * prepara-app.sh com o Flutter do checkout da VM e grava o resultado em
 * D:\FLUTTER\BUILD\<nome>: o app, os pacotes (pkg\) e o package_config.json.
 * O "build" copia de novo so o codigo do app e dos pacotes path: (o mesmo
 * script, --fontes: rapido, sem o pub get) e roda o D:\FLUTTER\FLUTC.BAT no
 * SODOS; o app compilado fica em D:\FLUTTER\BUILD\<nome>\APP. O "run" abre
 * esse APP com o D:\FLUTTER\BIN\FLUTTER.EXE (o runner) e espera ele fechar.
 *
 * Remendos do proprio app para o SODOS (o projeto nao e alterado): o
 * overrides.yaml (vira o pubspec_overrides.yaml: versoes que resolvem com o
 * Flutter 3.47) e o hook.sh (roda na copia do app, na VM) vem da pasta
 * <projeto>\sodos\ ou, sem ela, de D:\FLUTTER\apps\<nome>\.
 *
 * flutter/README.md, secao "O comando flutter". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <so.h>

#define N 600

static char g_proj[N];  /* D:\X\Y */
static char g_projl[N]; /* /d/X/Y (para a VM) */
static char g_nome[100];
static char g_saida[N]; /* D:\FLUTTER\BUILD\<nome> */

/* D:\X\Y -> /d/X/Y */
static void para_vm(const char* dos, char* out) {
  int i = 0, o = 0;
  if (dos[0] && dos[1] == ':') {
    char l = dos[0];
    if (l >= 'A' && l <= 'Z') l = (char)(l - 'A' + 'a');
    out[o++] = '/';
    out[o++] = l;
    i = 2;
  }
  for (; dos[i] && o < N - 1; i++) out[o++] = dos[i] == '\\' ? '/' : dos[i];
  if (o > 2 && out[o - 1] == '/') o--;
  out[o] = 0;
}

static int existe(const char* p) {
  FILE* f = fopen(p, "rb");
  if (!f) return 0;
  fclose(f);
  return 1;
}

/* --verbose / -v: a VM mostra os comandos do prepara-app (set -x) e o runner
 * grava cada mensagem dos canais (FLUTTER.EXE /V) na tela e no FLUTTER.LOG */
static int g_verbose = 0;

static int roda(const char* linha) {
  int rc;
  printf("FLUTTER> %s\n", linha);
  rc = __so_shell(linha);
  if (rc) printf("FLUTTER: falhou (codigo %d)\n", rc);
  return rc;
}

/* ---- o que o comando precisa ---------------------------------------------
 * Cada parte do SDK com o que fazer se ela falta. O "doctor" mostra todas;
 * pub get, build e run conferem as suas antes de comecar e dizem o que falta,
 * em vez de parar no meio com um erro de arquivo. */

#define P_VM 1     /* pub get (prepara-app na VM) */
#define P_BUILD 2  /* compilar no SODOS (FLUTC) */
#define P_RUN 4    /* abrir o app (runner) */
#define P_WEB 8    /* build web / run -d chrome */
#define P_AVISO 16 /* nao impede nada: so avisa */

static const struct {
  const char* arq;
  int uso;
  const char* falta;
} g_partes[] = {
    {"D:\\WSL.EXE", P_VM | P_WEB, "a VM do WSL (o pub get roda nela): instale o WSL.EXE do SODOS"},
    {"D:\\FLUTTER\\scripts\\prepara-app.sh", P_VM | P_WEB, "rode src13/flutter/scripts/stage-sdk.sh instala na VM"},
    {"D:\\FLUTTER\\scripts\\pacotes.py", P_VM | P_WEB, "rode src13/flutter/scripts/stage-sdk.sh instala na VM"},
    {"D:\\FLUTTER\\scripts\\ambiente.sh", P_VM | P_WEB, "rode src13/flutter/scripts/stage-sdk.sh instala na VM"},
    {"D:\\FLUTTER\\FLUTC.BAT", P_BUILD, "rode src13/flutter/scripts/stage-sdk.sh instala na VM"},
    {"D:\\FLUTTER\\package_config.json", P_BUILD, "rode src13/flutter/scripts/stage-sdk.sh instala na VM"},
    {"D:\\FLUTTER\\BIN\\GENSNAP.EXE", P_BUILD, "o gen_snapshot do engine: src13/flutter/scripts/build-engine.sh e stage-sdk.sh"},
    {"D:\\FLUTTER\\BIN\\snapshots\\frontend_server_aot.dart.snapshot", P_BUILD,
     "o frontend_server: src13/flutter/scripts/stage-sdk.sh instala"},
    {"D:\\FLUTTER\\lib\\flutter_patched_sdk", P_BUILD, "o SDK do Dart para o Flutter: src13/flutter/scripts/stage-sdk.sh instala"},
    {"D:\\DART\\DARTAOT.EXE", P_BUILD, "o Dart do SODOS (D:\\DART\\DARTC.BAT monta, etapa F1)"},
    {"D:\\DART\\GENSNAP.EXE", P_BUILD, "o Dart do SODOS (D:\\DART\\DARTC.BAT monta, etapa F1)"},
    {"D:\\FLUTTER\\BIN\\FLUTTER.EXE", P_RUN, "o runner (src13/flutter/runner): src13/flutter/scripts/stage-sdk.sh instala"},
    {"D:\\SODOS\\CACERT.PEM", P_RUN | P_AVISO, "sem ele o app nao abre conexoes HTTPS"},
    {"D:\\FLUTTER\\BIN\\WEBSRV.EXE", P_WEB, "o servidor da web: src13/flutter/scripts/stage-sdk.sh instala"},
    {"D:\\RODACHROME.BAT", P_WEB | P_AVISO, "o Chrome do SODOS (INSTCHRM.EXE): sem ele, run -d chrome so serve o site"},
};

/* arquivo ou pasta */
static int ha(const char* p) {
  struct k_direntl e;
  return existe(p) || k_dir_entry(p, &e) == 0;
}

/* confere as partes de "uso"; com mostra, lista todas (doctor). Devolve
 * quantas faltam (avisos nao contam). */
static int confere(int uso, int mostra) {
  int i, faltam = 0;
  for (i = 0; i < (int)(sizeof g_partes / sizeof g_partes[0]); i++) {
    if (!(g_partes[i].uso & uso)) continue;
    if (ha(g_partes[i].arq)) {
      if (mostra) printf("  ok         %s\n", g_partes[i].arq);
      continue;
    }
    if (g_partes[i].uso & P_AVISO) {
      if (mostra) printf("  aviso      %s: %s\n", g_partes[i].arq, g_partes[i].falta);
      continue;
    }
    printf("  FALTA      %s: %s\n", g_partes[i].arq, g_partes[i].falta);
    faltam++;
  }
  if (uso & (P_VM | P_WEB)) {
    char v[16];
    if (k_getenv("WSL", v, sizeof v) < 0 || strcmp(v, "1")) {
      if (mostra || !faltam)
        printf("  aviso      SET WSL nao e 1: se a VM nao responder, ligue o servico (SET WSL=1 no AUTOEXEC.BAT)\n");
    } else if (mostra) {
      printf("  ok         SET WSL=1\n");
    }
  }
  return faltam;
}

/* antes de pub get / build / run: para com a lista do que falta */
static int pronto(int uso) {
  if (confere(uso, 0) == 0) return 1;
  printf("FLUTTER: falta parte do SDK do Flutter (acima); FLUTTER doctor confere tudo\n");
  return 0;
}

/* a VM respondeu com erro: o ambiente.sh ja disse o que falta, se rodou;
 * se nem a VM subiu, nada apareceu */
static void dica_vm(void) {
  printf("FLUTTER: o erro esta nas linhas da VM acima (\"prepara-app: ...\" diz onde parou).\n"
         "  Se a VM nao escreveu nada, ela nao respondeu: confira SET WSL=1 e o D:\\WSL.EXE status.\n"
         "  FLUTTER doctor confere o SODOS e a VM.\n");
}

/* name: do pubspec.yaml da pasta atual */
static int le_projeto(void) {
  FILE* f;
  char l[300];
  k_pwd(g_proj, N);
  if (!existe("pubspec.yaml")) {
    printf("FLUTTER: sem pubspec.yaml em %s (rode na pasta do projeto)\n", g_proj);
    return 0;
  }
  f = fopen("pubspec.yaml", "rb");
  g_nome[0] = 0;
  while (f && fgets(l, sizeof l, f)) {
    if (!strncmp(l, "name:", 5)) {
      char* p = l + 5;
      int k = 0;
      while (*p == ' ' || *p == '\t' || *p == '\'' || *p == '"') p++;
      while (k < (int)sizeof g_nome - 1 &&
             ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_'))
        g_nome[k++] = *p++;
      g_nome[k] = 0;
      break;
    }
  }
  if (f) fclose(f);
  if (!g_nome[0]) {
    printf("FLUTTER: o pubspec.yaml nao tem name:\n");
    return 0;
  }
  para_vm(g_proj, g_projl);
  snprintf(g_saida, N, "D:\\FLUTTER\\BUILD\\%s", g_nome);
  return 1;
}

/* <projeto>\sodos\<arq> ou D:\FLUTTER\apps\<nome>\<arq>, no estilo /d/...
 * (para a VM); "" se nao ha. */
static void remendo(const char* arq, char* out) {
  char p[N];
  snprintf(p, N, "%s\\sodos\\%s", g_proj, arq);
  if (!existe(p)) snprintf(p, N, "D:\\FLUTTER\\apps\\%s\\%s", g_nome, arq);
  if (!existe(p)) {
    out[0] = 0;
    return;
  }
  para_vm(p, out);
}

static int prepara(int fontes) {
  char ovr[N], hook[N], saidal[N], linha[4 * N];
  remendo("overrides.yaml", ovr);
  remendo("hook.sh", hook);
  para_vm(g_saida, saidal);
  int rc;
  if (!pronto(P_VM)) return 1;
  if (ovr[0]) printf("FLUTTER: overrides %s\n", ovr);
  if (hook[0]) printf("FLUTTER: hook %s\n", hook);
  snprintf(linha, sizeof linha, "D:\\WSL.EXE exec %sbash /d/FLUTTER/scripts/prepara-app.sh %s%s %s %s %s",
           g_verbose ? "env SODOS_VERBOSE=1 " : "", fontes ? "--fontes " : "", g_projl, saidal,
           ovr[0] ? ovr : "-", hook);
  rc = roda(linha);
  if (rc) dica_vm();
  return rc;
}

/* -t lib/x.dart -> package:<nome>/x.dart */
static void alvo(int argc, char** argv, char* out) {
  const char* t = "lib/main.dart";
  int i;
  char b[N];
  int k = 0;
  for (i = 2; i < argc - 1; i++)
    if (!strcmp(argv[i], "-t") || !strcmp(argv[i], "--target")) t = argv[i + 1];
  for (; *t && k < N - 1; t++) b[k++] = *t == '\\' ? '/' : *t;
  b[k] = 0;
  snprintf(out, N, "package:%s/%s", g_nome, !strncmp(b, "lib/", 4) ? b + 4 : b);
}

/* --dart-define=K=V / --dart-define K=V (o bool.fromEnvironment do app): vao
 * como -DK=V ao frontend, nos argumentos 4 a 9 do FLUTC.BAT (ate 6) */
static void defines(int argc, char** argv, char* out, int max) {
  int i, n = 0;
  out[0] = 0;
  for (i = 2; i < argc; i++) {
    const char* d = 0;
    if (!strncmp(argv[i], "--dart-define=", 14)) d = argv[i] + 14;
    else if (!strcmp(argv[i], "--dart-define") && i + 1 < argc) d = argv[++i];
    if (!d || !*d) continue;
    if (n == 6) {
      printf("FLUTTER: mais de 6 --dart-define; o %s ficou de fora\n", d);
      continue;
    }
    snprintf(out + strlen(out), max - strlen(out), " -D%s", d);
    n++;
  }
  if (n) printf("FLUTTER: dart-define:%s\n", out);
}

static int build(int argc, char** argv) {
  char pc[N], linha[3 * N], pkg[N], defs[N];
  int rc;
  if (!pronto(P_BUILD)) return 1;
  snprintf(pc, N, "%s\\package_config.json", g_saida);
  rc = prepara(existe(pc) ? 1 : 0);
  if (rc) return rc;
  alvo(argc, argv, pkg);
  if (k_chdir(g_saida) != 0) {
    printf("FLUTTER: nao entrou em %s\n", g_saida);
    return 1;
  }
  defines(argc, argv, defs, N);
  snprintf(linha, sizeof linha, "D:\\FLUTTER\\FLUTC.BAT %s APP package_config.json%s", pkg, defs);
  rc = roda(linha);
  k_chdir(g_proj);
  return rc;
}

/* ---- web (-d chrome, -d web-server, build web) ---------------------------
 * O site e compilado na VM pelo Flutter oficial (prepara-app.sh --web) em
 * D:\FLUTTER\BUILD\<nome>\WEB e servido no SODOS pelo D:\FLUTTER\BIN\
 * WEBSRV.EXE (sdk/websrv.c), numa janela de Command propria que fica no ar
 * ate ser fechada. O servidor e um EXE do Windows: o kernel so tem soquete
 * cliente, e o listen/accept do WINE.DLL (a tabela WINELB) so e visto por
 * programas do WINE, como o Chrome. Os overrides da web vem do
 * overrides-web.yaml, se o app tem (senao, do overrides.yaml). */

static int g_porta = 8080;

static int prepara_web(int argc, char** argv) {
  char ovr[N], hook[N], saidal[N], linha[4 * N], t[N];
  const char* alvo_web = "lib/main.dart";
  int i, k = 0;
  for (i = 2; i < argc - 1; i++)
    if (!strcmp(argv[i], "-t") || !strcmp(argv[i], "--target")) alvo_web = argv[i + 1];
  for (; *alvo_web && k < N - 1; alvo_web++) t[k++] = *alvo_web == '\\' ? '/' : *alvo_web;
  t[k] = 0;
  remendo("overrides-web.yaml", ovr);
  if (!ovr[0]) remendo("overrides.yaml", ovr);
  remendo("hook.sh", hook);
  para_vm(g_saida, saidal);
  if (!pronto(P_WEB)) return 1;
  if (ovr[0]) printf("FLUTTER: overrides %s\n", ovr);
  snprintf(linha, sizeof linha,
           "D:\\WSL.EXE exec env WEB_ALVO=%s bash /d/FLUTTER/scripts/prepara-app.sh --web %s %s %s %s", t,
           g_projl, saidal, ovr[0] ? ovr : "-", hook);
  i = roda(linha);
  if (i) dica_vm();
  return i;
}

/* o servidor numa janela de Command propria (WEBSRV.BAT liga o WINE=1). Se
 * ja ha um na porta, de um run anterior, o novo avisa e sai, e o antigo serve
 * a mesma pasta, ja atualizada. */
static int serve(void) {
  char linha[2 * N];
  if (!existe("D:\\FLUTTER\\BIN\\WEBSRV.EXE")) {
    printf("FLUTTER: falta o D:\\FLUTTER\\BIN\\WEBSRV.EXE (flutter/scripts/stage-sdk.sh instala)\n");
    return 1;
  }
  snprintf(linha, sizeof linha, "command D:\\FLUTTER\\BIN\\WEBSRV.BAT %s\\WEB %d", g_saida, g_porta);
  return roda(linha);
}

/* Abre o Chrome do SODOS na pagina: o D:\RODACHROME.BAT (INSTCHRM.EXE) com o
 * endereco no fim do WINE_ARGS3, num BAT temporario (o WIN nao repassa
 * argumentos ao EXE; o WINE.DLL le os WINE_ARGS). */
static int abre_chrome(const char* url) {
  FILE *e = fopen("D:\\RODACHROME.BAT", "rb"), *s;
  char l[1200];
  int achou = 0;
  if (!e) {
    printf("FLUTTER: sem o D:\\RODACHROME.BAT (o Chrome do SODOS: INSTCHRM.EXE); abra %s em outro navegador\n", url);
    return 1;
  }
  s = fopen("D:\\TEMP\\FLUTCHRM.BAT", "wb");
  if (!s) {
    fclose(e);
    printf("FLUTTER: nao gravou D:\\TEMP\\FLUTCHRM.BAT\n");
    return 1;
  }
  while (fgets(l, sizeof l, e)) {
    int n = (int)strlen(l);
    while (n > 0 && (l[n - 1] == '\n' || l[n - 1] == '\r')) l[--n] = 0;
    if (!strncasecmp(l, "SET WINE_ARGS3=", 15)) {
      fprintf(s, "%s %s\r\n", l, url);
      achou = 1;
    } else if (!achou && !strncasecmp(l, "WIN ", 4)) {
      fprintf(s, "SET WINE_ARGS3=%s\r\n%s\r\n", url, l);
      achou = 1;
    } else if (!strncasecmp(l, "CALL D:\\RODACHROME.BAT", 22)) {
      fprintf(s, "CALL D:\\TEMP\\FLUTCHRM.BAT\r\n");
    } else {
      fprintf(s, "%s\r\n", l);
    }
  }
  fclose(e);
  fclose(s);
  return roda("D:\\TEMP\\FLUTCHRM.BAT"); /* CALL so vale dentro de um BAT */
}

/* ---- dispositivos -------------------------------------------------------- */

#define DEV_SODOS 0
#define DEV_CHROME 1
#define DEV_WEBSERVER 2

/* -d X / --device-id X / -d=X, com prefixo como no flutter_tools ("web" =
 * web-server). -1 = nao existe. */
static int dispositivo(int argc, char** argv) {
  int i, dev = DEV_SODOS;
  for (i = 2; i < argc; i++) {
    const char* d = 0;
    size_t n;
    if ((!strcmp(argv[i], "-d") || !strcmp(argv[i], "--device-id")) && i + 1 < argc) d = argv[i + 1];
    else if (!strncmp(argv[i], "-d=", 3)) d = argv[i] + 3;
    else if (!strncmp(argv[i], "--device-id=", 12)) d = argv[i] + 12;
    if (!d) continue;
    n = strlen(d);
    if (n && !strncasecmp(d, "sodos-x64", n)) dev = DEV_SODOS;
    else if (n && !strncasecmp(d, "chrome", n)) dev = DEV_CHROME;
    else if (n && !strncasecmp(d, "web-server", n)) dev = DEV_WEBSERVER;
    else {
      printf("FLUTTER: dispositivo %s nao existe aqui (FLUTTER devices: sodos, chrome, web-server)\n", d);
      return -1;
    }
  }
  for (i = 2; i < argc; i++) {
    if (!strncmp(argv[i], "--web-port=", 11)) g_porta = atoi(argv[i] + 11);
    else if (!strcmp(argv[i], "--web-port") && i + 1 < argc) g_porta = atoi(argv[i + 1]);
  }
  if (g_porta <= 0 || g_porta > 65535) g_porta = 8080;
  return dev;
}

static int run(int argc, char** argv, int dev) {
  char linha[2 * N];
  int i, sw = 0, rc;
  if (dev != DEV_SODOS) {
    char url[100];
    rc = prepara_web(argc, argv);
    if (rc) return rc;
    rc = serve();
    if (rc) return rc;
    snprintf(url, sizeof url, "http://127.0.0.1:%d/", g_porta);
    if (dev == DEV_WEBSERVER) {
      printf("FLUTTER: o app esta em %s, para navegadores do WINE (o Chrome); o Firefox nativo nao\n"
             "alcanca o TCP local do WINE. Feche a janela do WEBSRV para parar.\n", url);
      return 0;
    }
    printf("FLUTTER: abrindo %s no Chrome\n", url);
    return abre_chrome(url);
  }
  if (!pronto(P_RUN)) return 1;
  rc = build(argc, argv);
  if (rc) return rc;
  for (i = 2; i < argc; i++)
    if (!strcmp(argv[i], "/SW") || !strcmp(argv[i], "/sw")) sw = 1;
  snprintf(linha, sizeof linha, "D:\\FLUTTER\\BIN\\FLUTTER.EXE %s%s\\APP%s", g_verbose ? "/V " : "",
           g_saida, sw ? " /SW" : "");
  if (g_verbose)
    printf("FLUTTER: verbose: as mensagens dos canais vao para a tela e para %s\\APP\\FLUTTER.LOG\n"
           "(\"canal <-\" = do app, \"canal ->\" = do runner); os erros do Dart sem catch\n"
           "(\"Unhandled Exception\") saem so nesta janela\n", g_saida);
  return roda(linha);
}

/* FLUTTER doctor: o SDK no SODOS, a VM (o ambiente.sh conserta o que da:
 * monta o disco do Linux, refaz os links, instala o PyYAML) e, na pasta de um
 * projeto, em que pe ele esta. */
static int doctor(void) {
  int faltam, rc;
  char p[N];
  printf("SDK no SODOS:\n");
  faltam = confere(P_VM | P_BUILD | P_RUN | P_WEB, 1);
  printf("VM do WSL (pub get):\n");
  if (ha("D:\\WSL.EXE") && ha("D:\\FLUTTER\\scripts\\ambiente.sh")) {
    printf("FLUTTER> D:\\WSL.EXE exec bash /d/FLUTTER/scripts/ambiente.sh\n");
    rc = __so_shell("D:\\WSL.EXE exec bash /d/FLUTTER/scripts/ambiente.sh");
    if (rc) {
      dica_vm();
      faltam++;
    }
  } else {
    printf("  FALTA      sem o D:\\WSL.EXE ou o ambiente.sh (acima), a VM nao foi conferida\n");
    faltam++;
  }
  if (existe("pubspec.yaml") && le_projeto()) {
    char ovr[N], hook[N];
    printf("Projeto %s (%s):\n", g_nome, g_proj);
    remendo("overrides.yaml", ovr);
    remendo("hook.sh", hook);
    printf("  %s overrides.yaml%s%s\n", ovr[0] ? "ok        " : "aviso     ", ovr[0] ? " " : "",
           ovr[0] ? ovr : ": sem remendo de versoes (D:\\FLUTTER\\apps\\<nome> ou <projeto>\\sodos); se o pub get nao resolver, crie um");
    if (hook[0]) printf("  ok         hook.sh %s\n", hook);
    snprintf(p, N, "%s\\package_config.json", g_saida);
    if (existe(p)) printf("  ok         pub get feito (%s)\n", g_saida);
    else printf("  aviso      sem o pub get: o FLUTTER run faz na primeira vez (ou FLUTTER pub get)\n");
    snprintf(p, N, "%s\\APP\\app.so", g_saida);
    if (existe(p)) printf("  ok         compilado (%s\\APP)\n", g_saida);
    else printf("  aviso      ainda nao compilado: FLUTTER build ou FLUTTER run\n");
  }
  if (faltam) {
    printf("FLUTTER doctor: %d problema(s) que precisam de voce (linhas FALTA)\n", faltam);
    return 1;
  }
  printf("FLUTTER doctor: tudo pronto\n");
  return 0;
}

static void uso(void) {
  printf("uso (na pasta do projeto, a do pubspec.yaml):\n"
         "  FLUTTER pub get              pacotes do pub (na VM do WSL)\n"
         "  FLUTTER build [-t arq]       compila para o SODOS (lib/main.dart por padrao)\n"
         "  FLUTTER build web [-t arq]   compila para a web (na VM): BUILD\\<nome>\\WEB\n"
         "  FLUTTER run [-d sodos] [-t arq] [/SW]  compila e abre o app numa janela\n"
         "  --verbose (-v), com pub get/build/run: comandos da VM e mensagens dos canais\n"
         "  --dart-define=K=V, com build/run: o bool/String.fromEnvironment do app (ate 6)\n"
         "  FLUTTER run -d chrome [--web-port N]   web, servido no SODOS, no Chrome\n"
         "  FLUTTER run -d web-server [--web-port N]  web, so o servidor (-d web)\n"
         "  FLUTTER devices\n"
         "  FLUTTER doctor               confere o SDK, a VM (e conserta) e o projeto\n"
         "  FLUTTER version\n");
}

int main(int argc, char** argv) {
  int dev;
  if (argc < 2) {
    uso();
    return 1;
  }
  if (!strcmp(argv[1], "version") || !strcmp(argv[1], "--version")) {
    printf("Flutter 3.47.2 (engine para o SODOS), Dart 3.13; app compilado como linux-x64 release (AOT)\n"
           "web: o Flutter 3.47.2 oficial na VM; SDK: D:\\FLUTTER; apps: D:\\FLUTTER\\BUILD\\<nome>\n");
    return 0;
  }
  if (!strcmp(argv[1], "devices")) {
    printf("3 dispositivos:\n"
           "SODOS (desktop) * sodos      * sodos-x64      * janela do WIN (RX 570 pelo Mesa ou software com /SW)\n"
           "Chrome (web)    * chrome     * web-javascript * o Chrome do SODOS (D:\\RODACHROME.BAT)\n"
           "Web Server (web)* web-server * web-javascript * so o servidor, em http://127.0.0.1:8080/\n");
    return 0;
  }
  for (dev = 1; dev < argc; dev++)
    if (!strcmp(argv[dev], "--verbose") || !strcmp(argv[dev], "-v")) g_verbose = 1;
  if (!strcmp(argv[1], "doctor")) return doctor();
  dev = dispositivo(argc, argv);
  if (dev < 0) return 1;
  if (!le_projeto()) return 1;
  if (!strcmp(argv[1], "pub") && argc >= 3 && (!strcmp(argv[2], "get") || !strcmp(argv[2], "upgrade")))
    return prepara(0);
  if (!strcmp(argv[1], "build") && argc >= 3 && !strcmp(argv[2], "web")) return prepara_web(argc, argv);
  if (!strcmp(argv[1], "build")) return build(argc, argv);
  if (!strcmp(argv[1], "run")) return run(argc, argv, dev);
  uso();
  return 1;
}
