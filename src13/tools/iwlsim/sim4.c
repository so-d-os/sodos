/* ---------- iwl_start inteiro: laco de tentativas, scan e regulatorio ----------
 * So o iwl_up (carga do firmware, que depende da placa) e trocado; o scan,
 * o MCC, a escolha da rede, o connect e o fim do iwl_start sao os do driver. */
static int su_calls, su_fail_boot;
static int su_die_cmd[12], su_die_nth[12];

static int sim_iwl_up(void) {
  int k = su_calls++;
  fw_boot = su_calls;
  phy_ctxt_alive = 0;
  ilog("[iwl] (sim) placa reiniciada\n");
  if (slog) fprintf(slog, "  [fw] ===== boot %d =====\n", su_calls);
  memset((void*)mmio, 0, BAR_LEN);
  if (rings_alloc() != 0) return -1;
  sim_hw_reset();
  nvm_lar = (uint32_t)k_lar;
  k_die_cmd = (k < 12 && su_die_cmd[k]) ? su_die_cmd[k] : -1;
  k_die_nth = (k < 12 && su_die_nth[k]) ? su_die_nth[k] : 1;
  if (su_fail_boot == su_calls) return fail("a placa nao subiu (simulado)");
  return 0;
}
static void s_begin(const char* name) {
  begin(name);
  /* o iwl_start monta tudo sozinho: desfaz o que o begin() deixa pronto */
  iwl_matched = -1;
  scan_ch = 0;
  memset(&iwl_cfg, 0, sizeof iwl_cfg);
  memset(ap_bssid, 0, 6);
  ap_bi = 0; ap_dtim = 0; ap_cap = 0; ap_brates = 0; ap_cc[0] = ap_cc[1] = 0;
  reg_n = 0; n_bss = 0; conn_stage = 0; chub_mcc = 0;
  sim_full = 1;
  su_calls = 0; su_fail_boot = 0;
  memset(su_die_cmd, 0, sizeof su_die_cmd);
  memset(su_die_nth, 0, sizeof su_die_nth);
  mcc_hist_n = 0; all_n = 0; scan_reqs = 0; saves = 0; attached = 0; attach_calls = 0;
  memset(sim_nets, 0, sizeof sim_nets);
  memcpy(sim_nets[0].ssid, SSID, strlen(SSID));
  sim_nets[0].ssid_len = (int)strlen(SSID);
  memcpy(sim_nets[0].psk, PASS, strlen(PASS));
  memcpy(sim_nets[0].bssid, FA, 6);
  sim_nets[0].has_bssid = 1;
  sim_nets[0].channel = 36;                /* como o WIFI.CFG de verdade: canal velho, AP no 52 */
  sim_nets[0].dhcp = 1;
  sim_nets_n = 1;
}
static void die_at(int boot, int id, int nth) { su_die_cmd[boot - 1] = id; su_die_nth[boot - 1] = nth; }
static int s_run(void) {
  int rc, i;
  set_ap_pass();
  rc = iwl_start(0);
  printf("  rc %d, boots %d, scans %d, passos desligados 0x%X, MCC:", rc, su_calls, scan_reqs, opt_skip);
  for (i = 0; i < mcc_hist_n; i++)
    printf(" %u:%c%c/%u", mcc_hist[i] >> 24, (int)((mcc_hist[i] >> 16) & 0xFF), (int)((mcc_hist[i] >> 8) & 0xFF), mcc_hist[i] & 0xFF);
  printf("%s%s\n", rc ? "  erro: " : "", rc ? last_err : "");
  return rc;
}
static int mcc_seq(int n, const uint32_t* e) {
  int i;
  if (mcc_hist_n != n) return 0;
  for (i = 0; i < n; i++) if (mcc_hist[i] != e[i]) return 0;
  return 1;
}
static int n_cmd_boot(int boot, int id) {
  int i, c = 0;
  for (i = 0; i < all_n; i++) if ((int)(all_cmds[i] >> 16) == boot && (int)(all_cmds[i] & 0xFFFF) == id) c++;
  return c;
}
static void up_ok(void) {
  CHECK(conn_stage == 3 && attached == &iwl_link && fa_state == 4 && keys_ready, "no ar: pilha ligada, AP autorizou");
  CHECK(saves >= 1, "log gravado");
  CHECK(iwl_linked(), "iwl_linked() diz que sim");
}
static void up_fail(void) {
  CHECK(conn_stage == 0 && !iwl_linked(), "fica desligado");
  CHECK(saves >= 1, "log gravado mesmo falhando");
  CHECK(last_err[0] != 0, "tem mensagem de erro");
}

