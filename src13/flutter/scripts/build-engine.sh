#!/bin/bash
# build-engine.sh - compila a libflutter_engine (embedder, release, Skia em
# GL ou na CPU) para o SODOS e liga o FLUTTER.EXE (o runner, janela do WIN) e
# o teste FLUTMIN.EXE. Roda na VM do WSL, depois do fetch-engine.sh.
#
# O FLUTTER.EXE leva o Mesa radeonsi do port (docs/GPU.md): MESA_OBJ (o
# objeto do Mesa, padrao a copia no ext4 ou D:\TEMP\mesa_sodos_radeonsi_j3.o)
# e LIBDRM (libdrm_amdgpu.a do sysroot do Mesa). Sem eles o EXE sai so com o
# software (um sodos_mesa_eglGetProcAddress vazio), como no F3.
#
#   bash flutter/scripts/build-engine.sh [instala]
#
# Saida: $FLUTTER_SRC/engine/src/out/sodos_release/libflutter_engine.so (objeto
# relocavel: o -shared do port vira ld -r), flutter/build/FLUTTER.EXE e
# flutter/build/FLUTMIN.EXE. Com "instala", copia o teste e o icudtl.dat para
# D:\TEMP\FLUT (o SDK do D:\FLUTTER e o stage-sdk.sh).
#
# O build le milhares de vezes os headers do port; pelo 9p do /d isso deixa a
# VM 98% no kernel. Com BIND=1 (padrao) os headers vao para uma copia no ext4
# ($RO) montada por cima da pasta original durante o build.
set -e
D=$(cd "$(dirname "$0")/.." && pwd)
SRC13=$(dirname "$D")
R=${FLUTTER_SRC:-$HOME/fluttersrc}
E=$R/engine/src
TC=${TC:-$R/sodos-toolchain}
OUT=sodos_release
RO=${RO:-/mnt/linux/sodos-build/src13ro}
export PATH=$HOME/dartsrc/depot_tools:$PATH DEPOT_TOOLS_UPDATE=0

# 1. patches: o do engine (libc++ do port no alvo, fontes do SODOS), o da
# Skia (leitura de arquivo e nomes do FAT) e o do port do Dart
aplica() { # pasta patch
  if git -C "$1" apply --check -R "$2" 2>/dev/null; then
    echo "ja aplicado: $(basename "$2")"
  else
    git -C "$1" apply "$2" && echo "aplicado: $(basename "$2")"
  fi
}
aplica "$R" "$D/patches/engine-0001-sodos.patch"
aplica "$E/flutter/third_party/skia" "$D/patches/skia-0001-sodos.patch"
for p in "$SRC13"/dart/patches/dart-*.patch; do aplica "$E/flutter/third_party/dart" "$p"; done

# 2. toolchain custom e objetos do port do Dart (o link do engine usa)
TC=$TC sh "$D/scripts/toolchain.sh"
sh "$SRC13/dart/scripts/build-port.sh"

# 3. headers no ext4
MONTADOS=""
desmonta() { for d in $MONTADOS; do umount "$SRC13/$d" 2>/dev/null || true; done; }
trap desmonta EXIT
if [ "${BIND:-1}" = 1 ]; then
  for d in firefox/vendor/libcxx-18.1.8/include firefox/sodos firefox/toolchain \
           c_compiler/include dart/port flutter/toolchain; do
    # ja montada (outro build): a copia e a da montagem, nao a do D:
    if mountpoint -q "$SRC13/$d"; then echo "ja montada: $d"; continue; fi
    rm -rf "$RO/$d"; mkdir -p "$RO/$d"; cp -a "$SRC13/$d/." "$RO/$d/"
    mount --bind "$RO/$d" "$SRC13/$d" && MONTADOS="$MONTADOS $d"
  done
fi

