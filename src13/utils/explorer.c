/* explorer.c - gerenciador de arquivos do SODOS (EXPLORER.EXE), com o visual
 * do NOTEPAD.EXE (utils/winui.c: fonte TrueType suavizada e as cores do tema
 * do sistema, claro ou escuro, trocando na hora).
 *
 * Layout de 2026-12-05 (modelo do usuario):
 *   - painel da esquerda inteiro: Locais (Inicio, Area de Trabalho,
 *     Downloads, Documentos, Imagens, Lixeira, Sistema) e Unidades; nos temas
 *     Glasses ele e vidro fosco (k_gui_transp com K_TRANSP_VIDRO)
 *   - em cima: Voltar / Avancar, o caminho em trilha (D: > USER > ...;
 *     clique numa parte vai, no vazio edita o endereco) e a lupa (abre a
 *     caixa Pesquisar; digitar tambem)
 *   - o nome da pasta grande e os botoes Nova pasta, Copiar, Colar,
 *     Renomear, Excluir e Icones / Lista
 *   - a lista num cartao redondo (lista com colunas ou icones grandes); sem a
 *     linha "..": Backspace sobe
 *   - lista com Nome / Data de modificacao / Tipo / Tamanho; clique no
 *     cabecalho ordena (de novo inverte); duplo clique (ou Enter) abre pasta,
 *     executavel ou o programa associado (LINKEXT; texto no NOTEPAD.EXE)
 *   - botao direito num item: Abrir / Criar atalho (.EXE) / Recortar /
 *     Copiar / Colar dentro (pasta) / Renomear / Excluir / Copiar caminho;
 *     num espaco vazio: Nova pasta / Novo arquivo / Colar / Selecionar tudo /
 *     Atualizar / Abrir a Lixeira
 *   - F2 renomeia o marcado (so o nome fica marcado: a extensao continua),
 *     F5 atualiza; Ctrl+A marca tudo (Shift+setas marcam um trecho);
 *     Ctrl+C / Ctrl+X / Ctrl+V copiam, recortam e colam (a lista fica em
 *     USER\DEFAULT\CLIPARQ.TXT: cola em outra janela do Explorer tambem)
 *   - Del manda para a Lixeira (com confirmacao): X:\USER\DEFAULT\Trash da
 *     mesma unidade, no mesmo caminho do original (D:\A\B -> ...\Trash\A\B,
 *     a pasta com tudo dentro); dentro da Lixeira, ou com Shift+Del, apaga
 *     de vez. Trash e CLIPARQ.TXT nao aparecem na lista de USER\DEFAULT
 *     (a Lixeira abre pelo painel ou pelo menu)
 *   - a caixa Pesquisar tem o foco: digitar filtra a lista (pedaco do nome,
 *     ou curinga * e ?) e marca o melhor nome; Enter abre o marcado, o nome
 *     exato ou um caminho (.., ..\X, SUB\Y, D:\X); Backspace com a caixa
 *     vazia sobe uma pasta; Esc limpa (vazia: fecha); Tab vai ao endereco
 *
 * Dialogos do sistema (um argumento so, campos separados por |; quem chama
 * espera o arquivo de resposta, como o WINE no Escolher pasta):
 *   EXPLORER "/PICK|saida|pasta inicial|titulo"            escolher pasta
 *   EXPLORER "/OPEN|saida|pasta|titulo|filtros|nome|MULTI"  abrir arquivo(s)
 *   EXPLORER "/SAVE|saida|pasta|titulo|filtros|nome|extra"  salvar como
 * filtros: "Documentos de texto (*.txt)=*.txt;Todos os arquivos (*.*)=*.*"
 * (rotulos em UTF-8; varios padroes por virgula). extra (so /SAVE, opcional):
 * "Codificacao:=UTF-8,ANSI,...=indice", uma caixa de escolha a mais como a
 * Codificacao do Notepad. Pastas e nome: bytes do FAT (CP850). Resposta:
 *   "OK <caminho>\nFILTRO <n>\nEXTRA <n>\n" ou "CANCEL\n"
 * (no /PICK so "OK <pasta>\n"). "/PICK saida [pasta]" tambem vale.
 * MULTI (so /OPEN, opcional): Ctrl+clique, Shift+clique, Shift+setas e
 * Ctrl+A marcam varios; o Nome mostra "a.txt" "b.txt". Com mais de um, a
 * resposta segue o OK do primeiro com "MAIS <caminho>\n" por arquivo e
 * termina em "FIM\n". Ctrl+clique e Shift+clique precisam do k_kbd_mods
 * (kernel 496) e tambem valem no Explorer comum.
 * EXPLORER @arquivo: o argumento vem da primeira linha do arquivo (que e
 * apagado): o WIN guarda so 192 bytes de argumentos por programa e um
 * /SAVE com pasta, nome e codificacao passa disso.
 */
#include "winui.c"

#define ENT_INI 512     /* a lista comeca com isto e cresce ate caber... */
#define ENT_TOP 65536   /* ...a pasta inteira (a pasta FAT nao passa disso) */
#define MAXHIST 32
#define PATHMAX 260 /* caminho com nomes longos */

/* A lista da pasta e de memoria que cresce (ents_room): com os 512 fixos de
 * antes, os arquivos novos de uma pasta cheia sumiam sem aviso. */
static struct k_direntl* g_ent; /* nome inteiro, ate 255 */
static int* g_idx;          /* todas as entradas, ordenadas */
static int g_cap;           /* quantas cabem nos vetores daqui */
static int g_n;
static int* g_tgt;          /* itens da operacao em curso (targets) */
/* lista mostrada (filtro aplicado): -1 = "..", senao indice em g_ent.
 * g_sel, g_top, g_ren sao posicoes nesta lista. */
static int* g_vis;
static int g_nv;
static struct k_direntl g_up_ent;   /* a linha ".." */

static char g_path[PATHMAX];
static char g_hist[MAXHIST][PATHMAX];
static int g_hn;
static int g_hpos;

static int g_sel;
/* Marcados (Ctrl+A, Shift+setas): por indice em g_ent. Com algum marcado,
 * Copiar/Recortar/Excluir valem para eles; sem nenhum, para o g_sel. */
static unsigned char* g_mark;
static int g_nmark;
static int g_kmods;         /* modificadores da tecla em curso (GUI_MOD_*) */
static int g_cols = 1;      /* modo icones: colunas da grade (lista: 1) */
static int g_search_open;   /* lupa clicada: a caixa Pesquisar aparece */
static int g_top;
static int g_sort = 0;      /* 0 nome, 1 tamanho, 2 data, 3 tipo */
static int g_rev;           /* 1 = ordem invertida (clique de novo no cabecalho) */
static int g_confirm_del;
/* 1 = a selecao mudou (teclado, filtro, clique): rola ate ela. A roda do rato
 * e a barra de rolagem nao ligam isso, senao a lista volta para a selecao. */
static int g_follow;

static gui_edit_t g_edit;   /* endereco */
static char g_status[200];

/* caixa Pesquisar: o texto e o filtro que ele da (maiusculas, sem espacos
 * nas pontas). g_fkind: 0 sem filtro (vazio, caminho ou so pontos), 1 pedaco
 * do nome, 2 curinga (* ?) */
static gui_edit_t g_name;
static char g_filt[PATHMAX];
static int g_fkind;

/* 1 = "visao de pasta" (EXPLORER /P caminho, clique numa pasta do desktop):
 * o titulo da janela e o caminho */
static int g_folder;
/* 1 = EXPLORER /A arquivo sem programa: a barra de status avisa */
static int g_abrir;
/* dialogos: g_pick = PK_*, g_pick_out = arquivo de resposta */
#define PK_DIR  1
#define PK_OPEN 2
#define PK_SAVE 3
static int g_pick;
static int g_multi;                 /* /OPEN com MULTI: varios arquivos */
static int g_anchor = -1;           /* Shift+clique: marca do anchor ate o clicado */
static int g_pick_done;
static char g_pick_out[PATHMAX];
static char g_pick_title[80];
static gui_edit_t g_fname;          /* /OPEN /SAVE: o Nome */
static char g_flt_lab[8][72];       /* filtros: rotulo (UTF-8) e padroes */
static char g_flt_pat[8][64];
static int g_nflt, g_flt;
static char g_xlab[48];             /* caixa extra do /SAVE (Codificacao) */
static char g_xopt[8][40];
static int g_nx, g_xsel;
static char g_target[PATHMAX];      /* /SAVE: caminho a confirmar */

/* Renomear: linha em edicao (-1 = nenhuma). g_ren_ext: onde comeca a
 * extensao de um arquivo (-1 = pasta ou sem ponto): com o nome todo marcado,
 * digitar troca so o que vem antes. */
static int g_ren = -1;
static gui_edit_t g_ren_edit;
static int g_ren_ext = -1;
static int g_ren_x, g_ren_y, g_ren_w, g_ren_h;

/* Arrastar e soltar: segurar um item e mover leva o item (k_gui_dnd do WIN:
 * para outra pasta da lista, outra janela do Explorer, o desktop ou a barra
 * de tarefas). k_dnd = 0 num kernel antigo: so dentro da janela. O nome
 * comeca com k_ de proposito: o cc so passa os argumentos em registradores
 * (como o kernel espera) para chamadas a nomes k_*. */
static int (*k_dnd)(int, char*, int);
/* Shift/Ctrl apertados no clique (kernel 496; k_: o cc passa em registrador) */
static int (*k_mods)(void);
static int g_dn_row = -1;          /* linha com o botao apertado: pode virar arrasto */
static int g_dn_x, g_dn_y;
static int g_drag_on;              /* passou do limiar: levando g_drag_path */
static int g_drag_win;             /* o WIN desenha o item e diz o destino */
static int g_drag_dir;
static int g_drop_row = -1;        /* pasta da lista sob a seta (realce) */
static char g_drag_path[PATHMAX];  /* sem \ no fim */
static int g_reload_n;             /* reler a pasta daqui a pouco (outro mexeu) */

static int pick_pattern_ok(const char* name);
static const char* name_ext(const char* n);
static void focus_set(int f);
static void ask_delete(void);

/* ------------------------------------------------------------- utilidades */
static void set_status(const char* s) {
  int i = 0;
  while (s[i] && i < (int)sizeof(g_status) - 1) {
    g_status[i] = s[i];
    i++;
  }
  g_status[i] = 0;
}

static int ci_cmp(const char* a, const char* b) {
  int i = 0;
  for (;;) {
    int ca = (unsigned char)a[i];
    int cb = (unsigned char)b[i];
    if (ca >= 'a' && ca <= 'z') ca -= 32;
    if (cb >= 'a' && cb <= 'z') cb -= 32;
    if (ca != cb) return ca - cb;
    if (!ca) return 0;
    i++;
  }
}

static void copy_str(char* d, const char* s, int max) {
  int i = 0;
  while (s[i] && i < max - 1) {
    d[i] = s[i];
    i++;
  }
  d[i] = 0;
}

static void cat_str(char* d, const char* s, int max) {
  int n = (int)strlen(d);
  copy_str(d + n, s, max - n);
}

static int is_exe(const char* n) {
  int l = (int)strlen(n);
  if (l < 5) return 0;
  return n[l - 4] == '.' && (n[l - 3] == 'E' || n[l - 3] == 'e') &&
         (n[l - 2] == 'X' || n[l - 2] == 'x') &&
         (n[l - 1] == 'E' || n[l - 1] == 'e');
}

static int is_bat(const char* n) {
  int l = (int)strlen(n);
  if (l < 5) return 0;
  return n[l - 4] == '.' && (n[l - 3] == 'B' || n[l - 3] == 'b') &&
         (n[l - 2] == 'A' || n[l - 2] == 'a') &&
         (n[l - 1] == 'T' || n[l - 1] == 't');
}

/* Texto que o bloco de notas abre sem LINKEXT (a lista do @NOTEPAD do
 * LINKEXT.CFG de exemplo). */
static int is_text(const char* n) {
  static const char* const ext[] = {"TXT", "MD", "LOG", "INI", "CFG", "C", "H", "CSV"};
  const char* dot = strrchr(n, '.');
  int k;
  if (!dot || dot == n) return 0;
  for (k = 0; k < (int)(sizeof(ext) / sizeof(ext[0])); k++)
    if (ci_cmp(dot + 1, ext[k]) == 0) return 1;
  return 0;
}

static int ext_in(const char* n, const char* const* ext, int cnt) {
  const char* dot = strrchr(n, '.');
  int k;
  if (!dot || dot == n) return 0;
  for (k = 0; k < cnt; k++)
    if (ci_cmp(dot + 1, ext[k]) == 0) return 1;
  return 0;
}

/* Os visores do WIN (@IMAGEM e @VIDEO), a mesma lista do desktop. */
static int is_image(const char* n) {
  static const char* const ext[] = {"PNG", "JPG", "JPE", "JPEG", "GIF", "ICO", "BMP"};
  return ext_in(n, ext, (int)(sizeof(ext) / sizeof(ext[0])));
}

static int is_video(const char* n) {
  static const char* const ext[] = {"MP4", "MOV", "M4V", "AVI", "MPG", "MPE", "MPEG", "MJG",
                                    "MJP", "3GP", "MKV", "WMV", "FLV", "OGV"};
  return ext_in(n, ext, (int)(sizeof(ext) / sizeof(ext[0])));
}

/* Programa com um argumento, aberto pelo WIN (kexports.c); "@NOTEPAD" = o
 * bloco de notas, como no LINKEXT.CFG. */
int k_win_launch_arg(const char* exe, const char* arg);

/* Abre um arquivo que nao e programa, na ordem do duplo clique no desktop:
 * o programa do "Abrir com" (LINKEXT.DLL, Iniciar > Configuracoes), depois
 * os visores do WIN (imagem, video, texto). 1 = pediu ao WIN para abrir. */
static int open_assoc(const char* full) {
  if (k_open_file(full) == 0) return 1;
  if (is_image(full)) return k_win_launch_arg("@IMAGEM", full) == 0;
  if (is_video(full)) return k_win_launch_arg("@VIDEO", full) == 0;
  if (is_text(full)) return k_win_launch_arg("@NOTEPAD", full) == 0;
  return 0;
}

/* "1,2 MB" / "12 KB" / "345 B" */
static void fmt_size(unsigned sz, char* out, int max) {
  if (sz >= 1024u * 1024u)
    snprintf(out, max, "%u.%u MB", sz / (1024u * 1024u),
             (sz / (1024u * 102u)) % 10u);
  else if (sz >= 1024u)
    snprintf(out, max, "%u KB", (sz + 1023u) / 1024u);
  else
    snprintf(out, max, "%u B", sz);
}

static void fmt_date(unsigned short date, unsigned short time, char* out,
                     int max) {
  int d, m, y, hh, mm;
  if (!date || !(date & 31) || !((date >> 5) & 15)) {
    /* sem data (ou data zerada no FAT: "00/00/2017") */
    out[0] = 0;
    return;
  }
  d = date & 31;
  m = (date >> 5) & 15;
  y = 1980 + (date >> 9);
  hh = time >> 11;
  mm = (time >> 5) & 63;
  snprintf(out, max, "%02d/%02d/%04d %02d:%02d", d, m, y, hh, mm);
}

/* ------------------------------------------------------------- navegacao */
static int ends_with_dir(char* p) {
  int l = (int)strlen(p);
  return l > 0 && p[l - 1] == '\\';
}

static void path_normalize(char* p) {
  int i, j = 0;
  char tmp[PATHMAX];
  /* maiusculas e barras invertidas */
  for (i = 0; p[i] && j < PATHMAX - 1; i++) {
    char c = p[i];
    if (c == '/') c = '\\';
    if (c >= 'a' && c <= 'z') c -= 32;
    tmp[j++] = c;
  }
  tmp[j] = 0;
  /* colapsa barras duplicadas */
  j = 0;
  for (i = 0; tmp[i] && j < PATHMAX - 1; i++) {
    if (tmp[i] == '\\' && j > 0 && tmp[j - 1] == '\\') continue;
    p[j++] = tmp[i];
  }
  p[j] = 0;
  if (j > 0 && p[j - 1] != '\\') {
    p[j] = '\\';
    p[j + 1] = 0;
  }
}

/* Caminho digitado -> caminho completo (sempre com \ no fim), a partir da
 * pasta base: "." , "..", "..\\X", "SUB\\X", "\\X", "D:", "D:X", "D:\\X". */
static void path_resolve_in(const char* base, const char* arg, char* out) {
  char cwd[PATHMAX];
  char tmp[PATHMAX];
  int i, j, n;
  copy_str(cwd, base, PATHMAX);
  if (!cwd[0] || cwd[1] != ':') copy_str(cwd, "D:\\", PATHMAX);
  path_normalize(cwd);
  if (arg[0] && arg[1] == ':') {
    if (arg[2] == '\\' || arg[2] == '/') copy_str(tmp, arg, PATHMAX);
    else if ((arg[0] | 32) == (cwd[0] | 32))
      snprintf(tmp, PATHMAX, "%s%s", cwd, arg + 2); /* D:X na unidade atual */
    else
      snprintf(tmp, PATHMAX, "%c:\\%s", arg[0], arg + 2);
  } else if (arg[0] == '\\' || arg[0] == '/') {
    snprintf(tmp, PATHMAX, "%c:%s", cwd[0], arg);
  } else {
    snprintf(tmp, PATHMAX, "%s%s", cwd, arg);
  }
  path_normalize(tmp);
  /* tira os "." e resolve os ".." (sem passar da raiz "X:\\") */
  copy_str(out, tmp, PATHMAX);
  out[3] = 0;
  n = 3;
  i = 3;
  while (tmp[i]) {
    char part[PATHMAX];
    j = 0;
    while (tmp[i] && tmp[i] != '\\' && j < PATHMAX - 1) part[j++] = tmp[i++];
    part[j] = 0;
    if (tmp[i] == '\\') i++;
    if (!j || (j == 1 && part[0] == '.')) continue;
    if (j == 2 && part[0] == '.' && part[1] == '.') {
      if (n > 3) {
        n--; /* barra final */
        while (n > 3 && out[n - 1] != '\\') n--;
        out[n] = 0;
      }
      continue;
    }
    if (n + j + 1 >= PATHMAX) break;
    memcpy(out + n, part, (size_t)j);
    n += j;
    out[n++] = '\\';
    out[n] = 0;
  }
}

/* Argumento da linha de comando: a partir da pasta atual do shell
 * ("EXPLORER ." no Command). */
static void path_resolve(const char* arg, char* out) {
  char cwd[PATHMAX];
  k_pwd(cwd, PATHMAX);
  path_resolve_in(cwd, arg, out);
}

static void path_parent(char* p) {
  int l = (int)strlen(p);
  if (l > 3) {
    l--;
    if (l > 0 && p[l] == '\\') l--;
    while (l > 2 && p[l] != '\\') l--;
    if (l >= 2) {
      p[l + 1] = 0;
      if (!ends_with_dir(p)) {
        p[l + 1] = '\\';
        p[l + 2] = 0;
      }
    }
  }
}

static void hist_push(const char* p) {
  if (g_hpos < g_hn - 1) g_hn = g_hpos + 1;
  if (g_hn < MAXHIST) {
    copy_str(g_hist[g_hn], p, PATHMAX);
    g_hn++;
    g_hpos = g_hn - 1;
  }
}

static int dir_exists(const char* p) {
  char tmp[PATHMAX];
  char buf[8];
  int rc;
  copy_str(tmp, p, PATHMAX);
  path_normalize(tmp);
  rc = k_dirlist(tmp, buf, (int)sizeof(buf));
  return rc >= 0;
}

static void load_dir(const char* p);
static int select_name(const char* name);
static void filter_update(void);

static void go(const char* p, int add_hist) {
  char tmp[PATHMAX];
  char old[PATHMAX];
  int ol;
  copy_str(tmp, p, PATHMAX);
  path_normalize(tmp);
  if (!dir_exists(tmp)) {
    set_status("pasta nao encontrada");
    return;
  }
  copy_str(old, g_path, PATHMAX);
  copy_str(g_path, tmp, PATHMAX);
  if (add_hist) hist_push(g_path);
  gui_edit_set(&g_edit, g_path);
  /* pasta nova: o filtro da barra Nome era da pasta anterior */
  gui_edit_set(&g_name, "");
  filter_update();
  load_dir(g_path);
  if (g_folder) gui_title(g_path);
  /* subiu (.., Acima, Voltar): marca a pasta de onde veio */
  ol = (int)strlen(g_path);
  if ((int)strlen(old) > ol && memcmp(old, g_path, (size_t)ol) == 0) {
    char child[40];
    int j = 0;
    while (old[ol + j] && old[ol + j] != '\\' && j < (int)sizeof(child) - 1) {
      child[j] = old[ol + j];
      j++;
    }
    child[j] = 0;
    if (j) select_name(child);
  }
}

/* Sobe uma pasta (botao Acima, linha "..", Backspace, ".." na barra Nome). */
static void go_up(void) {
  char p[PATHMAX];
  if ((int)strlen(g_path) <= 3) {
    set_status("ja esta na raiz da unidade");
    return;
  }
  copy_str(p, g_path, PATHMAX);
  path_parent(p);
  go(p, 1);
}

/* --------------------------------------------------------------- listagem */
static int cmp_entries(int a, int b) {
  struct k_direntl* x = &g_ent[a];
  struct k_direntl* y = &g_ent[b];
  int c = 0;
  /* pastas sempre antes, em qualquer ordem */
  if (x->dir != y->dir) return x->dir ? -1 : 1;
  if (g_sort == 1) {
    if (x->size != y->size) c = x->size > y->size ? -1 : 1;
  } else if (g_sort == 3) {
    c = ci_cmp(name_ext(x->name), name_ext(y->name));
  } else if (g_sort == 2) {
    unsigned kx = ((unsigned)x->date << 16) | x->time;
    unsigned ky = ((unsigned)y->date << 16) | y->time;
    if (kx != ky) c = kx > ky ? -1 : 1;
  }
  if (c) return g_rev ? -c : c;
  /* empate (ou ordem por nome): nome A-Z, so invertido na coluna Nome */
  c = ci_cmp(x->name, y->name);
  return (g_sort == 0 && g_rev) ? -c : c;
}

/* Merge de baixo para cima, estavel: a insercao de antes levava segundos numa
 * pasta de milhares. g_tgt e o rascunho (cabem g_cap). */
static void sort_entries(void) {
  int* src = g_idx;
  int* dst = g_tgt;
  int w, lo;
  for (w = 1; w < g_n; w *= 2) {
    int* t;
    for (lo = 0; lo < g_n; lo += 2 * w) {
      int mid = lo + w < g_n ? lo + w : g_n;
      int hi = lo + 2 * w < g_n ? lo + 2 * w : g_n;
      int i = lo, j = mid, k = lo;
      while (i < mid && j < hi) {
        if (cmp_entries(src[i], src[j]) > 0) dst[k++] = src[j++];
        else dst[k++] = src[i++];
      }
      while (i < mid) dst[k++] = src[i++];
      while (j < hi) dst[k++] = src[j++];
    }
    t = src;
    src = dst;
    dst = t;
  }
  if (src != g_idx)
    for (lo = 0; lo < g_n; lo++) g_idx[lo] = src[lo];
}