static void s_feliz(void) {
  static const uint32_t e1[] = { MH(1, 'Z', 'Z', 0x10), MH(1, 'B', 'R', 5) };
  static const uint32_t e2[] = { MH(1, 'Z', 'Z', 0x10), MH(1, 'B', 'R', 5), MH(2, 'Z', 'Z', 0x10), MH(2, 'B', 'R', 5) };
  int rc;
  s_begin("start_feliz");
  k_chub = 1;
  rc = s_run();
  CHECK(rc == 0 && su_calls == 1 && scan_reqs == 1 && opt_skip == 0, "conecta na primeira tentativa");
  up_ok();
  CHECK(mcc_seq(2, e1), "MCC: ZZ (dominio em vigor) e depois o pais que o firmware achou");
  CHECK(scan_ch == 52 && iwl_cfg.has_bssid && !memcmp(ap_bssid, FA, 6) && ap_cc[0] == 'B' && ap_cc[1] == 'R', "achou o AP no canal 52 pelo BSSID");
  CHECK(n_bss == 3, "3 redes no scan (2 vizinhos e o AP)");
  CHECK(n_cmd_boot(1, 0x108) == 2 && n_cmd_boot(1, 0x308) == 2 && n_cmd_boot(1, 0x309) == 3, "PHY/MAC/LINK: ADD no scan (LINK tambem liga ao PHY) e MODIFY no connect");
  CHECK(reg_n == 51 && reg_ok(52) && reg_ok(149) && !reg_ok(14) && !reg_ok(169), "tabela regulatoria do firmware lida");
  data_roundtrip();
  /* de novo com a conexao no ar (net wifi intel duas vezes) */
  rc = s_run();
  CHECK(rc == 0 && su_calls == 2 && mcc_seq(4, e2), "segunda chamada reinicia e conecta de novo");
  up_ok();
  data_roundtrip();
  iwl_stop();
  CHECK(!iwl_linked() && attached == 0, "iwl_stop desliga");
  end();
}
static void s_sem_lar(void) {
  int rc;
  s_begin("start_sem_lar");
  k_lar = 0;
  rc = s_run();
  CHECK(rc == 0 && su_calls == 1 && mcc_hist_n == 0, "sem LAR: nenhum MCC_UPDATE e conecta");
  up_ok();
  CHECK(reg_n == 0 && reg_ok(52) && reg_ok(149), "sem tabela: canais de sempre");
  data_roundtrip();
  end();
}
static void s_ssid(void) {
  int rc;
  s_begin("start_pelo_ssid");
  sim_nets[0].has_bssid = 0;
  memset(sim_nets[0].bssid, 0, 6);
  sim_nets[0].channel = 0;
  rc = s_run();
  CHECK(rc == 0 && su_calls == 1 && scan_ch == 52 && !memcmp(iwl_cfg.bssid, FA, 6), "WIFI.CFG so com SSID: acha e conecta");
  up_ok();
  data_roundtrip();
  end();
}
static void s_trava_zz(void) {
  static const uint32_t e[] = { MH(2, '0', '0', 7) };   /* o que travou nao entra na lista */
  int rc;
  s_begin("start_trava_zz");
  die_at(1, 0x1C8, 1);
  rc = s_run();
  CHECK(rc == 0 && su_calls == 2 && opt_skip == OPT_MCC_ZZ && mcc_seq(1, e) && n_cmd_boot(1, 0x1C8) == 1, "firmware trava no MCC ZZ: segunda tentativa com 00/DEFAULT conecta");
  up_ok();
  data_roundtrip();
  end();
}
static void s_scan_zz(void) {
  static const uint32_t e[] = { MH(1, 'Z', 'Z', 0x10), MH(2, '0', '0', 7) };
  int rc;
  s_begin("start_scan_trava_com_zz");
  k_scan_die_zz = 1;
  rc = s_run();
  CHECK(rc == 0 && su_calls == 2 && opt_skip == OPT_MCC_ZZ && mcc_seq(2, e), "scan trava com o ZZ: volta ao MCC antigo e conecta");
  up_ok();
  data_roundtrip();
  end();
}
static void s_scan_mudo(void) {
  int rc;
  s_begin("start_scan_nao_termina");
  k_scan_cut = 1;
  rc = s_run();
  CHECK(rc == -1 && su_calls == 2 && scan_reqs == 2, "scan sem fim: uma repeticao com o MCC antigo e desiste");
  CHECK(strstr(last_err, "scan") != 0, "o erro fala do scan");
  up_fail();
  end();
}
static void s_sem_rede(void) {
  int rc;
  s_begin("start_sem_rede");
  k_ap_ch = 0;
  rc = s_run();
  CHECK(rc == -1 && su_calls == 2 && scan_reqs == 4, "AP fora do ar: scan + scan amplo, repete uma vez e desiste");
  CHECK(strstr(last_err, "nenhuma rede") != 0, "o erro diz que a rede nao apareceu");
  CHECK(n_cmd_boot(1, 0x305) == 0 && n_cmd_boot(2, 0x305) == 0, "nem tentou conectar");
  up_fail();
  end();
}
static void s_amplo(int ch) {
  int rc;
  s_begin(ch == 149 ? "start_rede_no_canal_149" : "start_rede_no_canal_6");
  k_ap_ch = ch;
  rc = s_run();
  CHECK(rc == 0 && su_calls == 1 && scan_reqs == 2 && scan_ch == ch, "AP so aparece no scan amplo e conecta");
  up_ok();
  data_roundtrip();
  end();
}
static void s_trava_rlc(void) {
  int rc;
  s_begin("start_trava_rlc");
  die_at(1, 0x508, 1);
  rc = s_run();
  CHECK(rc == 0 && su_calls == 2 && opt_skip == OPT_RLC && n_cmd_boot(2, 0x508) == 0, "trava no RLC: segunda tentativa sem ele conecta");
  up_ok();
  data_roundtrip();
  end();
}
static void s_trava_chub(void) {
  static const uint32_t e[] = { MH(1, 'Z', 'Z', 0x10), MH(2, 'Z', 'Z', 0x10) };   /* o que travou nao entra na lista */
  int rc;
  s_begin("start_trava_chub");
  k_chub = 1;
  die_at(1, 0x1C8, 2);
  rc = s_run();
  CHECK(rc == 0 && su_calls == 2 && opt_skip == OPT_MCC_CHUB && mcc_seq(2, e) && n_cmd_boot(1, 0x1C8) == 2 && n_cmd_boot(2, 0x1C8) == 1, "trava ao aplicar o pais do firmware: segue sem isso");
  up_ok();
  data_roundtrip();
  end();
}
static void s_serie(int n) {
  int rc, b = 1;
  uint32_t want = 0;
  s_begin(n == 7 ? "start_sete_travas" : n == 8 ? "start_oito_travas" : "start_seis_travas");
  if (n >= 7) { die_at(b++, 0x1C8, 1); want |= OPT_MCC_ZZ; }
  die_at(b++, 0x508, 1); want |= OPT_RLC;
  die_at(b++, 0x305, 1); want |= OPT_SESSION;
  die_at(b++, 0x30A, 2); want |= OPT_STA_ASSOC;
  die_at(b++, 0x308, 2); want |= OPT_MAC_ASSOC;
  die_at(b++, 0x1D0, 1); want |= OPT_MCAST;
  die_at(b++, 0x517, 2); want |= OPT_DATA_TXQ;
  if (n == 8) die_at(b++, 0x108, 2);       /* PHY MODIFY: obrigatorio, sem conserto */
  rc = s_run();
  if (n == 8) {
    CHECK(rc == -1 && su_calls == 8, "oitava tentativa falha num passo obrigatorio: para em 8");
    up_fail();
  } else {
    CHECK(rc == 0 && su_calls == n + 1 && opt_skip == want, "cada trava desliga um passo; conecta no fim");
    up_ok();
    CHECK(txq_data.qid == 0, "sem fila de dados: usa a de gerencia");
    data_roundtrip();
  }
  end();
}
static void s_ap_calado(void) {
  static const uint32_t e[] = { MH(1, 'Z', 'Z', 0x10), MH(2, 'Z', 'Z', 0x10), MH(3, 'Z', 'Z', 0x10), MH(3, 'B', 'R', 2), MH(4, '0', '0', 7) };
  int rc;
  s_begin("start_ap_calado");
  k_ap_on = 0;
  rc = s_run();
  CHECK(rc == -1 && su_calls == 4, "AP no scan mas mudo: 4 tentativas (normal, sem RLC, pais do AP, regulatorio antigo)");
  CHECK(mcc_seq(5, e), "MCC de cada tentativa");
  CHECK(n_cmd_boot(1, 0x508) == 1 && n_cmd_boot(2, 0x508) == 0 && n_cmd_boot(3, 0x508) == 0, "RLC so na primeira");
  CHECK(strstr(last_err, "auth") != 0, "o erro fala do auth");
  up_fail();
  end();
}
static void s_regra(int rule) {
  static const uint32_t e1[] = { MH(1, 'Z', 'Z', 0x10), MH(2, 'Z', 'Z', 0x10), MH(2, 'B', 'R', 2) };
  static const uint32_t e2[] = { MH(1, 'Z', 'Z', 0x10), MH(2, 'Z', 'Z', 0x10), MH(2, 'B', 'R', 2), MH(3, '0', '0', 7) };
  static const uint32_t e3[] = { MH(1, 'Z', 'Z', 0x10), MH(1, 'B', 'R', 5) };
  int rc;
  s_begin(rule == 1 ? "start_tx_so_com_pais" : rule == 2 ? "start_tx_so_regulatorio_antigo" : "start_tx_so_apos_chub");
  k_tx_rule = rule;
  if (rule == 3) k_chub = 1;
  rc = s_run();
  if (rule == 1) CHECK(rc == 0 && su_calls == 2 && mcc_seq(3, e1), "firmware so transmite com o pais dado pelo host: segunda tentativa");
  if (rule == 2) CHECK(rc == 0 && su_calls == 3 && mcc_seq(4, e2), "firmware so transmite no regime antigo: terceira tentativa");
  if (rule == 3) CHECK(rc == 0 && su_calls == 1 && mcc_seq(2, e3), "firmware so transmite depois da resposta ao CHUB: primeira tentativa");
  up_ok();
  if (rule != 3) CHECK(n_cmd_boot(su_calls, 0x508) == 1, "com beacons no canal o RLC continua");
  data_roundtrip();
  end();
}
static void s_senha(void) {
  int rc;
  s_begin("start_senha_errada");
  k_wrong_pass = 1;
  rc = s_run();
  CHECK(rc == -1 && su_calls == 1 && fail_stage == FS_WPA, "senha errada: nao adianta repetir");
  CHECK(strstr(last_err, "senha") != 0, "o erro fala da senha");
  up_fail();
  end();
}
static void s_dhcp(void) {
  int rc;
  s_begin("start_dhcp_falha");
  k_dhcp_rc = -1;
  rc = s_run();
  CHECK(rc == -1 && su_calls == 1 && conn_stage == 3 && attached == &iwl_link, "DHCP mudo: avisa, mas a conexao Wi-Fi fica");
  data_roundtrip();
  end();
}
static void s_placa(int sempre) {
  int rc;
  s_begin(sempre ? "start_sem_cfg" : "start_placa_falha_uma_vez");
  if (sempre) sim_nets_n = 0; else su_fail_boot = 1;
  rc = s_run();
  if (sempre) {
    CHECK(rc == -1 && su_calls == 1 && scan_reqs == 2 && n_bss == 3, "sem WIFI.CFG: scan e scan amplo, lista as 3 redes, nao repete");
    up_fail();
  } else {
    CHECK(rc == -1 && su_calls == 1 && mcc_hist_n == 0, "placa nao sobe: erro direto, sem culpar o MCC");
    up_fail();
  }
  end();
}
static void s_taxa_fw(void) {
  int rc;
  s_begin("start_taxa_fw");
  k_ack_host = 0;
  rc = s_run();
  CHECK(rc == 0 && su_calls == 1 && tx_style == 1, "AP so confirma com a taxa do firmware: mesma tentativa");
  up_ok();
  data_roundtrip();
  end();
}

