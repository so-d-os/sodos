
/* ---------- cenarios ---------- */
static uint8_t pay[1700], ebuf[1700], outb[1700];

static void knobs_default(void) {
  k_ack_host = 1; k_ack_fw = 1; k_txresp = 1; k_die_cmd = -1; k_die_nth = 1; k_wrong_pass = 0;
  k_reject_spec = 0; k_eapol_delay = 0; k_fcs = 0; k_fcs_flag = 0; k_beacons = 1; k_stale_deauth = 0; k_ap_on = 1;
  k_tx_rule = 0; k_chub = 0; k_scan_die_zz = 0; k_scan_cut = 0; k_ap_ch = 52; k_lar = 1; k_dhcp_rc = 0;
  fa_cap = 0x0111; sim_full = 0; sim_nets_n = 0; fw_boot = 0;
}
static void sim_reset(void) {
  conn_reset();
  opt_hit = 0;
  fail_stage = FS_NONE;
  last_err = "";
  memset((void*)mmio, 0, BAR_LEN);
  rings_alloc();
  phy_ctxt_alive = 1;
  sim_hw_reset();
}
static void begin(const char* name) {
  char nm[128];
  int i;
  static const uint8_t ok_ch[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 36, 40, 44, 48, 52, 56, 60, 64,
                                   100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165 };
  tname = name;
  snprintf(nm, sizeof nm, "sim_%s.log", name);
  slog = fopen(nm, "w");
  tela_bol = 1;
  knobs_default();
  memcpy(ap_bssid, FA, 6);
  ap_bi = 100; ap_dtim = 2; ap_cap = 0x0111; ap_brates = 0x0150;
  ap_cc[0] = 'B'; ap_cc[1] = 'R'; ap_cc[2] = 0;
  scan_ch = 52; scan_band = PHY_BAND_5; iwl_matched = 0;
  memset(&iwl_cfg, 0, sizeof iwl_cfg);
  memcpy(iwl_cfg.ssid, SSID, strlen(SSID));
  iwl_cfg.ssid_len = (int)strlen(SSID);
  memcpy(iwl_cfg.psk, PASS, strlen(PASS));
  iwl_cfg.dhcp = 1;
  pmk_done = 0; opt_skip = 0;
  memset(reg_flags, 0, sizeof reg_flags);
  reg_n = 51;
  for (i = 0; i < (int)sizeof ok_ch; i++) reg_flags[reg_index(ok_ch[i])] = 1;
  logn = 0;
  attach_calls = 0;
  printf("== %s\n", name);
}
static void set_ap_pass(void) {
  wpa_pmk(k_wrong_pass ? "outra-senha-qualquer" : PASS, (const uint8_t*)SSID, (int)strlen(SSID), fa_pmk);
}
static void end(void) {
  if (slog) fclose(slog);
  slog = 0;
}
static int mk_payload(uint8_t* p, int n, uint8_t seed) {
  int i;
  memcpy(p, llc_snap, 6);
  p[6] = 0x08; p[7] = 0x00;
  for (i = 0; i < n; i++) p[8 + i] = (uint8_t)(seed + i * 3);
  return n + 8;
}
static int mk_eth(uint8_t* e, const uint8_t* dst, int n, uint8_t seed) {
  int i;
  memcpy(e, dst, 6); memcpy(e + 6, ST, 6);
  e[12] = 0x08; e[13] = 0x00;
  for (i = 0; i < n; i++) e[14 + i] = (uint8_t)(seed ^ (i * 5));
  return n + 14;
}
static int connect_ok(void) {
  int rc;
  set_ap_pass();
  sim_reset();
  rc = iwl_connect();
  return rc;
}
/* troca basica de dados depois de conectado */
static void data_roundtrip(void) {
  int n, r, before;
  conn_stage = 3;
  n = mk_payload(pay, 100, 7);
  fa_data(ST, GW, pay, n, 1); net_ms();
  r = iwl_link_rx(outb, 1600);
  CHECK(r == 114, "RX unicast: tamanho Ethernet");
  CHECK(!memcmp(outb, ST, 6) && !memcmp(outb + 6, GW, 6) && outb[12] == 8 && outb[13] == 0 && !memcmp(outb + 14, pay + 8, 100),
        "RX unicast: enderecos, tipo e dados");
  n = mk_payload(pay, 60, 9);
  fa_data(BC, GW, pay, n, 2); net_ms();
  r = iwl_link_rx(outb, 1600);
  CHECK(r == 74 && !memcmp(outb, BC, 6) && !memcmp(outb + 6, GW, 6) && !memcmp(outb + 14, pay + 8, 60), "RX broadcast (GTK)");
  before = fa_rx_data_n;
  n = mk_eth(ebuf, GW, 200, 0x31);
  r = iwl_link_tx(ebuf, n); net_ms();
  CHECK(r == 0 && fa_rx_data_n == before + 1, "TX unicast chegou ao AP");
  CHECK(fa_last_len == 208 && !memcmp(fa_last, llc_snap, 6) && fa_last[6] == 8 && fa_last[7] == 0 &&
        !memcmp(fa_last + 8, ebuf + 14, 200) && !memcmp(fa_last_da, GW, 6), "TX unicast: LLC, tipo, dados e destino");
  n = mk_eth(ebuf, BC, 1500, 0x77);
  r = iwl_link_tx(ebuf, n); net_ms();
  CHECK(r == 0 && fa_rx_data_n == before + 2 && fa_last_len == 1508 && !memcmp(fa_last_da, BC, 6) &&
        !memcmp(fa_last + 8, ebuf + 14, 1500), "TX broadcast de 1514 bytes");
  CHECK(fa_clear_data == 0, "nenhum dado saiu em claro");
  CHECK(fa_rx_bad == 0 && fa_bad_addr == 0 && fa_replay_err == 0 && rx_bad == 0, "sem erro de cifra/enderecos");
}