/* ----------------------------------------------------------------- filtro */
static int up_c(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

/* curinga do DOS/Windows: * qualquer sequencia, ? um caractere (p ja em
 * maiusculas) */
static int wild_match(const char* p, const char* s) {
  const char* star = 0;
  const char* ss = 0;
  while (*s) {
    if (*p == '?' || (*p && *p != '*' && *p == up_c((unsigned char)*s))) {
      p++;
      s++;
    } else if (*p == '*') {
      star = p++;
      ss = s;
    } else if (star) {
      p = star + 1;
      s = ++ss;
    } else
      return 0;
  }
  while (*p == '*') p++;
  return !*p;
}

static int wild_ok(const char* name) {
  int l;
  if (wild_match(g_filt, name)) return 1;
  /* "*.*" e "X*.*" pegam tambem nomes sem extensao, como no DOS */
  l = (int)strlen(g_filt);
  if (l >= 2 && g_filt[l - 2] == '.' && g_filt[l - 1] == '*' && !strchr(name, '.')) {
    char p[PATHMAX];
    copy_str(p, g_filt, PATHMAX);
    p[l - 2] = 0;
    return wild_match(p, name);
  }
  return 0;
}

static int has_prefix(const char* s, const char* pre) {
  int i;
  for (i = 0; pre[i]; i++)
    if (up_c((unsigned char)s[i]) != pre[i]) return 0;
  return 1;
}

static int has_sub(const char* s, const char* sub) {
  int i;
  for (i = 0; s[i]; i++)
    if (has_prefix(s + i, sub)) return 1;
  return !sub[0];
}

/* texto da barra Nome -> g_filt / g_fkind */
static void filter_update(void) {
  const char* s = g_name.text;
  int i = 0, n = 0, path = 0, wild = 0, dots = 1;
  while (s[i] == ' ') i++;
  for (; s[i] && n < PATHMAX - 1; i++) {
    char c = (char)up_c((unsigned char)s[i]);
    if (c == '\\' || c == '/' || c == ':') path = 1;
    if (c == '*' || c == '?') wild = 1;
    if (c != '.' && c != ' ') dots = 0;
    g_filt[n++] = c;
  }
  while (n > 0 && g_filt[n - 1] == ' ') n--;
  g_filt[n] = 0;
  if (!n || path || dots) g_fkind = 0;
  else g_fkind = wild ? 2 : 1;
}

static int real_count(void) {
  return g_nv - (g_nv > 0 && g_vis[0] < 0);
}

/* Monta a lista mostrada (g_vis) com o filtro. pick = 1 (o filtro mudou):
 * marca o melhor nome (igual > comeca com > contem; curinga so marca se
 * sobrou um). pick = 0: mantem marcado o item que estava, se ele aparece. */
static void rebuild_view(int pick) {
  int old = (g_sel >= 0 && g_sel < g_nv) ? g_vis[g_sel] : -2;
  int i, best = -1, best_sc = 0;
  if (pick) {   /* o filtro mudou: as marcas escondidas nao valem mais */
    if (g_mark) memset(g_mark, 0, (size_t)g_cap);
    g_nmark = 0;
  }
  g_nv = 0;
  /* sem a linha ".." desde o layout de 2026-12-05: sobe pela trilha do
   * caminho, por Voltar ou por Backspace */
  for (i = 0; i < g_n; i++) {
    const char* nm = g_ent[g_idx[i]].name;
    int sc = 1;
    if (g_fkind == 1) {
      if (ci_cmp(nm, g_filt) == 0) sc = 3;
      else if (has_prefix(nm, g_filt)) sc = 2;
      else if (!has_sub(nm, g_filt)) continue;
    } else if (g_fkind == 2) {
      if (!wild_ok(nm)) continue;
    }
    if (sc > best_sc) {
      best_sc = sc;
      best = g_nv;
    }
    g_vis[g_nv++] = g_idx[i];
  }
  g_sel = -1;
  if (pick) {
    g_top = 0;
    if (g_fkind == 1) g_sel = best;
    else if (g_fkind == 2 && real_count() == 1) g_sel = best;
    else if (g_fkind == 0 && strcmp(g_filt, "..") == 0 && g_nv && g_vis[0] < 0)
      g_sel = 0;   /* ".." digitado: marca a linha ".." */
    else if (g_fkind == 0 && old != -2) pick = 0;   /* limpou: volta a de antes */
  }
  if (!pick && old != -2)
    for (i = 0; i < g_nv; i++)
      if (g_vis[i] == old) g_sel = i;
  g_follow = 1;
  g_confirm_del = 0;
}

/* O texto da barra Nome mudou: refiltra e diz quantos sobraram. */
static void name_changed(void) {
  char old[PATHMAX];
  int okind = g_fkind;
  copy_str(old, g_filt, PATHMAX);
  filter_update();
  if (okind == g_fkind && strcmp(old, g_filt) == 0) return;
  rebuild_view(1);
  {
    char b[200];
    int n = real_count();
    if (g_fkind && n)
      snprintf(b, sizeof(b), "%d item(ns) com \"%s\"%s", n, g_filt,
               g_sel >= 0 ? " - Enter abre o marcado" : " - escolha com as setas");
    else if (g_fkind)
      snprintf(b, sizeof(b), "nenhum item com \"%s\" nesta pasta", g_filt);
    else if (g_filt[0])
      snprintf(b, sizeof(b), "Enter vai para %s", g_filt);
    else
      snprintf(b, sizeof(b), "%d item(ns) em %s", g_n, g_path);
    set_status(b);
  }
}

static void name_set(const char* s) {
  gui_edit_set(&g_name, s);
  name_changed();
}

/* Faz caber cap itens na lista (o conteudo se perde). Os vetores velhos nao
 * sao soltos: quem guardou um sel_ent() antes de reler a pasta ainda le algo
 * valido, e isso acontece poucas vezes por janela. 0 ok, -1 sem memoria. */
static int ents_room(int cap) {
  struct k_direntl* e;
  int* a;
  int* v;
  int* t;
  unsigned char* m;
  if (cap <= g_cap) return 0;
  e = (struct k_direntl*)malloc(sizeof(*e) * (size_t)cap);
  a = (int*)malloc(sizeof(int) * (size_t)cap);
  v = (int*)malloc(sizeof(int) * (size_t)(cap + 1));
  t = (int*)malloc(sizeof(int) * (size_t)cap);
  m = (unsigned char*)malloc((size_t)cap);
  if (!e || !a || !v || !t || !m) {
    if (e) free(e);
    if (a) free(a);
    if (v) free(v);
    if (t) free(t);
    if (m) free(m);
    return -1;
  }
  memset(m, 0, (size_t)cap);
  g_ent = e;
  g_idx = a;
  g_vis = v;
  g_tgt = t;
  g_mark = m;
  g_cap = cap;
  g_nv = 0;
  g_nmark = 0;
  g_sel = -1;
  return 0;
}

static void load_dir(const char* p) {
  int i, cortada = 0;
  if (!g_cap && ents_room(ENT_INI) != 0) {
    set_status("sem memoria para listar a pasta");
    return;
  }
  for (;;) {
    g_n = k_dir_long(p, g_ent, g_cap);
    if (g_n < g_cap || g_cap >= ENT_TOP) break;
    if (ents_room(g_cap * 4) != 0) {   /* fica com o que coube, e avisa */
      cortada = 1;
      break;
    }
  }
  if (g_n < 0) {
    g_n = 0;
    set_status("erro ao listar a pasta");
  }
  if (g_pick) {
    /* selecionar pasta: os arquivos nao entram na lista; abrir/salvar:
     * so os do filtro escolhido (Documentos de texto, Todos...) */
    int k = 0;
    for (i = 0; i < g_n; i++)
      if (g_ent[i].dir || (g_pick != PK_DIR && pick_pattern_ok(g_ent[i].name)))
        g_ent[k++] = g_ent[i];
    g_n = k;
  }
  {
    /* "ocultos" do Explorer em X:\USER\DEFAULT\: a Lixeira (Trash, aberta
     * pelo painel ou pelo menu) e a lista do Copiar (CLIPARQ.TXT). O FAT do
     * SODOS nao tem atributo de oculto para marcar. */
    char u[24];
    snprintf(u, sizeof(u), "%c:\\USER\\DEFAULT\\", p[0]);
    if (ci_cmp(p, u) == 0) {
      int k = 0;
      for (i = 0; i < g_n; i++)
        if (ci_cmp(g_ent[i].name, "Trash") != 0 && ci_cmp(g_ent[i].name, "CLIPARQ.TXT") != 0)
          g_ent[k++] = g_ent[i];
      g_n = k;
    }
  }
  for (i = 0; i < g_n; i++) g_idx[i] = i;
  sort_entries();
  if (g_mark) memset(g_mark, 0, (size_t)g_cap);
  g_nmark = 0;
  g_sel = -1;
  g_top = 0;
  g_confirm_del = 0;
  rebuild_view(0);
  {
    char b[200];
    if (g_fkind)
      snprintf(b, sizeof(b), "%d de %d item(ns) em %s (filtro \"%s\")", real_count(), g_n,
               p, g_filt);
    else
      snprintf(b, sizeof(b), "%d item(ns) em %s%s", g_n, p,
               cortada ? " - ha mais (sem memoria)" : "");
    set_status(b);
  }
}

static int is_up_row(int i) { return i >= 0 && i < g_nv && g_vis[i] < 0; }

static struct k_direntl* row_ent(int i) {
  if (i < 0 || i >= g_nv) return 0;
  return g_vis[i] < 0 ? &g_up_ent : &g_ent[g_vis[i]];
}

/* item marcado; a linha ".." nao conta (nao se exclui nem renomeia) */
static struct k_direntl* sel_ent(void) {
  return is_up_row(g_sel) ? 0 : row_ent(g_sel);
}

/* Abre a pasta ou executa o arquivo selecionado. */
static void open_sel(void) {
  struct k_direntl* e = sel_ent();
  char full[PATHMAX];
  if (is_up_row(g_sel)) {
    go_up();
    return;
  }
  if (!e) {
    set_status("nada selecionado");
    return;
  }
  if (e->dir) {
    copy_str(full, g_path, PATHMAX);
    cat_str(full, e->name, PATHMAX);
    go(full, 1);
    return;
  }
  if (is_exe(e->name) || is_bat(e->name)) {
    char full2[PATHMAX];
    int rc;
    copy_str(full2, g_path, PATHMAX);
    cat_str(full2, e->name, PATHMAX);
    /* .EXE abre na propria janela do WIN, como pelo desktop: k_exec aqui
     * rodava o programa dentro da tarefa do Explorer (o Firefox nao abria e
     * o Explorer ficava preso ate ele sair). .BAT e caminho que nao cabe no
     * pedido do WIN (63 caracteres) continuam pelo k_exec. */
    if (is_exe(e->name) && strlen(full2) < 63 && k_win_launch(full2) == 0) {
      char b[160];
      snprintf(b, sizeof(b), "abrindo %s", full2);
      set_status(b);
      return;
    }
    set_status("executando...");
    gui_present();
    rc = k_exec(full2, 0, 0);
    {
      char b[160];
      snprintf(b, sizeof(b), "%s terminou (codigo %d)", e->name, rc);
      set_status(b);
    }
    load_dir(g_path);
    return;
  }
  {
    /* Associacao de extensoes (LINKEXT.DLL): 1 = desligado ou sem programa. */
    char full3[PATHMAX];
    copy_str(full3, g_path, PATHMAX);
    cat_str(full3, e->name, PATHMAX);
    if (open_assoc(full3)) {
      char b[200];
      snprintf(b, sizeof(b), "abrindo %s", e->name);
      set_status(b);
      return;
    }
  }
  {
    char b[200];
    char sz[32];
    char dt[32];
    fmt_size(e->size, sz, sizeof(sz));
    fmt_date(e->date, e->time, dt, sizeof(dt));
    snprintf(b, sizeof(b), "%s  %s  %s", e->name, sz, dt);
    set_status(b);
  }
}

/* Seleciona a entrada com esse nome (sem diferenciar maiusculas). Se o
 * filtro a esconde, limpa o filtro. */
static int select_name(const char* name) {
  int i;
  for (i = 0; i < g_nv; i++)
    if (g_vis[i] >= 0 && ci_cmp(g_ent[g_vis[i]].name, name) == 0) {
      g_sel = i;
      g_follow = 1;
      return 1;
    }
  if (g_fkind) {
    gui_edit_set(&g_name, "");
    filter_update();
    rebuild_view(0);
    return select_name(name);
  }
  return 0;
}

/* Poe o nome do item selecionado em edicao (todo marcado). */
static void start_rename(void) {
  struct k_direntl* e = sel_ent();
  if (!e) return;
  g_ren = g_sel;
  gui_edit_set(&g_ren_edit, e->name);
  gui_edit_select_all(&g_ren_edit);
  g_ren_w = 0;
  g_ren_ext = -1;
  if (!e->dir) {
    int i;
    for (i = 1; e->name[i]; i++)
      if (e->name[i] == '.') g_ren_ext = i;
  }
}

/* Tecla no nome em edicao. Como no Windows, com tudo marcado a primeira
 * letra (ou Backspace/Del) troca so o nome e deixa a extensao. */
static void ren_key(int k) {
  if (g_ren_edit.all && g_ren_ext > 0 && g_ren_ext < g_ren_edit.len &&
      (k == '\b' || k == GUI_KEY_DEL || (k >= 32 && k < 127) || (k >= 0x80 && k <= 0xFF))) {
    char ext[64];
    copy_str(ext, g_ren_edit.text + g_ren_ext, (int)sizeof(ext));
    gui_edit_set(&g_ren_edit, ext);
    g_ren_edit.caret = 0;
    g_ren_ext = -1;
    if (k == '\b' || k == GUI_KEY_DEL) return;
  }
  if (k == GUI_KEY_LEFT || k == GUI_KEY_RIGHT || k == GUI_KEY_HOME || k == GUI_KEY_END)
    g_ren_ext = -1;
  gui_edit_key(&g_ren_edit, k);
}

static void cancel_rename(void) { g_ren = -1; }

/* Enter: grava o novo nome. Nao substitui arquivo que ja exista. */
static void commit_rename(void) {
  struct k_direntl* e;
  char nm[256];
  char from[PATHMAX];
  char to[PATHMAX];
  int i, n = 0, rc;
  if (g_ren < 0 || g_ren >= g_nv || is_up_row(g_ren)) {
    g_ren = -1;
    return;
  }
  e = row_ent(g_ren);
  g_ren = -1;
  /* sem espacos nas pontas */
  for (i = 0; g_ren_edit.text[i] == ' '; i++) { }
  for (; g_ren_edit.text[i] && n < (int)sizeof(nm) - 1; i++) nm[n++] = g_ren_edit.text[i];
  while (n > 0 && (nm[n - 1] == ' ' || nm[n - 1] == '.')) n--;
  nm[n] = 0;
  if (!n || strcmp(nm, e->name) == 0) {
    set_status("nome mantido");
    return;
  }
  if (n > 255) {
    set_status("nome longo demais (max 255)");
    return;
  }
  for (i = 0; i < n; i++) {
    char c = nm[i];
    if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' ||
        c == '<' || c == '>' || c == '|') {
      set_status("nome nao pode ter \\ / : * ? \" < > |");
      return;
    }
  }
  copy_str(from, g_path, PATHMAX);
  cat_str(from, e->name, PATHMAX);
  copy_str(to, g_path, PATHMAX);
  cat_str(to, nm, PATHMAX);
  /* outro item com esse nome? (so mudar maiusculas/minusculas pode) */
  if (ci_cmp(nm, e->name) != 0 && (k_fsize(to) >= 0 || dir_exists(to))) {
    set_status("ja existe um item com esse nome");
    return;
  }
  rc = k_frename(from, to);
  if (rc != 0) {
    char b[120];
    snprintf(b, sizeof(b), "nao foi possivel renomear (erro %d)", rc);
    set_status(b);
    return;
  }
  load_dir(g_path);
  select_name(nm);
  {
    char b[160];
    snprintf(b, sizeof(b), "renomeado para %s", nm);
    set_status(b);
  }
}

/* Novo arquivo: arquivo.txt vazio, depois arquivo2.txt, arquivo3.txt...
 * (como o "Novo Documento de Texto" do Windows), ja com o nome em edicao. */
static void make_file(void) {
  char full[PATHMAX];
  int i;
  for (i = 1; i < 1000; i++) {
    char name[24];
    if (i == 1) copy_str(name, "arquivo.txt", sizeof(name));
    else snprintf(name, sizeof(name), "arquivo%d.txt", i);
    copy_str(full, g_path, PATHMAX);
    cat_str(full, name, PATHMAX);
    if (k_fsize(full) >= 0 || dir_exists(full)) continue;
    if (k_fsave(full, "", 0) < 0 || k_fsize(full) < 0) break;
    {
      char b[120];
      snprintf(b, sizeof(b), "%s criado: digite o nome e Enter", name);
      gui_edit_set(&g_name, "");   /* o filtro esconderia o arquivo novo */
      filter_update();
      load_dir(g_path);
      set_status(b);
      select_name(name);
      start_rename();
    }
    return;
  }
  set_status("nao foi possivel criar o arquivo");
}

/* Nova pasta NOVAPASTA, NOVAPA~1, ... */
static void make_dir(void) {
  char full[PATHMAX];
  int i;
  for (i = 0; i < 100; i++) {
    char name[16];
    if (i == 0) copy_str(name, "NOVAPASTA", sizeof(name));
    else snprintf(name, sizeof(name), "NOVAP%03d", i);
    copy_str(full, g_path, PATHMAX);
    cat_str(full, name, PATHMAX);
    if (k_mkdir(full) == 0) {
      char b[120];
      snprintf(b, sizeof(b), "pasta %s criada: digite o nome e Enter", name);
      gui_edit_set(&g_name, "");   /* o filtro esconderia a pasta nova */
      filter_update();
      load_dir(g_path);
      set_status(b);
      select_name(name);
      start_rename();
      return;
    }
  }
  set_status("nao foi possivel criar a pasta");
}

/* ------------------------------------------------------------- atalhos */
static int dir_has_items(const char* p) {
  char buf[64];
  return k_dirlist(p, buf, (int)sizeof(buf)) > 0;
}

/* Pasta do desktop que o WIN mostra: D:\USER\DEFAULT\DESKTOP com itens, senao
 * a do pendrive (U:); se nenhuma existe, cria em D: (ou U: sem D:). */
static int desktop_dir(char* out, int max) {
  static const char* parts[3] = {"USER", "DEFAULT", "DESKTOP"};
  unsigned mask = k_drive_mask();
  char p[PATHMAX];
  char L;
  int i;
  if ((mask & (1u << 3)) && dir_has_items("D:\\USER\\DEFAULT\\DESKTOP\\")) {
    copy_str(out, "D:\\USER\\DEFAULT\\DESKTOP\\", max);
    return 0;
  }
  if ((mask & (1u << 20)) && dir_has_items("U:\\USER\\DEFAULT\\DESKTOP\\")) {
    copy_str(out, "U:\\USER\\DEFAULT\\DESKTOP\\", max);
    return 0;
  }
  if (mask & (1u << 3)) L = 'D';
  else if (mask & (1u << 20)) L = 'U';
  else return -1;
  p[0] = L;
  p[1] = ':';
  p[2] = '\\';
  p[3] = 0;
  for (i = 0; i < 3; i++) {
    cat_str(p, parts[i], PATHMAX);
    if (!dir_exists(p)) k_mkdir(p);
    cat_str(p, "\\", PATHMAX);
  }
  if (!dir_exists(p)) return -1;
  copy_str(out, p, max);
  return 0;
}

/* Grava NOME.LNK (texto com o caminho do .EXE target, de nome exe) na pasta
 * dir; o nome do .LNK vai para nm_out. 0 = criado, 1 = ja havia um para o
 * mesmo programa, <0 = erro (status ja escrito). */
static int make_lnk(const char* target, const char* exe, const char* dir, char* nm_out, int nmax) {
  char base[9];
  char lnk[PATHMAX];
  char body[PATHMAX + 4];
  char nm[16];
  int i, n, try_;
  if (strlen(target) > 62) {
    set_status("caminho longo demais para atalho (max 62)");
    return -1;
  }
  /* nome 8.3: ate 8 letras do nome do programa */
  n = 0;
  for (i = 0; exe[i] && exe[i] != '.' && n < 8; i++) {
    char c = exe[i];
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c == ' ') continue;
    base[n++] = c;
  }
  base[n] = 0;
  if (!n) copy_str(base, "ATALHO", sizeof(base));
  copy_str(body, target, PATHMAX);
  cat_str(body, "\r\n", sizeof(body));
  for (try_ = 0; try_ < 10; try_++) {
    char old[PATHMAX];
    int ol;
    copy_str(nm, base, sizeof(nm));
    if (try_ > 0) {
      int l = (int)strlen(nm);
      if (l > 7) l = 7;
      nm[l] = (char)('0' + try_);
      nm[l + 1] = 0;
    }
    cat_str(nm, ".LNK", sizeof(nm));
    copy_str(lnk, dir, PATHMAX);
    cat_str(lnk, nm, PATHMAX);
    if (k_fsize(lnk) < 0) break;
    /* ja existe: se aponta para o mesmo programa, nada a fazer */
    ol = k_fload(lnk, old, PATHMAX);
    if (ol > 0) {
      int k = 0;
      old[ol < PATHMAX ? ol : PATHMAX - 1] = 0;
      while (old[k] && old[k] != '\r' && old[k] != '\n') k++;
      old[k] = 0;
      if (ci_cmp(old, target) == 0) {
        char b[200];
        snprintf(b, sizeof(b), "atalho ja existe: %s", lnk);
        set_status(b);
        copy_str(nm_out, nm, nmax);
        return 1;
      }
    }
  }
  if (k_fsave(lnk, body, (int)strlen(body)) < 0) {
    set_status("nao foi possivel gravar o atalho");
    return -1;
  }
  {
    char b[200];
    snprintf(b, sizeof(b), "atalho criado: %s", lnk);
    set_status(b);
  }
  copy_str(nm_out, nm, nmax);
  return 0;
}

/* Botao direito > Criar atalho: grava NOME.LNK (texto com o caminho do .EXE)
 * na pasta do desktop. O WIN abre o .EXE ao clicar no icone. */
static void make_shortcut(void) {
  struct k_direntl* e = sel_ent();
  char target[PATHMAX];
  char dir[PATHMAX];
  char nm[16];
  if (!e || e->dir || !is_exe(e->name)) {
    set_status("atalho so para .EXE");
    return;
  }
  copy_str(target, g_path, PATHMAX);
  cat_str(target, e->name, PATHMAX);
  if (desktop_dir(dir, PATHMAX) != 0) {
    set_status("nao achei nem criei USER\\DEFAULT\\DESKTOP");
    return;
  }
  if (make_lnk(target, e->name, dir, nm, (int)sizeof(nm)) == 0 && ci_cmp(g_path, dir) == 0)
    load_dir(g_path);
}

/* ------------------------------------------------- copiar / mover / soltar */
/* nome no fim do caminho (sem \ no fim) */
static const char* base_name(const char* p) {
  const char* b = p;
  int i;
  for (i = 0; p[i]; i++)
    if ((p[i] == '\\' || p[i] == ':') && p[i + 1]) b = p + i + 1;
  return b;
}

static int same_drive(const char* a, const char* b) {
  return a[0] && b[0] && a[1] == ':' && b[1] == ':' && up_c((unsigned char)a[0]) == up_c((unsigned char)b[0]);
}

/* 1 se p comeca pela pasta d (d sem \ no fim): p e d ou fica dentro de d */
static int path_inside(const char* p, const char* d) {
  int i;
  for (i = 0; d[i]; i++)
    if (up_c((unsigned char)p[i]) != up_c((unsigned char)d[i])) return 0;
  return p[i] == 0 || p[i] == '\\';
}

/* Copia um arquivo inteiro (ate 256 MB). 0 ok. */
static int copy_file(const char* from, const char* to) {
  int sz = k_fsize(from), r;
  char* b;
  if (sz < 0) return -1;
  if (sz > 256 * 1024 * 1024) return -2;
  b = (char*)malloc((size_t)sz + 1);
  if (!b) return -3;
  r = sz ? k_fload(from, b, sz + 1) : 0;
  if (r != sz) {
    free(b);
    return -4;
  }
  r = k_fsave(to, b, sz);
  free(b);
  return r < 0 ? -5 : 0;
}

/* A pasta inteira em memoria nova (free). 0 = erro em *rc (-3 sem memoria,
 * -7 nao e pasta): copiar ou mover pela metade, calado, perde arquivo. */
static struct k_direntl* dir_read(const char* p, int* n, int* rc) {
  int max = ENT_INI;
  for (;;) {
    struct k_direntl* e = (struct k_direntl*)malloc(sizeof(*e) * (size_t)max);
    *rc = -3;
    if (!e) return 0;
    *n = k_dir_long(p, e, max);
    if (*n >= 0 && (*n < max || max >= ENT_TOP)) {
      *rc = 0;
      return e;
    }
    free(e);
    if (*n < 0) {
      *rc = -7;
      return 0;
    }
    max *= 4;
  }
}

/* Copia a pasta from (sem \ no fim) para to, com tudo dentro. 0 ok. */
static int copy_tree(const char* from, const char* to, int depth) {
  struct k_direntl* ents;
  char lst[PATHMAX];
  int n, i, rc = 0;
  if (depth > 16) return -9;
  if (!dir_exists(to) && k_mkdir(to) != 0) return -6;
  snprintf(lst, sizeof(lst), "%s\\", from);
  ents = dir_read(lst, &n, &rc);
  if (!ents) return rc;
  for (i = 0; i < n && rc == 0; i++) {
    char s[PATHMAX];
    char d[PATHMAX];
    if (!strcmp(ents[i].name, ".") || !strcmp(ents[i].name, "..")) continue;
    snprintf(s, sizeof(s), "%s\\%s", from, ents[i].name);
    snprintf(d, sizeof(d), "%s\\%s", to, ents[i].name);
    rc = ents[i].dir ? copy_tree(s, d, depth + 1) : copy_file(s, d);
  }
  free(ents);
  return rc;
}

/* Apaga a pasta p (sem \ no fim) com tudo dentro. 0 ok. */
static int del_tree(const char* p, int depth) {
  struct k_direntl* ents;
  char lst[PATHMAX];
  int n, i, rc = 0;
  if (depth > 16) return -9;
  snprintf(lst, sizeof(lst), "%s\\", p);
  ents = dir_read(lst, &n, &rc);
  if (!ents) return rc;
  for (i = 0; i < n && rc == 0; i++) {
    char s[PATHMAX];
    if (!strcmp(ents[i].name, ".") || !strcmp(ents[i].name, "..")) continue;
    snprintf(s, sizeof(s), "%s\\%s", p, ents[i].name);
    rc = ents[i].dir ? del_tree(s, depth + 1) : (k_fdelete(s) >= 0 ? 0 : -8);
  }
  free(ents);
  if (rc == 0) rc = k_rmdir(p);
  return rc;
}

/* Leva src (arquivo ou pasta, sem \ no fim) para a pasta dst (com \ no fim):
 * na mesma unidade move, em outra copia (o original fica). desk: dst e o
 * desktop, onde um .EXE vira atalho (como no Windows) e o icone fica no
 * ponto em que soltaram. 1 = mudou algo no disco. */