int main(void) {
  mmio = (volatile uint8_t*)calloc(1, BAR_LEN);
  memcpy(mac, ST, 6);
  ethq = dma_alloc(ETHQ_N * ETH_MAX, 4096);
  fw_phy_cfg = 0x00330018u;
  CHECK(wpa_selftest() == 0, "autoteste do wpa.c");
  t_feliz();
  t_stop();
  t_taxa_fw();
  t_die("trava_rlc", 0x508, 1, OPT_RLC);
  t_die("trava_sessao", 0x305, 1, OPT_SESSION);
  t_die("trava_sta_aid", 0x30A, 2, OPT_STA_ASSOC);
  t_die("trava_mac_assoc", 0x308, 1, OPT_MAC_ASSOC);
  t_die("trava_mcast", 0x1D0, 1, OPT_MCAST);
  t_die("trava_fila_dados", 0x517, 2, OPT_DATA_TXQ);
  t_die("trava_phy", 0x108, 1, 0);
  t_die("trava_link", 0x309, 1, 0);
  t_senha(1);
  t_senha(2);
  t_simples("assoc_sem_11h", 1);
  t_simples("eapol_atrasado", 2);
  t_simples("deauth_antigo", 3);
  t_simples("fcs_avisado", 4);
  t_simples("fcs_calado", 5);
  t_simples("ap_sem_spectrum", 6);
  t_sem_ap(0);
  t_sem_ap(1);
  printf("\n--- iwl_start inteiro ---\n");
  s_feliz();
  s_sem_lar();
  s_ssid();
  s_trava_zz();
  s_scan_zz();
  s_scan_mudo();
  s_sem_rede();
  s_amplo(149);
  s_amplo(6);
  s_trava_rlc();
  s_trava_chub();
  s_serie(6);
  s_serie(7);
  s_serie(8);
  s_ap_calado();
  s_regra(1);
  s_regra(2);
  s_regra(3);
  s_senha();
  s_dhcp();
  s_placa(0);
  s_placa(1);
  s_taxa_fw();
  printf("\nTOTAL: %d verificacoes, %d falhas\n", checks, fails);
  return fails ? 1 : 0;
}
