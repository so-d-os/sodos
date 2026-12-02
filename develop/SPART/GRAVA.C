/* GRAVA.C - Monta a GPT nova a partir das linhas da tela e grava: entradas e
 * cabecalho de reserva (fim do disco), depois entradas e cabecalho principal
 * (setores 1..). Usa o k_nvme_disk_write do kernel; sem ele nada e gravado.
 *
 * O que nao muda: o MBR protetor, o GUID do disco, o numero e o tamanho das
 * entradas, e cada particao que ja existia continua na mesma entrada (o
 * numero que o mount nvme e o WSL -b usam). Particoes novas vao para a
 * primeira entrada vazia. */
#include "SPART.H"

static unsigned tab_crc[256];

unsigned crc32(const unsigned char* p, unsigned n, unsigned crc) {
  unsigned i;
  if (!tab_crc[1]) {
    for (i = 0; i < 256; i++) {
      unsigned c = i;
      int k;
      for (k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      tab_crc[i] = c;
    }
  }
  crc = ~crc;
  for (i = 0; i < n; i++) crc = tab_crc[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

static unsigned char novas[65536];
static unsigned char cab[512], cab2[512], conf[512];

/* Grava count setores em pedacos de 32. 0 ok. */
static int grava(int d, unsigned long long lba, unsigned count, const unsigned char* buf) {
  unsigned i;
  for (i = 0; i < count; i += 32) {
    unsigned c = count - i > 32 ? 32 : count - i;
    int r = disco_grava_setores(d, lba + i, c, buf + i * 512);
    if (r) return r;
  }
  return 0;
}

static void guid_novo(unsigned char* g) {
  k_random(g, 16);
  g[7] = (unsigned char)((g[7] & 0x0F) | 0x40);   /* versao 4 */
  g[8] = (unsigned char)((g[8] & 0x3F) | 0x80);
}

int grava_gpt(int d, char* msg, int max) {
  struct disco* dk = &discos[d];
  unsigned char* h = dk->hdr;
  unsigned hs = r32(h + 12), nsec, i, crc;
  unsigned long long alt = r64(h + 32), bkp_ent;
  unsigned char usado[1024];
  int j, r;
  (void)max;
  if (d == 0) {
    strcpy(msg, "O SSD do D: (disco 0) nunca e gravado:\no SODOS roda dele.");
    return -1;
  }
  if (!disco_pode_gravar()) {
    strcpy(msg, "Este kernel nao grava tabelas de particao\n(falta o export k_nvme_disk_write).\nNada foi gravado.");
    return -1;
  }
  if (dk->tabela != TAB_GPT) {
    strcpy(msg, "So discos com GPT podem ser alterados.");
    return -1;
  }
  if (dk->gpt_ruim || dk->tam_ent != 128 || dk->n_ent > 1024 || hs < 92 || hs > 512) {
    strcpy(msg, "A GPT deste disco tem CRC errado ou formato\nque o SPART nao regrava. Nada foi gravado.");
    return -1;
  }
  nsec = (dk->n_ent * 128 + 511) / 512;
  bkp_ent = dk->ult_uso + 1;
  if (alt >= dk->setores || bkp_ent + nsec > alt || dk->ent_lba + nsec > dk->prim_uso) {
    strcpy(msg, "Os cabecalhos da GPT nao estao onde deviam.\nNada foi gravado.");
    return -1;
  }
  /* confere limites e sobreposicao (as linhas estao em ordem de setor) */
  {
    unsigned long long ult = 0;
    int prim = 1;
    for (j = 0; j < dk->n; j++) {
      const struct part* p = &dk->p[j];
      if (p->tipo_linha != P_PART) continue;
      if (p->ini < dk->prim_uso || p->fim > dk->ult_uso || p->fim < p->ini ||
          (!prim && p->ini <= ult)) {
        sprintf(msg, "A particao que comeca no setor %llu passa dos\nlimites ou encosta em outra. Nada foi gravado.", p->ini);
        return -1;
      }
      ult = p->fim;
      prim = 0;
    }
  }
  /* entradas: as que existiam no mesmo lugar, as novas nas vazias */
  memset(novas, 0, nsec * 512);
  memset(usado, 0, sizeof usado);
  for (j = 0; j < dk->n; j++)
    if (dk->p[j].tipo_linha == P_PART && dk->p[j].slot >= 0) usado[dk->p[j].slot] = 1;
  for (j = 0; j < dk->n; j++) {
    struct part* p = &dk->p[j];
    unsigned char* e;
    int k;
    if (p->tipo_linha != P_PART) continue;
    if (p->slot < 0) {
      for (i = 0; i < dk->n_ent && usado[i]; i++) {}
      if (i >= dk->n_ent) {
        strcpy(msg, "A GPT nao tem mais entradas livres.");
        return -1;
      }
      usado[i] = 1;
      p->slot = (int)i;
    }
    e = novas + p->slot * 128;
    if (p->nova) {
      memset(e, 0, 128);
      guid_novo(p->guid);
      memcpy(e + 16, p->guid, 16);
    } else {
      memcpy(e, p->cru, 128);
    }
    memcpy(e, p->tipo, 16);
    w64(e + 32, p->ini);
    w64(e + 40, p->fim);
    if (p->nova || p->mudou) {
      memset(e + 56, 0, 72);
      for (k = 0; k < 36 && p->nome[k]; k++) e[56 + 2 * k] = (unsigned char)p->nome[k];
    }
  }
  crc = crc32(novas, dk->n_ent * 128, 0);
  /* cabecalho principal */
  memset(cab, 0, 512);
  memcpy(cab, h, hs);
  w32(cab + 88, crc);
  w32(cab + 16, 0);
  w32(cab + 16, crc32(cab, hs, 0));
  /* cabecalho de reserva: troca este/outro e aponta as entradas de reserva */
  memcpy(cab2, cab, 512);
  w64(cab2 + 24, alt);
  w64(cab2 + 32, 1);
  w64(cab2 + 72, bkp_ent);
  w32(cab2 + 16, 0);
  w32(cab2 + 16, crc32(cab2, hs, 0));
  /* reserva primeiro: se a gravacao parar no meio, uma das duas fica boa */
  if ((r = grava(d, bkp_ent, nsec, novas)) != 0 || (r = grava(d, alt, 1, cab2)) != 0) {
    sprintf(msg, "Erro %d ao gravar a GPT de reserva (fim do disco).\nA principal nao foi tocada.", r);
    return -1;
  }
  if ((r = grava(d, dk->ent_lba, nsec, novas)) != 0 || (r = grava(d, 1, 1, cab)) != 0) {
    sprintf(msg, "Erro %d ao gravar a GPT principal.\nA de reserva ja esta nova: um reparo da GPT a recupera.", r);
    return -1;
  }
  if (disco_le_setores(d, 1, 1, conf) || memcmp(conf, cab, 512)) {
    strcpy(msg, "A GPT foi gravada, mas a releitura nao bateu.\nConfira com o GPTLS antes de usar o disco.");
    return -1;
  }
  strcpy(msg, "GPT gravada e conferida (principal e reserva).");
  return 0;
}