static int dnd_transfer(const char* src, int isdir, const char* dst, int desk) {
  char from_dir[PATHMAX];
  char to[PATHMAX];
  char b[300];
  const char* name = base_name(src);
  int rc, mv;
  if (!name[0] || name == src) return 0;
  copy_str(from_dir, src, PATHMAX);
  from_dir[name - src] = 0; /* com \ no fim */
  if (desk && !isdir && is_exe(name)) {
    char nm[16];
    int r = make_lnk(src, name, dst, nm, (int)sizeof(nm));
    if (r >= 0 && k_dnd) k_dnd(4, nm, 0);
    return r == 0;
  }
  if (ci_cmp(from_dir, dst) == 0) {
    if (desk && k_dnd) {
      k_dnd(4, (char*)name, 0);
      set_status("icone no lugar novo");
      return 0;
    }
    set_status("ja esta nesta pasta");
    return 0;
  }
  if (isdir && path_inside(dst, src)) {
    set_status("nao da para mover a pasta para dentro dela mesma");
    return 0;
  }
  copy_str(to, dst, PATHMAX);
  cat_str(to, name, PATHMAX);
  if (k_fsize(to) >= 0 || dir_exists(to)) {
    snprintf(b, sizeof(b), "ja existe %s em %s", name, dst);
    set_status(b);
    return 0;
  }
  /* o WIN guarda o lugar pelo nome: antes de o icone aparecer */
  if (desk && k_dnd) k_dnd(4, (char*)name, 0);
  mv = same_drive(src, dst);
  set_status(mv ? "movendo..." : "copiando...");
  if (mv) {
    rc = k_frename(src, to);
    if (rc == -5 || rc == -7) {
      /* a unidade (ou o FAT32.DLL) nao move: copia e apaga o original */
      rc = isdir ? copy_tree(src, to, 0) : copy_file(src, to);
      if (rc == 0) rc = isdir ? del_tree(src, 0) : (k_fdelete(src) >= 0 ? 0 : -8);
    }
  } else
    rc = isdir ? copy_tree(src, to, 0) : copy_file(src, to);
  if (rc != 0) {
    snprintf(b, sizeof(b), "nao foi possivel %s %s (erro %d)", mv ? "mover" : "copiar", name, rc);
    set_status(b);
    return 1;
  }
  snprintf(b, sizeof(b), "%s %s para %s", name, mv ? "movido" : "copiado", dst);
  set_status(b);
  return 1;
}

/* ------------------------------------------------------------- marcas */
static void marks_clear(void) {
  if (g_mark) memset(g_mark, 0, (size_t)g_cap);
  g_nmark = 0;
}

static void mark_set(int row, int on) {
  int i;
  if (row < 0 || row >= g_nv || g_vis[row] < 0) return;
  i = g_vis[row];
  if (!g_mark[i] == !on) return;
  g_mark[i] = (unsigned char)(on ? 1 : 0);
  g_nmark += on ? 1 : -1;
}

static int row_marked(int row) {
  return row >= 0 && row < g_nv && g_vis[row] >= 0 && g_mark[g_vis[row]];
}

/* Ctrl+A: marca tudo o que a lista mostra (com filtro, so o filtrado) */
static void mark_all(void) {
  int i;
  char b[80];
  marks_clear();
  for (i = 0; i < g_nv; i++) mark_set(i, 1);
  if (g_sel < 0 || is_up_row(g_sel))
    for (i = 0; i < g_nv; i++)
      if (g_vis[i] >= 0) {
        g_sel = i;
        break;
      }
  snprintf(b, sizeof(b), "%d item(ns) marcado(s)", g_nmark);
  set_status(b);
}

/* Itens das operacoes (indices em g_ent): os marcados visiveis ou, sem
 * nenhum, o marcado pelo cursor. */
static int targets(int* out, int max) {
  int i, n = 0;
  if (g_nmark > 0) {
    for (i = 0; i < g_nv && n < max; i++)
      if (row_marked(i)) out[n++] = g_vis[i];
    if (n) return n;
  }
  if (sel_ent() && g_sel >= 0 && g_vis[g_sel] >= 0 && max > 0) out[n++] = g_vis[g_sel];
  return n;
}

static int has_targets(void) {
  int t[1];
  return targets(t, 1) > 0;
}

/* --------------------------------------------------------- lixeira */
/* X:\USER\DEFAULT\Trash (sem \ no fim), na mesma unidade do item: mover para
 * ela e so trocar de pasta. O item vai para Trash\<caminho original>, com as
 * pastas de cima recriadas (D:\A\B\X.TXT -> D:\USER\DEFAULT\Trash\A\B\X.TXT). */
static void trash_root(char drive, char* out, int max) {
  snprintf(out, (size_t)max, "%c:\\USER\\DEFAULT\\Trash", up_c((unsigned char)drive));
}

/* cria a pasta p (sem \ no fim) e as de cima; 0 = existe */
static int mkdir_p(const char* p) {
  char t[PATHMAX];
  int i, l;
  copy_str(t, p, PATHMAX);
  l = (int)strlen(t);
  if (l > 3 && t[l - 1] == '\\') t[--l] = 0;
  for (i = 3; i <= l; i++) {
    if (t[i] == '\\' || t[i] == 0) {
      char c = t[i];
      t[i] = 0;
      if (!dir_exists(t)) k_mkdir(t);
      t[i] = c;
    }
  }
  return dir_exists(t) ? 0 : -1;
}

static int path_taken(const char* p) {
  return k_fsize(p) >= 0 || dir_exists(p);
}

/* dir (com \ no fim) + um nome livre a partir de name: "X.TXT", depois
 * "X<sfx>.TXT" (se sfx), "X<sfx> (2).TXT"... A extensao fica no fim. */
static int uniq_path(const char* dir, const char* name, int isdir, const char* sfx, char* out) {
  char base[256], ext[64];
  int i, dot = -1, k;
  copy_str(base, name, (int)sizeof(base));
  ext[0] = 0;
  if (!isdir) {
    for (i = 1; base[i]; i++)
      if (base[i] == '.') dot = i;
    if (dot > 0 && (int)strlen(base + dot) < (int)sizeof(ext)) {
      copy_str(ext, base + dot, (int)sizeof(ext));
      base[dot] = 0;
    }
  }
  for (k = 0; k < 1000; k++) {
    char nm[300];
    if (k == 0 && !sfx[0]) copy_str(nm, name, (int)sizeof(nm));
    else if (k == 0) snprintf(nm, sizeof(nm), "%s%s%s", base, sfx, ext);
    else snprintf(nm, sizeof(nm), "%s%s (%d)%s", base, sfx, k + 1, ext);
    if ((int)strlen(dir) + (int)strlen(nm) >= PATHMAX) return -1;
    copy_str(out, dir, PATHMAX);
    cat_str(out, nm, PATHMAX);
    if (!path_taken(out)) return 0;
  }
  return -1;
}

/* move src (sem \ no fim) para to; se a unidade nao move (FAT32.DLL, outra
 * unidade), copia e apaga o original so se a copia deu certo */
static int move_item(const char* src, int isdir, const char* to) {
  int rc = same_drive(src, to) ? k_frename(src, to) : -5;
  if (rc != 0) {
    rc = isdir ? copy_tree(src, to, 0) : copy_file(src, to);
    if (rc == 0) rc = isdir ? del_tree(src, 0) : (k_fdelete(src) >= 0 ? 0 : -8);
  }
  return rc;
}

/* 1 = dentro da Lixeira (a propria pasta Trash, sem \ no fim, nao conta;
 * "...\Trash\" aberta conta) */
static int in_trash(const char* full) {
  char r[PATHMAX];
  trash_root(full[0], r, PATHMAX);
  return path_inside(full, r) && strlen(full) > strlen(r);
}

static void places_init(void);
static void render_now(void);

/* 0 ok; <0 erro */
static int trash_move(const char* src, int isdir) {
  char root[PATHMAX], dst[PATHMAX], dir[PATHMAX];
  const char* name = base_name(src);
  int had, rc;
  if ((int)strlen(src) <= 3 || src[1] != ':') return -20;
  trash_root(src[0], root, PATHMAX);
  if (path_inside(root, src)) return -21;   /* a pasta tem a lixeira dentro */
  had = dir_exists(root);
  if ((int)(strlen(root) + 1 + strlen(src + 3)) >= PATHMAX) return -23;
  /* pasta de destino: Trash\ + o caminho de cima do item */
  snprintf(dir, sizeof(dir), "%s\\%s", root, src + 3);
  dir[strlen(root) + 1 + (name - (src + 3))] = 0;   /* corta o nome: fica com \ no fim */
  if (mkdir_p(dir) != 0) return -22;
  if (uniq_path(dir, name, isdir, "", dst) != 0) return -23;
  rc = move_item(src, isdir, dst);
  if (rc == 0 && !had) places_init();   /* a Lixeira aparece no painel */
  return rc;
}

/* ------------------------------------------------------ copiar / colar */
/* A lista do Copiar/Recortar fica num arquivo (as outras janelas do
 * Explorer colam tambem): "COPY" ou "CUT" e um caminho por linha, pasta com
 * \ no fim. A area de transferencia de texto recebe os caminhos (UTF-8);
 * se ela mudou depois (copiaram um texto), a lista nao vale mais. */
static char g_clipf[PATHMAX];
static unsigned g_clip_ms;
static int g_clip_n = -1;           /* itens colaveis (cache, -1 = reler) */

static const char* clip_file(void) {
  if (!g_clipf[0]) {
    char d[PATHMAX];
    if (desktop_dir(d, PATHMAX) == 0) {
      path_parent(d);   /* ...\USER\DEFAULT\ */
      copy_str(g_clipf, d, PATHMAX);
    } else
      copy_str(g_clipf, "D:\\", PATHMAX);
    cat_str(g_clipf, "CLIPARQ.TXT", PATHMAX);
  }
  return g_clipf;
}

/* le a lista; devolve malloc (ou 0) com o texto, *cut = 1 Recortar */
static char* clip_read(int* cut) {
  int sz = k_fsize(clip_file()), n;
  char* b;
  *cut = 0;
  if (sz <= 0 || sz > 256 * 1024) return 0;
  b = (char*)malloc((size_t)sz + 1);
  if (!b) return 0;
  n = k_fload(clip_file(), b, sz + 1);
  if (n <= 0) {
    free(b);
    return 0;
  }
  b[n < sz ? n : sz] = 0;
  if (strncmp(b, "CUT", 3) == 0) *cut = 1;
  else if (strncmp(b, "COPY", 4) != 0) {
    free(b);
    return 0;
  }
  /* a area de transferencia ainda tem os caminhos que pusemos? */
  {
    static char t[4100];
    char first[PATHMAX], u[PATHMAX * 2];
    const char* p = strchr(b, '\n');
    int k = 0, l, tl = k_clip_get(t, (int)sizeof(t) - 1);
    if (tl < 0) tl = 0;
    t[tl] = 0;
    if (!p) {
      free(b);
      return 0;
    }
    p++;
    while (p[k] && p[k] != '\r' && p[k] != '\n' && k < PATHMAX - 1) {
      first[k] = p[k];
      k++;
    }
    first[k] = 0;
    l = (int)strlen(first);
    if (l > 3 && first[l - 1] == '\\') first[l - 1] = 0;
    cp_to_u8(first, u, (int)sizeof(u));
    if (strncmp(t, u, strlen(u)) != 0) {
      free(b);
      return 0;
    }
  }
  return b;
}

static int clip_count(void) {
  unsigned now = k_ms();
  if (g_clip_n < 0 || now - g_clip_ms > 1500) {
    int cut, n = 0;
    char* b = clip_read(&cut);
    if (b) {
      char* p;
      for (p = strchr(b, '\n'); p; p = strchr(p + 1, '\n'))
        if (p[1] && p[1] != '\r' && p[1] != '\n') n++;
      free(b);
    }
    g_clip_n = n;
    g_clip_ms = now;
  }
  return g_clip_n;
}

/* Ctrl+C (cut 0) / Ctrl+X (cut 1) */
static void clip_files(int cut) {
  int* t = g_tgt;
  int n = targets(t, g_cap), i, o = 0, uo = 0;
  char* b;
  char* u;
  char st[120];
  if (!n) {
    set_status("nada selecionado");
    return;
  }
  b = (char*)malloc((size_t)n * (PATHMAX + 2) + 8);
  u = (char*)malloc((size_t)n * (PATHMAX * 2 + 2) + 8);
  if (!b || !u) {
    if (b) free(b);
    if (u) free(u);
    set_status("sem memoria");
    return;
  }
  o += sprintf(b + o, "%s\r\n", cut ? "CUT" : "COPY");
  for (i = 0; i < n; i++) {
    struct k_direntl* e = &g_ent[t[i]];
    char full[PATHMAX];
    copy_str(full, g_path, PATHMAX);
    cat_str(full, e->name, PATHMAX);
    o += sprintf(b + o, "%s%s\r\n", full, e->dir ? "\\" : "");
    if (i) {
      u[uo++] = '\r';
      u[uo++] = '\n';
    }
    cp_to_u8(full, u + uo, PATHMAX * 2);
    uo += (int)strlen(u + uo);
  }
  u[uo] = 0;
  if (k_fsave(clip_file(), b, o) < 0) {
    set_status("nao foi possivel gravar a lista (CLIPARQ.TXT)");
  } else {
    k_clip_set(u, uo);
    g_clip_n = n;
    g_clip_ms = k_ms();
    if (n == 1)
      snprintf(st, sizeof(st), "%s %s: Ctrl+V cola", g_ent[t[0]].name, cut ? "recortado" : "copiado");
    else
      snprintf(st, sizeof(st), "%d itens %s: Ctrl+V cola", n, cut ? "recortados" : "copiados");
    set_status(st);
  }
  free(b);
  free(u);
}

/* Ctrl+V: cola na pasta dst (com \ no fim). Copiar: na mesma pasta vira
 * "X - Copia.TXT"; Recortar: move (outra unidade: copia e apaga). */
static void paste_into(const char* dst) {
  int cut, ok = 0, bad = 0, n = 0;
  char* b = clip_read(&cut);
  char* p;
  char last[256], st[300];
  last[0] = 0;
  st[0] = 0;
  if (!b) {
    set_status("nada para colar (copie com Ctrl+C ou Ctrl+X)");
    return;
  }
  set_status(cut ? "movendo..." : "copiando...");
  render_now();
  p = strchr(b, '\n');
  while (p) {
    char src[PATHMAX], to[PATHMAX];
    const char* name;
    int k = 0, l, isdir = 0, rc;
    p++;
    while (p[k] && p[k] != '\r' && p[k] != '\n' && k < PATHMAX - 1) {
      src[k] = p[k];
      k++;
    }
    src[k] = 0;
    p = strchr(p, '\n');
    l = (int)strlen(src);
    if (!l) continue;
    if (l > 3 && src[l - 1] == '\\') {
      isdir = 1;
      src[--l] = 0;
    }
    n++;
    name = base_name(src);
    if (!path_taken(src)) {
      snprintf(st, sizeof(st), "nao existe mais: %s", src);
      bad++;
      continue;
    }
    if (isdir && path_inside(dst, src)) {
      snprintf(st, sizeof(st), "nao da para colar %s dentro dela mesma", name);
      bad++;
      continue;
    }
    {
      char from_dir[PATHMAX];
      copy_str(from_dir, src, PATHMAX);
      from_dir[name - src] = 0;
      if (cut && ci_cmp(from_dir, dst) == 0) {
        ok++;   /* recortar e colar na mesma pasta: nada a fazer */
        copy_str(last, name, (int)sizeof(last));
        continue;
      }
      if (uniq_path(dst, name, isdir, ci_cmp(from_dir, dst) == 0 ? " - Copia" : "", to) != 0) {
        snprintf(st, sizeof(st), "sem nome livre para %s", name);
        bad++;
        continue;
      }
      /* com o mesmo nome em outra pasta, o Windows pergunta: aqui vira
       * "X (2).TXT", nada e substituido */
    }
    rc = cut ? move_item(src, isdir, to) : isdir ? copy_tree(src, to, 0) : copy_file(src, to);
    if (rc != 0) {
      snprintf(st, sizeof(st), "nao foi possivel %s %s (erro %d)", cut ? "mover" : "copiar", name, rc);
      bad++;
      continue;
    }
    ok++;
    copy_str(last, base_name(to), (int)sizeof(last));
  }
  free(b);
  if (cut && !bad) {
    k_fdelete(clip_file());   /* recortado ja foi: nao cola de novo */
    g_clip_n = 0;
  }
  load_dir(g_path);   /* recortar daqui para uma subpasta tambem muda a lista */
  if (last[0] && ci_cmp(dst, g_path) == 0) select_name(last);
  if (!bad) {
    if (ok == 1) snprintf(st, sizeof(st), "%s %s", last, cut ? "movido" : "colado");
    else snprintf(st, sizeof(st), "%d itens %s", ok, cut ? "movidos" : "colados");
  } else if (n > 1) {
    char t2[300];
    snprintf(t2, sizeof(t2), "%d de %d colados; %s", ok, n, st);
    copy_str(st, t2, (int)sizeof(st));
  }
  set_status(st);
}

/* Excluir: os itens vao para a Lixeira (USER\DEFAULT\Trash da unidade);
 * dentro da Lixeira, ou com Shift+Del, apagam de vez. */
static int g_del_perm;

static void delete_sel(void) {
  int* t = g_tgt;
  int n = targets(t, g_cap), i, ok = 0, bad = 0, rc = 0;
  char st[300];
  if (!n) {
    set_status("nada selecionado");
    return;
  }
  st[0] = 0;
  for (i = 0; i < n; i++) {
    struct k_direntl* e = &g_ent[t[i]];
    char full[PATHMAX];
    copy_str(full, g_path, PATHMAX);
    cat_str(full, e->name, PATHMAX);
    if (g_del_perm || in_trash(full))
      rc = e->dir ? del_tree(full, 0) : (k_fdelete(full) >= 0 ? 0 : -8);
    else
      rc = trash_move(full, e->dir);
    if (rc == 0) ok++;
    else {
      bad++;
      if (rc == -21) snprintf(st, sizeof(st), "%s tem a Lixeira dentro: use Shift+Del", e->name);
      else if (rc == -22) snprintf(st, sizeof(st), "nao consegui criar a Lixeira em %c:", full[0]);
      else snprintf(st, sizeof(st), "nao foi possivel excluir %s (erro %d)", e->name, rc);
    }
  }
  set_status(st);
  load_dir(g_path);
  if (!bad) {
    if (g_del_perm || in_trash(g_path))
      snprintf(st, sizeof(st), "%d item(ns) apagado(s) de vez", ok);
    else
      snprintf(st, sizeof(st), "%d item(ns) movido(s) para a Lixeira", ok);
  } else if (n > 1) {
    char t2[300];
    snprintf(t2, sizeof(t2), "%d de %d excluidos; %s", ok, n, st);
    copy_str(st, t2, (int)sizeof(st));
  }
  g_del_perm = 0;
  g_confirm_del = 0;
  set_status(st);
}


/* ------------------------------------------------------ barra Nome / teclas */
/* Enter com um caminho (barra Nome ou endereco): pasta vai; arquivo abre na
 * pasta dele, marcado. */
static int nav_path(const char* t) {
  char full[PATHMAX];
  int l;
  path_resolve_in(g_path, t, full);
  if (dir_exists(full)) {
    go(full, 1);
    return 1;
  }
  l = (int)strlen(full);
  if (l > 3 && full[l - 1] == '\\') full[--l] = 0;
  if (l > 3 && k_fsize(full) >= 0) {
    char dir[PATHMAX];
    char base[40];
    int s = l;
    while (s > 0 && full[s - 1] != '\\') s--;
    copy_str(base, full + s, (int)sizeof(base));
    copy_str(dir, full, PATHMAX);
    dir[s] = 0;
    if (strcmp(dir, g_path) != 0) {
      go(dir, 1);
      if (strcmp(dir, g_path) != 0) return 0;
    }
    if (select_name(base)) open_sel();
    return 1;
  }
  {
    char b[200];
    snprintf(b, sizeof(b), "nao encontrado: %s", full);
    set_status(b);
  }
  return 0;
}

/* Enter na barra Nome: vazio abre o marcado; caminho ou ".." navega; nome
 * exato abre; senao abre o marcado pelo filtro. */
static void name_enter(void) {
  int i;
  if (!g_filt[0]) {
    open_sel();
    return;
  }
  if (g_fkind == 0) {
    nav_path(g_filt);
    return;
  }
  for (i = 0; i < g_nv; i++)
    if (g_vis[i] >= 0 && ci_cmp(g_ent[g_vis[i]].name, g_filt) == 0) {
      g_sel = i;
      open_sel();
      return;
    }
  if (g_sel >= 0) {
    open_sel();
    return;
  }
  {
    char b[200];
    if (real_count())
      snprintf(b, sizeof(b), "%d item(ns) com \"%s\": escolha com as setas", real_count(),
               g_filt);
    else
      snprintf(b, sizeof(b), "nenhum item com \"%s\" nesta pasta", g_filt);
    set_status(b);
  }
}

/* setas, PgUp/PgDn, Home/End movem a selecao (e a lista vai junto) */
static void list_key(int k, int rows) {
  int page = rows > 1 ? rows - 1 : 1;
  int cur = g_sel >= 0 ? g_sel : -1;
  if (!g_nv) return;
  if (k == GUI_KEY_UP) cur = cur < 0 ? g_top : cur - g_cols;
  else if (k == GUI_KEY_DOWN) cur = cur < 0 ? g_top : cur + g_cols;
  else if (k == GUI_KEY_LEFT) cur = cur < 0 ? g_top : cur - 1;
  else if (k == GUI_KEY_RIGHT) cur = cur < 0 ? g_top : cur + 1;
  else if (k == GUI_KEY_PGUP) cur = (cur < 0 ? g_top : cur) - page;
  else if (k == GUI_KEY_PGDN) cur = (cur < 0 ? g_top : cur) + page;
  else if (k == GUI_KEY_HOME) cur = 0;
  else if (k == GUI_KEY_END) cur = g_nv - 1;
  if (cur < 0) cur = 0;
  if (cur > g_nv - 1) cur = g_nv - 1;
  if (g_kmods & GUI_MOD_SHIFT) {
    /* Shift: marca do item de antes ate o novo */
    int a = g_sel >= 0 ? g_sel : cur, b = cur, i;
    if (a > b) {
      int t = a;
      a = b;
      b = t;
    }
    for (i = a; i <= b; i++) mark_set(i, 1);
  } else
    marks_clear();
  g_sel = cur;
  g_follow = 1;
  g_confirm_del = 0;
}

/* Tecla com o foco na barra Nome (o normal). Devolve 1 para fechar. */
static int name_key(int k, int rows) {
  int empty = g_name.len == 0;
  if (k == '\r' || k == '\n') {
    name_enter();
    return 0;
  }
  if (k == 27) {
    if (empty && g_search_open) {   /* fecha a caixa Pesquisar (fica a lupa) */
      g_search_open = 0;
      return 0;
    }
    if (empty) return 1;
    name_set("");
    return 0;
  }
  if (k == '\t') {
    focus_set(1);
    gui_edit_select_all(&g_edit);
    return 0;
  }
  if (k == GUI_KEY_UP || k == GUI_KEY_DOWN || k == GUI_KEY_PGUP || k == GUI_KEY_PGDN ||
      (empty && (k == GUI_KEY_HOME || k == GUI_KEY_END)) ||
      (empty && g_cols > 1 && (k == GUI_KEY_LEFT || k == GUI_KEY_RIGHT))) {
    list_key(k, rows);
    return 0;
  }
  if (empty && k == 8) { /* Backspace com o campo vazio: sobe um nivel */
    go_up();
    return 0;
  }
  if (empty && k == GUI_KEY_DEL) {
    g_del_perm = (g_kmods & GUI_MOD_SHIFT) != 0;   /* Shift+Del: apaga de vez */
    if (has_targets()) ask_delete();
    return 0;
  }
  if (k == GUI_KEY_F1 + 1) { /* F2: renomear */
    if (sel_ent() && !is_up_row(g_sel)) start_rename();
    return 0;
  }
  if (k == GUI_KEY_F1 + 4) { /* F5: atualizar */
    load_dir(g_path);
    set_status("lista atualizada");
    return 0;
  }
  if (gui_edit_key(&g_name, k)) name_changed();
  return 0;
}


/* ------------------------------------------------------------- dialogos (pick) */
/* O nome passa no filtro escolhido (/OPEN e /SAVE)? */
static int pick_pattern_ok(const char* name) {
  const char* p;
  if (g_pick < PK_OPEN || g_nflt <= 0) return 1;
  p = g_flt_pat[g_flt >= 0 && g_flt < g_nflt ? g_flt : 0];
  while (*p) {
    char pat[64];
    int k = 0;
    while (*p == ' ' || *p == ',' || *p == ';') p++;
    while (*p && *p != ',' && *p != ';' && k < 63) pat[k++] = (char)up_c((unsigned char)*p++);
    while (k > 0 && pat[k - 1] == ' ') k--;
    pat[k] = 0;
    if (!k) continue;
    if (!strcmp(pat, "*") || !strcmp(pat, "*.*")) return 1;
    if (wild_match(pat, name)) return 1;
  }
  return 0;
}

/* ".txt" do primeiro padrao "*.txt" do filtro (0 = nenhuma) */
static int pick_default_ext(char* out, int max) {
  const char* p;
  int k = 0;
  out[0] = 0;
  if (g_nflt <= 0) return 0;
  p = g_flt_pat[g_flt >= 0 && g_flt < g_nflt ? g_flt : 0];
  while (*p == ' ') p++;
  if (p[0] != '*' || p[1] != '.' || p[2] == '*' || !p[2]) return 0;
  p++;
  while (*p && *p != ',' && *p != ';' && *p != ' ' && k < max - 1) out[k++] = *p++;
  out[k] = 0;
  return k > 1;
}

/* ------------------------------------------------------------- tipo e tamanho */
static const char* name_ext(const char* n) {
  const char* d = strrchr(n, '.');
  return (d && d != n) ? d + 1 : "";
}