static void t_feliz(void) {
  int rc, n, r, i, before, refused = 0, got = 0;
  static const uint8_t other[6] = { 0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE };
  begin("feliz");
  rc = connect_ok();
  CHECK(rc == 0, "iwl_connect devolve 0");
  CHECK(fa_state == 4 && keys_ready == 1 && iwl_sm.state == WPA_DONE, "handshake completo dos dois lados");
  CHECK(!memcmp(iwl_sm.ptk, fa_ptk, 48) && !memcmp(iwl_sm.gtk, fa_gtk, 16) && iwl_sm.gtk_idx == 1, "PTK e GTK iguais as do AP");
  CHECK(tx_style == 0 && txq_mgmt.qid == 2 && txq_data.qid == 3, "taxa do host; filas 2 (mgmt) e 3 (dados)");
  CHECK(fa_auth_n == 1 && fa_assoc_n == 1 && fa_assoc_spec == 1, "1 auth, 1 assoc (com 802.11h)");
  CHECK(fa_mic_fail == 0 && fa_replay_err == 0, "MICs e replay do EAPOL certos");
  printf("  comandos:");
  for (i = 0; i < n_cmds; i++) printf(" %03X", cmd_ids[i]);
  printf("\n  quadros TX (flags):");
  for (i = 0; i < n_tx_seen && i < 12; i++) printf(" %X", tx_flags_seen[i]);
  printf("\n  tempo simulado ate as chaves: %u ms\n", sim_time);
  data_roundtrip();
  /* replay do ultimo quadro de broadcast? o ultimo enviado pelo AP foi o broadcast */
  n = mk_payload(pay, 30, 1);
  fa_data(ST, GW, pay, n, 1); net_ms();
  CHECK(iwl_link_rx(outb, 1600) == 44, "RX unicast curto");
  sim_mpdu(fa_lastf, fa_lastf_len); net_ms();
  CHECK(iwl_link_rx(outb, 1600) == 0 && rx_replay == 1, "mesmo quadro de novo (mesmo PN) e descartado");
  fa_data(ST, GW, pay, n, 1); net_ms();
  CHECK(iwl_link_rx(outb, 1600) == 44, "RX unicast seguinte");
  fa_lastf[1] |= 0x08;
  sim_mpdu(fa_lastf, fa_lastf_len); net_ms();
  CHECK(iwl_link_rx(outb, 1600) == 0 && rx_dup == 1, "retransmissao (Retry, mesma sequencia) descartada");
  fa_data(BC, ST, pay, n, 2); net_ms();
  CHECK(iwl_link_rx(outb, 1600) == 0, "nosso broadcast voltando do AP e ignorado");
  fa_data(ST, GW, pay, n, 0); net_ms();
  CHECK(iwl_link_rx(outb, 1600) == 0 && rx_clear == 1, "dado em claro e descartado");
  fa_data(other, GW, pay, n, 1); net_ms();
  CHECK(iwl_link_rx(outb, 1600) == 0, "quadro para outra estacao e ignorado");
  n = mk_payload(pay, 1500, 3);
  fa_data(ST, GW, pay, n, 1); net_ms();
  r = iwl_link_rx(outb, 1600);
  CHECK(r == 1514 && !memcmp(outb + 14, pay + 8, 1500), "RX de 1514 bytes");
  /* rajada com a pilha lendo */
  before = fa_rx_data_n;
  for (i = 0; i < 1000; i++) {
    n = mk_eth(ebuf, GW, 100, (uint8_t)i);
    if (iwl_link_tx(ebuf, n) != 0) refused++;
    net_ms();
    iwl_link_rx(outb, 1600);
  }
  net_ms(); iwl_link_rx(outb, 1600);
  CHECK(refused == 0 && fa_rx_data_n == before + 1000 && fa_replay_err == 0 && fa_rx_bad == 0, "rajada de 1000 quadros com leitura");
  CHECK(txq_data.wp == 1004u && txq_data.done == txq_data.sent, "ponteiro de escrita e respostas em dia");
  /* rajada sem ninguem ler o RX */
  refused = 0;
  before = fa_rx_data_n;
  for (i = 0; i < 400; i++) {
    n = mk_eth(ebuf, GW, 100, (uint8_t)i);
    if (iwl_link_tx(ebuf, n) != 0) refused++;
  }
  net_ms(); iwl_link_rx(outb, 1600); net_ms();
  printf("  rajada sem leitura: %d de 400 recusados, %d chegaram\n", refused, fa_rx_data_n - before);
  CHECK(fa_rx_data_n - before == 400 - refused, "o que foi aceito chegou");
  n = mk_eth(ebuf, GW, 100, 1);
  CHECK(iwl_link_tx(ebuf, n) == 0, "a fila volta a aceitar depois de ler as respostas");
  net_ms(); iwl_link_rx(outb, 1600);
  /* 60 quadros de RX de uma vez (mais que meia fila de Ethernet) */
  for (i = 0; i < 60; i++) {
    n = mk_payload(pay, 40, (uint8_t)i);
    fa_data(ST, GW, pay, n, 1);
  }
  net_ms();
  while ((r = iwl_link_rx(outb, 1600)) > 0) { CHECK(r == 54 && outb[14] == (uint8_t)got, "ordem dos quadros"); got++; }
  CHECK(got == 60 && rx_eth_drop == 0, "60 quadros seguidos sem perda");
  CHECK(sim_overflow == 0, "o anel de RX nao transbordou");
  /* troca da chave de grupo */
  fa_group_rekey(); net_ms();
  iwl_link_rx(outb, 1600); net_ms();
  CHECK(fa_group_ok == 1 && fa_eapol_enc_n == 1, "troca da GTK respondida (cifrada)");
  n = mk_payload(pay, 50, 5);
  fa_data(BC, GW, pay, n, 2); net_ms();
  CHECK(iwl_link_rx(outb, 1600) == 64, "broadcast com a GTK nova");
  iwl_note("arp sem resposta", 0xC0A80001u);
  iwl_status();
  /* o AP desconecta */
  fa_deauth(3); net_ms();
  iwl_link_rx(outb, 1600);
  CHECK(link_dead == 1, "deauth marca a queda");
  before = attach_calls;
  iwl_tick();
  CHECK(conn_stage == 0 && attach_calls == before + 1 && attached == 0, "tick solta a pilha");
  n = mk_eth(ebuf, GW, 100, 1);
  CHECK(iwl_link_tx(ebuf, n) == -1, "TX recusado depois da queda");
  end();
}
static void t_stop(void) {
  begin("stop");
  CHECK(connect_ok() == 0, "conecta");
  conn_stage = 3;
  iwl_stop();
  net_ms();
  CHECK(fa_deauth_seen == 1 && conn_stage == 0 && attach_calls == 1, "stop manda deauth e solta a pilha");
  end();
}
static void t_taxa_fw(void) {
  int i, n, r;
  begin("taxa_fw");
  k_ack_host = 0;
  CHECK(connect_ok() == 0, "conecta quando so a taxa do firmware funciona");
  CHECK(tx_style == 1 && fa_auth_n == 1, "ficou no estilo 1 (flags 0x6)");
  printf("  quadros TX (flags):");
  for (i = 0; i < n_tx_seen && i < 12; i++) printf(" %X", tx_flags_seen[i]);
  printf("\n");
  conn_stage = 3;
  n = mk_eth(ebuf, GW, 100, 1);
  r = iwl_link_tx(ebuf, n); net_ms();
  CHECK(r == 0 && tx_flags_seen[n_tx_seen - 1] == 0x2u && tx_rate_seen[n_tx_seen - 1] == 0, "dados: so ENCRYPT_DIS, taxa do firmware");
  data_roundtrip();
  end();
}
static void t_die(const char* name, int id, int nth, uint32_t bit) {
  int rc, i, cnt = 0, base;
  begin(name);
  set_ap_pass();
  k_die_cmd = id; k_die_nth = nth;
  sim_reset();
  rc = iwl_connect();
  CHECK(rc == -1, "a tentativa falha");
  CHECK(opt_hit == bit, "marcou o passo certo");
  if (bit) {
    for (i = 0; i < n_cmds; i++) if (cmd_ids[i] == id) cnt++;
    base = cnt;
    opt_skip |= opt_hit;
    k_die_cmd = -1;
    sim_reset();
    rc = iwl_connect();
    CHECK(rc == 0 && fa_state == 4, "a tentativa seguinte conecta sem o passo");
    cnt = 0;
    for (i = 0; i < n_cmds; i++) if (cmd_ids[i] == id) cnt++;
    CHECK(cnt == base - 1, "o comando nao foi mais enviado");
    data_roundtrip();
  } else {
    printf("  erro: %s\n", last_err);
  }
  end();
}
static void t_senha(int modo) {
  int rc;
  begin(modo == 1 ? "senha_deauth" : "senha_calado");
  k_wrong_pass = modo;
  rc = connect_ok();
  CHECK(rc == -1 && fail_stage == FS_WPA, "falha no handshake");
  CHECK(strstr(last_err, "senha") != 0, "o erro fala da senha");
  printf("  erro: %s\n", last_err);
  end();
}
static void t_simples(const char* name, int which) {
  int rc;
  begin(name);
  if (which == 1) k_reject_spec = 1;
  if (which == 2) k_eapol_delay = 40;
  if (which == 3) k_stale_deauth = 1;
  if (which == 4) { k_fcs = 1; k_fcs_flag = 1; }
  if (which == 5) { k_fcs = 1; k_fcs_flag = 0; }
  if (which == 6) { ap_cap = 0x0011; }
  rc = connect_ok();
  CHECK(rc == 0 && fa_state == 4, "conecta");
  if (which == 1) CHECK(fa_assoc_n == 2 && fa_assoc_spec == 1, "segundo pedido de assoc sem a parte 802.11h");
  if (which == 6) CHECK(fa_assoc_n == 1 && fa_assoc_spec == 0, "AP sem spectrum mgmt: pedido simples");
  data_roundtrip();
  if (which == 5) CHECK(rx_trim == 4 && rx_trim_ok, "achou os 4 bytes de sobra sozinho");
  if (which == 4) CHECK(rx_trim == 4, "usou o que o descritor disse");
  end();
}
static void t_sem_ap(int modo) {
  int rc;
  begin(modo == 0 ? "ap_fora" : "sem_txresp");
  if (modo == 0) k_ap_on = 0; else k_txresp = 0;
  rc = connect_ok();
  CHECK(rc == -1 && fail_stage == FS_AUTH && opt_hit == 0, "falha no auth, sem culpar passo opcional");
  if (modo == 0) CHECK(n_ap_bcn == 0 && rlc_sent == 1 && txq_mgmt.done == 6 && txq_mgmt.ok == 0, "6 quadros sem ACK, nenhum beacon");
  else CHECK(txq_mgmt.done == 0 && txq_mgmt.sent == 6, "nenhuma resposta de TX");
  printf("  erro: %s\n", last_err);
  end();
}

