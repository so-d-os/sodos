/* iwl.h - Intel Wi-Fi 6 AX203 (CNVi 8086:51F1: MAC "so", radio "hr"),
 * porte parcial do iwlwifi do Linux.
 *
 * Etapa 1: acha a placa no PCI, liga (APM), monta o context info gen3
 * (aneis de comando e de RX, secoes do firmware na DRAM, IML), da a partida
 * no firmware, espera o ALIVE, manda INIT_EXTENDED_CFG e NVM_ACCESS_COMPLETE,
 * espera o INIT_COMPLETE e le o NVM (NVM_GET_INFO) e o MAC.
 * Firmware: iwlwifi-so-a0-hr-b0-89.ucode do linux-firmware, como
 * IWLSOHR.BIN em D:\NET (ou U:\NET). Log: [iwl] na COM1 e D:\NET\IWL.LOG. */
#pragma once
#include <stdint.h>

/* 1 se a placa Intel de Wi-Fi esta no barramento (sem ligar nada). */
int iwl_present(void);
/* Etapa 1 inteira. 0 = firmware no ar e NVM lido.
 * Antes do ALIVE: PCI D3hot->D0, limpa persistence, force_power_gating
 * (AX203/22000 integrado) — recupera NIC sticky apos UMAC fatal. */
int iwl_up(void);
/* Etapa 2: MCC/PHY/MAC/LINK + SCAN_REQ UMAC multi-canal (WIFI.CFG+UNII-1). */
int iwl_scan(void);
/* Como net wifi start no Realtek: WIFI.CFG → scan → match SSID/BSSID →
 * PMK → LINK ACTIVE → auth/assoc → WPA2 (CCMP por software) → net_attach
 * → DHCP. 0 = conectado e com IP. */
int iwl_start(const char* cfg_path);
/* 1 enquanto o link Intel esta entregue a pilha de rede. */
int iwl_linked(void);
/* Deauth, solta a pilha e para o firmware. */
void iwl_stop(void);
/* Estado e contadores na tela; grava o log. */
void iwl_status(void);
/* Falha de ARP/DNS/TCP da pilha (net_note) para o IWL.LOG. */
void iwl_note(const char* what, uint32_t v);
/* Comando "net wifi intel": chama iwl_start (fluxo WIFI.CFG completo). */
int iwl_cmd(void);
/* MAC lido da placa (valido depois de iwl_up). */
const uint8_t* iwl_mac(void);