static void type_of(const struct k_direntl* e, char* out, int max) {
  static const char* const map[][2] = {
    {"TXT", "Documento de texto"}, {"MD", "Documento Markdown"}, {"LOG", "Registro (log)"},
    {"EXE", "Aplicativo"}, {"BAT", "Arquivo em lotes"}, {"DLL", "Extens\xc3\xa3o de aplicativo"},
    {"LNK", "Atalho"}, {"PNG", "Imagem PNG"}, {"JPG", "Imagem JPEG"}, {"JPE", "Imagem JPEG"},
    {"GIF", "Imagem GIF"}, {"BMP", "Imagem BMP"}, {"ICO", "\xc3\x8d" "cone"},
    {"MP4", "V\xc3\xad" "deo MP4"}, {"AVI", "V\xc3\xad" "deo AVI"}, {"MKV", "V\xc3\xad" "deo MKV"},
    {"MP3", "\xc3\x81udio MP3"}, {"WAV", "\xc3\x81udio WAV"}, {"C", "Arquivo C"}, {"H", "Arquivo de cabe\xc3\xa7" "alho C"},
    {"CPP", "Arquivo C++"}, {"INI", "Configura\xc3\xa7\xc3\xb5" "es"}, {"CFG", "Configura\xc3\xa7\xc3\xb5" "es"},
    {"HTM", "Documento HTML"}, {"HTML", "Documento HTML"}, {"ZIP", "Pasta compactada"},
    {"TTF", "Fonte TrueType"}, {"PDF", "Documento PDF"}, {"CSV", "Valores separados por v\xc3\xadrgula"},
    {"JS", "Arquivo JavaScript"}, {"JSON", "Arquivo JSON"}, {"THM", "Miniatura"},
  };
  const char* x;
  int k;
  if (e->dir) {
    scopy(out, "Pasta de arquivos", max);
    return;
  }
  x = name_ext(e->name);
  for (k = 0; k < (int)(sizeof(map) / sizeof(map[0])); k++)
    if (ci_cmp(x, map[k][0]) == 0) {
      scopy(out, map[k][1], max);
      return;
    }
  if (x[0]) {
    char u[16];
    int i;
    for (i = 0; x[i] && i < 15; i++) u[i] = (char)up_c((unsigned char)x[i]);
    u[i] = 0;
    snprintf(out, max, "Arquivo %s", u);
  } else
    scopy(out, "Arquivo", max);
}

/* "12 KB", "1.234 KB" (como o Explorador do Windows) */
static void size_kb(unsigned sz, char* out, int max) {
  unsigned kb = (sz + 1023u) / 1024u;
  if (kb >= 1000u)
    snprintf(out, max, "%u.%03u KB", kb / 1000u, kb % 1000u);
  else
    snprintf(out, max, "%u KB", kb);
}

/* ------------------------------------------------------------- caixas de texto */
static int edit_w(const char* s, int n) {
  int i, pen = 0;
  for (i = 0; i < n && s[i]; i++) pen += f_ui.g[gmap(cp850_to_uni((unsigned char)s[i]))].adv;
  return (pen + 128) >> 8;
}

/* gui_edit_t (bytes CP850, como o teclado manda) com a fonte da interface.
 * sel_end: marcado [0, sel_end) quando e->all (renomear: so o nome). */
static void edit_draw(gui_edit_t* e, int x, int y, int w, int h, int focused,
                      const char* hint, int sel_end) {
  int avail = w - 12, i, pen, ty = y + (h - f_ui.h) / 2;
  fill(x, y, w, h, P.field_bg);
  frame(x, y, w, h, focused ? P.focus : P.field_b);
  if (focused) fill(x, y + h - 2, w, 2, P.focus);
  if (e->caret > e->len) e->caret = e->len;
  if (e->scroll > e->caret) e->scroll = e->caret;
  while (e->scroll < e->caret && edit_w(e->text + e->scroll, e->caret - e->scroll) > avail)
    e->scroll++;
  clip_to(x + 2, y + 1, w - 4, h - 2);
  if (!e->len && hint) text_draw(&f_ui, x + 6, ty, hint, P.dim);
  pen = (x + 6) * 256;
  if (sel_end < 0 || sel_end > e->len) sel_end = e->len;
  for (i = e->scroll; i < e->len; i++) {
    int idx = gmap(cp850_to_uni((unsigned char)e->text[i]));
    int px = (pen + 128) >> 8, adv = (f_ui.g[idx].adv + 128) >> 8;
    int sel = focused && e->all && i < sel_end;
    if (px > x + w) break;
    if (sel) fill(px, y + 4, adv + 1, h - 8, P.sel_bg);
    glyph_draw(&f_ui, idx, px, ty, sel ? P.sel_fg : P.text);
    pen += f_ui.g[idx].adv;
  }
  if (focused && !(e->all && sel_end >= e->len)) {
    int cx = x + 6 + edit_w(e->text + e->scroll, e->caret - e->scroll);
    fill(cx, y + 5, 1, h - 10, P.text);
  }
  clip_all();
}

static void edit_click(gui_edit_t* e, int x, int px) {
  int i, cx = x + 6;
  for (i = e->scroll; i < e->len; i++) {
    int adv = (f_ui.g[gmap(cp850_to_uni((unsigned char)e->text[i]))].adv + 128) >> 8;
    if (px < cx + adv / 2) break;
    cx += adv;
  }
  e->caret = i;
  e->all = 0;
}

/* texto em CP850 (nomes do FAT) com corte "..." */
static void cp_text(int x, int y, const char* s, int maxw, unsigned rgb) {
  char b[600];
  cp_to_u8(s, b, (int)sizeof(b));
  text_fit(&f_ui, x, y, b, maxw, rgb);
}

/* ------------------------------------------------------------- icones */
static void ico_folder(int x, int y, int s) {
  int th = s / 5 > 2 ? s / 5 : 2;
  fill(x, y + 1, s * 5 / 12, th + 1, 0xE0A92C);
  fill(x, y + th, s, s * 3 / 4 - th + 1, 0xE8B739);
  fill(x, y + th + 2, s, s * 3 / 4 - th - 1, 0xF8D775);
  fill(x, y + th + 2, s, 1, 0xFCE6A4);
}

static void ico_file(int x, int y, int s, const char* name) {
  const char* e = name_ext(name);
  unsigned band = 0;
  int w = s * 3 / 4, k;
  if (!ci_cmp(e, "EXE") || !ci_cmp(e, "BAT") || !ci_cmp(e, "LNK")) band = 0x2F78D0;
  else if (!ci_cmp(e, "PNG") || !ci_cmp(e, "JPG") || !ci_cmp(e, "GIF") || !ci_cmp(e, "BMP") ||
           !ci_cmp(e, "JPE") || !ci_cmp(e, "ICO"))
    band = 0x3AA55A;
  else if (!ci_cmp(e, "MP4") || !ci_cmp(e, "AVI") || !ci_cmp(e, "MKV") || !ci_cmp(e, "MOV"))
    band = 0xD04A4A;
  fill(x + 2, y, w, s, 0xFFFFFF);
  frame(x + 2, y, w, s, 0x8A8A8A);
  fill(x + 2 + w - 4, y, 4, 4, P.dark ? 0x30363F : 0xE6E6E6);
  if (band) {
    fill(x + 4, y + s / 2 - 2, w - 4, s / 3, band);
  } else {
    for (k = 0; k < 3; k++) fill(x + 5, y + 4 + k * (s / 5), w - 6 - (k == 2 ? 3 : 0), 1, 0x9A9A9A);
  }
}

static void ico_drive(int x, int y, int s, int letter) {
  fill(x, y + s / 4, s, s / 2, 0xB9BDC3);
  frame(x, y + s / 4, s, s / 2, 0x7D838C);
  fill(x + 3, y + s / 2, s / 3, 2, letter == 'U' ? 0xE0A92C : 0x3AA55A);
}

static void ico_desktop(int x, int y, int s) {
  fill(x, y + 1, s, s * 2 / 3, 0x2F78D0);
  frame(x, y + 1, s, s * 2 / 3, 0x1F5596);
  fill(x + s / 2 - 1, y + s * 2 / 3 + 1, 3, s / 6, 0x7D838C);
  fill(x + s / 4, y + s * 5 / 6, s / 2 + 1, 2, 0x7D838C);
}

/* setas da barra de cima: 0 esquerda, 1 direita, 2 cima */
static void ico_arrow(int cx, int cy, int dir, unsigned c) {
  int i;
  if (dir == 2) {
    for (i = 0; i < 6; i++) fill(cx - i, cy - 5 + i, 2 * i + 1, 1, c);
    fill(cx - 1, cy, 3, 7, c);
    return;
  }
  for (i = 0; i < 6; i++) {
    int x = dir == 0 ? cx - 5 + i : cx + 5 - i;
    fill(x, cy - i, 1, 2 * i + 1, c);
  }
  fill(dir == 0 ? cx : cx - 7, cy - 1, 8, 3, c);
}

static void ico_refresh(int cx, int cy, unsigned c) {
  int x, y;
  for (y = -7; y <= 7; y++)
    for (x = -7; x <= 7; x++) {
      int d = x * x + y * y;
      if (d >= 25 && d <= 49 && !(x > 1 && y < -1)) fill(cx + x, cy + y, 1, 1, c);
    }
  for (y = 0; y < 4; y++) fill(cx + 2, cy - 7 + y, 4 - y, 1, c);
  fill(cx + 2, cy - 4, 4, 1, c);
}

/* ------------------------------------------------------------- botoes */
static void btn_draw(int x, int y, int w, int h, const char* label, int hot, int def, int en) {
  unsigned bg = hot && en ? P.btn_hot : P.btn, bd = (hot && en) || def ? P.focus : P.btn_b;
  fill(x, y, w, h, bg);
  frame(x, y, w, h, bd);
  if (def) frame(x + 1, y + 1, w - 2, h - 2, bd);
  text_draw(&f_ui, x + (w - text_w(&f_ui, label)) / 2, y + (h - f_ui.h) / 2, label,
            en ? P.text : P.dis);
}

/* combo: caixa com o texto escolhido e a setinha (abre um menu) */
static void combo_draw(int x, int y, int w, int h, const char* t, int hot) {
  fill(x, y, w, h, hot ? P.btn_hot : P.field_bg);
  frame(x, y, w, h, hot ? P.focus : P.field_b);
  text_fit(&f_ui, x + 8, y + (h - f_ui.h) / 2, t, w - 30, P.text);
  draw_tri_down(x + w - 16, y + h / 2 - 2, 4, P.text);
}

/* ------------------------------------------------------------- regioes de clique */
#define H_BACK 1
#define H_FWD 2
#define H_UP 3
#define H_REF 4
#define H_ADDR 5
#define H_SEARCH 6
#define H_CMD 7
#define H_PLACE 8
#define H_HEAD 9
#define H_ROW 10
#define H_LIST 11
#define H_SB 12
#define H_FNAME 13
#define H_FILTER 14
#define H_EXTRA 15
#define H_OK 16
#define H_CANCEL 17
#define H_DYES 18
#define H_DNO 19
#define H_DCLOSE 20
#define HR_MAX 160
struct hr {
  int x, y, w, h, id, arg;
};
static struct hr hrs[HR_MAX];
static int nhr;
static int g_mx = -1, g_my = -1;

static void hr_add(int x, int y, int w, int h, int id, int arg) {
  if (nhr >= HR_MAX) return;
  hrs[nhr].x = x;
  hrs[nhr].y = y;
  hrs[nhr].w = w;
  hrs[nhr].h = h;
  hrs[nhr].id = id;
  hrs[nhr].arg = arg;
  nhr++;
}

/* a ultima regiao que contem (x, y): a de cima */
static int hr_find(int x, int y, int* arg) {
  int i;
  for (i = nhr - 1; i >= 0; i--)
    if (x >= hrs[i].x && y >= hrs[i].y && x < hrs[i].x + hrs[i].w && y < hrs[i].y + hrs[i].h) {
      if (arg) *arg = hrs[i].arg;
      return hrs[i].id;
    }
  return 0;
}

static int hover(int x, int y, int w, int h) {
  return g_mx >= x && g_my >= y && g_mx < x + w && g_my < y + h;
}

/* ------------------------------------------------------------- foco */
#define FOC_NAME 0   /* caixa Pesquisar (o normal: digitar filtra) */
#define FOC_PATH 1   /* endereco */
#define FOC_FNAME 2  /* Nome do /OPEN /SAVE */
static int g_focus;

static void focus_set(int f) {
  if (g_focus == FOC_PATH && f != FOC_PATH) gui_edit_set(&g_edit, g_path);
  g_focus = f;
}

/* ------------------------------------------------------------- menus */
#define MN_CTX 1
#define MN_FILTER 2
#define MN_EXTRA 3
#define CM_OPEN 1
#define CM_LINK 2
#define CM_REN 3
#define CM_DEL 4
#define CM_COPY 5
#define CM_NEWDIR 6
#define CM_NEWFILE 7
#define CM_REF 8
#define CM_CUT 9
#define CM_CPY 10
#define CM_PASTE 11      /* na pasta aberta */
#define CM_PASTE_IN 12   /* dentro da pasta clicada */
#define CM_ALL 13
#define CM_TRASH 14
#define ID_FLT0 100
#define ID_X0 200
static int mn_kind;
static struct mi mn_items[14];
static int mn_x, mn_y, mn_hot = -1;

static int mi_enabled(int id) {
  if (id == CM_PASTE || id == CM_PASTE_IN) return clip_count() > 0;
  return 1;
}
static int mi_checked(int id) {
  if (mn_kind == MN_FILTER) return id - ID_FLT0 == g_flt;
  if (mn_kind == MN_EXTRA) return id - ID_X0 == g_xsel;
  return 0;
}

static void mn_add(int* n, const char* t, const char* k, int id) {
  if (*n >= 13) return;
  mn_items[*n].t = t;
  mn_items[*n].k = k;
  mn_items[*n].id = id;
  mn_items[*n].sub = 0;
  (*n)++;
  mn_items[*n].t = 0;
}

static void ctx_open_at(int x, int y, int on_item) {
  struct k_direntl* e = on_item ? sel_ent() : 0;
  int n = 0;
  int many = g_nmark > 1;
  mn_items[0].t = 0;
  if (e && !g_pick) {
    if (!many) {
      mn_add(&n, "Abrir", "Enter", CM_OPEN);
      if (!e->dir && is_exe(e->name)) mn_add(&n, "Criar atalho na \xc3\x81rea de Trabalho", "", CM_LINK);
      mn_add(&n, "-", 0, 0);
    }
    mn_add(&n, "Recortar", "Ctrl+X", CM_CUT);
    mn_add(&n, "Copiar", "Ctrl+C", CM_CPY);
    if (e->dir && !many) mn_add(&n, "Colar dentro", "", CM_PASTE_IN);
    mn_add(&n, "-", 0, 0);
    if (!many) mn_add(&n, "Renomear", "F2", CM_REN);
    mn_add(&n, "Excluir", "Del", CM_DEL);
    mn_add(&n, "-", 0, 0);
    mn_add(&n, "Copiar caminho", "", CM_COPY);
  } else if (e) {   /* dialogos Abrir/Salvar/Selecionar pasta */
    mn_add(&n, "Abrir", "Enter", CM_OPEN);
    mn_add(&n, "-", 0, 0);
    mn_add(&n, "Renomear", "F2", CM_REN);
    mn_add(&n, "Excluir", "Del", CM_DEL);
    mn_add(&n, "-", 0, 0);
    mn_add(&n, "Copiar caminho", "", CM_COPY);
  } else {
    mn_add(&n, "Nova pasta", "", CM_NEWDIR);
    if (g_pick != PK_DIR) mn_add(&n, "Novo arquivo", "", CM_NEWFILE);
    mn_add(&n, "-", 0, 0);
    if (!g_pick) {
      mn_add(&n, "Colar", "Ctrl+V", CM_PASTE);
      mn_add(&n, "Selecionar tudo", "Ctrl+A", CM_ALL);
      mn_add(&n, "-", 0, 0);
    }
    mn_add(&n, "Atualizar", "F5", CM_REF);
    mn_add(&n, "Copiar caminho da pasta", "", CM_COPY);
    if (!g_pick) mn_add(&n, "Abrir a Lixeira", "", CM_TRASH);
  }
  mn_kind = MN_CTX;
  mn_x = x;
  mn_y = y;
  mn_hot = -1;
}

static void combo_menu(int kind, int x, int y) {
  int n = 0, i;
  mn_items[0].t = 0;
  if (kind == MN_FILTER)
    for (i = 0; i < g_nflt; i++) mn_add(&n, g_flt_lab[i], "", ID_FLT0 + i);
  else
    for (i = 0; i < g_nx; i++) mn_add(&n, g_xopt[i], "", ID_X0 + i);
  if (!n) return;
  mn_kind = kind;
  mn_x = x;
  mn_y = y;
  mn_hot = -1;
}

/* ------------------------------------------------------------- confirmacao */
#define DK_DEL 1
#define DK_OVER 2
#define DK_MSG 3
static int dk;
static char dk_title[64];
static char dk_msg[400];

static void dk_open(int kind, const char* title, const char* msg) {
  dk = kind;
  scopy(dk_title, title, (int)sizeof(dk_title));
  scopy(dk_msg, msg, (int)sizeof(dk_msg));
  mn_kind = 0;
}

static void ask_delete(void) {
  int* t = g_tgt;
  int n = targets(t, g_cap);
  int perm = g_del_perm || in_trash(g_path);
  char m[400], nm[300];
  struct k_direntl* e;
  if (!n) return;
  e = &g_ent[t[0]];
  cp_to_u8(e->name, nm, (int)sizeof(nm));
  if (n > 1)
    snprintf(m, sizeof(m), perm ? "Tem certeza de que deseja apagar de vez estes %d itens?\n(n\xc3\xa3o d\xc3\xa1 para desfazer)"
                                : "Tem certeza de que deseja mover estes %d itens para a Lixeira?", n);
  else if (perm)
    snprintf(m, sizeof(m), "Tem certeza de que deseja apagar de vez %s \"%s\"?\n(n\xc3\xa3o d\xc3\xa1 para desfazer)",
             e->dir ? "a pasta" : "o arquivo", nm);
  else
    snprintf(m, sizeof(m), "Tem certeza de que deseja mover %s \"%s\" para a Lixeira?",
             e->dir ? "a pasta" : "o arquivo", nm);
  dk_open(DK_DEL, perm ? "Excluir permanentemente" : n > 1 ? "Excluir itens" : e->dir ? "Excluir pasta" : "Excluir arquivo", m);
}

/* ------------------------------------------------------------- respostas */
static void pick_target(char* out, int max) {
  struct k_direntl* e = sel_ent();
  int l;
  copy_str(out, g_path, max);
  if (e && e->dir) cat_str(out, e->name, max);
  l = (int)strlen(out);
  if (l > 3 && out[l - 1] == '\\') out[l - 1] = 0;
}

static void pick_write(const char* b) {
  if (g_pick_out[0]) k_fsave(g_pick_out, b, (int)strlen(b));
}

/* /PICK: OK com a pasta marcada (ou a aberta); 0 = cancelado */
static void pick_answer(int ok) {
  char b[PATHMAX + 8];
  if (!g_pick || g_pick_done) return;
  g_pick_done = 1;
  if (ok && g_pick == PK_DIR) {
    char t[PATHMAX];
    pick_target(t, PATHMAX);
    snprintf(b, sizeof(b), "OK %s\n", t);
  } else
    copy_str(b, "CANCEL\n", (int)sizeof(b));
  pick_write(b);
}

/* /OPEN /SAVE: OK com o arquivo */
static void pick_answer_file(const char* full) {
  char b[PATHMAX + 64];
  if (g_pick_done) return;
  g_pick_done = 1;
  snprintf(b, sizeof(b), "OK %s\nFILTRO %d\nEXTRA %d\n", full, g_flt, g_xsel);
  pick_write(b);
}

static int run = 1;

/* /OPEN MULTI: varios arquivos. O primeiro vai no OK (quem so le o OK fica
 * com ele), os outros em linhas "MAIS <caminho>" e o fim em "FIM". */
static void pick_answer_files(char** full, int n) {
  int i, o, cap = 64 + n * (PATHMAX + 8);
  char* b;
  if (g_pick_done || n <= 0) return;
  if (n == 1) {
    pick_answer_file(full[0]);
    return;
  }
  b = (char*)malloc((size_t)cap);
  if (!b) {
    pick_answer_file(full[0]);
    return;
  }
  g_pick_done = 1;
  o = snprintf(b, (size_t)cap, "OK %s\nFILTRO %d\nEXTRA %d\n", full[0], g_flt, g_xsel);
  for (i = 1; i < n && o < cap - PATHMAX - 16; i++) o += snprintf(b + o, (size_t)(cap - o), "MAIS %s\n", full[i]);
  snprintf(b + o, (size_t)(cap - o), "FIM\n");
  pick_write(b);
  free(b);
}

/* Arquivos (nao pastas) marcados que a lista mostra, na ordem dela */
static int marked_files(int* out, int max) {
  int i, n = 0;
  for (i = 0; i < g_nv && n < max; i++)
    if (row_marked(i) && !g_ent[g_vis[i]].dir) out[n++] = g_vis[i];
  return n;
}

/* /OPEN MULTI: o Nome mostra os marcados como no Windows: "a.txt" "b.txt"
 * (um so: o nome puro). Sem marcas, o arquivo do cursor. */
static void fname_from_marks(void) {
  char t[512];
  int idx[256], n, i, o = 0;
  struct k_direntl* e;
  n = g_nmark > 0 ? marked_files(idx, 256) : 0;
  if (n == 0) {
    e = sel_ent();
    if (e && !e->dir) gui_edit_set(&g_fname, e->name);
    return;
  }
  if (n == 1) {
    gui_edit_set(&g_fname, g_ent[idx[0]].name);
    return;
  }
  t[0] = 0;
  for (i = 0; i < n; i++) {
    int l = (int)strlen(g_ent[idx[i]].name);
    if (o + l + 4 >= (int)sizeof(t)) break;   /* o campo enche: a resposta usa as marcas */
    o += snprintf(t + o, sizeof(t) - (size_t)o, "%s\"%s\"", o ? " " : "", g_ent[idx[i]].name);
  }
  gui_edit_set(&g_fname, t);
}

static void marks_status(void) {
  char b[80];
  if (g_nmark <= 0) return;
  snprintf(b, sizeof(b), "%d item(ns) marcado(s)", g_nmark);
  set_status(b);
}

/* /OPEN MULTI com o Nome entre aspas: os marcados ou, sem marcas, os nomes
 * digitados ("a.txt" "b.txt", na pasta aberta). 1 = tratado (respondeu ou
 * avisou de um nome que nao existe); 0 = segue o Abrir de um arquivo so. */
static int multi_accept(const char* nm) {
  int idx[1024], n, i, cnt = 0, ok = 1;
  char** full;
  if (!g_multi || nm[0] != '"') return 0;
  n = g_nmark > 0 ? marked_files(idx, 1024) : 0;
  full = (char**)malloc(sizeof(char*) * 1024);
  if (!full) return 0;
  if (n > 0) {
    for (i = 0; i < n; i++) {
      full[cnt] = (char*)malloc(PATHMAX);
      if (!full[cnt]) break;
      copy_str(full[cnt], g_path, PATHMAX);
      cat_str(full[cnt], g_ent[idx[i]].name, PATHMAX);
      cnt++;
    }
  } else {
    const char* p = nm;
    while (*p && cnt < 1024) {
      char one[PATHMAX];
      int k = 0;
      while (*p == ' ') p++;
      if (*p != '"') break;
      p++;
      while (*p && *p != '"' && k < PATHMAX - 1) one[k++] = *p++;
      one[k] = 0;
      if (*p == '"') p++;
      if (!k) continue;
      full[cnt] = (char*)malloc(PATHMAX);
      if (!full[cnt]) break;
      if (one[1] == ':') copy_str(full[cnt], one, PATHMAX);
      else {
        copy_str(full[cnt], g_path, PATHMAX);
        cat_str(full[cnt], one, PATHMAX);
      }
      if (k_fsize(full[cnt]) < 0) {
        char m[400], u[300];
        cp_to_u8(one, u, (int)sizeof(u));
        snprintf(m, sizeof(m), "%s\nArquivo n\xc3\xa3o encontrado.\nVerifique o nome e tente de novo.", u);
        dk_open(DK_MSG, g_pick_title[0] ? g_pick_title : "Abrir", m);
        free(full[cnt]);
        ok = 0;
        break;
      }
      cnt++;
    }
  }
  if (ok && cnt > 0) {
    pick_answer_files(full, cnt);
    run = 0;
  }
  for (i = 0; i < cnt; i++) free(full[i]);
  free(full);
  return ok ? cnt > 0 : 1;
}


