#!/bin/sh
# toolchain.sh - monta o toolchain custom do engine para o SODOS em $TC
# (padrao ~/fluttersrc/sodos-toolchain; o /d da VM pode vir sem bit de
# execucao, por isso os atalhos ficam no ext4):
#
#   $TC/bin/clang, clang++           -> flutter/toolchain/sodos-clang.py
#   $TC/bin/x86_64-sodos-ar/nm/readelf (os do host)
#   $TC/bin/x86_64-sodos-strip       copia: a saida do link ja e SOX2
#   $TC/sysroot                      vazio (o GN exige um; os headers vem do port)
#
# Uso no gn: --target-toolchain $TC --target-sysroot $TC/sysroot
#            --target-triple x86_64-sodos
set -e
D=$(cd "$(dirname "$0")/.." && pwd)
TC=${TC:-$HOME/fluttersrc/sodos-toolchain}
mkdir -p "$TC/bin" "$TC/sysroot" "$TC/lib"
printf '#!/bin/sh\nSODOS_CLANG_KIND=c exec python3 "%s/toolchain/sodos-clang.py" "$@"\n' "$D" > "$TC/bin/clang"
printf '#!/bin/sh\nSODOS_CLANG_KIND=cxx exec python3 "%s/toolchain/sodos-clang.py" "$@"\n' "$D" > "$TC/bin/clang++"
for t in ar nm readelf; do
  printf '#!/bin/sh\nexec %s "$@"\n' "$t" > "$TC/bin/x86_64-sodos-$t"
done
cat > "$TC/bin/x86_64-sodos-strip" <<'EOF'
#!/bin/sh
# strip -o SAIDA ENTRADA: o executavel ja e SOX2 (sem simbolos); so copia.
out=; in=
while [ $# -gt 0 ]; do
  case "$1" in
    -o) out=$2; shift 2 ;;
    -*) shift ;;
    *) in=$1; shift ;;
  esac
done
[ -n "$out" ] && [ "$out" != "$in" ] && cp -f "$in" "$out"
exit 0
EOF
chmod +x "$TC"/bin/*
echo "toolchain.sh: $TC"
