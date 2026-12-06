# VIGIA.SH - liga o vigia de compilacao do SBUILDER na VM e volta na hora.
# O SBUILDER.EXE chama:  WSL exec sh /d/SOURCE/SODOS/develop/SBUILDER/VIGIA.SH
# O VIGIA.PY segura uma trava: chamar de novo com ele vivo nao faz nada.
# "VIGIA.SH para" encerra o vigia.
D=$(dirname "$0")
if [ "$1" = para ]; then
  kill "$(cat /tmp/sbvigia.pid 2>/dev/null)" 2>/dev/null && echo "vigia parado" || echo "vigia nao estava rodando"
  exit 0
fi
# copia para o /tmp: o vigia nao depende do 9p depois de ligado
cp "$D/VIGIA.PY" /tmp/sbvigia.py || exit 1
setsid python3 /tmp/sbvigia.py </dev/null >/tmp/sbvigia.log 2>&1 &
echo "vigia ligado"