/* Abrir / Salvar do /OPEN /SAVE: o Nome (ou a pasta marcada) */
static void file_accept(void) {
  char nm[PATHMAX], full[PATHMAX];
  int n, i;
  copy_str(nm, g_fname.text, PATHMAX);
  i = 0;
  while (nm[i] == ' ') i++;
  if (i) memmove(nm, nm + i, strlen(nm + i) + 1);
  n = (int)strlen(nm);
  while (n > 0 && (nm[n - 1] == ' ')) nm[--n] = 0;
  if (g_pick == PK_OPEN && multi_accept(nm)) return;
  if (!n) {
    struct k_direntl* e = sel_ent();
    if (is_up_row(g_sel)) go_up();
    else if (e && e->dir) open_sel();
    return;
  }
  if (strchr(nm, '*') || strchr(nm, '?')) {
    /* curinga: vira o filtro da lista */
    gui_edit_set(&g_name, nm);
    gui_edit_set(&g_fname, "");
    name_changed();
    return;
  }
  if (nm[1] == ':') copy_str(full, nm, PATHMAX);
  else if (nm[0] == '\\') snprintf(full, PATHMAX, "%c:%s", g_path[0], nm);
  else {
    copy_str(full, g_path, PATHMAX);
    cat_str(full, nm, PATHMAX);
  }
  if (dir_exists(full)) {
    go(full, 1);
    gui_edit_set(&g_fname, "");
    return;
  }
  if (g_pick == PK_OPEN) {
    if (k_fsize(full) < 0) {
      char ext[16], t2[PATHMAX], m[400], u[300];
      if (!strchr(nm, '.') && pick_default_ext(ext, (int)sizeof(ext))) {
        copy_str(t2, full, PATHMAX);
        cat_str(t2, ext, PATHMAX);
        if (k_fsize(t2) >= 0) {
          pick_answer_file(t2);
          run = 0;
          return;
        }
      }
      cp_to_u8(nm, u, (int)sizeof(u));
      snprintf(m, sizeof(m), "%s\nArquivo n\xc3\xa3o encontrado.\nVerifique o nome e tente de novo.", u);
      dk_open(DK_MSG, g_pick_title[0] ? g_pick_title : "Abrir", m);
      return;
    }
    pick_answer_file(full);
    run = 0;
    return;
  }
  /* Salvar como: sem extensao ganha a do filtro (*.txt -> .txt) */
  {
    char ext[16];
    const char* base = strrchr(full, '\\');
    base = base ? base + 1 : full;
    if (!strchr(base, '.') && pick_default_ext(ext, (int)sizeof(ext))) cat_str(full, ext, PATHMAX);
  }
  copy_str(g_target, full, PATHMAX);
  if (k_fsize(full) >= 0) {
    char m[400], u[300];
    const char* base = strrchr(full, '\\');
    cp_to_u8(base ? base + 1 : full, u, (int)sizeof(u));
    snprintf(m, sizeof(m), "%s j\xc3\xa1 existe.\nDeseja substitu\xc3\xad-lo?", u);
    dk_open(DK_OVER, "Confirmar Salvar como", m);
    return;
  }
  pick_answer_file(full);
  run = 0;
}

/* ------------------------------------------------------------- comandos */
static void cmd_run(int id) {
  mn_kind = 0;
  switch (id) {
    case CM_OPEN:
      if (g_pick >= PK_OPEN) {
        struct k_direntl* e = sel_ent();
        if (e && !e->dir) {
          gui_edit_set(&g_fname, e->name);
          file_accept();
        } else
          open_sel();
      } else
        open_sel();
      break;
    case CM_LINK: make_shortcut(); break;
    case CM_REN:
      if (sel_ent()) start_rename();
      break;
    case CM_DEL:
      g_del_perm = 0;
      if (has_targets()) ask_delete();
      break;
    case CM_CUT: clip_files(1); break;
    case CM_CPY: clip_files(0); break;
    case CM_PASTE: paste_into(g_path); break;
    case CM_PASTE_IN: {
      struct k_direntl* e = sel_ent();
      char d[PATHMAX];
      if (!e || !e->dir) break;
      copy_str(d, g_path, PATHMAX);
      cat_str(d, e->name, PATHMAX);
      cat_str(d, "\\", PATHMAX);
      paste_into(d);
      break;
    }
    case CM_ALL: mark_all(); break;
    case CM_TRASH: {
      char r[PATHMAX];
      trash_root(g_path[0] ? g_path[0] : 'D', r, PATHMAX);
      if (mkdir_p(r) != 0) {
        set_status("nao consegui criar a Lixeira");
        break;
      }
      places_init();
      cat_str(r, "\\", PATHMAX);
      go(r, 1);
      break;
    }
    case CM_COPY: {
      char p[PATHMAX], u[PATHMAX * 2];
      struct k_direntl* e = sel_ent();
      copy_str(p, g_path, PATHMAX);
      if (e) cat_str(p, e->name, PATHMAX);
      cp_to_u8(p, u, (int)sizeof(u));
      k_clip_set(u, -1);
      set_status("caminho copiado");
      break;
    }
    case CM_NEWDIR: make_dir(); break;
    case CM_NEWFILE: make_file(); break;
    case CM_REF:
      load_dir(g_path);
      set_status("lista atualizada");
      break;
    default:
      if (id >= ID_FLT0 && id < ID_FLT0 + 8) {
        g_flt = id - ID_FLT0;
        load_dir(g_path);
      } else if (id >= ID_X0 && id < ID_X0 + 8)
        g_xsel = id - ID_X0;
      break;
  }
}

/* ------------------------------------------------------------- lugares */
#define NPL 20
static char pl_lab[NPL][48];
static char pl_path[NPL][PATHMAX];
static int pl_kind[NPL];   /* 0 cabecalho, 1 lugar, 3 unidade */
static int pl_ico[NPL];    /* IC_*: icone de linha */
static int npl;

/* icones de linha (painel da esquerda, emblema das pastas) */
#define IC_HOME 1
#define IC_DESK 2
#define IC_DOWN 3
#define IC_DOC 4
#define IC_IMG 5
#define IC_TRASH 6
#define IC_GEAR 7
#define IC_DRIVE 8
#define IC_FOLDER 9
#define IC_USB 10
#define IC_MEM 11
#define IC_NOTE 12
#define IC_PLAY 13
#define IC_COPY 14
#define IC_PASTE 15
#define IC_REN 16
#define IC_DEL 17
#define IC_NEWDIR 18
#define IC_GRID 19
#define IC_LIST 20
#define IC_BACK 21
#define IC_FWD 22
#define IC_SEARCH 23
#define IC_CODE 24

static void pl_add(const char* lab, const char* path, int kind, int ico) {
  if (npl >= NPL) return;
  scopy(pl_lab[npl], lab, 48);
  copy_str(pl_path[npl], path, PATHMAX);
  pl_kind[npl] = kind;
  pl_ico[npl] = ico;
  npl++;
}

static void places_init(void) {
  unsigned mask = k_drive_mask();
  char d[PATHMAX];
  int L;
  npl = 0;
  pl_add("Locais", "", 0, 0);
  if (desktop_dir(d, PATHMAX) == 0) {
    /* as pastas do usuario do sistema, ao lado da Area de Trabalho
     * (D:\USER\DEFAULT\...): as mesmas do Firefox e dos programas do
     * Windows (o WINE.DLL aponta Downloads, Documentos e Imagens para ca) */
    static const char* const up[3] = {"DOWNLOADS\\", "DOCUMENTS\\", "IMAGES\\"};
    static const char* const upl[3] = {"Downloads", "Documentos", "Imagens"};
    static const int upi[3] = {IC_DOWN, IC_DOC, IC_IMG};
    char u[PATHMAX];
    int i;
    copy_str(u, d, PATHMAX);
    path_parent(u); /* ...\USER\DEFAULT\ */
    pl_add("In\xc3\xad" "cio", u, 1, IC_HOME);
    pl_add("\xc3\x81rea de Trabalho", d, 1, IC_DESK);
    for (i = 0; i < 3; i++) {
      char p[PATHMAX];
      copy_str(p, u, PATHMAX);
      cat_str(p, up[i], PATHMAX);
      if (dir_exists(p)) pl_add(upl[i], p, 1, upi[i]);
    }
    if (!g_pick) {
      char t[PATHMAX];
      copy_str(t, u, PATHMAX);
      cat_str(t, "Trash\\", PATHMAX);
      /* a Lixeira existe sempre (o atalho Lixeira.LNK do desktop abre ela) */
      if (!dir_exists(t)) mkdir_p(t);
      if (dir_exists(t)) pl_add("Lixeira", t, 1, IC_TRASH);
    }
  }
  if (g_pick == PK_DIR) {
    static const char* const pk[2] = {"D:\\REPO\\", "D:\\SRC\\"};
    static const char* const pkl[2] = {"Reposit\xc3\xb3rios", "Fontes (SRC)"};
    int i;
    for (i = 0; i < 2; i++)
      if (dir_exists(pk[i])) pl_add(pkl[i], pk[i], 1, IC_CODE);
  } else {
    if (dir_exists("D:\\SODOS\\")) pl_add("Sistema", "D:\\SODOS\\", 1, IC_GEAR);
  }
  pl_add("Unidades", "", 0, 0);
  for (L = 0; L < 26 && npl < NPL; L++) {
    char lab[48], p[4];
    if (!(mask & (1u << L)) || L < 2) continue;
    if (L == 'U' - 'A') snprintf(lab, sizeof(lab), "%c:  Pendrive", 'A' + L);
    else if (L == 'Z' - 'A') snprintf(lab, sizeof(lab), "%c:  Mem\xc3\xb3ria", 'A' + L);
    else snprintf(lab, sizeof(lab), "%c:  Disco local", 'A' + L);
    p[0] = (char)('A' + L);
    p[1] = ':';
    p[2] = '\\';
    p[3] = 0;
    pl_add(lab, p, 3, L == 'U' - 'A' ? IC_USB : L == 'Z' - 'A' ? IC_MEM : IC_DRIVE);
  }
}

/* ------------------------------------------------------------- desenho */
/* Layout (2026-12-05, pedido do usuario): painel da esquerda inteiro (Locais,
 * Unidades) e, a direita, Voltar/Avancar + o caminho em trilha + a lupa; o
 * nome da pasta grande com Nova pasta, Copiar, Colar, Renomear, Excluir e
 * Lista/Icones; a lista num cartao redondo; a barra de status embaixo.
 * Temas Glasses: o painel da esquerda e vidro fosco (k_gui_transp com
 * K_TRANSP_VIDRO: o WIN borra o que esta atras da janela). */
static int top_h, cmd_h, nav_w, bot_h, stat_h, row_h, head_h;
static int lx, ly, lw, lh;          /* cartao da lista (com o cabecalho) */
static int cx0, cw0;                /* area da direita */
static int g_rows = 10;             /* lista: linhas visiveis; icones: itens visiveis */
static int tile_w, tile_h;
static int g_view;                  /* 0 lista, 1 icones */
static int sb_drag, sb_off;
static int col_date_x, col_type_x, col_size_x;   /* 0 = coluna escondida */

static struct font f_bold, f_big, f_bigl;  /* negrito; titulo negrito e fino */
static int g_glass;                 /* tema Glasses: painel de vidro */
static unsigned side_bg, side_hot, side_sel, side_line;
#define GLASS_A_BG 185              /* opacidade (0..255) do painel de vidro */
#define GLASS_A_HOT 205
#define GLASS_A_SEL 220

#define H_CRUMB 21
#define H_VIEW 22
#define H_SBTN 23

/* fontes a mais: negrito do tamanho da interface e o titulo (1,45x) */
static void fonts_extra(int px) {
  static const char* const bd[] = {"INTERBD.TTF", "DEJAVUBD.TTF", "MONTSBD.TTF"};
  static const char* const rg[] = {"INTER.TTF", "NOTOSANS.TTF", "DEJAVU.TTF"};
  int i, n, big = px * 145 / 100;
  unsigned char* d;
  for (i = 0; i < 3 && !f_bold.ok; i++)
    if ((d = font_file(bd[i], &n)) != 0) {
      if (font_build(&f_bold, d, n, px) == 0) font_build(&f_big, d, n, big);
      free(d);
    }
  for (i = 0; i < 3 && !f_bigl.ok; i++)
    if ((d = font_file(rg[i], &n)) != 0) {
      font_build(&f_bigl, d, n, big);
      free(d);
    }
  if (!f_bold.ok) f_bold = f_ui;
  if (!f_big.ok) f_big = f_bold;
  if (!f_bigl.ok) f_bigl = f_big;
}

/* tema: o painel de vidro so nos Glasses (e so muda quando o tema muda) */
static void glass_sync(void) {
  k_ui_theme_t t;
  int g;
  memset(&t, 0, sizeof(t));
  k_ui_theme(0, &t);
  g = !g_pick && t.name[0] && (strncmp(t.name, "GLASSES", 7) == 0 || strncmp(t.name, "glasses", 7) == 0);
  if (g != g_glass) {
    g_glass = g;
    k_gui_transp(g ? 1 | K_TRANSP_VIDRO : 0);
  }
  {
    unsigned acc = P.focus;
    if (g_glass) {
      side_bg = P.dark ? 0x16202A : 0xEEF3F7;
      side_hot = P.dark ? 0x26323E : 0xFFFFFF;
      side_sel = mixc(side_bg, acc, P.dark ? 120 : 90);
    } else {
      side_bg = P.dark ? mixc(P.bar_bg, 0x000000, 40) : mixc(P.bar_bg, 0x000000, 12);
      side_hot = mixc(side_bg, acc, P.dark ? 35 : 25);
      side_sel = mixc(side_bg, acc, P.dark ? 80 : 55);
    }
    side_line = mixc(side_bg, P.text, P.dark ? 30 : 25);
    /* as cores do vidro sao achadas pela cor exata (glass_mark): nao podem
     * coincidir */
    if (side_hot == side_bg) side_hot ^= 0x000001;
    if (side_sel == side_bg || side_sel == side_hot) side_sel ^= 0x000002;
  }
}

/* Painel de vidro: os pixels do fundo, do realce e da selecao do painel
 * ficam meio transparentes (o WIN borra o que esta atras); texto e icones
 * continuam opacos. */
static void glass_mark(int x0, int y0, int w, int h) {
  unsigned pb = px_of(side_bg) & 0xFFFFFFu, ph = px_of(side_hot) & 0xFFFFFFu,
           ps = px_of(side_sel) & 0xFFFFFFu;
  int x, y;
  if (!g_glass) return;
  for (y = y0; y < y0 + h && y < fbh; y++) {
    unsigned* r = fb + y * fbw;
    for (x = x0; x < x0 + w && x < fbw; x++) {
      unsigned c = r[x] & 0xFFFFFFu;
      if (c == pb) r[x] = c | ((unsigned)GLASS_A_BG << 24);
      else if (c == ph) r[x] = c | ((unsigned)GLASS_A_HOT << 24);
      else if (c == ps) r[x] = c | ((unsigned)GLASS_A_SEL << 24);
    }
  }
}

/* ---- primitivas suavizadas */
static void bpx(int x, int y, unsigned rgb, int a) {
  unsigned *p, s, r, g, b, na;
  if (a <= 0 || x < clx0 || y < cly0 || x >= clx1 || y >= cly1) return;
  p = fb + y * fbw + x;
  if (a >= 255) {
    *p = px_of(rgb);
    return;
  }
  s = *p;
  na = 255u - (unsigned)a;
  r = (((rgb >> 16) & 255u) * (unsigned)a + (s & 255u) * na) / 255u;
  g = (((rgb >> 8) & 255u) * (unsigned)a + ((s >> 8) & 255u) * na) / 255u;
  b = ((rgb & 255u) * (unsigned)a + ((s >> 16) & 255u) * na) / 255u;
  *p = 0xFF000000u | (b << 16) | (g << 8) | r;
}

static int isq(int v) {
  int r = 0, b = 1 << 30;
  if (v <= 0) return 0;
  while (b > v) b >>= 2;
  while (b) {
    if (v >= r + b) {
      v -= r + b;
      r = (r >> 1) + b;
    } else
      r >>= 1;
    b >>= 2;
  }
  return r;
}

/* cobertura (0..255) do pixel (xx, yy) do canto de raio r (centro em r, r) */
static int corner_cov(int xx, int yy, int r) {
  int i, j, n = 0, c = r * 8, rr = r * 8 * r * 8;
  for (j = 0; j < 4; j++)
    for (i = 0; i < 4; i++) {
      int sx = xx * 8 + 1 + 2 * i - c, sy = yy * 8 + 1 + 2 * j - c;
      if (sx * sx + sy * sy <= rr) n++;
    }
  return n * 255 / 16;
}

/* retangulo de cantos redondos (suavizados) */
static void rrect(int x, int y, int w, int h, int r, unsigned rgb) {
  int yy, xx;
  if (w <= 0 || h <= 0) return;
  if (r * 2 > h) r = h / 2;
  if (r * 2 > w) r = w / 2;
  if (r <= 0) {
    fill(x, y, w, h, rgb);
    return;
  }
  fill(x, y + r, w, h - 2 * r, rgb);
  for (yy = 0; yy < r; yy++) {
    fill(x + r, y + yy, w - 2 * r, 1, rgb);
    fill(x + r, y + h - 1 - yy, w - 2 * r, 1, rgb);
    for (xx = 0; xx < r; xx++) {
      int a = corner_cov(xx, yy, r);
      if (!a) continue;
      bpx(x + xx, y + yy, rgb, a);
      bpx(x + w - 1 - xx, y + yy, rgb, a);
      bpx(x + xx, y + h - 1 - yy, rgb, a);
      bpx(x + w - 1 - xx, y + h - 1 - yy, rgb, a);
    }
  }
}

/* com borda de 1 px */
static void rrect2(int x, int y, int w, int h, int r, unsigned border, unsigned in) {
  rrect(x, y, w, h, r, border);
  rrect(x + 1, y + 1, w - 2, h - 2, r > 1 ? r - 1 : 0, in);
}

/* segmento suavizado; pontas e espessura t em 1/16 px */
static void aline(int x0, int y0, int x1, int y1, int t, unsigned c) {
  int bx0 = (x0 < x1 ? x0 : x1) - t, bx1 = (x0 > x1 ? x0 : x1) + t;
  int by0 = (y0 < y1 ? y0 : y1) - t, by1 = (y0 > y1 ? y0 : y1) + t;
  long long dx = x1 - x0, dy = y1 - y0, L2 = dx * dx + dy * dy;
  int px, py;
  for (py = by0 >> 4; py <= (by1 >> 4); py++)
    for (px = bx0 >> 4; px <= (bx1 >> 4); px++) {
      long long qx = px * 16 + 8 - x0, qy = py * 16 + 8 - y0, tt = 0, ex, ey;
      int d, cov;
      if (L2 > 0) {
        tt = qx * dx + qy * dy;
        if (tt < 0) tt = 0;
        if (tt > L2) tt = L2;
      }
      ex = qx - (L2 > 0 ? dx * tt / L2 : 0);
      ey = qy - (L2 > 0 ? dy * tt / L2 : 0);
      d = isq((int)(ex * ex + ey * ey));
      cov = (t / 2 + 8 - d) * 255 / 16;
      if (cov > 255) cov = 255;
      if (cov > 0) bpx(px, py, c, cov);
    }
}

/* circulo (anel) suavizado: centro e raio em 1/16 px */
static void aring(int cx, int cy, int r, int t, unsigned c) {
  int px, py;
  for (py = (cy - r - t) >> 4; py <= (cy + r + t) >> 4; py++)
    for (px = (cx - r - t) >> 4; px <= (cx + r + t) >> 4; px++) {
      int qx = px * 16 + 8 - cx, qy = py * 16 + 8 - cy, d = isq(qx * qx + qy * qy) - r, cov;
      if (d < 0) d = -d;
      cov = (t / 2 + 8 - d) * 255 / 16;
      if (cov > 255) cov = 255;
      if (cov > 0) bpx(px, py, c, cov);
    }
}

static void adisc(int cx, int cy, int r, unsigned c) {
  int px, py;
  for (py = (cy - r - 16) >> 4; py <= (cy + r + 16) >> 4; py++)
    for (px = (cx - r - 16) >> 4; px <= (cx + r + 16) >> 4; px++) {
      int qx = px * 16 + 8 - cx, qy = py * 16 + 8 - cy, d = isq(qx * qx + qy * qy), cov;
      cov = (r + 8 - d) * 255 / 16;
      if (cov > 255) cov = 255;
      if (cov > 0) bpx(px, py, c, cov);
    }
}

/* Icones de linha numa grade 16x16 (pontos em meias unidades: 3 = 1,5) */
static int ic_x, ic_y, ic_s, ic_t;
static unsigned ic_c;
#define IX(v) (ic_x * 16 + (v) * ic_s / 2)
#define IY(v) (ic_y * 16 + (v) * ic_s / 2)
static void ic_poly(const signed char* p, int n, int closed) {
  int i;
  for (i = 0; i + 1 < n; i++) aline(IX(p[2 * i]), IY(p[2 * i + 1]), IX(p[2 * i + 2]), IY(p[2 * i + 3]), ic_t, ic_c);
  if (closed && n > 2) aline(IX(p[2 * n - 2]), IY(p[2 * n - 1]), IX(p[0]), IY(p[1]), ic_t, ic_c);
}
#define POLY(closed, ...)                                     \
  do {                                                        \
    static const signed char pp_[] = {__VA_ARGS__};           \
    ic_poly(pp_, (int)(sizeof(pp_) / 2), closed);             \
  } while (0)

static void line_icon(int kind, int x, int y, int s, unsigned c) {
  ic_x = x;
  ic_y = y;
  ic_s = s;
  ic_c = c;
  ic_t = s * 3 / 2 > 16 ? s * 3 / 2 : 16;   /* 1,5 px num icone de 16 */
  switch (kind) {
    case IC_HOME:
      POLY(0, 3, 16, 16, 4, 29, 16);
      POLY(0, 7, 13, 7, 28, 25, 28, 25, 13);
      POLY(0, 13, 28, 13, 20, 19, 20, 19, 28);
      break;
    case IC_DESK:
      POLY(1, 3, 5, 29, 5, 29, 22, 3, 22);
      POLY(0, 16, 22, 16, 27);
      POLY(0, 10, 28, 22, 28);
      break;
    case IC_DOWN:
      POLY(0, 16, 4, 16, 20);
      POLY(0, 9, 13, 16, 20, 23, 13);
      POLY(0, 4, 22, 4, 28, 28, 28, 28, 22);
      break;
    case IC_DOC:
      POLY(1, 7, 3, 20, 3, 25, 8, 25, 29, 7, 29);
      POLY(0, 20, 3, 20, 8, 25, 8);
      POLY(0, 11, 15, 21, 15);
      POLY(0, 11, 20, 21, 20);
      POLY(0, 11, 25, 18, 25);
      break;
    case IC_IMG:
      POLY(1, 3, 5, 29, 5, 29, 27, 3, 27);
      POLY(0, 6, 24, 13, 15, 18, 21, 21, 18, 26, 24);
      aring(IX(21), IY(11), ic_s * 5 / 4, ic_t, c);
      break;
    case IC_TRASH:
      POLY(0, 4, 8, 28, 8);
      POLY(0, 12, 8, 12, 4, 20, 4, 20, 8);
      POLY(0, 7, 8, 9, 29, 23, 29, 25, 8);
      POLY(0, 13, 13, 13, 24);
      POLY(0, 19, 13, 19, 24);
      break;
    case IC_GEAR: {
      int k;
      static const signed char tx[8][4] = {{16, 2, 16, 6}, {26, 6, 23, 9}, {30, 16, 26, 16}, {26, 26, 23, 23},
                                            {16, 30, 16, 26}, {6, 26, 9, 23}, {2, 16, 6, 16}, {6, 6, 9, 9}};
      aring(IX(16), IY(16), ic_s * 9 / 2, ic_t, c);
      aring(IX(16), IY(16), ic_s * 3 / 2, ic_t, c);
      for (k = 0; k < 8; k++) aline(IX(tx[k][0]), IY(tx[k][1]), IX(tx[k][2]), IY(tx[k][3]), ic_t + 8, c);
      break;
    }
    case IC_DRIVE:
      POLY(1, 3, 10, 29, 10, 29, 22, 3, 22);
      POLY(0, 7, 16, 16, 16);
      adisc(IX(23), IY(16), ic_s, c);
      break;
    case IC_USB:
      POLY(1, 11, 3, 21, 3, 21, 11, 11, 11);
      POLY(1, 8, 11, 24, 11, 24, 29, 8, 29);
      break;
    case IC_MEM:
      POLY(1, 7, 7, 25, 7, 25, 25, 7, 25);
      POLY(0, 12, 3, 12, 7);
      POLY(0, 20, 3, 20, 7);
      POLY(0, 12, 25, 12, 29);
      POLY(0, 20, 25, 20, 29);
      POLY(0, 3, 12, 7, 12);
      POLY(0, 3, 20, 7, 20);
      POLY(0, 25, 12, 29, 12);
      POLY(0, 25, 20, 29, 20);
      break;
    case IC_FOLDER:
    case IC_CODE:
      POLY(1, 3, 6, 12, 6, 15, 9, 29, 9, 29, 27, 3, 27);
      if (kind == IC_CODE) {
        POLY(0, 13, 14, 10, 18, 13, 22);
        POLY(0, 19, 14, 22, 18, 19, 22);
      }
      break;
    case IC_NOTE:
      POLY(0, 13, 24, 13, 5, 26, 3, 26, 21);
      adisc(IX(10), IY(24), ic_s * 3 / 2, c);
      adisc(IX(23), IY(21), ic_s * 3 / 2, c);
      break;
    case IC_PLAY:
      POLY(1, 10, 6, 26, 16, 10, 26);
      break;
    case IC_COPY:
      POLY(1, 10, 3, 27, 3, 27, 22, 10, 22);
      POLY(0, 6, 9, 5, 9, 5, 29, 21, 29, 21, 27);
      break;
    case IC_PASTE:
      POLY(1, 6, 6, 26, 6, 26, 29, 6, 29);
      POLY(1, 11, 3, 21, 3, 21, 9, 11, 9);
      break;
    case IC_REN:
      POLY(1, 3, 9, 29, 9, 29, 23, 3, 23);
      POLY(0, 10, 13, 10, 19);
      POLY(0, 8, 13, 12, 13);
      POLY(0, 8, 19, 12, 19);
      break;
    case IC_DEL:
      POLY(0, 4, 8, 28, 8);
      POLY(0, 12, 8, 12, 4, 20, 4, 20, 8);
      POLY(0, 7, 8, 9, 29, 23, 29, 25, 8);
      break;
    case IC_NEWDIR:
      POLY(0, 15, 27, 3, 27, 3, 6, 12, 6, 15, 9, 29, 9, 29, 15);
      POLY(0, 24, 18, 24, 30);
      POLY(0, 18, 24, 30, 24);
      break;
    case IC_GRID:
      POLY(1, 4, 4, 14, 4, 14, 14, 4, 14);
      POLY(1, 18, 4, 28, 4, 28, 14, 18, 14);
      POLY(1, 4, 18, 14, 18, 14, 28, 4, 28);
      POLY(1, 18, 18, 28, 18, 28, 28, 18, 28);
      break;
    case IC_LIST:
      POLY(0, 10, 7, 28, 7);
      POLY(0, 10, 16, 28, 16);
      POLY(0, 10, 25, 28, 25);
      adisc(IX(5), IY(7), ic_s, c);
      adisc(IX(5), IY(16), ic_s, c);
      adisc(IX(5), IY(25), ic_s, c);
      break;
    case IC_BACK:
    case IC_FWD:
      if (kind == IC_BACK) {
        POLY(0, 28, 16, 5, 16);
        POLY(0, 14, 7, 5, 16, 14, 25);
      } else {
        POLY(0, 4, 16, 27, 16);
        POLY(0, 18, 7, 27, 16, 18, 25);
      }
      break;
    case IC_SEARCH:
      aring(IX(14), IY(14), ic_s * 9 / 2, ic_t, c);
      POLY(0, 21, 21, 28, 28);
      break;
  }
}

