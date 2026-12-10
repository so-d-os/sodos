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
/* Etapa 2: MCC (se LAR) + PHY + MAC_CONFIG/LINK (MLD) + SCAN_REQ UMAC.
 * Canal: D:\NET\IWLCH.TXT (override) > WIFI.CFG channel= > default.
 * DFS do CFG remapeia para 36. PHY lmac_id=0 ate parsear capa CDB.
 * PHY_CONTEXT = CMD_VERSIONS ver 4; MAC/LINK = MAC_CONF grp3 ver 2 (MLD). */
int iwl_scan(void);
/* Comando "net wifi intel": etapas 1 e 2, mostra as redes e grava o log. */
int iwl_cmd(void);
/* MAC lido da placa (valido depois de iwl_up). */
const uint8_t* iwl_mac(void);
