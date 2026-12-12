
/* ---------- firmware e AP de mentira ---------- */
static const uint8_t FA[6] = { 0xA2, 0x09, 0x2E, 0x62, 0x82, 0x3C };   /* AP */
static const uint8_t ST[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };   /* nos */
static const uint8_t GW[6] = { 0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E };   /* roteador atras do AP */
static const uint8_t BC[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
static const char* SSID = "Rede de Teste 5G";
static const char* PASS = "senha-de-teste-123";

/* botoes dos cenarios */
static int k_ack_host = 1;       /* o AP confirma quadro com taxa do host (CMD_RATE) */
static int k_ack_fw = 1;         /* ... e com taxa do firmware */
static int k_txresp = 1;         /* o firmware manda resposta de TX */
static int k_die_cmd = -1;       /* grupo<<8|cmd em que o firmware trava */
static int k_die_nth = 1;
static int k_wrong_pass;         /* 1 = AP com outra senha e deauth; 2 = fica calado */
static int k_reject_spec;        /* AP recusa assoc que traz Supported Channels */
static int k_eapol_delay;        /* ms entre o assoc resp e o EAPOL 1/4 */
static int k_fcs, k_fcs_flag;    /* 4 bytes de FCS no fim; o descritor avisa ou nao */
static int k_beacons = 1;
static int k_stale_deauth;       /* deauth de sessao antiga junto do auth */
static int k_ap_on = 1;
/* iwl_start inteiro: regulatorio e scan */
static int k_tx_rule;            /* 0 = transmite sempre; 1 = so com o pais BR dado pelo host (fonte BIOS);
                                  * 2 = so no regime antigo ("00", fonte DEFAULT); 3 = so depois da resposta ao CHUB */
static int k_chub;               /* o firmware manda MCC_CHUB_UPDATE "BR" (fonte WIFI) no scan */
static int k_scan_die_zz;        /* trava no scan quando o ultimo MCC foi o "ZZ" */
static int k_scan_cut;           /* o scan nunca manda SCAN_COMPLETE */
static int k_ap_ch = 52;         /* canal do AP; 0 = fora do ar no scan */
static int k_lar = 1;
static uint16_t fa_cap = 0x0111;
static int sim_full;             /* cenario roda o iwl_start inteiro */
static int fw_boot, fw_mcc_n, fw_ctx, scan_reqs;
static uint32_t fw_mcc_last, fw_phy_ch;
static int fw_link_on;
static uint32_t mcc_hist[64];
static int mcc_hist_n;
static uint32_t all_cmds[4096];
static int all_n;
static int sim_rx_ch;            /* canal no descritor de RX; 0 = scan_ch */

static uint32_t sim_cmd_seen, sim_free_rd, sim_seen_mgmt, sim_seen_data, sim_next_qid = 2;
static int sim_busy, sim_dead, sim_overflow;
static uint8_t* sim_rb;
static uint32_t sim_rb_off, sim_rb_id;
static int cmd_ids[256], n_cmds;
static uint32_t tx_flags_seen[2400], tx_rate_seen[2400];
static int n_tx_seen;

static uint64_t fa_pn_uni, fa_pn_grp, fa_rx_pn;
static uint8_t fa_pmk[32], fa_anonce[32], fa_snonce[32], fa_ptk[48], fa_gtk[16];
static int fa_gtk_id = 1;
static uint8_t fa_replay[8];
static int fa_state;             /* 1 auth, 2 assoc + msg1, 3 msg3, 4 autorizado */
static uint32_t fa_msg1_at;
static uint16_t fa_seq;
static uint8_t fa_last[2400], fa_last_da[6];
static int fa_last_len, fa_rx_data_n, fa_rx_bad, fa_bad_addr, fa_deauth_seen, fa_mic_fail, fa_group_ok;
static int fa_clear_data, fa_auth_n, fa_assoc_n, fa_assoc_spec, fa_eapol_enc_n, fa_replay_err;
static uint8_t fa_lastf[2400];
static uint32_t fa_lastf_len;

static void sim_flush(void) {
  uint32_t c, idx;
  if (!sim_rb) return;
  if (sim_rb_off + 4u <= RB_SIZE) put32(sim_rb + sim_rb_off, 0);
  c = get16(rb_stts) & 0xFFFu;
  idx = c & (RXQ_N - 1u);
  put16(rx_used + idx * 32u + 4, sim_rb_id);
  put16(rb_stts, (c + 1u) & 0xFFFu);
  sim_rb = 0;
}
static void sim_inject(uint8_t cmd, uint8_t group, uint16_t seq, const uint8_t* pl, uint32_t n) {
  uint32_t need = (n + 8u + 63u) & ~63u;
  uint8_t* b;
  if (sim_dead) return;
  if (sim_rb && sim_rb_off + need > RB_SIZE) sim_flush();
  if (!sim_rb) {
    if (((rx_write & ~7u) - sim_free_rd) == 0u || (int32_t)((rx_write & ~7u) - sim_free_rd) < 0) { sim_overflow++; return; }
    sim_rb_id = get16(rx_free + (sim_free_rd & (RXQ_N - 1u)) * 16u);
    sim_free_rd++;
    sim_rb = rb[sim_rb_id - 1u];
    sim_rb_off = 0;
  }
  b = sim_rb + sim_rb_off;
  put32(b, n + 4u);
  b[4] = cmd;
  b[5] = group;
  put16(b + 6, seq);
  memcpy(b + 8, pl, n);
  sim_rb_off += need;
}
static void sim_mpdu(const uint8_t* frame, uint32_t flen) {
  static uint8_t pl[3000];
  uint32_t tail = k_fcs ? 4u : 0u, i;
  memset(pl, 0, 64);
  put16(pl + 0, flen + tail);
  pl[2] = (uint8_t)((k_fcs && k_fcs_flag) ? (2u << 4) : 0u);
  put32(pl + 12, 1);
  pl[40] = 48; pl[41] = 52; pl[42] = (uint8_t)(sim_rx_ch ? sim_rx_ch : scan_ch);
  memcpy(pl + 64, frame, flen);
  for (i = 0; i < tail; i++) pl[64 + flen + i] = (uint8_t)(0xF0u + i);
  sim_inject(0xC1, 0, 0x8000, pl, 64u + flen + tail);
}
static void fa_hdr(uint8_t* f, uint8_t fc0, uint8_t fc1, const uint8_t* a1, const uint8_t* a3) {
  memset(f, 0, 24);
  f[0] = fc0; f[1] = fc1;
  memcpy(f + 4, a1, 6); memcpy(f + 10, FA, 6); memcpy(f + 16, a3, 6);
  put16(f + 22, ((uint32_t)(fa_seq++) & 0xFFFu) << 4);
}
static void fa_beacon(void) {
  static const uint8_t rates[10] = { 1, 8, 0x8C, 0x12, 0x98, 0x24, 0xB0, 0x48, 0x60, 0x6C };
  static const uint8_t ctry[8] = { 7, 6, 'B', 'R', ' ', 36, 4, 23 };
  static const uint8_t tim[6] = { 5, 4, 0, 2, 0, 0 };
  uint8_t f[256];
  int n = 24, l = (int)strlen(SSID);
  fa_hdr(f, 0x80, 0, BC, FA);
  memset(f + n, 0, 8); n += 8;
  put16(f + n, 100); n += 2;
  put16(f + n, fa_cap); n += 2;
  f[n++] = 0; f[n++] = (uint8_t)l; memcpy(f + n, SSID, (unsigned long)l); n += l;
  memcpy(f + n, rates, 10); n += 10;
  memcpy(f + n, ctry, 8); n += 8;
  memcpy(f + n, tim, 6); n += 6;
  memcpy(f + n, wpa_rsn_ie, 22); n += 22;
  sim_mpdu(f, (uint32_t)n);
}
/* enc: 0 em claro, 1 com a TK, 2 com a GTK */
static void fa_data(const uint8_t* da, const uint8_t* sa, const uint8_t* payload, int plen, int enc) {
  uint8_t* f = fa_lastf;
  fa_hdr(f, 0x08, 0x02, da, sa);
  if (!enc) {
    memcpy(f + 24, payload, (unsigned long)plen);
    fa_lastf_len = (uint32_t)(24 + plen);
  } else {
    memcpy(f + 32, payload, (unsigned long)plen);
    if (enc == 1) wpa_ccmp_encrypt(fa_ptk + 32, ++fa_pn_uni, 0, f, 24, plen);
    else wpa_ccmp_encrypt(fa_gtk, ++fa_pn_grp, fa_gtk_id, f, 24, plen);
    fa_lastf_len = (uint32_t)(24 + 8 + plen + 8);
  }
  sim_mpdu(f, fa_lastf_len);
}
static int fa_eapol_build(uint8_t* e, uint32_t info, const uint8_t* nonce, const uint8_t* kd, int kdlen) {
  int i;
  memset(e, 0, 99);
  e[0] = 2; e[1] = 3; e[2] = (uint8_t)((95 + kdlen) >> 8); e[3] = (uint8_t)(95 + kdlen);
  e[4] = 2; e[5] = (uint8_t)(info >> 8); e[6] = (uint8_t)info; e[7] = 0; e[8] = 16;
  for (i = 7; i >= 0; i--) if (++fa_replay[i]) break;
  memcpy(e + 9, fa_replay, 8);
  if (nonce) memcpy(e + 17, nonce, 32);
  e[97] = (uint8_t)(kdlen >> 8); e[98] = (uint8_t)kdlen;
  if (kdlen) memcpy(e + 99, kd, (unsigned long)kdlen);
  if (info & 0x0100u) {
    uint8_t m[20];
    h_hmac(fa_ptk, 16, e, 99 + kdlen, 0, 0, m);
    memcpy(e + 81, m, 16);
  }
  return 99 + kdlen;
}
static void fa_eapol_send(const uint8_t* e, int n, int enc) {
  uint8_t p[700];
  memcpy(p, llc_snap, 6); p[6] = 0x88; p[7] = 0x8E;
  memcpy(p + 8, e, (unsigned long)n);
  fa_data(ST, FA, p, n + 8, enc);
}
static void fa_msg1(void) {
  uint8_t e[200];
  int i, n;
  for (i = 0; i < 32; i++) fa_anonce[i] = (uint8_t)(0x40 + i * 7 + sim_time);
  n = fa_eapol_build(e, 0x008A, fa_anonce, 0, 0);
  if (slog) fprintf(slog, "  [ap] EAPOL 1/4 enviado\n");
  fa_eapol_send(e, n, 0);
}
static void fa_deauth(uint32_t why) {
  uint8_t f[26];
  fa_hdr(f, 0xC0, 0, ST, FA);
  put16(f + 24, why);
  if (slog) fprintf(slog, "  [ap] deauth motivo %u\n", why);
  sim_mpdu(f, 26);
}
static int fa_mic_ok(const uint8_t* e, int n) {
  uint8_t t[700], m[20];
  if (n > (int)sizeof t) return 0;
  memcpy(t, e, (unsigned long)n);
  memset(t + 81, 0, 16);
  h_hmac(fa_ptk, 16, t, n, 0, 0, m);
  return memcmp(m, e + 81, 16) == 0;
}
static void fa_group_rekey(void) {
  uint8_t kd[24], w[40], e[200];
  int i, n;
  fa_gtk_id = 2;
  for (i = 0; i < 16; i++) fa_gtk[i] = (uint8_t)(0xC3 ^ (i * 29));
  fa_pn_grp = 0;
  kd[0] = 0xDD; kd[1] = 22; kd[2] = 0x00; kd[3] = 0x0F; kd[4] = 0xAC; kd[5] = 0x01;
  kd[6] = (uint8_t)fa_gtk_id; kd[7] = 0;
  memcpy(kd + 8, fa_gtk, 16);
  h_wrap(fa_ptk + 16, kd, 24, w);
  n = fa_eapol_build(e, 0x1382, 0, w, 32);
  fa_eapol_send(e, n, 1);
}
static void fa_eapol_rx(const uint8_t* e, int n, int was_enc) {
  uint32_t info;
  if (n < 99 || e[1] != 3) { fa_rx_bad++; return; }
  info = ((uint32_t)e[5] << 8) | e[6];
  if (was_enc) fa_eapol_enc_n++;
  if (!(info & 0x0100u)) { fa_rx_bad++; return; }
  if ((info & 0x0008u) && !(info & 0x0200u)) {             /* 2/4 */
    uint8_t d[76], kd[48], w[64], e3[300];
    const uint8_t *a = FA, *b = ST, *x = fa_anonce, *y = e + 17;
    int i, n3;
    memcpy(fa_snonce, e + 17, 32);
    if (memcmp(a, b, 6) > 0) { a = ST; b = FA; }
    if (memcmp(x, y, 32) > 0) { x = e + 17; y = fa_anonce; }
    memcpy(d, a, 6); memcpy(d + 6, b, 6); memcpy(d + 12, x, 32); memcpy(d + 44, y, 32);
    h_prf(fa_pmk, 32, "Pairwise key expansion", d, 76, fa_ptk, 48);
    if (!fa_mic_ok(e, n)) {
      fa_mic_fail++;
      if (slog) fprintf(slog, "  [ap] EAPOL 2/4 com MIC errado\n");
      if (k_wrong_pass == 1) fa_deauth(15);
      return;
    }
    if (memcmp(e + 9, fa_replay, 8)) fa_replay_err++;
    CHECK(was_enc == 0, "EAPOL 2/4 tem de sair em claro");
    CHECK(((uint32_t)e[97] << 8 | e[98]) == 22 && memcmp(e + 99, wpa_rsn_ie, 22) == 0, "EAPOL 2/4 leva o RSN IE");
    if (slog) fprintf(slog, "  [ap] EAPOL 2/4 ok; mandando 3/4\n");
    memcpy(kd, wpa_rsn_ie, 22);
    kd[22] = 0xDD; kd[23] = 22; kd[24] = 0x00; kd[25] = 0x0F; kd[26] = 0xAC; kd[27] = 0x01;
    kd[28] = (uint8_t)fa_gtk_id; kd[29] = 0;
    for (i = 0; i < 16; i++) fa_gtk[i] = (uint8_t)(0x5A ^ (i * 13));
    memcpy(kd + 30, fa_gtk, 16);
    kd[46] = 0xDD; kd[47] = 0;
    h_wrap(fa_ptk + 16, kd, 48, w);
    n3 = fa_eapol_build(e3, 0x13CA, fa_anonce, w, 56);
    fa_state = 3;
    fa_eapol_send(e3, n3, 0);
  } else if ((info & 0x0008u) && (info & 0x0200u)) {       /* 4/4 */
    if (!fa_mic_ok(e, n)) { fa_mic_fail++; return; }
    CHECK(was_enc == 0, "EAPOL 4/4 tem de sair em claro (o pedido veio em claro)");
    if (slog) fprintf(slog, "  [ap] EAPOL 4/4 ok: estacao autorizada\n");
    fa_state = 4;
  } else {                                                  /* grupo 2/2 */
    if (!fa_mic_ok(e, n)) { fa_mic_fail++; return; }
    CHECK(was_enc == 1, "grupo 2/2 tem de sair cifrado");
    fa_group_ok++;
  }
}
static void fa_rx(const uint8_t* f, uint32_t n) {
  if (!k_ap_on) return;
  if (memcmp(f + 4, FA, 6) || memcmp(f + 10, ST, 6)) { fa_bad_addr++; return; }
  if (f[0] == 0xB0) {
    uint8_t r[30];
    fa_auth_n++;
    CHECK(n == 30 && get16(f + 24) == 0 && get16(f + 26) == 1 && get16(f + 28) == 0, "auth: algoritmo 0, transacao 1, status 0");
    CHECK(!memcmp(f + 16, FA, 6), "auth: A3 = BSSID");
    if (k_stale_deauth) fa_deauth(7);
    fa_hdr(r, 0xB0, 0, ST, FA);
    put16(r + 24, 0); put16(r + 26, 2); put16(r + 28, 0);
    fa_state = 1;
    sim_mpdu(r, 30);
  } else if (f[0] == 0x00) {
    static const uint8_t rt[10] = { 1, 8, 0x8C, 0x12, 0x98, 0x24, 0xB0, 0x48, 0x60, 0x6C };
    uint8_t r[64];
    uint32_t i = 28, st = 0;
    int has_ssid = 0, has_rates = 0, has_rsn = 0, has_sup = 0, has_pwr = 0, bad_ie = 0;
    fa_assoc_n++;
    CHECK(fa_state >= 1, "assoc so depois do auth");
    if (slog) fprintf(slog, "  [ap] assoc req: %u bytes, cap 0x%04X, listen %u\n", n, get16(f + 24), get16(f + 26));
    while (i + 2 <= n) {
      uint32_t id = f[i], l = f[i + 1];
      if (i + 2 + l > n) { bad_ie = 1; break; }
      if (slog) fprintf(slog, "  [ap]   IE %u, %u bytes\n", id, l);
      if (id == 0) has_ssid = l == strlen(SSID) && !memcmp(f + i + 2, SSID, l);
      if (id == 1) has_rates = l == 8;
      if (id == 48) has_rsn = l == 20 && !memcmp(f + i, wpa_rsn_ie, 22);
      if (id == 36) has_sup = (int)l;
      if (id == 33) has_pwr = l == 2;
      i += 2 + l;
    }
    CHECK(!bad_ie && i == n, "assoc: IEs bem formados");
    CHECK(has_ssid && has_rates && has_rsn, "assoc: SSID, taxas e RSN");
    CHECK((get16(f + 24) & 0x0011u) == 0x0011u, "assoc: capability ESS + Privacy");
    if (has_sup) { fa_assoc_spec++; CHECK(has_pwr && (get16(f + 24) & 0x0100u) && has_sup % 2 == 0, "assoc: parte 802.11h coerente"); }
    else CHECK(!(get16(f + 24) & 0x0100u), "assoc simples: sem spectrum mgmt");
    if (k_reject_spec && has_sup) st = 1;
    fa_hdr(r, 0x10, 0, ST, FA);
    put16(r + 24, 0x0011); put16(r + 26, st); put16(r + 28, 0xC001);
    memcpy(r + 30, rt, 10);
    sim_mpdu(r, 40);
    if (!st) {
      fa_state = 2;
      memset(fa_replay, 0, 8);
      fa_pn_uni = fa_pn_grp = 0; fa_rx_pn = 0;
      if (k_eapol_delay) fa_msg1_at = sim_time + (uint32_t)k_eapol_delay;
      else fa_msg1();
    }
  } else if ((f[0] & 0x0Cu) == 0x08u) {
    static uint8_t t[2400];
    const uint8_t* p;
    int plen, enc = (f[1] & 0x40u) ? 1 : 0;
    CHECK((f[1] & 3u) == 1u, "dados: ToDS");
    if (n > sizeof t) { fa_rx_bad++; return; }
    memcpy(t, f, n);
    if (enc) {
      uint64_t pn = 0;
      plen = (int)n - 24 - 16;
      if (fa_state < 3 || wpa_ccmp_decrypt(fa_ptk + 32, t, 24, plen, &pn) != 0) { fa_rx_bad++; return; }
      if (pn <= fa_rx_pn) fa_replay_err++;
      fa_rx_pn = pn;
      p = t + 32;
    } else {
      p = t + 24;
      plen = (int)n - 24;
    }
    if (plen < 8 || memcmp(p, llc_snap, 6)) { fa_rx_bad++; return; }
    if (p[6] == 0x88 && p[7] == 0x8E) {
      fa_eapol_rx(p + 8, plen - 8, enc);
    } else {
      if (!enc) fa_clear_data++;
      memcpy(fa_last, p, (unsigned long)plen);
      fa_last_len = plen;
      memcpy(fa_last_da, f + 16, 6);
      fa_rx_data_n++;
    }
  } else if (f[0] == 0xC0) {
    fa_deauth_seen++;
  }
}
#define MH(boot, a, b, src) (((uint32_t)(boot) << 24) | ((uint32_t)(a) << 16) | ((uint32_t)(b) << 8) | (uint32_t)(src))
/* o firmware so poe quadro no ar se o regulatorio deixar (botao k_tx_rule) */
static int fw_tx_allowed(void) {
  if (k_tx_rule == 1) return fw_mcc_last == (MH(0, 'B', 'R', 2));
  if (k_tx_rule == 2) return fw_mcc_last == (MH(0, '0', '0', 7));
  if (k_tx_rule == 3) return fw_mcc_last == (MH(0, 'B', 'R', 5));
  return 1;
}
static void sim_hw_reset(void) {
  sim_cmd_seen = 0; sim_free_rd = 0; sim_seen_mgmt = sim_seen_data = 0; sim_next_qid = 2;
  sim_dead = 0; sim_rb = 0; sim_overflow = 0; n_cmds = 0; n_tx_seen = 0;
  fa_state = 0; fa_pn_uni = fa_pn_grp = fa_rx_pn = 0; fa_seq = 0; fa_msg1_at = 0; fa_gtk_id = 1;
  fa_last_len = fa_rx_data_n = fa_rx_bad = fa_bad_addr = fa_deauth_seen = fa_mic_fail = fa_group_ok = 0;
  fa_clear_data = fa_auth_n = fa_assoc_n = fa_assoc_spec = fa_eapol_enc_n = fa_replay_err = 0;
  memset(fa_replay, 0, 8);
  fw_mcc_n = 0; fw_mcc_last = 0; fw_phy_ch = 0; fw_ctx = 0; sim_rx_ch = 0; fw_link_on = 0;
}
/* beacon de um vizinho qualquer */
static void nb_beacon(const uint8_t* bssid, const char* ssid) {
  static const uint8_t rates[10] = { 1, 8, 0x8C, 0x12, 0x98, 0x24, 0xB0, 0x48, 0x60, 0x6C };
  uint8_t f[128];
  int n = 24, l = (int)strlen(ssid);
  memset(f, 0, 24);
  f[0] = 0x80;
  memcpy(f + 4, BC, 6); memcpy(f + 10, bssid, 6); memcpy(f + 16, bssid, 6);
  memset(f + n, 0, 8); n += 8;
  put16(f + n, 100); n += 2;
  put16(f + n, 0x0011); n += 2;
  f[n++] = 0; f[n++] = (uint8_t)l; memcpy(f + n, ssid, (unsigned long)l); n += l;
  memcpy(f + n, rates, 10); n += 10;
  sim_mpdu(f, (uint32_t)n);
}
/* SCAN_REQ_UMAC v17: passa pelos canais pedidos, entrega os beacons de
 * quem mora em cada um e avisa o fim. pl = corpo do comando. */
static void sim_scan(const uint8_t* pl) {
  static const uint8_t N1[6] = { 0x10, 0x22, 0x33, 0x44, 0x55, 0x01 }, N2[6] = { 0x10, 0x22, 0x33, 0x44, 0x55, 0x02 };
  uint8_t note[16];
  int nch = pl[IWL_SCAN_V17_CHAN + 1], i;
  scan_reqs++;
  CHECK(nch >= 1 && nch <= 67, "SCAN_REQ: numero de canais");
  if (k_scan_die_zz && fw_mcc_last == (MH(0, 'Z', 'Z', 0x10))) {
    if (slog) fprintf(slog, "  [fw] ASSERT (simulado) no scan com o MCC ZZ\n");
    sim_flush();
    sim_dead = 1;
    w32(CSR_INT, CSR_INT_BIT_SW_ERR);
    return;
  }
  for (i = 0; i < nch; i++) {
    int c = pl[IWL_SCAN_V17_CHAN_CFG + (uint32_t)i * IWL_SCAN_CHAN_CFG_SIZE + 4];
    int k;
    for (k = 0; k < i; k++) CHECK(pl[IWL_SCAN_V17_CHAN_CFG + (uint32_t)k * IWL_SCAN_CHAN_CFG_SIZE + 4] != c, "SCAN_REQ: canal repetido");
    sim_rx_ch = c;
    if (c == 36) nb_beacon(N1, "Vizinho 1");
    if (c == 44) nb_beacon(N2, "");
    if (c == k_ap_ch) fa_beacon();
  }
  if (slog) fprintf(slog, "  [fw] scan em %d canais (primeiro %d, ultimo %d)\n", nch, pl[IWL_SCAN_V17_CHAN_CFG + 4],
                    pl[IWL_SCAN_V17_CHAN_CFG + (uint32_t)(nch - 1) * IWL_SCAN_CHAN_CFG_SIZE + 4]);
  sim_rx_ch = 0;
  memset(note, 0, sizeof note);
  if (k_chub) {
    put16(note, ((uint32_t)'B' << 8) | 'R');
    note[2] = 5;
    sim_inject(0xC9, 0, 0x8000, note, 4);
    memset(note, 0, sizeof note);
  }
  sim_inject(0xB5, 0, 0x8000, note, 16);
  if (!k_scan_cut) sim_inject(0x0F, 0, 0x8000, note, 16);
}
static void sim_txq(struct txq* q, uint32_t* seen) {
  if (!q->qid || !q->buf) { *seen = 0; return; }
  if (q->sent < *seen) *seen = 0;
  while (*seen < q->sent) {
    uint32_t slot = (*seen) & (q->n - 1u);
    uint8_t* b = q->buf + slot * TXQ_BUF_SZ;
    uint8_t* tfd = q->tfd + slot * TXQ_TFD_SZ;
    uint32_t flen = get16(b + 4), flags = get16(b + 6), off = get32(b + 8), rate = get32(b + 20);
    uint64_t addr = (uint64_t)get32(tfd + 4) | ((uint64_t)get32(tfd + 8) << 32);
    uint8_t r[48];
    int ack, drop = !fw_tx_allowed();
    CHECK(b[0] == 0x1C && b[1] == 0, "TX: cabecalho curto do TX_CMD");
    CHECK(get16(b + 2) == (((q->qid & 0x1Fu) << 8) | (slot & 0xFFu)), "TX: seq = fila<<8 | indice");
    CHECK(get16(tfd) == 1 && get16(tfd + 2) == 32u + flen && addr == pa(b), "TX: TFD com 1 TB do tamanho certo");
    CHECK(get16(q->bc + slot * 2u) == flen, "TX: byte-count = bytes do quadro");
    CHECK(off == 0x0C00u, "TX: offload_assist com o tamanho do cabecalho MAC");
    CHECK(flags & 2u, "TX: ENCRYPT_DIS sempre");
    CHECK((flags & 1u) ? (rate & 0x100u || rate) != 0 : rate == 0, "TX: taxa coerente com CMD_RATE");
    CHECK(flen >= 24 && flen <= 2000, "TX: tamanho");
    if (sim_full) CHECK(fw_phy_ch == (uint32_t)scan_ch && (fw_ctx & 7) == 7, "TX so com PHY/MAC/LINK criados e no canal do AP");
    if (n_tx_seen < 2400) { tx_flags_seen[n_tx_seen] = flags; tx_rate_seen[n_tx_seen] = rate; n_tx_seen++; }
    (*seen)++;
    ack = (flags & 1u) ? k_ack_host : k_ack_fw;
    if (!k_ap_on) ack = 0;
    if (drop) ack = 0;
    if (k_txresp) {
      memset(r, 0, sizeof r);
      r[0] = 1;
      put32(r + 4, rate);
      put16(r + 36, q->qid);
      put16(r + 40, drop ? 0x0090u : ack ? 0x0201u : 0x0083u);
      sim_inject(0x1C, 0, (uint16_t)get16(b + 2), r, 48);
    }
    if (ack && k_txresp) fa_rx(b + 32, flen);
  }
}
static void sim_step(void) {
  static uint8_t r[512];
  if (sim_busy || sim_dead || !rb_stts) return;
  sim_busy = 1;
  while (sim_cmd_seen != cmd_wp) {
    uint32_t slot = sim_cmd_seen & (CMDQ_N - 1u);
    uint8_t* b = cmd_buf + slot * CMD_BUF;
    uint8_t cmd = b[0], group = b[1], ver = b[7];
    uint16_t seq = (uint16_t)get16(b + 2);
    uint32_t len = get16(b + 4), rn = 4;
    int id = ((int)group << 8) | cmd;
    sim_cmd_seen = (sim_cmd_seen + 1u) & 0xFFFFu;
    if (slog) fprintf(slog, "  [fw] comando grupo %u cmd 0x%02X ver %u, %u bytes\n", group, cmd, ver, len);
    if (n_cmds < 256) cmd_ids[n_cmds++] = id;
    if (all_n < 4096) all_cmds[all_n++] = ((uint32_t)fw_boot << 16) | (uint32_t)id;
    if (id == k_die_cmd && --k_die_nth == 0) {
      if (slog) fprintf(slog, "  [fw] ASSERT (simulado) neste comando\n");
      sim_dead = 1;
      w32(CSR_INT, CSR_INT_BIT_SW_ERR);
      sim_busy = 0;
      return;
    }
    memset(r, 0, sizeof r);
    if (id == 0x108) {
      uint32_t act = get32(b + 8 + 4);
      CHECK(len == 32 && ver == 4 && (act == 1 || act == 2), "PHY_CONTEXT: tamanho, versao e acao");
      if (act == 1) {
        CHECK(!(fw_ctx & 1), "PHY_CONTEXT ADD uma vez por boot");
        fw_ctx |= 1;
      } else {
        CHECK(get32(b + 8 + 8) == scan_ch, "PHY_CONTEXT MODIFY no canal do AP");
        if (sim_full) CHECK(fw_ctx & 1, "PHY_CONTEXT MODIFY so depois do ADD");
      }
      fw_phy_ch = get32(b + 8 + 8);
    }
    if (id == 0x508) CHECK(len == 32 && ver == 2 && get32(b + 8 + 4) == 0x2806u, "RLC_CONFIG");
    if (id == 0x309) {
      uint32_t act = get32(b + 8);
      CHECK(len == 208 && (act == 1 || act == 2), "LINK_CONFIG: tamanho e acao");
      if (act == 1) {
        CHECK(!(fw_ctx & 4) && (!sim_full || (fw_ctx & 3) == 3), "LINK_CONFIG ADD uma vez, depois de PHY e MAC");
        fw_ctx |= 4;
      } else {
        uint32_t mask = get32(b + 8 + 24), on = get32(b + 8 + 28);
        /* no scan: liga o link ao PHY ainda inativo; no connect: ativa */
        CHECK((on == 1 && mask == 3) || (on == 0 && mask == (LINK_CONTEXT_MODIFY_RATES_INFO | LINK_CONTEXT_MODIFY_QOS_PARAMS) && !fw_link_on),
              "LINK_CONFIG MODIFY: bind inativo no scan, ACTIVE|RATES no connect");
        if (on) fw_link_on = 1;
        if (sim_full) CHECK(fw_ctx & 4, "LINK_CONFIG MODIFY so depois do ADD");
      }
    }
    if (id == 0x30A) CHECK(len == 96 && !memcmp(b + 8 + 8, FA, 6) && !memcmp(b + 8 + 16, FA, 6), "STA_CONFIG com o BSSID");
    if (id == 0x305) CHECK(len == 24 && get32(b + 8 + 4) == 1 && get32(b + 8 + 8) == 0 && get32(b + 8 + 12) == 878, "SESSION_PROTECTION conf 0, 878 TU");
    if (id == 0x308) {
      uint32_t act = get32(b + 8 + 4);
      CHECK(len == 52 && (act == 1 || act == 2), "MAC_CONFIG: tamanho e acao");
      if (act == 1) {
        CHECK(!(fw_ctx & 2), "MAC_CONFIG ADD uma vez por boot");
        fw_ctx |= 2;
      } else {
        CHECK(b[8 + 36] == 1 && get16(b + 8 + 40) == 1, "MAC_CONFIG MODIFY associado, AID 1");
        if (sim_full) CHECK(fw_ctx & 2, "MAC_CONFIG MODIFY so depois do ADD");
      }
    }
    if (id == 0x1D0) CHECK(len == 12 && b[8 + 3] == 1 && !memcmp(b + 8 + 4, FA, 6), "MCAST_FILTER pass_all");
    if (id == 0x517) {
      CHECK(len == 36 && get32(b + 8) == 0 && get32(b + 8 + 4) == 1, "SCD_QUEUE_CONFIG ADD para a estacao 0");
      put16(r, sim_next_qid++);
      rn = 8;
    }
    if (id == 0x1C8) {
      /* MCC_UPDATE_CMD -> resposta v4 com 51 canais */
      uint32_t mcc = get16(b + 8), src = b[8 + 2], st = 0, i2;
      CHECK(len == 28 && ver == 0, "MCC_UPDATE: 28 bytes");
      for (i2 = 3; i2 < 28; i2++) if (b[8 + i2]) break;
      CHECK(i2 == 28, "MCC_UPDATE: chave e reservados em zero");
      CHECK((mcc == 0x5A5Au && src == 0x10u) || (mcc == 0x3030u && src == 7u) || (mcc == 0x4252u && (src == 2u || src == 5u)),
            "MCC_UPDATE: pais e fonte esperados");
      if (mcc_hist_n < 64) mcc_hist[mcc_hist_n++] = ((uint32_t)fw_boot << 24) | (mcc << 8) | src;
      if (slog) fprintf(slog, "  [fw] MCC_UPDATE %c%c fonte %u\n", (int)(mcc >> 8), (int)(mcc & 0xFF), src);
      fw_mcc_n++;
      fw_mcc_last = (mcc << 8) | src;
      if (mcc == 0x5A5Au) mcc = 0x3030u;        /* "ZZ": devolve o pais do NVM (mundo) */
      else if (mcc == 0x3030u) st = 4;
      put32(r, st);
      put16(r + 4, mcc);
      r[12] = (uint8_t)(src == 0x10u ? 7u : src);
      r[13] = 0x48;                             /* o firmware real deixou lixo aqui (log do build 469) */
      put32(r + 16, 51);
      for (i2 = 0; i2 < 51; i2++) {
        uint32_t ch = i2 < 14 ? i2 + 1 : i2 < 42 ? 36 + 4 * (i2 - 14) : 149 + 4 * (i2 - 42);
        uint32_t fl = 0;
        if (ch <= 13 || (ch >= 36 && ch <= 64) || (ch >= 100 && ch <= 144) || (ch >= 149 && ch <= 165)) fl = 1;
        if (fl && ch >= 52 && ch <= 144) fl |= 0x10;
        if (fl && (mcc != 0x3030u || ch <= 11)) fl |= 0x8;
        put32(r + 20 + 4 * i2, fl);
      }
      rn = 20 + 51 * 4;
    }
    if (id == 0x10D) CHECK(len == IWL_SCAN_REQ_V17_SIZE && ver == IWL_SCAN_REQ_CMD_VER && (fw_ctx & 7) == 7, "SCAN_REQ v17 depois de PHY/MAC/LINK");
    sim_inject(cmd, group, seq, r, rn);
    if (id == 0x10D) {
      sim_scan(b + 8);
      if (sim_dead) { sim_busy = 0; return; }
    }
  }
  sim_txq(&txq_mgmt, &sim_seen_mgmt);
  sim_txq(&txq_data, &sim_seen_data);
  if (fa_msg1_at && sim_time >= fa_msg1_at) { fa_msg1_at = 0; fa_msg1(); }
  if (k_beacons && k_ap_on && fw_phy_ch == (uint32_t)k_ap_ch && (sim_time % 100u) == 37u) fa_beacon();
  sim_flush();
  sim_busy = 0;
}