/* ---- icones coloridos das pastas e arquivos */
static int up_eq(const char* a, const char* b) { return ci_cmp(a, b) == 0; }

/* pasta conhecida: cor e emblema */
static void folder_style(const char* nm, unsigned* dark, unsigned* light, int* emb) {
  *dark = 0xE3A33A;
  *light = 0xFFC94D;
  *emb = 0;
  if (up_eq(nm, "DOCUMENTS") || up_eq(nm, "DOCUMENTOS") || up_eq(nm, "DOCS")) {
    *dark = 0x2D7FE0;
    *light = 0x4FA6FF;
    *emb = IC_DOC;
  } else if (up_eq(nm, "DOWNLOADS")) {
    *dark = 0x0E9C8C;
    *light = 0x2ED3BE;
    *emb = IC_DOWN;
  } else if (up_eq(nm, "IMAGES") || up_eq(nm, "IMAGENS") || up_eq(nm, "PICTURES") || up_eq(nm, "WALLPAPERS") ||
             up_eq(nm, "FOTOS")) {
    *dark = 0xE07A1A;
    *light = 0xFFA43B;
    *emb = IC_IMG;
  } else if (up_eq(nm, "MUSIC") || up_eq(nm, "MUSICA") || up_eq(nm, "M\x9aSICA")) {
    *dark = 0x1E88E5;
    *light = 0x5DB2F5;
    *emb = IC_NOTE;
  } else if (up_eq(nm, "VIDEOS") || up_eq(nm, "V\xa1" "DEOS")) {
    *dark = 0x7C4DDB;
    *light = 0xA585F7;
    *emb = IC_PLAY;
  } else if (up_eq(nm, "DESKTOP")) {
    *dark = 0x2D7FE0;
    *light = 0x4FA6FF;
    *emb = IC_DESK;
  } else if (up_eq(nm, "TRASH")) {
    *dark = 0x6B7785;
    *light = 0x95A2B0;
    *emb = IC_TRASH;
  }
}

static void icon_folder(int x, int y, int s, const char* nm) {
  unsigned dk, lt;
  int emb, r = s / 8 > 1 ? s / 8 : 1;
  folder_style(nm, &dk, &lt, &emb);
  rrect(x + s / 16, y + s * 3 / 16, s * 6 / 16, s * 4 / 16, r, dk);
  rrect(x + s / 16, y + s * 4 / 16, s * 14 / 16, s * 10 / 16, r, dk);
  rrect(x + s / 16, y + s * 6 / 16, s * 14 / 16, s * 9 / 16, r, lt);
  if (emb && s >= 18) {
    int es = s * 7 / 16;
    line_icon(emb, x + s / 2 - es / 2, y + s * 6 / 16 + (s * 9 / 16 - es) / 2, es, 0xFFFFFF);
  }
}

/* arquivo: folha branca com linhas, ou um quadrado colorido pelo tipo */
static void icon_file(int x, int y, int s, const char* name) {
  const char* e = name_ext(name);
  unsigned tile = 0;
  int emb = IC_DOC;
  if (!ci_cmp(e, "PDF")) tile = 0xE5383B;
  else if (!ci_cmp(e, "PNG") || !ci_cmp(e, "JPG") || !ci_cmp(e, "GIF") || !ci_cmp(e, "BMP") ||
           !ci_cmp(e, "JPEG") || !ci_cmp(e, "ICO") || !ci_cmp(e, "WEBP") || !ci_cmp(e, "THM")) {
    tile = 0xA35BF0;
    emb = IC_IMG;
  } else if (!ci_cmp(e, "MP4") || !ci_cmp(e, "AVI") || !ci_cmp(e, "MKV") || !ci_cmp(e, "MOV")) {
    tile = 0xE24C7A;
    emb = IC_PLAY;
  } else if (!ci_cmp(e, "MP3") || !ci_cmp(e, "WAV") || !ci_cmp(e, "OGG") || !ci_cmp(e, "FLAC")) {
    tile = 0x1E88E5;
    emb = IC_NOTE;
  } else if (!ci_cmp(e, "EXE") || !ci_cmp(e, "BAT") || !ci_cmp(e, "DLL") || !ci_cmp(e, "COM")) {
    tile = 0x2D7FE0;
    emb = IC_GEAR;
  } else if (!ci_cmp(e, "LNK")) {
    tile = 0x2D7FE0;
    emb = IC_FWD;
  } else if (!ci_cmp(e, "ZIP") || !ci_cmp(e, "RAR") || !ci_cmp(e, "7Z") || !ci_cmp(e, "TGZ") || !ci_cmp(e, "GZ")) {
    tile = 0xD9961E;
    emb = IC_MEM;
  } else if (!ci_cmp(e, "C") || !ci_cmp(e, "H") || !ci_cmp(e, "JS") || !ci_cmp(e, "PY") || !ci_cmp(e, "SH") ||
             !ci_cmp(e, "ASM") || !ci_cmp(e, "CPP") || !ci_cmp(e, "HTML") || !ci_cmp(e, "CSS")) {
    tile = 0x3C9A5F;
    emb = IC_CODE;
  }
  if (tile) {
    int es = s * 10 / 16;
    rrect(x + s / 16, y + s / 16, s * 14 / 16, s * 14 / 16, s / 5, tile);
    line_icon(emb, x + (s - es) / 2, y + (s - es) / 2, es, 0xFFFFFF);
    return;
  }
  {
    /* folha com a ponta dobrada e linhas */
    int px = x + s * 3 / 16, pw = s * 10 / 16, f = s * 4 / 16, k;
    unsigned paper = 0xF4F6F8, edge = 0xA9B3BE, ln = 0x8A96A3;
    rrect2(px, y + s / 16, pw, s * 14 / 16, s / 10, edge, paper);
    fill(px + pw - f, y + s / 16, f, f, P.dark ? P.list_bg : P.list_bg);
    for (k = 0; k < f; k++) {
      fill(px + pw - f, y + s / 16 + k, k + 1, 1, 0xDCE2E8);
      bpx(px + pw - f + k, y + s / 16 + k, edge, 255);
    }
    for (k = 0; k < 3; k++)
      fill(px + s * 2 / 16, y + s * (7 + 2 * k) / 16, pw - s * 4 / 16 - (k == 2 ? s * 2 / 16 : 0), s >= 32 ? 2 : 1, ln);
  }
}

/* nome mostrado de pastas do sistema; nome 8.3 todo em maiusculas vira
 * "Default" (so no titulo) */
static const char* nice_name(const char* nm) {
  static char cap[64];
  int i, lower = 0;
  if (up_eq(nm, "DESKTOP")) return "\xc3\x81rea de Trabalho";
  if (up_eq(nm, "DOCUMENTS")) return "Documentos";
  if (up_eq(nm, "IMAGES")) return "Imagens";
  if (up_eq(nm, "TRASH")) return "Lixeira";
  if (up_eq(nm, "DOWNLOADS")) return "Downloads";
  for (i = 0; nm[i]; i++)
    if ((nm[i] >= 'a' && nm[i] <= 'z') || (unsigned char)nm[i] >= 0x80) lower = 1;
  if (lower || i < 2 || i >= (int)sizeof(cap)) return 0;
  for (i = 0; nm[i]; i++) cap[i] = (char)(i && nm[i] >= 'A' && nm[i] <= 'Z' ? nm[i] + 32 : nm[i]);
  cap[i] = 0;
  return cap;
}

static void ui_geometry(void) {
  int bh = f_ui.h + 16;
  row_h = f_ui.h + 16;
  stat_h = f_ui.h + 14;
  nav_w = fbw >= 900 ? 236 : fbw >= 640 ? 196 : 0;
  /* dialogos: /PICK uma linha (Pasta + botoes); /OPEN /SAVE duas */
  bot_h = g_pick == PK_DIR ? (f_ui.h + 14) + 24 : g_pick ? 2 * (f_ui.h + 14) + 36 : 0;
  cx0 = nav_w + 16;
  cw0 = fbw - cx0 - 16;
  top_h = 12 + bh;
  cmd_h = (f_big.h > bh ? f_big.h : bh) + 22;
  lx = cx0;
  ly = top_h + cmd_h;
  lw = cw0;
  lh = fbh - ly - bot_h - stat_h - 12;
  if (g_view == 1) {
    head_h = 10;
    tile_w = 116;
    tile_h = 56 + 2 * f_ui.h + 18;
    g_cols = (lw - 20 - 14) / tile_w;
    if (g_cols < 1) g_cols = 1;
    if (lh < head_h + tile_h) lh = head_h + tile_h;
    g_rows = ((lh - head_h - 8) / tile_h) * g_cols;
    if (g_rows < g_cols) g_rows = g_cols;
  } else {
    head_h = f_ui.h + 18;
    g_cols = 1;
    if (lh < head_h + row_h) lh = head_h + row_h;
    g_rows = (lh - head_h - 8) / row_h;
    if (g_rows < 1) g_rows = 1;
  }
}

/* botao quadrado redondo com icone de linha */
static void sq_btn(int x, int y, int b, int ic, int en, int on, int id, int arg) {
  int h = en && hover(x, y, b, b);
  unsigned bg = on ? mixc(P.field_bg, P.focus, P.dark ? 90 : 60) : h ? P.btn_hot : P.field_bg;
  rrect2(x, y, b, b, 7, on ? P.focus : P.list_b, bg);
  line_icon(ic, x + (b - 16) / 2, y + (b - 16) / 2, 16, en ? P.text : P.dis);
  if (en) hr_add(x, y, b, b, id, arg);
}

/* caminho em trilha: D: > USER > DEFAULT > DESKTOP */
#define NCRUMB 24
static char crumb_path[NCRUMB][PATHMAX];

static void draw_top(void) {
  int b = f_ui.h + 16, y = 12, x = cx0, ax, aw, sw;
  sq_btn(x, y, b, IC_BACK, g_hpos > 0, 0, H_BACK, 0);
  x += b + 6;
  sq_btn(x, y, b, IC_FWD, g_hpos < g_hn - 1, 0, H_FWD, 0);
  x += b + 10;
  /* pesquisa: so a lupa; aberta (clique, ou ja digitaram) vira a caixa */
  sw = (g_search_open || g_name.len) ? (cw0 >= 700 ? 260 : 180) : b;
  ax = x;
  aw = cx0 + cw0 - sw - 8 - ax;
  if (aw < 120) aw = 120;
  if (g_focus == FOC_PATH) {
    edit_draw(&g_edit, ax, y, aw, b, 1, 0, -1);
    hr_add(ax, y, aw, b, H_ADDR, 0);
  } else {
    char seg[NCRUMB][128];
    int segw[NCRUMB], n = 0, i, k, l = (int)strlen(g_path), st = 0, first, cx, tot = 0, chev = 18;
    rrect2(ax, y, aw, b, 8, hover(ax, y, aw, b) ? P.focus : P.list_b, P.field_bg);
    hr_add(ax, y, aw, b, H_ADDR, 0);
    /* partes */
    for (i = 0; i <= l && n < NCRUMB; i++) {
      if (g_path[i] == '\\' || !g_path[i]) {
        char t[PATHMAX];
        int m = i - st;
        if (m > 0) {
          if (m > (int)sizeof(t) - 1) m = (int)sizeof(t) - 1;
          memcpy(t, g_path + st, (size_t)m);
          t[m] = 0;
          cp_to_u8(t, seg[n], (int)sizeof(seg[n]));
          copy_str(crumb_path[n], g_path, PATHMAX);
          crumb_path[n][i < l ? i + 1 : l] = 0;
          if (n == 0) cat_str(crumb_path[n], "", PATHMAX);
          segw[n] = text_w(&f_ui, seg[n]) + 14;
          tot += segw[n] + (n ? chev : 0);
          n++;
        }
        st = i + 1;
      }
    }
    /* nao cabe: tira do comeco (fica "...") */
    first = 0;
    while (first < n - 1 && tot + 30 > aw - 12) {
      tot -= segw[first] + chev;
      first++;
    }
    cx = ax + 6;
    clip_to(ax + 1, y + 1, aw - 2, b - 2);
    if (first > 0) {
      text_draw(&f_ui, cx + 4, y + (b - f_ui.h) / 2, "...", P.dim);
      cx += 26;
    }
    for (k = first; k < n; k++) {
      int on = hover(cx, y + 4, segw[k], b - 8), last = k == n - 1;
      if (k > first || first > 0) {
        int mx = cx + 7, my = y + b / 2;
        aline(mx * 16, (my - 4) * 16, (mx + 4) * 16, my * 16, 22, P.dim);
        aline((mx + 4) * 16, my * 16, mx * 16, (my + 4) * 16, 22, P.dim);
        cx += chev;
      }
      if (on) rrect(cx, y + 4, segw[k], b - 8, 5, P.list_hot);
      text_draw(last ? &f_ui : &f_ui, cx + 7, y + (b - f_ui.h) / 2, seg[k], last ? P.text : P.text);
      hr_add(cx, y + 4, segw[k], b - 8, H_CRUMB, k);
      cx += segw[k];
    }
    clip_all();
  }
  /* lupa / caixa Pesquisar */
  {
    int sx = cx0 + cw0 - sw;
    if (sw == b && g_focus != FOC_PATH && !g_name.len && !g_search_open) {
      sq_btn(sx, y, b, IC_SEARCH, 1, 0, H_SBTN, 0);
    } else {
      char hint[300], u[260];
      const char* base = g_path;
      int k2, l2 = (int)strlen(g_path);
      for (k2 = 0; k2 < l2 - 1; k2++)
        if (g_path[k2] == '\\') base = g_path + k2 + 1;
      cp_to_u8(base, u, (int)sizeof(u));
      l2 = (int)strlen(u);
      if (l2 && u[l2 - 1] == '\\') u[l2 - 1] = 0;
      if (!u[0] || u[1] == ':') snprintf(hint, sizeof(hint), "Pesquisar");
      else snprintf(hint, sizeof(hint), "Pesquisar em %s", u);
      edit_draw(&g_name, sx, y, sw, b, g_focus == FOC_NAME, hint, -1);
      if (!g_name.len) line_icon(IC_SEARCH, sx + sw - 24, y + (b - 16) / 2, 16, P.dim);
      hr_add(sx, y, sw, b, H_SEARCH, 0);
    }
  }
}

/* titulo (nome da pasta) e os botoes de comando */
static void draw_cmdbar(void) {
  static const char* const lab[5] = {"Nova pasta", "Copiar", "Colar", "Renomear", "Excluir"};
  static const int ids[5] = {CM_NEWDIR, CM_CPY, CM_PASTE, CM_REN, CM_DEL};
  static const int ics[5] = {IC_NEWDIR, IC_COPY, IC_PASTE, IC_REN, IC_DEL};
  int b = f_ui.h + 16, y = top_h + 12, i, has = sel_ent() != 0, many = has_targets();
  int bx, labels, wsum = 0, tw;
  char name[260], par[260];
  /* nome grande e a pasta de cima, fina */
  {
    char t[PATHMAX];
    int l = (int)strlen(g_path), s, e2;
    name[0] = par[0] = 0;
    e2 = l;
    if (e2 > 3 && g_path[e2 - 1] == '\\') e2--;
    s = e2;
    while (s > 0 && g_path[s - 1] != '\\') s--;
    if (e2 <= 3) {
      snprintf(name, sizeof(name), "%c:", g_path[0]);
      snprintf(par, sizeof(par), "%s", g_path[0] == 'U' ? "Pendrive" : g_path[0] == 'Z' ? "Mem\xc3\xb3ria" : "Disco local");
    } else {
      int ps, pe;
      memcpy(t, g_path + s, (size_t)(e2 - s));
      t[e2 - s] = 0;
      if (nice_name(t)) scopy(name, nice_name(t), (int)sizeof(name));
      else cp_to_u8(t, name, (int)sizeof(name));
      pe = s - 1;
      ps = pe;
      while (ps > 0 && g_path[ps - 1] != '\\') ps--;
      if (pe > ps && pe - ps < (int)sizeof(t)) {
        memcpy(t, g_path + ps, (size_t)(pe - ps));
        t[pe - ps] = 0;
        if (pe - ps == 2 && t[1] == ':') par[0] = 0;
        else if (nice_name(t)) scopy(par, nice_name(t), (int)sizeof(par));
        else cp_to_u8(t, par, (int)sizeof(par));
      }
    }
  }
  /* botoes da direita: com rotulo se couber, senao so o icone */
  for (i = 0; i < 5; i++) wsum += text_w(&f_ui, lab[i]) + 44 + 6;
  wsum += 12 + 2 * b + 4;
  labels = cw0 - wsum > 260;
  bx = cx0 + cw0;
  /* Lista / Icones */
  if (!g_pick) {
    bx -= b;
    sq_btn(bx, y, b, IC_LIST, 1, g_view == 0, H_VIEW, 0);
    bx -= b + 4;
    sq_btn(bx, y, b, IC_GRID, 1, g_view == 1, H_VIEW, 1);
    bx -= 12;
  }
  for (i = 4; i >= 0; i--) {
    int en = i == 0 || (i == 1 && many) || (i == 2 && !g_pick && clip_count() > 0) ||
             (i == 3 && has && g_nmark <= 1) || (i == 4 && many);
    int w = labels || i == 0 ? text_w(&f_ui, lab[i]) + 44 : b;
    int hv = en && hover(bx - w, y, w, b);
    unsigned c = en ? P.text : P.dis;
    if (g_pick && i > 0) continue;
    if (!labels && i == 0 && cw0 < 520) w = b;
    bx -= w;
    rrect2(bx, y, w, b, 7, hv ? P.focus : P.list_b, hv ? P.btn_hot : P.field_bg);
    line_icon(ics[i], bx + (w == b ? (b - 16) / 2 : 12), y + (b - 16) / 2, 16, i == 4 && en ? 0xD9534F : c);
    if (w != b) text_draw(&f_ui, bx + 36, y + (b - f_ui.h) / 2, lab[i], c);
    if (en) hr_add(bx, y, w, b, H_CMD, ids[i]);
    bx -= 6;
  }
  /* o titulo ocupa o que sobra */
  {
    int ty = y + (b - f_big.h) / 2, room = bx - cx0 - 10;
    clip_to(cx0, top_h, room > 0 ? room : 0, cmd_h);
    tw = text_draw(&f_big, cx0 + 2, ty, name, P.text);
    if (par[0]) text_draw(&f_bigl, cx0 + 2 + tw + 10, ty, par, P.dim);
    clip_all();
  }
}

static void draw_nav(void) {
  int i, y = 16, ih = f_ui.h + 14, x = 12, w = nav_w - 24, hgt = fbh - stat_h - bot_h;
  if (!nav_w) return;
  fill(0, 0, nav_w, hgt, side_bg);
  fill(nav_w - 1, 0, 1, hgt, side_line);
  clip_to(0, 0, nav_w - 1, hgt);
  for (i = 0; i < npl; i++) {
    int on = 0;
    if (pl_kind[i] == 0) {
      if (i) y += 12;
      text_draw(&f_bold, x + 8, y + (ih - f_bold.h) / 2, pl_lab[i], P.text);
      y += ih;
      continue;
    }
    {
      /* marcado: o lugar de prefixo mais longo da pasta aberta */
      int n = (int)strlen(pl_path[i]), k, best = 1, j;
      for (k = 0; k < n && up_c((unsigned char)g_path[k]) == up_c((unsigned char)pl_path[i][k]); k++) { }
      if (k == n) {
        for (j = 0; j < npl; j++) {
          int m = (int)strlen(pl_path[j]), q;
          if (j == i || !pl_kind[j] || m <= n) continue;
          for (q = 0; q < m && up_c((unsigned char)g_path[q]) == up_c((unsigned char)pl_path[j][q]); q++) { }
          if (q == m) best = 0;
        }
        on = best;
      }
    }
    if (on) rrect(x, y, w, ih, 8, side_sel);
    else if (hover(x, y, w, ih)) rrect(x, y, w, ih, 8, side_hot);
    line_icon(pl_ico[i], x + 12, y + (ih - 16) / 2, 16, P.text);
    text_fit(&f_ui, x + 40, y + (ih - f_ui.h) / 2, pl_lab[i], w - 48, P.text);
    hr_add(x, y, w, ih, H_PLACE, i);
    y += ih + 2;
  }
  clip_all();
  glass_mark(0, 0, nav_w, hgt);
}

/* nome em ate duas linhas, centrado (modo icones) */
static void name2(int x, int y, int w, const char* cp, unsigned c, int bold) {
  const struct font* f = bold ? &f_bold : &f_ui;
  char u[600], a[300];
  int n, cut = 0, i;
  cp_to_u8(cp, u, (int)sizeof(u));
  if (text_w(f, u) <= w) {
    text_draw(f, x + (w - text_w(f, u)) / 2, y, u, c);
    return;
  }
  n = (int)strlen(u);
  for (i = 1; i <= n && i < (int)sizeof(a); i++) {
    if (i < n && ((unsigned char)u[i] & 0xC0) == 0x80) continue;
    memcpy(a, u, (size_t)i);
    a[i] = 0;
    if (text_w(f, a) > w) break;
    cut = i;
  }
  if (cut <= 0) cut = 1;
  /* quebra num espaco ou antes da extensao, se houver na linha */
  for (i = cut; i > 2; i--)
    if (u[i] == ' ' || u[i] == '.') {
      if (text_w(f, u + i + (u[i] == ' ')) <= w) cut = i;
      break;
    }
  memcpy(a, u, (size_t)cut);
  a[cut] = 0;
  text_draw(f, x + (w - text_w(f, a)) / 2, y, a, c);
  if (u[cut] == ' ') cut++;
  if (text_w(f, u + cut) <= w) text_draw(f, x + (w - text_w(f, u + cut)) / 2, y + f->h, u + cut, c);
  else text_fit(f, x, y + f->h, u + cut, w, c);
}

static void draw_scrollbar(int x, int y, int w, int h, int total, int vis, int top) {
  int sbw = 12, tx = x + w - sbw - 2, tl, tp, hv;
  if (total <= vis) return;
  tl = h * vis / total;
  if (tl < 28) tl = 28;
  tp = (h - tl) * top / (total - vis);
  hv = sb_drag || hover(tx, y, sbw, h);
  rrect(tx + (hv ? 3 : 5), y + tp + 2, hv ? 6 : 4, tl - 4, 3, sb_drag ? P.sb_drag : hv ? P.sb_hot : P.sb_thumb);
  hr_add(tx, y, sbw, h, H_SB, 0);
}

