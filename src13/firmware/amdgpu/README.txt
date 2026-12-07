Firmware da AMD usado pelos drivers de placa do SODOS (docs/GPU.md).

polaris10_k_smc.bin
  Firmware do SMU (SMC) da Polaris 10 "kicker": RX 470/480/570/580
  PCI 1002:67DF revisoes E3, E4, E5, E7 e EF (ASICID_IS_P20 no amdgpu do
  Linux). O AMDSMC.DLL carrega esta imagem no SMC (etapa C2 da RX 570).
  Origem: linux-firmware, amdgpu/polaris10_k_smc.bin
    https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git
    (conferido igual ao espelho gitlab.com/kernel-firmware/linux-firmware)
  Baixado em 2026-11-17, 130.244 bytes
  sha256 98fa36d74fa933a73419257daae924fda290a7208aa42584a9dd89e1cc44e05d
  Cabecalho: smc_firmware_header_v1_0, ucode_version 0x00171100,
  ucode de 0x1FBC4 bytes em 0x100, carregado a partir de 0x20000.

No disco do SODOS fica em \SODOS\FW\P10KSMC.BIN (nome 8.3), copiado pelo
"make disk-files"/"make sendpc".

polaris10_sdma.bin
  Microcodigo do motor de copia SDMA da Polaris 10 (sdma_firmware_header
  v1.1, ucode_version 0x3A, ucode de 0x3094 bytes em 0x100). O AMDSDMA.DLL
  poe o ucode na VRAM e pede ao SMU que o carregue na SDMA0 (etapa E).
  Origem: linux-firmware, amdgpu/polaris10_sdma.bin (igual nos dois
  servidores acima). Baixado em 2026-11-18, 12.692 bytes
  sha256 e27b3ec976f87e32883b9190e653b20d27f9e77da8dd2d77eeb10c35ee9f1e61
  No disco: \SODOS\FW\P10SDMA.BIN.

polaris10_rlc.bin, polaris10_ce.bin, polaris10_pfp.bin, polaris10_me.bin,
polaris10_mec.bin
  Microcodigos do motor grafico (GFX 8) da Polaris 10: RLC (rlc header v2.0,
  ucode_version 0x11E), CE (0x86), PFP (0xEB), ME (0xA1) e MEC (computacao,
  ainda sem uso; o polaris10_mec2.bin e identico). O AMDGFX.DLL poe RLC, CE,
  PFP e ME na VRAM e pede ao SMU que os carregue (etapa F).
  Origem: linux-firmware (git.kernel.org), baixados em 2026-12-07.
  sha256
    rlc a5d4c2d3acc5c3c4988b95855fe21a5f682552b2b065f76439370835178ccbaf
    ce  d1664bd98b69bf21c2fb4e6654860e6648d2a202eeb2175e718982ffb7be1dc5
    pfp 066cf60af4cf266eb302c8d327513159d964e1bef9dacbb65a6b07483bbd440a
    me  db550bf611ed416a93057b207014ee78b0abe90e5474995b56e915133ff4d1b0
    mec c19c1e2e36b47c4a8c25d601f5ae04a26458d98c3000f851d1be5c3a0a424b07
  No disco: \SODOS\FW\P10RLC.BIN, P10CE.BIN, P10PFP.BIN, P10ME.BIN.

Licenca: LICENSE.amdgpu (redistribuivel em forma binaria, sem modificar),
a mesma do linux-firmware (LICENSES/LICENSE.amdgpu).
