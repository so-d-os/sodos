# basht.sh - o bash do Claude Code como programa do Windows (busybox-w32 pelo
# WINE.DLL, wine/docs/09-bash.md). No SODOS, com o desktop (WIN) aberto:
#   command D:\BASH.EXE D:/BASHT.SH
# O resultado fica em D:\BASHT.TXT e termina com "BASHT OK" ou "BASHT FALHOU".
T=/d/WINE/TEMP/basht
exec > D:/BASHT.TXT 2>&1
ok=1
t() { # t NOME ESPERADO OBTIDO
  if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "ERRO $1: esperava [$2], veio [$3]"; ok=0; fi
}
mkdir -p $T/x/y; t "mkdir -p" 0 $?
cd $T && t "cd e pwd -P" D:/WINE/TEMP/basht "$(pwd -P)"
cd 'D:\WINE\TEMP'; t "cd D:\\..." D:/WINE/TEMP "$(pwd -P)"
echo um > $T/a.txt; echo dois >> $T/a.txt
t "escrita e leitura" "um dois" "$(cat $T/a.txt | tr '\n' ' ' | sed 's/ $//')"
t "pipe de 2" 2 "$(cat $T/a.txt | wc -l | tr -d ' ')"
t "pipe de 3" dois "$(cat $T/a.txt | sort -r | tail -1)"
t "subshell com pipe" 2 "$( (cd $T; cat a.txt | wc -l) | tr -d ' ')"
t "pipe dentro de pipe" DOIS "$( (cat $T/a.txt | tail -1) | tr a-z A-Z)"
t "dois comandos no subshell" "a b" "$( (echo a; echo b) | tr '\n' ' ' | sed 's/ $//')"
t "sh -c com pipe" 1 "$(sh -c "echo x | wc -l" | tr -d ' ')"
t "heredoc" "soma 3" "$(cat <<EOF
soma $((1 + 2))
EOF
)"
f() { echo "func $1"; }
t "funcao" "func arg" "$(f arg)"
sh -c 'exit 7'; t "codigo de saida" 7 $?
ls /naoexiste 2>$T/err.txt; t "erro do ls" 1 $?
t "texto do erro" 1 "$(grep -c 'No such file' $T/err.txt)"
eval 'echo ev' < /dev/null > $T/ev.txt; t "eval com /dev/null" ev "$(cat $T/ev.txt)"
echo abc > $T/s.txt; sed -i s/b/Z/ $T/s.txt; t "sed -i" aZc "$(cat $T/s.txt)"
m=$(mktemp $T/tmp.XXXXXX); [ -f "$m" ]; t "mktemp" 0 $?
t "find" 1 "$(find $T -name a.txt | wc -l | tr -d ' ')"
t "awk" 42 "$(awk 'BEGIN{print 6*7}')"
t "date com fim de linha" 1 "$(date | wc -l | tr -d ' ')"
t "bash --version" 1 "$(D:/BASH.EXE --version | grep -c 'GNU bash')"
if [ -f /d/HELLO.EXE ]; then t "programa do SODOS" 1 "$(/d/HELLO.EXE | grep -c 'Ola do C')"; fi
if [ -f /d/GIT.EXE ]; then t "GIT.EXE" 1 "$(/d/GIT.EXE --version | grep -c 'git version')"; fi
rm -rf $T; [ ! -d $T ]; t "rm -rf" 0 $?
[ $ok = 1 ] && echo "BASHT OK" || echo "BASHT FALHOU"