static void draw_list(void) {
  int x = lx, y = ly, w = lw, h = lh, i, iw, col_name_w, rx, rw;
  static const char* const hn[4] = {"Nome", "Data de modifica\xc3\xa7\xc3\xa3o", "Tipo", "Tamanho"};
  static const int sortk[4] = {0, 2, 3, 1};
  rrect2(x, y, w, h, 12, P.list_b, P.list_bg);
  if (g_view == 1) {
    /* icones */
    int gy = y + head_h, gh = h - head_h - 6, n = g_rows, gx0;
    int tot_rows = (g_nv + g_cols - 1) / g_cols;
    gx0 = x + 10 + (w - 20 - 14 - g_cols * tile_w) / 2;
    hr_add(x, gy, w, gh, H_LIST, 0);
    clip_to(x + 2, gy, w - 4, gh);
    for (i = 0; i < n + g_cols && g_top + i < g_nv; i++) {
      int idx = g_top + i, tx = gx0 + (i % g_cols) * tile_w, ty = gy + (i / g_cols) * tile_h;
      int sel = idx == g_sel || row_marked(idx), is = 56;
      struct k_direntl* e = row_ent(idx);
      if (idx == g_drop_row) {
        rrect(tx + 4, ty + 2, tile_w - 8, tile_h - 4, 10, P.list_sel);
      } else if (sel)
        rrect(tx + 4, ty + 2, tile_w - 8, tile_h - 4, 10, P.list_sel);
      else if (!g_drag_on && hover(tx + 4, ty + 2, tile_w - 8, tile_h - 4))
        rrect(tx + 4, ty + 2, tile_w - 8, tile_h - 4, 10, P.list_hot);
      if (e->dir) icon_folder(tx + (tile_w - is) / 2, ty + 8, is, e->name);
      else icon_file(tx + (tile_w - is) / 2, ty + 8, is, e->name);
      if (idx == g_ren) {
        g_ren_x = tx + 4;
        g_ren_y = ty + 8 + is + 4;
        g_ren_w = tile_w - 8;
        g_ren_h = f_ui.h + 8;
      } else
        name2(tx + 8, ty + 8 + is + 6, tile_w - 16, e->name, P.text, sel);
      hr_add(tx + 4, ty + 2, tile_w - 8, tile_h - 4, H_ROW, idx);
    }
    clip_all();
    if (g_nv == 0)
      text_draw(&f_ui, x + 24, gy + 16,
                g_fkind ? "Nenhum item corresponde \xc3\xa0 pesquisa." : "Esta pasta est\xc3\xa1 vazia.", P.dim);
    if (g_ren >= 0 && g_ren >= g_top && g_ren < g_top + n)
      {
        edit_draw(&g_ren_edit, g_ren_x, g_ren_y, g_ren_w, g_ren_h, 1, 0, g_ren_ext > 0 ? g_ren_ext : -1);
        hr_add(g_ren_x, g_ren_y, g_ren_w, g_ren_h, H_ROW, g_ren);
      }
    draw_scrollbar(x, gy, w, gh, tot_rows * g_cols, n, g_top);
    return;
  }
  iw = w - 14;
  /* colunas: tamanho na direita; tipo e data somem em janela estreita */
  col_size_x = x + iw - 100;
  col_type_x = iw >= 640 ? col_size_x - 160 : 0;
  col_date_x = iw >= 480 ? (col_type_x ? col_type_x : col_size_x) - 190 : 0;
  col_name_w = (col_date_x ? col_date_x : col_type_x ? col_type_x : col_size_x) - (x + 52) - 10;
  /* cabecalho */
  {
    int cx[5], k, hy = y + 4, hh = head_h - 6;
    cx[0] = x + 24;
    cx[1] = col_date_x;
    cx[2] = col_type_x;
    cx[3] = col_size_x;
    for (k = 0; k < 4; k++) {
      int x0 = cx[k], x1 = x + iw, j, tx;
      const char* t = hn[k];
      if (!x0) continue;
      for (j = k + 1; j < 4; j++)
        if (cx[j]) {
          x1 = cx[j];
          break;
        }
      if (hover(x0 - 8, hy, x1 - x0, hh)) rrect(x0 - 8, hy + 3, x1 - x0 - 6, hh - 6, 6, P.list_hot);
      if (k) fill(x0 - 12, hy + 8, 1, hh - 16, P.list_b);
      tx = k == 3 ? x + iw - 14 - text_w(&f_ui, t) - 14 : x0;
      text_draw(&f_ui, tx, hy + (hh - f_ui.h) / 2, t, P.head);
      if (g_sort == sortk[k]) {
        int asc = sortk[k] == 0 || sortk[k] == 3 ? !g_rev : g_rev;
        int mx = tx + text_w(&f_ui, t) + 8, my = hy + hh / 2;
        if (asc) {
          aline(mx * 16, (my + 2) * 16, (mx + 4) * 16, (my - 2) * 16, 20, P.dim);
          aline((mx + 4) * 16, (my - 2) * 16, (mx + 8) * 16, (my + 2) * 16, 20, P.dim);
        } else {
          aline(mx * 16, (my - 2) * 16, (mx + 4) * 16, (my + 2) * 16, 20, P.dim);
          aline((mx + 4) * 16, (my + 2) * 16, (mx + 8) * 16, (my - 2) * 16, 20, P.dim);
        }
      }
      hr_add(x0 - 8, hy, x1 - x0, hh, H_HEAD, sortk[k]);
    }
  }
  y += head_h;
  h -= head_h + 6;
  rx = x + 10;
  rw = iw - 10 - (g_nv > g_rows ? 4 : 0);
  hr_add(x, y, w, h, H_LIST, 0);
  if (g_top > g_nv - g_rows) g_top = g_nv - g_rows;
  if (g_top < 0) g_top = 0;
  clip_to(x + 2, y, w - 4, h);
  for (i = 0; i < g_rows + 1 && g_top + i < g_nv; i++) {
    int idx = g_top + i, iy = y + i * row_h, sel = idx == g_sel || row_marked(idx), ty = iy + (row_h - f_ui.h) / 2;
    struct k_direntl* e = row_ent(idx);
    char b[120];
    if (idx == g_drop_row) {
      rrect2(rx, iy + 1, rw, row_h - 2, 8, P.focus, P.list_sel);
    } else if (sel) {
      rrect(rx, iy + 1, rw, row_h - 2, 8, P.list_sel);
    } else if (!g_drag_on && hover(rx, iy + 1, rw, row_h - 2))
      rrect(rx, iy + 1, rw, row_h - 2, 8, P.list_hot);
    if (e->dir) icon_folder(x + 20, iy + (row_h - 22) / 2, 22, e->name);
    else icon_file(x + 20, iy + (row_h - 22) / 2, 22, e->name);
    if (g_vis[idx] < 0) {
      int tw = text_draw(&f_ui, x + 52, ty, "..", P.text);
      text_draw(&f_ui, x + 52 + tw + 12, ty, "(pasta acima)", P.dim);
    } else if (idx == g_ren) {
      g_ren_x = x + 48;
      g_ren_y = iy + 2;
      g_ren_w = col_name_w + 6;
      g_ren_h = row_h - 4;
      if (g_ren_w < 140) g_ren_w = 140;
    } else {
      char u[600];
      cp_to_u8(e->name, u, (int)sizeof(u));
      text_fit(sel ? &f_bold : &f_ui, x + 52, ty, u, col_name_w, P.text);
    }
    if (g_vis[idx] >= 0) {
      if (col_date_x && e->date) {
        fmt_date(e->date, e->time, b, (int)sizeof(b));
        text_draw(&f_ui, col_date_x, ty, b, P.dim);
      }
      if (col_type_x) {
        if (e->dir) scopy(b, "Pasta", (int)sizeof(b));
        else type_of(e, b, (int)sizeof(b));
        text_fit(&f_ui, col_type_x, ty, b, 150, P.dim);
      }
      if (!e->dir) size_kb(e->size, b, (int)sizeof(b));
      else scopy(b, "\xe2\x80\x94", (int)sizeof(b));
      text_draw(&f_ui, x + iw - 14 - text_w(&f_ui, b), ty, b, P.dim);
    }
    hr_add(rx, iy + 1, rw, row_h - 2, H_ROW, idx);
  }
  clip_all();
  if (g_nv == 0)
    text_draw(&f_ui, x + 52, y + 12,
              g_fkind ? "Nenhum item corresponde \xc3\xa0 pesquisa." : "Esta pasta est\xc3\xa1 vazia.", P.dim);
  /* campo de renomear por cima da linha */
  if (g_ren >= 0 && g_ren >= g_top && g_ren < g_top + g_rows) {
    edit_draw(&g_ren_edit, g_ren_x, g_ren_y, g_ren_w, g_ren_h, 1, 0, g_ren_ext > 0 ? g_ren_ext : -1);
    hr_add(g_ren_x, g_ren_y, g_ren_w, g_ren_h, H_ROW, g_ren);
  }
  draw_scrollbar(x, y, w, h, g_nv, g_rows, g_top);
}

/* parte de baixo dos dialogos: Nome, filtro, extra, botoes */
static void draw_bottom(void) {
  int y = fbh - stat_h - bot_h, x = 12, bh = f_ui.h + 14, bw = 104, labw;
  const char* ok = g_pick == PK_DIR ? "Selecionar pasta" : g_pick == PK_OPEN ? "Abrir" : "Salvar";
  int okw = text_w(&f_ui, ok) + 40;
  if (!g_pick) return;
  if (okw < bw) okw = bw;
  fill(0, y, fbw, bot_h, P.dlg_bg);
  fill(0, y, fbw, 1, P.bar_line);
  labw = text_w(&f_ui, g_nx ? g_xlab : "Nome:") + 14;
  if (labw < text_w(&f_ui, "Pasta:") + 14) labw = text_w(&f_ui, "Pasta:") + 14;
  y += 12;
  if (g_pick == PK_DIR) {
    char t[PATHMAX];
    int fw = fbw - x - labw - 12 - okw - 8 - bw - 12;
    pick_target(t, PATHMAX);
    text_draw(&f_ui, x, y + (bh - f_ui.h) / 2, "Pasta:", P.text);
    fill(x + labw, y, fw, bh, P.field_bg);
    frame(x + labw, y, fw, bh, P.field_b);
    cp_text(x + labw + 6, y + (bh - f_ui.h) / 2, t, fw - 12, P.text);
    btn_draw(fbw - 12 - bw - 8 - okw, y, okw, bh, ok, hover(fbw - 12 - bw - 8 - okw, y, okw, bh), 1, 1);
    hr_add(fbw - 12 - bw - 8 - okw, y, okw, bh, H_OK, 0);
    btn_draw(fbw - 12 - bw, y, bw, bh, "Cancelar", hover(fbw - 12 - bw, y, bw, bh), 0, 1);
    hr_add(fbw - 12 - bw, y, bw, bh, H_CANCEL, 0);
    return;
  }
  {
    int cw = 270, fw = fbw - x - labw - 12 - cw - 12;
    text_draw(&f_ui, x, y + (bh - f_ui.h) / 2, "Nome:", P.text);
    edit_draw(&g_fname, x + labw, y, fw, bh, g_focus == FOC_FNAME, 0, -1);
    hr_add(x + labw, y, fw, bh, H_FNAME, 0);
    if (g_nflt) {
      int cx = fbw - 12 - cw;
      combo_draw(cx, y, cw, bh, g_flt_lab[g_flt], hover(cx, y, cw, bh) || mn_kind == MN_FILTER);
      hr_add(cx, y, cw, bh, H_FILTER, 0);
    }
  }
  y += bh + 12;
  if (g_nx) {
    text_draw(&f_ui, x, y + (bh - f_ui.h) / 2, g_xlab, P.text);
    combo_draw(x + labw, y, 220, bh, g_xopt[g_xsel], hover(x + labw, y, 220, bh) || mn_kind == MN_EXTRA);
    hr_add(x + labw, y, 220, bh, H_EXTRA, 0);
  }
  btn_draw(fbw - 12 - bw - 8 - okw, y, okw, bh, ok, hover(fbw - 12 - bw - 8 - okw, y, okw, bh), 1, 1);
  hr_add(fbw - 12 - bw - 8 - okw, y, okw, bh, H_OK, 0);
  btn_draw(fbw - 12 - bw, y, bw, bh, "Cancelar", hover(fbw - 12 - bw, y, bw, bh), 0, 1);
  hr_add(fbw - 12 - bw, y, bw, bh, H_CANCEL, 0);
}

static void draw_status(void) {
  int y = fbh - stat_h, i, nd = 0, nf = 0, w;
  char b[160];
  fill(0, y, fbw, stat_h, P.stat_bg);
  fill(0, y, fbw, 1, P.stat_line);
  for (i = 0; i < g_nv; i++) {
    if (g_vis[i] < 0) continue;
    if (g_ent[g_vis[i]].dir) nd++;
    else nf++;
  }
  if (nd + nf == 1) snprintf(b, sizeof(b), "1 item");
  else snprintf(b, sizeof(b), "%d itens", nd + nf);
  w = 4 + text_draw(&f_ui, 16, y + (stat_h - f_ui.h) / 2, b, P.text);
  {
    struct k_direntl* e = sel_ent();
    if (g_nmark > 1) {
      unsigned tot = 0;
      char s[64];
      for (i = 0; i < g_nv; i++)
        if (row_marked(i) && !g_ent[g_vis[i]].dir) tot += g_ent[g_vis[i]].size;
      size_kb(tot, s, (int)sizeof(s));
      snprintf(b, sizeof(b), "%d selecionados  %s", g_nmark, s);
      fill(12 + w + 12, y + 5, 1, stat_h - 10, P.stat_line);
      w += 24 + text_draw(&f_ui, 12 + w + 24, y + (stat_h - f_ui.h) / 2, b, P.text);
    } else if (e) {
      char s[64];
      if (!e->dir) {
        size_kb(e->size, s, (int)sizeof(s));
        snprintf(b, sizeof(b), "1 selecionado  %s", s);
      } else
        snprintf(b, sizeof(b), "1 selecionado");
      fill(12 + w + 12, y + 5, 1, stat_h - 10, P.stat_line);
      w += 24 + text_draw(&f_ui, 12 + w + 24, y + (stat_h - f_ui.h) / 2, b, P.text);
    }
  }
  if (g_status[0]) {
    char u[400];
    int sw;
    cp_to_u8(g_status, u, (int)sizeof(u));
    sw = text_w(&f_ui, u);
    if (sw > fbw - (12 + w + 40)) sw = fbw - (12 + w + 40);
    if (sw > 20) text_fit(&f_ui, fbw - 12 - sw, y + (stat_h - f_ui.h) / 2, u, sw, P.dim);
  }
}

static void draw_dialog(void) {
  int nl = 1, mw = 0, k, w, h, x, y, th = f_ui.h + 14, by, bw = 96, bh = f_ui.h + 14;
  char line[200];
  int j, n = 0;
  if (!dk) return;
  for (j = 0;; j++) {
    if (dk_msg[j] == '\n' || !dk_msg[j]) {
      line[n] = 0;
      if (text_w(&f_ui, line) > mw) mw = text_w(&f_ui, line);
      if (!dk_msg[j]) break;
      nl++;
      n = 0;
    } else if (n < 199)
      line[n++] = dk_msg[j];
  }
  w = mw + 60;
  if (w < 360) w = 360;
  if (w > fbw - 20) w = fbw - 20;
  h = th + 24 + nl * (f_ui.h + 4) + 24 + bh + 18;
  x = (fbw - w) / 2;
  y = (fbh - h) / 3;
  /* fundo escurecido de leve: a janela de baixo fica "presa" */
  shadow(x, y, w, h, 6);
  fill(x, y, w, h, P.dlg_bg);
  fill(x, y, w, th, P.dlg_title);
  frame(x, y, w, h, P.dlg_frame);
  text_draw(&f_ui, x + 12, y + (th - f_ui.h) / 2, dk_title, P.text);
  {
    int bx = x + w - 46, on = hover(bx, y, 45, th - 1), cx = bx + 22, cy = y + th / 2;
    if (on) fill(bx, y + 1, 45, th - 2, 0xE81123);
    for (k = -5; k <= 5; k++) {
      fill(cx + k, cy + k, 1, 1, on ? 0xFFFFFF : P.text);
      fill(cx + k, cy - k, 1, 1, on ? 0xFFFFFF : P.text);
    }
    hr_add(bx, y, 45, th, H_DCLOSE, 0);
  }
  fill(x + 1, y + th, w - 2, h - th - bh - 26, P.dlg_body);
  n = 0;
  {
    int ly2 = y + th + 22;
    for (j = 0;; j++) {
      if (dk_msg[j] == '\n' || !dk_msg[j]) {
        line[n] = 0;
        text_draw(&f_ui, x + 24, ly2, line, dk == DK_MSG ? P.text : P.ask);
        ly2 += f_ui.h + 4;
        n = 0;
        if (!dk_msg[j]) break;
      } else if (n < 199)
        line[n++] = dk_msg[j];
    }
  }
  by = y + h - bh - 13;
  if (dk == DK_MSG) {
    btn_draw(x + w - 12 - bw, by, bw, bh, "OK", hover(x + w - 12 - bw, by, bw, bh), 1, 1);
    hr_add(x + w - 12 - bw, by, bw, bh, H_DYES, 0);
  } else {
    btn_draw(x + w - 12 - bw - 8 - bw, by, bw, bh, "Sim", hover(x + w - 12 - bw - 8 - bw, by, bw, bh), dk == DK_DEL, 1);
    hr_add(x + w - 12 - bw - 8 - bw, by, bw, bh, H_DYES, 0);
    btn_draw(x + w - 12 - bw, by, bw, bh, "N\xc3\xa3o", hover(x + w - 12 - bw, by, bw, bh), dk == DK_OVER, 1);
    hr_add(x + w - 12 - bw, by, bw, bh, H_DNO, 0);
  }
  /* o dialogo e o unico que recebe clique */
  {
    int i, keep = 0;
    for (i = 0; i < nhr; i++)
      if (hrs[i].id >= H_DYES) hrs[keep++] = hrs[i];
    nhr = keep;
  }
}

static void render(void) {
  nhr = 0;
  clip_all();
  ui_geometry();
  fill(0, 0, fbw, fbh, P.bar_bg);
  draw_top();
  draw_cmdbar();
  draw_list();
  draw_nav();
  draw_bottom();
  draw_status();
  if (mn_kind) {
    struct pg g;
    pop_geom(mn_items, mn_x, mn_y, &g);
    draw_pop(mn_items, &g, mn_hot, -1);
  }
  draw_dialog();
  clip_all();
}

/* mostra o status ja (antes de uma copia demorada) */
static void render_now(void) {
  if (!fb) return;
  render();
  gui_pixels(0, 0, fbw, fbh, fb, fbw * 4);
  gui_present();
}

static int fb_alloc(void) {
  int w = 0, h = 0;
  unsigned* n;
  k_gui_size(&w, &h);
  if (w < 64) w = 64;
  if (h < 64) h = 64;
  if (fb && w == fbw && h == fbh) return 1;
  n = (unsigned*)malloc((size_t)w * (size_t)h * 4);
  if (!n) return 0;
  if (fb) free(fb);
  fb = n;
  fbw = w;
  fbh = h;
  clip_all();
  return 1;
}

static int wait_ev(gui_event_t* ev, int ms) {
  int raw[4];
  int t = k_gui_event(raw, ms);
  if (t < 0) {
    ev->type = -1;
    return -1;
  }
  ev->type = raw[0];
  ev->x = raw[1];
  ev->y = raw[2];
  ev->key = raw[3];
  return ev->type;
}

/* ------------------------------------------------------------- argumentos */
/* campo k (0..) de "a|b|c" para out */
static void arg_field(const char* a, int k, char* out, int max) {
  int i = 0;
  while (k > 0 && *a) {
    if (*a == '|') k--;
    a++;
  }
  while (*a && *a != '|' && i < max - 1) out[i++] = *a++;
  out[i] = 0;
}

/* "/PICK|...", "/OPEN|...", "/SAVE|..." ou /PICK saida [pasta] */
static int pick_args(int argc, char** argv, char* init, int imax) {
  const char* a = argc > 1 ? argv[1] : 0;
  int mode = 0;
  char word[8];
  int i;
  init[0] = 0;
  if (!a || (a[0] != '/' && a[0] != '-')) return 0;
  for (i = 0; i < 4 && a[1 + i]; i++) word[i] = (char)up_c((unsigned char)a[1 + i]);
  word[i] = 0;
  if (!strcmp(word, "PICK")) mode = PK_DIR;
  else if (!strcmp(word, "OPEN")) mode = PK_OPEN;
  else if (!strcmp(word, "SAVE")) mode = PK_SAVE;
  else return 0;
  if (a[5] == '|') {
    char f[700];
    arg_field(a, 1, g_pick_out, PATHMAX);
    arg_field(a, 2, init, imax);
    arg_field(a, 3, g_pick_title, (int)sizeof(g_pick_title));
    if (mode >= PK_OPEN) {
      const char* p;
      arg_field(a, 4, f, (int)sizeof(f));
      p = f;
      g_nflt = 0;
      while (*p && g_nflt < 8) {
        int k = 0;
        char item[140];
        char* eq;
        while (*p && *p != ';' && k < 139) item[k++] = *p++;
        item[k] = 0;
        if (*p == ';') p++;
        eq = strrchr(item, '=');
        if (!eq) continue;
        *eq = 0;
        scopy(g_flt_lab[g_nflt], item, 72);
        scopy(g_flt_pat[g_nflt], eq + 1, 64);
        g_nflt++;
      }
      arg_field(a, 5, f, (int)sizeof(f));
      gui_edit_set(&g_fname, f);
      if (mode == PK_OPEN) {
        /* "MULTI": o programa aceita varios (FOS_ALLOWMULTISELECT) */
        arg_field(a, 6, f, (int)sizeof(f));
        g_multi = up_c((unsigned char)f[0]) == 'M' && up_c((unsigned char)f[1]) == 'U';
      }
      if (mode == PK_SAVE) {
        /* "Rotulo=op1,op2,...=indice" */
        char* e1;
        char* e2;
        arg_field(a, 6, f, (int)sizeof(f));
        e1 = strchr(f, '=');
        e2 = e1 ? strrchr(e1 + 1, '=') : 0;
        if (e1 && e2) {
          char* q = e1 + 1;
          *e1 = 0;
          *e2 = 0;
          scopy(g_xlab, f, (int)sizeof(g_xlab));
          g_nx = 0;
          while (*q && g_nx < 8) {
            int k = 0;
            while (*q && *q != ',' && k < 39) g_xopt[g_nx][k++] = *q++;
            g_xopt[g_nx][k] = 0;
            if (*q == ',') q++;
            g_nx++;
          }
          g_xsel = clampi(atoi(e2 + 1), 0, g_nx > 0 ? g_nx - 1 : 0);
        }
      }
    }
  } else if (mode == PK_DIR) {
    if (argc > 2 && argv[2]) copy_str(g_pick_out, argv[2], PATHMAX);
    if (argc > 3 && argv[3]) copy_str(init, argv[3], imax);
  }
  return mode;
}

/* ------------------------------------------------------------- eventos */
static unsigned last_ms;
static int last_row = -1;

/* g_top dentro dos limites (icones: no comeco de uma linha) */
static void top_clamp(void) {
  if (g_cols > 1) {
    int vr = g_rows / g_cols, tr = (g_nv + g_cols - 1) / g_cols - vr;
    if (tr < 0) tr = 0;
    g_top = g_top / g_cols;
    if (g_top > tr) g_top = tr;
    if (g_top < 0) g_top = 0;
    g_top *= g_cols;
    return;
  }
  if (g_top > g_nv - g_rows) g_top = g_nv - g_rows;
  if (g_top < 0) g_top = 0;
}

static void scroll_to_sel(void) {
  if (g_follow && g_sel >= 0) {
    if (g_cols > 1) {
      int vr = g_rows / g_cols, tr = g_top / g_cols, sr = g_sel / g_cols;
      if (sr < tr) tr = sr;
      if (sr >= tr + vr) tr = sr - vr + 1;
      g_top = tr * g_cols;
    } else {
      if (g_sel < g_top) g_top = g_sel;
      if (g_sel >= g_top + g_rows) g_top = g_sel - g_rows + 1;
    }
  }
  g_follow = 0;
  top_clamp();
}

/* ------------------------------------------------------ arrastar: eventos */
/* Pasta de destino sob (x, y) da janela: uma pasta da lista, a linha ".."
 * (a pasta de cima) ou um lugar do painel da esquerda: 1 (*row = a linha da
 * lista, -1 no painel). No resto da lista: a pasta aberta, 2. Fora: 0.
 * skip: a linha que esta sendo levada. out com \ no fim. */
static int drop_dest_at(int x, int y, int skip, char* out, int* row) {
  int arg = 0, id = hr_find(x, y, &arg);
  *row = -1;
  if (id == H_ROW && arg != skip) {
    struct k_direntl* e = row_ent(arg);
    if (is_up_row(arg)) {
      copy_str(out, g_path, PATHMAX);
      path_parent(out);
      *row = arg;
      return 1;
    }
    if (e && e->dir) {
      copy_str(out, g_path, PATHMAX);
      cat_str(out, e->name, PATHMAX);
      cat_str(out, "\\", PATHMAX);
      *row = arg;
      return 1;
    }
  }
  if (id == H_PLACE && arg >= 0 && arg < NPL && pl_path[arg][0]) {
    copy_str(out, pl_path[arg], PATHMAX);
    path_normalize(out);
    return 1;
  }
  if (id == H_ROW || id == H_LIST) {
    copy_str(out, g_path, PATHMAX);
    return 2;
  }
  return 0;
}

/* rele a pasta sem perder a rolagem, a marca e o status */
static void reload_keep(void) {
  int top = g_top;
  char nm[256];
  char st[200];
  struct k_direntl* e = sel_ent();
  nm[0] = 0;
  if (e) copy_str(nm, e->name, (int)sizeof(nm));
  copy_str(st, g_status, (int)sizeof(st));
  load_dir(g_path);
  g_top = top;
  if (nm[0]) select_name(nm);
  g_follow = 0;
  set_status(st);
}

static void drag_reset(void) {
  g_dn_row = -1;
  g_drop_row = -1;
  g_drag_on = 0;
  g_drag_win = 0;
}

/* Esc durante o arrasto */
static void drag_cancel(void) {
  if (g_drag_win && k_dnd) k_dnd(0, 0, 0);
  drag_reset();
  set_status("arrastar cancelado");
}

static void drag_begin(void) {
  struct k_direntl* e;
  if (g_dn_row < 0 || is_up_row(g_dn_row) || !(e = row_ent(g_dn_row))) {
    g_dn_row = -1;
    return;
  }
  copy_str(g_drag_path, g_path, PATHMAX);
  cat_str(g_drag_path, e->name, PATHMAX);
  g_drag_dir = e->dir;
  g_drag_on = 1;
  g_drag_win = k_dnd && k_dnd(1, g_drag_path, g_drag_dir) == 0;
  g_sel = g_dn_row;
  last_row = -1; /* o soltar nao vale como primeiro clique de um duplo */
}