# 4. GN + ninja (o ninja do depot_tools pede bootstrap; o do sistema serve)
cd "$E"
if [ ! -f "out/$OUT/build.ninja" ]; then
  python3 flutter/tools/gn --target-os linux --linux-cpu x64 --runtime-mode release \
    --embedder-for-target --target-toolchain "$TC" --target-sysroot "$TC/sysroot" \
    --target-triple x86_64-sodos --target-dir "$OUT" --enable-minimal-linux \
    --no-rbe --no-goma --disable-desktop-embeddings --no-enable-unittests \
    --no-build-embedder-examples --no-build-glfw-shell --no-lto \
    --no-backtrace
fi
# HTTPS no dart:io (SecureSocket, BoringSSL): o F2 saiu com
# --no-dart-secure-socket; um app de verdade (C8x_clinica: dio, google_fonts)
# precisa. Um out/ antigo e virado aqui.
if grep -q "^dart_disable_secure_socket = true" "out/$OUT/args.gn"; then
  sed -i 's/^dart_disable_secure_socket = true/dart_disable_secure_socket = false/' "out/$OUT/args.gn"
  flutter/third_party/gn/gn gen "out/$OUT"
fi
/usr/bin/ninja -C "out/$OUT" -j"$(nproc)" flutter/shell/platform/embedder:flutter_engine

# 5. runner (FLUTTER.EXE) e teste minimo (FLUTMIN.EXE)
mkdir -p "$D/build"
T=$(mktemp -d)
"$TC/bin/clang++" -std=c++20 -O2 -I"$E" -c "$D/runner/flutter_sodos.cc" -o "$T/fs.o"
"$TC/bin/clang++" -std=c++20 -O2 -I"$E" -c "$D/runner/plugins_sodos.cc" -o "$T/pl.o"
MESA_OBJ=${MESA_OBJ:-/mnt/linux/sodos-build/f5/mesa_sodos_radeonsi_j3.o}
[ -f "$MESA_OBJ" ] || MESA_OBJ=/d/TEMP/mesa_sodos_radeonsi_j3.o
LIBDRM=${LIBDRM:-/mnt/linux/sodos-build/home/ffsrc/mesa-build/sysroot/lib/libdrm_amdgpu.a}
if [ -f "$MESA_OBJ" ] && [ -f "$LIBDRM" ]; then
  echo "FLUTTER.EXE com o Mesa: $MESA_OBJ"
  GL="$MESA_OBJ $LIBDRM"
else
  echo "AVISO: sem o Mesa ($MESA_OBJ) ou a libdrm ($LIBDRM): FLUTTER.EXE so com software"
  printf 'extern "C" void* sodos_mesa_eglGetProcAddress(const char*) { return 0; }\n' > "$T/semgl.cc"
  "$TC/bin/clang++" -O2 -c "$T/semgl.cc" -o "$T/semgl.o"
  GL="$T/semgl.o"
fi
# shellcheck disable=SC2086
# fstat de pasta (o fd falso do port do Dart): o engine do FLUTTER.EXE chama
# o sodos_flutter_fstat do plugins_sodos.cc (sem isso nenhum asset carrega)
objcopy --redefine-sym fstat=sodos_flutter_fstat "out/$OUT/libflutter_engine.so" "$T/engine_fst.so"
"$TC/bin/clang++" "$T/fs.o" "$T/pl.o" "$T/engine_fst.so" $GL -o "$D/build/FLUTTER.EXE"
"$TC/bin/clang++" -std=c++20 -O2 -I"$E" -c "$D/test/embedder_min.cc" -o "$T/fm.o"
"$TC/bin/clang++" "$T/fm.o" "out/$OUT/libflutter_engine.so" -o "$D/build/FLUTMIN.EXE"
rm -rf "$T"
cp "out/$OUT/icudtl.dat" "$D/build/"
if [ "$1" = instala ]; then
  mkdir -p /d/TEMP/FLUT/flutter_assets
  cp "$D/build/FLUTMIN.EXE" "$D/build/icudtl.dat" /d/TEMP/FLUT/
fi
echo "ENGINE_OK $(ls -la "out/$OUT/libflutter_engine.so" | awk '{print $5}') bytes"
