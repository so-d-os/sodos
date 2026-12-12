#!/bin/bash
# Simulacao do driver Intel Wi-Fi (net/iwl.c) no PC de desenvolvimento:
# firmware e AP de mentira no lugar da placa, com os aneis de verdade do
# driver. Cobre o iwl_start inteiro (scan, MCC, escolha da rede, auth,
# assoc, WPA2, dados, novas tentativas), menos a carga do firmware (iwl_up),
# que depende da placa. Nao prova o formato que o firmware real exige.
#
# Uso (WSL):      tools/iwlsim/run.sh [asan]
# Do Windows:     wsl -e bash /mnt/c/dev/sodos/src13/tools/iwlsim/run.sh asan
# Saida em tools/iwlsim/out/: sim_<cenario>.log (tela, driver, firmware e AP
# de mentira) e IWL_<cenario>.LOG (o IWL.LOG que o driver gravaria).
SIM="$(cd "$(dirname "$0")" && pwd)"
OUT="$SIM/out"
cd "$SIM/../.." || exit 1
mkdir -p "$OUT"
# copia do driver com um unico gancho: dentro do iwl_start, iwl_up() vira
# sim_iwl_up()
sed '/^int iwl_start(const char\* cfg_path) {$/i static int sim_iwl_up(void);\n#define iwl_up sim_iwl_up' net/iwl.c > "$OUT/iwl_sim.c"
[ "$(grep -c '^#define iwl_up sim_iwl_up$' "$OUT/iwl_sim.c")" = "1" ] || { echo "gancho nao entrou"; exit 1; }
[ "$(diff net/iwl.c "$OUT/iwl_sim.c" | grep -c '^[<>]')" = "2" ] || { echo "copia do driver diferente do esperado"; exit 1; }
cat "$SIM/sim1.c" "$SIM/sim2.c" "$SIM/sim3.c" "$SIM/sim4.c" > "$OUT/sim.c"
SAN=""
[ "$1" = "asan" ] && SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
BIN="$(mktemp /tmp/iwlsim.XXXXXX)"
gcc -O1 -g -ffreestanding -fno-builtin -Wall -Wno-unused-function -Wno-unused-variable -Wno-comment $SAN \
  -I. -Ikernel -Ifs -Inet -Ivideo -o "$BIN" "$OUT/sim.c" net/wpa.c 2>&1 | grep -v "^In file included\|^\s*from " | head -60
[ -s "$BIN" ] || { rm -f "$BIN"; echo "nao compilou"; exit 1; }
cd "$OUT" && rm -f sim_*.log IWL_*.LOG && timeout 300 "$BIN"
RC=$?
rm -f "$BIN"
echo "exit=$RC"
exit $RC