/* GUI_EV_DRAG: depois de 6 pixels o item vai junto da seta */
static void drag_move(int x, int y) {
  char d[PATHMAX];
  int row, dx = x - g_dn_x, dy = y - g_dn_y;
  if (g_dn_row < 0) return;
  if (!g_drag_on) {
    if (dx <= 6 && dx >= -6 && dy <= 6 && dy >= -6) return;
    drag_begin();
    if (!g_drag_on) return;
  }
  g_drop_row = -1;
  if (x >= 0 && y >= 0 && x < fbw && y < fbh && drop_dest_at(x, y, g_dn_row, d, &row) == 1) {
    char b[300];
    g_drop_row = row;
    snprintf(b, sizeof(b), "soltar em %s", d);
    set_status(b);
  } else if (x >= 0 && y >= 0 && x < fbw && y < fbh)
    set_status("solte numa pasta, no desktop ou na barra de tarefas");
}

/* GUI_EV_UP: onde caiu o item levado */
static void drag_end(int x, int y) {
  char d[PATHMAX];
  int r = GUI_DND_PROPRIA, row, changed = 0, was = g_drag_on, win = g_drag_win;
  drag_reset();
  if (!was) return;
  d[0] = 0;
  if (win) r = k_dnd(2, d, PATHMAX);
  else if (x < 0 || y < 0 || x >= fbw || y >= fbh) r = GUI_DND_RECUSA;
  if (r == GUI_DND_NADA) r = GUI_DND_PROPRIA;
  switch (r & 0x0F) {
    case GUI_DND_PROPRIA:
      if (drop_dest_at(x, y, -1, d, &row) == 1 && row != g_sel)
        changed = dnd_transfer(g_drag_path, g_drag_dir, d, 0);
      else
        set_status("");
      break;
    case GUI_DND_PASTA:
      if (d[0]) changed = dnd_transfer(g_drag_path, g_drag_dir, d, (r & GUI_DND_DESK) != 0);
      break;
    case GUI_DND_BARRA:
      set_status("fixado na barra de tarefas");
      break;
    case GUI_DND_JANELA:
      set_status("enviado para a outra janela");
      g_reload_n = 2; /* a outra janela move; rele daqui a pouco */
      break;
    default:
      set_status("nao pode soltar ali");
      break;
  }
  if (changed) reload_keep();
}

/* GUI_EV_DROP: outra janela (ou o desktop) soltou um item aqui */
static void on_drop(int x, int y) {
  char src[PATHMAX];
  char d[PATHMAX];
  int dir, row, l;
  if (!k_dnd || g_pick) return;
  dir = k_dnd(3, src, PATHMAX);
  if (dir < 0) return;
  l = (int)strlen(src);
  if (l > 3 && src[l - 1] == '\\') src[--l] = 0;
  if (!drop_dest_at(x, y, -1, d, &row)) copy_str(d, g_path, PATHMAX);
  if (dnd_transfer(src, dir, d, 0)) reload_keep();
}

static void dk_answer(int yes) {
  int kind = dk;
  dk = 0;
  if (kind == DK_DEL) {
    if (yes) {
      g_confirm_del = 1;
      delete_sel();
    } else {
      g_del_perm = 0;
      set_status("exclusao cancelada");
    }
  } else if (kind == DK_OVER) {
    if (yes) {
      pick_answer_file(g_target);
      run = 0;
    }
  }
}

static void on_down(int x, int y, int button) {
  int arg = 0, id;
  /* menu aberto: escolhe ou fecha */
  if (mn_kind) {
    struct pg g;
    int h;
    pop_geom(mn_items, mn_x, mn_y, &g);
    h = pop_hit(mn_items, &g, x, y);
    if (h >= 0) cmd_run(mn_items[h].id);
    else mn_kind = 0;
    return;
  }
  id = hr_find(x, y, &arg);
  if (dk) {
    if (id == H_DYES) dk_answer(1);
    else if (id == H_DNO || id == H_DCLOSE) dk_answer(0);
    return;
  }
  /* renomeando: clique no campo move o cursor; fora dele grava */
  if (g_ren >= 0) {
    if (x >= g_ren_x && x < g_ren_x + g_ren_w && y >= g_ren_y && y < g_ren_y + g_ren_h) {
      edit_click(&g_ren_edit, g_ren_x, x);
      g_ren_ext = -1;
      return;
    }
    commit_rename();
    id = hr_find(x, y, &arg);
  }
  if (button == 2) {
    if (id == H_ROW) {
      /* sobre um dos marcados: o menu vale para todos */
      if (!row_marked(arg)) marks_clear();
      g_sel = arg;
      g_confirm_del = 0;
      ctx_open_at(x, y, !is_up_row(arg));
    } else if (id == H_LIST) {
      marks_clear();
      g_sel = -1;
      ctx_open_at(x, y, 0);
    }
    return;
  }
  if (id != H_ADDR && g_focus == FOC_PATH) focus_set(g_pick >= PK_OPEN ? FOC_FNAME : FOC_NAME);
  switch (id) {
    case H_BACK:
      if (g_hpos > 0) {
        g_hpos--;
        go(g_hist[g_hpos], 0);
      }
      break;
    case H_FWD:
      if (g_hpos < g_hn - 1) {
        g_hpos++;
        go(g_hist[g_hpos], 0);
      }
      break;
    case H_UP: go_up(); break;
    case H_REF:
      load_dir(g_path);
      set_status("lista atualizada");
      break;
    case H_ADDR:
      if (g_focus != FOC_PATH) {
        focus_set(FOC_PATH);
        gui_edit_set(&g_edit, g_path);
        gui_edit_select_all(&g_edit);
      } else {
        int k;
        for (k = 0; k < nhr; k++)
          if (hrs[k].id == H_ADDR) edit_click(&g_edit, hrs[k].x, x);
      }
      break;
    case H_SEARCH:
    case H_FNAME: {
      int k, want = id == H_SEARCH ? H_SEARCH : H_FNAME;
      gui_edit_t* e = id == H_SEARCH ? &g_name : &g_fname;
      focus_set(id == H_SEARCH ? FOC_NAME : FOC_FNAME);
      for (k = 0; k < nhr; k++)
        if (hrs[k].id == want) edit_click(e, hrs[k].x, x);
      break;
    }
    case H_CMD: cmd_run(arg); break;
    case H_CRUMB:
      if (arg >= 0 && arg < NCRUMB && crumb_path[arg][0]) go(crumb_path[arg], 1);
      break;
    case H_VIEW:
      g_view = arg;
      g_follow = 1;
      break;
    case H_SBTN:
      g_search_open = 1;
      focus_set(FOC_NAME);
      break;
    case H_PLACE:
      if (pl_path[arg][0]) go(pl_path[arg], 1);
      break;
    case H_HEAD:
      if (g_sort == arg) g_rev = !g_rev;
      else {
        g_sort = arg;
        g_rev = 0;
      }
      sort_entries();
      rebuild_view(0);
      break;
    case H_ROW: {
      unsigned now = k_ms();
      /* Ctrl+clique liga/desliga a marca; Shift+clique marca do anchor ate
       * aqui (no Explorer e no Abrir que aceita varios) */
      int mods = k_mods && (!g_pick || g_multi) && !is_up_row(arg) ? k_mods() & (GUI_MOD_SHIFT | GUI_MOD_CTRL) : 0;
      int dbl = !mods && last_row == arg && now - last_ms < 480;
      last_row = mods ? -1 : arg;
      last_ms = now;
      g_confirm_del = 0;
      if (mods & GUI_MOD_SHIFT) {
        int a = g_anchor >= 0 && g_anchor < g_nv ? g_anchor : g_sel >= 0 ? g_sel : arg, b = arg, i;
        if (a > b) {
          int t = a;
          a = b;
          b = t;
        }
        if (!(mods & GUI_MOD_CTRL)) marks_clear();
        for (i = a; i <= b; i++) mark_set(i, 1);
        g_sel = arg;
        marks_status();
      } else if (mods & GUI_MOD_CTRL) {
        /* o que estava so selecionado entra na marca */
        if (g_nmark == 0 && g_sel >= 0 && g_sel != arg && !is_up_row(g_sel)) mark_set(g_sel, 1);
        if (!(g_nmark == 0 && g_sel == arg)) mark_set(arg, !row_marked(arg));
        g_sel = arg;
        g_anchor = arg;
        marks_status();
      } else {
        g_sel = arg;
        g_anchor = arg;
        marks_clear();
      }
      if (g_pick >= PK_OPEN) {
        struct k_direntl* e = sel_ent();
        if (g_multi) fname_from_marks();
        else if (e && !e->dir) gui_edit_set(&g_fname, e->name);
      }
      if (mods) break;
      if (dbl) {
        last_row = -1;
        g_dn_row = -1;
        cmd_run(CM_OPEN);
      } else if (!g_pick && !is_up_row(arg)) {
        /* segurar e mover leva o item (drag_move) */
        g_dn_row = arg;
        g_dn_x = x;
        g_dn_y = y;
      }
      break;
    }
    case H_LIST:
      marks_clear();
      g_sel = -1;
      break;
    case H_SB: {
      int y0 = ly + head_h, h = lh - head_h, tl = h * g_rows / (g_nv > 0 ? g_nv : 1), tp;
      if (tl < 24) tl = 24;
      tp = g_nv > g_rows ? (h - tl) * g_top / (g_nv - g_rows) : 0;
      if (y >= y0 + tp && y < y0 + tp + tl) {
        sb_drag = 1;
        sb_off = y - (y0 + tp);
      } else if (y < y0 + tp)
        g_top -= g_rows - 1;
      else
        g_top += g_rows - 1;
      break;
    }
    case H_FILTER: {
      int k;
      for (k = 0; k < nhr; k++)
        if (hrs[k].id == H_FILTER) combo_menu(MN_FILTER, hrs[k].x, hrs[k].y + hrs[k].h);
      break;
    }
    case H_EXTRA: {
      int k;
      for (k = 0; k < nhr; k++)
        if (hrs[k].id == H_EXTRA) combo_menu(MN_EXTRA, hrs[k].x, hrs[k].y + hrs[k].h);
      break;
    }
    case H_OK:
      if (g_pick == PK_DIR) {
        pick_answer(1);
        run = 0;
      } else
        file_accept();
      break;
    case H_CANCEL:
      pick_answer(0);
      run = 0;
      break;
  }
}

static void on_drag(int y) {
  int y0 = ly + head_h, h = lh - head_h, tl, span;
  if (!sb_drag || g_nv <= g_rows) return;
  tl = h * g_rows / g_nv;
  if (tl < 24) tl = 24;
  span = h - tl;
  if (span < 1) span = 1;
  g_top = clampi((y - sb_off - y0) * (g_nv - g_rows) / span, 0, g_nv - g_rows);
}

static void menu_key(int k) {
  int n, i, s = mn_hot;
  for (n = 0; mn_items[n].t; n++) { }
  if (k == 27) {
    mn_kind = 0;
    return;
  }
  if (k == GUI_KEY_DOWN || k == GUI_KEY_UP) {
    for (i = 0; i < n; i++) {
      s = (s + (k == GUI_KEY_DOWN ? 1 : -1) + n) % n;
      if (!(mn_items[s].t[0] == '-' && !mn_items[s].t[1])) break;
    }
    mn_hot = s;
    return;
  }
  if ((k == '\r' || k == '\n' || k == ' ') && mn_hot >= 0) cmd_run(mn_items[mn_hot].id);
}

/* tecla; 1 = fechar a janela */
static int on_key(int k, int mods) {
  g_kmods = mods;
  if (g_drag_on && k == 27) {
    drag_cancel();
    return 0;
  }
  if (dk) {
    if (k == 27 || k == 'n' || k == 'N') dk_answer(dk == DK_MSG);
    else if (k == '\r' || k == '\n') dk_answer(dk != DK_OVER);
    else if (k == 's' || k == 'S') dk_answer(1);
    return 0;
  }
  if (mn_kind) {
    menu_key(k);
    return 0;
  }
  if (g_ren >= 0) {
    if (k == '\r' || k == '\n') commit_rename();
    else if (k == 27) {
      cancel_rename();
      set_status("renomear cancelado");
    } else if (k == 22) {
      static char t[512];
      char c[512];
      int n = k_clip_get(t, (int)sizeof(t) - 1), i;
      if (n < 0) n = 0;
      t[n] = 0;
      u8_to_cp(t, c, (int)sizeof(c));
      for (i = 0; c[i] && c[i] != '\r' && c[i] != '\n'; i++) ren_key((unsigned char)c[i]);
    } else
      ren_key(k);
    return 0;
  }
  if (k == GUI_KEY_F1 + 1) {   /* F2 */
    if (sel_ent()) start_rename();
    return 0;
  }
  if (k == GUI_KEY_F1 + 4) {   /* F5 */
    load_dir(g_path);
    set_status("lista atualizada");
    return 0;
  }
  /* Ctrl+letra chega como 1..26 (Ctrl+A = 1) */
  if (k == 22) {   /* Ctrl+V: arquivos copiados, senao o texto na caixa */
    gui_edit_t* ed = g_focus == FOC_PATH ? &g_edit : g_focus == FOC_FNAME ? &g_fname : &g_name;
    if (g_focus == FOC_NAME && !g_pick && clip_count() > 0) {
      paste_into(g_path);
      return 0;
    }
    {
      static char t[1024];
      char c[1024];
      int n = k_clip_get(t, (int)sizeof(t) - 1), i;
      if (n < 0) n = 0;
      t[n] = 0;
      u8_to_cp(t, c, (int)sizeof(c));
      for (i = 0; c[i] && c[i] != '\r' && c[i] != '\n'; i++) gui_edit_key(ed, (unsigned char)c[i]);
      if (ed == &g_name) name_changed();
    }
    return 0;
  }
  if (g_focus == FOC_NAME && g_multi && k == 1) {   /* Ctrl+A no Abrir de varios */
    mark_all();
    fname_from_marks();
    return 0;
  }
  if (g_focus == FOC_NAME && !g_pick) {
    if (k == 1) {   /* Ctrl+A */
      mark_all();
      return 0;
    }
    if (k == 3 || k == 24) {   /* Ctrl+C, Ctrl+X */
      clip_files(k == 24);
      return 0;
    }
  }
  if (g_focus == FOC_PATH) {
    if (k == '\r' || k == '\n') {
      if (nav_path(g_edit.text)) focus_set(g_pick >= PK_OPEN ? FOC_FNAME : FOC_NAME);
    } else if (k == 27 || k == '\t')
      focus_set(g_pick >= PK_OPEN ? FOC_FNAME : FOC_NAME);
    else
      gui_edit_key(&g_edit, k);
    return 0;
  }
  if (g_focus == FOC_FNAME) {
    if (k == '\r' || k == '\n') file_accept();
    else if (k == 27) {
      pick_answer(0);
      return 1;
    } else if (k == '\t') {
      focus_set(FOC_NAME);
    } else if (k == GUI_KEY_UP || k == GUI_KEY_DOWN || k == GUI_KEY_PGUP || k == GUI_KEY_PGDN) {
      struct k_direntl* e;
      list_key(k, g_rows);
      e = sel_ent();
      if (g_multi) fname_from_marks();   /* Shift+setas marcam varios */
      else if (e && !e->dir) gui_edit_set(&g_fname, e->name);
    } else
      gui_edit_key(&g_fname, k);
    return 0;
  }
  /* caixa Pesquisar (o normal) */
  if (k == '\t') {
    if (g_pick >= PK_OPEN) focus_set(FOC_FNAME);
    else {
      focus_set(FOC_PATH);
      gui_edit_select_all(&g_edit);
    }
    return 0;
  }
  if (g_pick && k == 27 && g_name.len == 0) {
    pick_answer(0);
    return 1;
  }
  if (g_pick == PK_DIR && (k == '\r' || k == '\n') && !g_name.len && !sel_ent()) {
    pick_answer(1);
    return 1;
  }
  return name_key(k, g_rows);
}

int main(int argc, char** argv) {
  gui_event_t ev;
  char lastpath[PATHMAX];
  char pick_init[PATHMAX];
  char marcar[PATHMAX];
  int scr_w = 0, scr_h = 0, need = 1;
  int (*k_hov)(int) = 0; /* k_: o cc passa o argumento em registrador */
  const char* title;

  marcar[0] = 0;
  if (argc > 1 && argv[1] && argv[1][0] == '@') {
    /* argumento longo num arquivo (o WIN corta argumentos em 192 bytes) */
    static char argf[1800];
    int n = k_fload(argv[1] + 1, argf, (int)sizeof(argf));
    if (n > 0) {
      if (n >= (int)sizeof(argf)) n = (int)sizeof(argf) - 1;
      argf[n] = 0;
      while (n > 0 && (argf[n - 1] == '\r' || argf[n - 1] == '\n')) argf[--n] = 0;
      k_fdelete(argv[1] + 1);
      argv[1] = argf;
    }
  }
  if (argc > 2 && argv[1] && (argv[1][0] == '/' || argv[1][0] == '-') &&
      (argv[1][1] == 'A' || argv[1][1] == 'a') && !argv[1][2] && argv[2] && argv[2][0]) {
    /* EXPLORER /A arquivo (COMMAND arquivo, win_open_doc): abre como o duplo
     * clique; sem programa para ele, a pasta com o arquivo marcado e o aviso */
    static char afull[PATHMAX];
    static char* av[3];
    int al;
    path_resolve(argv[2], afull);
    al = (int)strlen(afull);
    while (al > 3 && afull[al - 1] == '\\') afull[--al] = 0;
    if (k_fsize(afull) >= 0 && !dir_exists(afull)) {
      if (is_exe(afull) && strlen(afull) < 63 && k_win_launch(afull) == 0) return 0;
      if (!is_exe(afull) && !is_bat(afull) && open_assoc(afull)) return 0;
      g_abrir = 1;
    }
    av[0] = argv[0];
    av[1] = afull;
    av[2] = 0;
    argv = av;
    argc = 2;
  }
  g_pick = pick_args(argc, argv, pick_init, PATHMAX);
  if (!g_pick && argc > 2 && argv[1] && (argv[1][0] == '/' || argv[1][0] == '-') &&
      (argv[1][1] == 'P' || argv[1][1] == 'p') && argv[2] && argv[2][0])
    g_folder = 1;
  title = g_pick_title[0] ? g_pick_title
          : g_pick == PK_DIR ? "Selecionar pasta"
          : g_pick == PK_OPEN ? "Abrir"
          : g_pick == PK_SAVE ? "Salvar como" : "Explorer";
  {
    /* o titulo do WIN so tem ASCII */
    char t[80];
    int i;
    scopy(t, title, (int)sizeof(t));
    for (i = 0; t[i]; i++)
      if ((unsigned char)t[i] >= 127) t[i] = '?';
    if (gui_open_pct(t, g_pick ? 62 : 70, g_pick ? 66 : 64) != 0) {
      pick_answer(0);
      printf("EXPLORER: nao abriu a janela\n");
      return 1;
    }
  }
  k_hov = (int (*)(int))k_dl_sym(0, "k_gui_hover", 0);
  if (k_hov) k_hov(1);
  /* Ctrl+V chega como 22 (sem isso o WIN digita o texto da area de
   * transferencia): o Explorer cola arquivos, ou o texto na caixa */
  k_gui_clip(1);
  k_dnd = (int (*)(int, char*, int))k_dl_sym(0, "k_gui_dnd", 0);
  k_mods = (int (*)(void))k_dl_sym(0, "k_kbd_mods", 0);
  k_win_size(&scr_w, &scr_h);
  pal_sync();
  ui_font_init(scr_h >= 1000 ? 16 : scr_h >= 700 ? 15 : 13);
  fonts_extra(scr_h >= 1000 ? 16 : scr_h >= 700 ? 15 : 13);
  glass_sync();
  if (!fb_alloc()) {
    pick_answer(0);
    gui_close();
    return 1;
  }
  /* comeca na unidade do proprio .EXE (D:, o disco) e, se nao houver,
   * na pasta atual do shell */
  {
    int d = k_exe_drive();
    char root[4];
    if (!d) d = k_drive();
    if (!d) d = 'D';
    root[0] = (char)d;
    root[1] = ':';
    root[2] = '\\';
    root[3] = 0;
    copy_str(g_path, root, PATHMAX);
  }
  if (g_pick) {
    /* pasta inicial que nao existe: a mais proxima acima que existe */
    if (pick_init[0]) {
      char t[PATHMAX];
      path_resolve(pick_init, t);
      while ((int)strlen(t) > 3 && !dir_exists(t)) path_parent(t);
      if (dir_exists(t)) copy_str(g_path, t, PATHMAX);
    } else {
      char d[PATHMAX];
      if (desktop_dir(d, PATHMAX) == 0) path_resolve(d, g_path);
    }
  } else if (g_folder) {
    path_resolve(argv[2], g_path);
    gui_title(g_path);
  } else if (argc > 1 && argv[1] && argv[1][0]) {
    path_resolve(argv[1], g_path);
    /* um arquivo: abre a pasta dele com ele marcado (o "Abrir pasta" do
     * RECVID, como o explorer /select do Windows) */
    if ((int)strlen(g_path) > 3 && !dir_exists(g_path) && k_fsize(g_path) >= 0) {
      int ml;
      copy_str(marcar, base_name(g_path), PATHMAX);
      /* o path_resolve poe "\" no fim: "ARQ.TXT\" nao casava com nada */
      ml = (int)strlen(marcar);
      while (ml > 0 && marcar[ml - 1] == '\\') marcar[--ml] = 0;
      path_parent(g_path);
    }
    gui_title(g_path);
  }
  k_pwd(lastpath, PATHMAX);
  if (!g_path[0] && lastpath[0] && lastpath[1] == ':') {
    char root[4];
    root[0] = lastpath[0];
    root[1] = ':';
    root[2] = '\\';
    root[3] = 0;
    copy_str(g_path, root, PATHMAX);
  }
  gui_edit_set(&g_edit, g_path);
  gui_edit_set(&g_name, "");
  copy_str(g_up_ent.name, "..", (int)sizeof(g_up_ent.name));
  g_up_ent.dir = 1;
  g_focus = g_pick >= PK_OPEN ? FOC_FNAME : FOC_NAME;
  if (g_pick >= PK_OPEN) {
    /* o nome do argumento vem em UTF-8 (Sem titulo.txt): o FAT usa CP850 */
    char c[PATHMAX];
    u8_to_cp(g_fname.text, c, PATHMAX);
    gui_edit_set(&g_fname, c);
    gui_edit_select_all(&g_fname);
  }
  places_init();
  hist_push(g_path);
  load_dir(g_path);
  if (marcar[0]) select_name(marcar);
  if (g_abrir && marcar[0]) {
    /* EXPLORER /A sem programa para a extensao */
    char b[200];
    const char* dot = strrchr(marcar, '.');
    snprintf(b, sizeof(b), "sem programa para %s: Iniciar > Configuracoes > Abrir com",
             dot ? dot : marcar);
    set_status(b);
  }

  while (run) {
    int t;
    if (need) {
      ui_geometry();
      scroll_to_sel();
      render();
      gui_pixels(0, 0, fbw, fbh, fb, fbw * 4);
      gui_present();
      need = 0;
    }
    t = wait_ev(&ev, 600);
    if (t < 0) break;
    if (pal_sync()) {
      glass_sync();
      need = 1;
    }
    if (t == GUI_EV_NONE) {
      /* mandou um item para outra janela: ela move, depois esta rele */
      if (g_reload_n > 0 && --g_reload_n == 0 && !g_drag_on && g_ren < 0) {
        reload_keep();
        need = 1;
      }
      continue;
    }
    do {
      if (ev.type == GUI_EV_CLOSE) {
        pick_answer(0);
        run = 0;
      } else if (ev.type == GUI_EV_RESIZE) {
        fb_alloc();
      } else if (ev.type == GUI_EV_MOVE || ev.type == GUI_EV_DRAG) {
        g_mx = ev.x;
        g_my = ev.y;
        if (sb_drag) on_drag(ev.y);
        else if (ev.type == GUI_EV_DRAG && g_dn_row >= 0 && !mn_kind && !dk) drag_move(ev.x, ev.y);
        if (mn_kind) {
          struct pg g;
          int h;
          pop_geom(mn_items, mn_x, mn_y, &g);
          h = pop_hit(mn_items, &g, ev.x, ev.y);
          if (h != -2) mn_hot = h;
        }
      } else if (ev.type == GUI_EV_UP) {
        sb_drag = 0;
        if (g_drag_on) drag_end(ev.x, ev.y);
        g_dn_row = -1;
      } else if (ev.type == GUI_EV_DROP) {
        on_drop(ev.x, ev.y);
      } else if (ev.type == GUI_EV_DOWN) {
        g_mx = ev.x;
        g_my = ev.y;
        on_down(ev.x, ev.y, ev.key);
      } else if (ev.type == GUI_EV_WHEEL) {
        if (!mn_kind && !dk) {
          g_top += ev.key * (g_cols > 1 ? g_cols : 3);
          top_clamp();
        }
      } else if (ev.type == GUI_EV_KEY) {
        if (on_key(ev.key, ev.x)) run = 0;
      }
      if (!run) break;
      t = wait_ev(&ev, 0);
      if (t < 0) run = 0;
    } while (t > 0);
    need = 1;
  }
  pick_answer(0); /* fechou a janela ou Esc: cancelado */
  gui_close();
  return 0;
}
