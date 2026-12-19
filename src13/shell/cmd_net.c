#include "shell.h"
#include "net.h"
#include "wifi.h"
#include "wpa.h"
#include "r8125.h"
#include "virtio_net.h"
#include "iwl.h"

static int usage(void) {
  puts_k("Uso: net [status]          placa e endereco atuais\n");
  puts_k("     net dhcp              pede endereco por DHCP\n");
  puts_k("     net eth               Ethernet RTL8125: link, velocidade, contadores\n");
  puts_k("     net wifi start [cfg]  conecta usando " WIFI_CFG_PATH "\n");
  puts_k("     net wifi scan [canal] procura redes no ar (auto = 5 GHz todo)\n");
  puts_k("     net wifi intel        Intel AX203: WIFI.CFG scan/match/auth/assoc\n");
  puts_k("     net wifi stop | status | test | watch [s]\n");
  puts_k("     net wifi drop [placa] simula uma queda (o vigia reconecta)\n");
  puts_k("     net dhcp renew        pede de novo o mesmo IP (INIT-REBOOT)\n");
  puts_k("     net janela [KB [s|fixa]] anel de recepcao dos soquetes novos (padrao 128);\n");
  puts_k("                           com prazo (padrao 120 s) volta sozinho a 128\n");
  puts_k("     net janela ok | 0     confirma o tamanho atual | volta a 128 agora\n");
  return 1;
}

static void put_ip(uint32_t ip) {
  char num[16];
  int i;
  for (i = 3; i >= 0; i--) {
    uint32_to_string((ip >> (i * 8)) & 0xFFu, num, (int)sizeof(num));
    puts_k(num);
    if (i) putc('.');
  }
}

static int do_dhcp(void) {
  uint32_t ip, mask, gw, dns;
  int rc;
  puts_k("DHCP...\n");
  rc = net_dhcp();
  if (rc == -1) {
    puts_k("net: sem placa de rede\n");
    return 1;
  }
  if (rc < 0) {
    puts_k("net: nenhum servidor DHCP respondeu\n");
    return 1;
  }
  net_get_addr(&ip, &mask, &gw, &dns);
  puts_k("ip ");
  put_ip(ip);
  puts_k("  mascara ");
  put_ip(mask);
  puts_k("  gateway ");
  put_ip(gw);
  puts_k("  dns ");
  put_ip(dns);
  puts_k("\n");
  return 0;
}

static int do_wifi(int argc, char** argv) {
  if (argc < 3 || name_eq(argv[2], "status")) {
    wifi_status();
    return 0;
  }
  if (name_eq(argv[2], "start")) return wifi_start(argc > 3 ? argv[3] : 0) == 0 ? 0 : 1;
  if (name_eq(argv[2], "scan")) return wifi_scan(argc > 3 ? argv[3] : 0) == 0 ? 0 : 1;
  if (name_eq(argv[2], "intel")) return iwl_cmd() == 0 ? 0 : 1;
  if (name_eq(argv[2], "stop")) {
    wifi_stop();
    return 0;
  }
  if (name_eq(argv[2], "drop")) return wifi_drop(argc > 3 && name_eq(argv[3], "placa")) ? 1 : 0;
  if (name_eq(argv[2], "watch")) {
    int secs = argc > 3 ? (int)str_to_uint32(argv[3], 10) : 40;
    return wifi_watch(secs > 0 ? secs : 40) > 0 ? 0 : 1;
  }
  if (name_eq(argv[2], "test")) {
    int rc = wpa_selftest();
    char num[16];
    if (!rc) {
      puts_k("WPA2: SHA1, HMAC, PRF, AES, unwrap, CCMP e PBKDF2 ok\n");
      return 0;
    }
    uint32_to_string((uint32_t)rc, num, (int)sizeof(num));
    puts_k("WPA2: falhou o teste ");
    puts_k(num);
    puts_k("\n");
    return 1;
  }
  return usage();
}

static void put_u(uint32_t v) {
  char num[16];
  uint32_to_string(v, num, (int)sizeof(num));
  puts_k(num);
}

static int do_janela(int argc, char** argv) {
  uint32_t kb, resta, grandes, padrao, secs = 120;
  if (argc > 2 && name_eq(argv[2], "ok")) {
    if (net_sock_janela_ok() == 0) puts_k("net janela: confirmada, sem prazo\n");
    else puts_k("net janela: nada a confirmar (ja esta no padrao ou sem prazo)\n");
  } else if (argc > 2) {
    kb = str_to_uint32(argv[2], 10);
    if (argc > 3) secs = name_eq(argv[3], "fixa") ? 0 : str_to_uint32(argv[3], 10);
    if (kb && argc > 3 && !secs && !name_eq(argv[3], "fixa")) secs = 120;
    if (net_sock_janela(kb, secs) != 0) {
      puts_k("net janela: KB precisa ser potencia de 2 entre 64 e 4096 (ou 0 = 128)\n");
      return 1;
    }
  }
  net_sock_janela_info(&kb, &resta, &grandes, &padrao);
  puts_k("Soquetes novos: anel de ");
  put_u(kb);
  puts_k(" KB");
  if (resta) {
    puts_k("; volta a 128 KB em ");
    put_u(resta);
    puts_k(" s (net janela ok confirma)");
  } else if (kb != 128) {
    puts_k(" (fixo ate o reboot)");
  }
  puts_k("\nVagas com anel maior: ");
  put_u(grandes);
  puts_k("; com 128 KB: ");
  put_u(padrao);
  puts_k("\n");
  return 0;
}

int cmd_net(int argc, char** argv) {
  if (argc < 2 || name_eq(argv[1], "status")) {
    if (virtio_net_present()) virtio_net_status();
    if (r8125_present()) r8125_status();
    wifi_status();
    return 0;
  }
  if (name_eq(argv[1], "eth")) {
    if (virtio_net_present()) virtio_net_status();
    else r8125_status();
    return 0;
  }
  if (name_eq(argv[1], "dhcp") && argc > 2 && name_eq(argv[2], "renew")) {
    int rc = net_dhcp_reboot();
    if (rc == 0) {
      puts_k("DHCP: o servidor confirmou o mesmo IP\n");
      return 0;
    }
    puts_k(rc == -1 ? "DHCP: ainda nao ha IP do DHCP (use: net dhcp)\n"
                    : rc == -3 ? "DHCP: o servidor recusou o IP (use: net dhcp)\n"
                               : "DHCP: o servidor nao respondeu\n");
    return 1;
  }
  if (name_eq(argv[1], "dhcp")) return do_dhcp();
  if (name_eq(argv[1], "wifi")) return do_wifi(argc, argv);
  if (name_eq(argv[1], "janela")) return do_janela(argc, argv);
  return usage();
}
