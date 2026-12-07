#!/bin/sh
# build-mesa.sh - Mesa (EGL surfaceless + GLES, gallium em software) para o
# FIREFOX.EXE. Saida: $MESA_OUT (padrao ~/ffsrc/mesa-build/mesa_sodos.o), um
# objeto relocavel com o Mesa inteiro em que so sodos_mesa_eglGetProcAddress
# fica global; o link-firefox64.sh o inclui se existir. Ver docs/07-webgl.md.
#
#   MESA_DRIVER=llvmpipe (padrao; compila tambem o LLVM 18) | softpipe
#              | radeonsi (RX 570 pelo k_gpu; docs/GPU.md, etapas G2e/G3: LLVM
#                com o alvo AMDGPU, o render node dos patches libdrm-0001 e
#                mesa-0003 e a libelf do SODOS, sodos/mesa/libelf_sodos.c).
#                Use outro MESA_OUT: o mesa_sodos.o e o do FIREFOX.EXE.
#
# Fontes e builds em ~/ffsrc (fora do git), como o do Firefox: llvm18/,
# mesa-src/mesa-25.0.7, mesa-src/libdrm-2.4.124, mesa-venv (meson + mako),
# mesa-build/{llvm,llvmpipe,softpipe,drm}. O LLVM leva ~20 min com 16 CPUs.
set -e
S=$(cd "$(dirname "$0")/../.." && pwd)        # src13/firefox
F=${FFSRC:-$HOME/ffsrc}
B=$F/mesa-build
DRIVER=${MESA_DRIVER:-llvmpipe}
MESA_V=25.0.7
DRM_V=2.4.124
OUT=${MESA_OUT:-$B/mesa_sodos.o}
TC=$S/toolchain/bin
OV=$S/sodos/mesa/include
GCC13=${GCC13:-$F/gcc-13}

# libc++ 18 pede o g++ 13 (o mesmo do build do Firefox).
export PATH="$GCC13/bin:$F/mesa-venv/bin:$PATH"
export LD_LIBRARY_PATH="$GCC13/lib64${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

mkdir -p "$F/dl" "$F/mesa-src" "$B"
[ -x "$F/mesa-venv/bin/meson" ] || {
  python3 -m venv "$F/mesa-venv"
  "$F/mesa-venv/bin/pip" -q install meson mako pyyaml packaging
}
fetch() { [ -f "$F/dl/$2" ] || curl -sSL -o "$F/dl/$2" "$1/$2"; }
if [ ! -d "$F/mesa-src/mesa-$MESA_V" ]; then
  fetch https://archive.mesa3d.org mesa-$MESA_V.tar.xz
  tar xf "$F/dl/mesa-$MESA_V.tar.xz" -C "$F/mesa-src"
  patch -d "$F/mesa-src/mesa-$MESA_V" -p1 < "$S/patches/mesa-0001-sodos.patch" ||
    { rm -rf "$F/mesa-src/mesa-$MESA_V"; echo "patch do Mesa falhou (falta o patch?)" >&2; exit 1; }
fi
# Radeon (docs/GPU.md, G2e): o ac_linux_drm do SODOS (sobre o k_gpu) no lugar
# do do Linux, e os drm* do ac_gpu_info.c redirecionados para ele. Nao muda o
# llvmpipe: so os drivers da AMD compilam esses arquivos.
MS=$F/mesa-src/mesa-$MESA_V
grep -q ac_sodos_drm_get_cap "$MS/src/amd/common/ac_gpu_info.c" ||
  patch -d "$MS" -p1 < "$S/patches/mesa-0002-amdgpu-sodos.patch" ||
  { echo "patch 0002 do Mesa falhou (falta o patch?)" >&2; exit 1; }
cmp -s "$S/sodos/mesa/ac_linux_drm_sodos.c" "$MS/src/amd/common/ac_linux_drm.c" ||
  cp "$S/sodos/mesa/ac_linux_drm_sodos.c" "$MS/src/amd/common/ac_linux_drm.c"
# G3: o loader abre o render node da RX 570 pelo gancho do ac_linux_drm_sodos.c
# (fraco: no llvmpipe nao existe e nada muda).
grep -q sodos_drm_abre "$MS/src/loader/loader.c" ||
  patch -d "$MS" -p1 < "$S/patches/mesa-0003-sodos-render-node.patch" ||
  { echo "patch 0003 do Mesa falhou (falta o patch?)" >&2; exit 1; }
LLVM_V=18.1.8
LLVM_URL=https://github.com/llvm/llvm-project/releases/download/llvmorg-$LLVM_V
if { [ "$DRIVER" = llvmpipe ] || [ "$DRIVER" = radeonsi ]; } && [ ! -d "$F/llvm18/llvm" ]; then
  mkdir -p "$F/llvm18"
  for c in llvm cmake third-party; do
    fetch "$LLVM_URL" $c-$LLVM_V.src.tar.xz
    tar xf "$F/dl/$c-$LLVM_V.src.tar.xz" -C "$F/llvm18"
    mv "$F/llvm18/$c-$LLVM_V.src" "$F/llvm18/$c"
  done
  patch -d "$F/llvm18/llvm" -p1 < "$S/patches/llvm-0001-sodos.patch" ||
    { rm -rf "$F/llvm18"; echo "patch do LLVM falhou (falta o patch?)" >&2; exit 1; }
fi
if [ ! -d "$F/mesa-src/libdrm-$DRM_V" ]; then
  fetch https://dri.freedesktop.org/libdrm libdrm-$DRM_V.tar.xz
  tar xf "$F/dl/libdrm-$DRM_V.tar.xz" -C "$F/mesa-src"
fi
# G3: drmGetVersion/drmGetDevice2/drmGetDevices2 pelos ganchos fracos do
# ac_linux_drm_sodos.c (so existem no build com o radeonsi). Recompila a libdrm.
if ! grep -q sodos_drm_versao "$F/mesa-src/libdrm-$DRM_V/xf86drm.c"; then
  patch -d "$F/mesa-src/libdrm-$DRM_V" -p1 < "$S/patches/libdrm-0001-sodos.patch" ||
    { echo "patch da libdrm falhou (falta o patch?)" >&2; exit 1; }
  rm -f "$B/sysroot/lib/libdrm.a"
fi

# llvm-config pelo python3: o /d da VM pode vir sem o bit de execucao, e ai o
# meson nao acha o LLVM ("Neither a subproject directory nor a llvm.wrap").
cat > "$B/sodos-cross.ini" <<EOF
[binaries]
c = '$TC/x86_64-sodos-gcc64'
cpp = '$TC/x86_64-sodos-g++64'
ar = 'ar'
strip = 'strip'
pkg-config = 'pkg-config'
llvm-config = ['python3', '$S/sodos/mesa/llvm-config-sodos.py']

[host_machine]
system = 'sodos'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'

[built-in options]
c_args = ['-isystem', '$OV', '-include', '$OV/sodos_mesa_compat.h']
cpp_args = ['-isystem', '$OV', '-include', '$OV/sodos_mesa_compat.h']

[properties]
pkg_config_libdir = ['$B/sysroot/lib/pkgconfig']
EOF

# libdrm: o EGL do Mesa so compila com ele; sem /dev/dri as chamadas falham
# e a plataforma surfaceless cai no swrast. Com o radeonsi, tambem a
# libdrm_amdgpu: o amdgpu.h e o gerenciador de VA (amdgpu_vamgr.c), que o
# ac_linux_drm_sodos.c usa; o resto dela (ioctls) nao entra no link.
DRM_AMDGPU=disabled
[ "$DRIVER" = radeonsi ] && DRM_AMDGPU=enabled
if [ ! -f "$B/sysroot/lib/libdrm.a" ] ||
   { [ "$DRM_AMDGPU" = enabled ] && [ ! -f "$B/sysroot/lib/libdrm_amdgpu.a" ]; }; then
  rm -rf "$B/drm"
  meson setup "$B/drm" "$F/mesa-src/libdrm-$DRM_V" --cross-file "$B/sodos-cross.ini" \
    --prefix="$B/sysroot" -Ddefault_library=static -Dintel=disabled -Dradeon=disabled \
    -Damdgpu=$DRM_AMDGPU -Dnouveau=disabled -Dvmwgfx=disabled -Dfreedreno=disabled \
    -Dvc4=disabled -Detnaviv=disabled -Dexynos=disabled -Domap=disabled -Dtegra=disabled \
    -Dcairo-tests=disabled -Dman-pages=disabled -Dvalgrind=disabled -Dtests=false \
    -Dinstall-test-programs=false -Dudev=false >/dev/null
  ninja -C "$B/drm" install >/dev/null
fi

# LLVM so com o necessario ao llvmpipe (MCJIT/ORC + X86), estatico, sem
# RTTI/excecoes, alvo "linux" (o JIT gera ELF x86-64 na memoria; o SODOS so
# precisa de mmap executavel, que o JIT do SpiderMonkey ja usa). O radeonsi
# pede tambem o alvo AMDGPU (os shaders viram codigo GCN; docs/GPU.md, G3):
# o mesmo build, reconfigurado, serve aos dois.
LLVM_ALVOS=X86
LLVM_PRONTO=$B/llvm/lib/libLLVMX86CodeGen.a
if [ "$DRIVER" = radeonsi ]; then
  LLVM_ALVOS="X86;AMDGPU"
  LLVM_PRONTO=$B/llvm/lib/libLLVMAMDGPUCodeGen.a
fi
if { [ "$DRIVER" = llvmpipe ] || [ "$DRIVER" = radeonsi ]; } && [ ! -f "$LLVM_PRONTO" ]; then
  {
    echo "set(CMAKE_SYSTEM_NAME Linux)"
    echo "set(CMAKE_SYSTEM_PROCESSOR x86_64)"
    echo "set(CMAKE_C_COMPILER $TC/x86_64-sodos-gcc64)"
    echo "set(CMAKE_CXX_COMPILER $TC/x86_64-sodos-g++64)"
    echo "set(CMAKE_AR /usr/bin/ar)"
    echo "set(CMAKE_RANLIB /usr/bin/ranlib)"
    echo "set(CMAKE_C_FLAGS_INIT \"-isystem $OV -include $OV/sodos_mesa_compat.h\")"
    echo "set(CMAKE_CXX_FLAGS_INIT \"-isystem $OV -include $OV/sodos_mesa_compat.h\")"
    echo "set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)"
    echo "set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)"
    echo "set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)"
    echo "set(CMAKE_FIND_ROOT_PATH $B/sysroot)"
  } > "$B/llvm-toolchain.cmake"
  cmake -G Ninja -S "$F/llvm18/llvm" -B "$B/llvm" -DCMAKE_TOOLCHAIN_FILE="$B/llvm-toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DLLVM_TARGETS_TO_BUILD="$LLVM_ALVOS" \
    -DLLVM_HOST_TRIPLE=x86_64-unknown-linux-gnu -DLLVM_DEFAULT_TARGET_TRIPLE=x86_64-unknown-linux-gnu \
    -DLLVM_ENABLE_THREADS=ON -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF \
    -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_TERMINFO=OFF -DLLVM_ENABLE_LIBEDIT=OFF \
    -DLLVM_ENABLE_LIBPFM=OFF -DLLVM_ENABLE_PIC=OFF -DLLVM_BUILD_TOOLS=OFF -DLLVM_BUILD_UTILS=OFF \
    -DLLVM_INCLUDE_TOOLS=OFF -DLLVM_INCLUDE_UTILS=OFF -DLLVM_INCLUDE_TESTS=OFF \
    -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_DOCS=OFF \
    -DLLVM_ENABLE_RTTI=OFF -DLLVM_ENABLE_EH=OFF -DLLVM_ENABLE_BACKTRACES=OFF \
    -DLLVM_ENABLE_CRASH_OVERRIDES=OFF -DLLVM_ENABLE_UNWIND_TABLES=OFF \
    -DLLVM_ENABLE_ASSERTIONS=OFF -DLLVM_ENABLE_BINDINGS=OFF >/dev/null
  ninja -C "$B/llvm" >"$B/llvm.log" 2>&1 || { grep -A5 "^FAILED" "$B/llvm.log" | head -30 >&2; exit 1; }
fi

LLVM_OPT="-Dllvm=disabled -Ddraw-use-llvm=false"
[ "$DRIVER" = llvmpipe ] && LLVM_OPT="-Dllvm=enabled -Dshared-llvm=disabled -Ddraw-use-llvm=true"
[ "$DRIVER" = radeonsi ] && LLVM_OPT="-Dllvm=enabled -Dshared-llvm=disabled -Ddraw-use-llvm=false"
W=$B/$DRIVER
if [ ! -f "$W/build.ninja" ]; then
  meson setup "$W" "$F/mesa-src/mesa-$MESA_V" --cross-file "$B/sodos-cross.ini" \
    -Dbuildtype=release -Ddefault_library=static -Dplatforms= \
    -Dgallium-drivers=$DRIVER -Dvulkan-drivers= -Degl=enabled -Dgbm=disabled \
    -Dglx=disabled -Dgles1=disabled -Dgles2=enabled -Dopengl=true $LLVM_OPT \
    -Dshader-cache=disabled -Dxmlconfig=disabled -Dzstd=disabled -Dzlib=disabled \
    -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled -Dtools= \
    -Dbuild-tests=false -Dexpat=disabled -Dcpp_rtti=false
fi
# As .so finais nao ligam (nao ha linker ELF do alvo); os objetos bastam.
ninja -C "$W" -k 0 >"$B/$DRIVER.log" 2>&1 || true
if grep -q "^FAILED: .*\.o *$" "$B/$DRIVER.log"; then
  grep -A3 "^FAILED: .*\.o *$" "$B/$DRIVER.log" | head -30 >&2
  exit 1
fi

cd "$W"
G=libgallium-$MESA_V.so
EGLO=$(ninja -t commands src/egl/libEGL.so.1.0.0 | tail -1 | tr ' ' '\n' | grep -E '\.o$')
GA=$(ninja -t commands src/gallium/targets/dri/$G | tail -1 | tr ' ' '\n' | grep -E '\.a$' | grep -v libdri.a)
LLVMLIBS=
{ [ "$DRIVER" = llvmpipe ] || [ "$DRIVER" = radeonsi ]; } &&
  LLVMLIBS=$(python3 "$S/sodos/mesa/llvm-config-sodos.py" --libfiles)
# radeonsi: o ac_rtld le o codigo dos shaders com a libelf (so leitura, na
# memoria); a do SODOS e um arquivo so.
ELFO=
if [ "$DRIVER" = radeonsi ]; then
  ELFO=$B/libelf_sodos.o
  "$TC/x86_64-sodos-gcc64" -std=c11 -O2 -Wall -isystem "$OV" -include "$OV/sodos_mesa_compat.h" \
    -c "$S/sodos/mesa/libelf_sodos.c" -o "$ELFO"
fi
# Um objeto so, como se fossem libEGL + libGLESv2 + libgallium; o pipe-loader
# dinamico do libEGL fica de fora (o estatico do libgallium serve aos dois).
ld -r -o "$OUT.tmp" $EGLO "src/mapi/es2api/libGLESv2.so.2.0.0.p/.._entry.c.o" \
  "src/gallium/targets/dri/$G.p/dri_target.c.o" \
  --whole-archive src/gallium/frontends/dri/libdri.a --no-whole-archive \
  --start-group $GA src/loader/libloader.a $LLVMLIBS --end-group $ELFO
# So a porta de entrada fica global: nada do Mesa/LLVM colide com o Firefox.
# Simbolos fracos/COMDAT (templates e inlines da libc++) continuam globais: o
# ld junta as copias iguais do libxul; localizados, o grupo COMDAT do Mesa
# seria descartado com referencias para dentro dele.
nm --defined-only "$OUT.tmp" | awk '$2 ~ /^[TDBRGS]$/ && $3 != "eglGetProcAddress" {print $3}' \
  > "$OUT.local"
objcopy --localize-symbols="$OUT.local" \
  --redefine-sym eglGetProcAddress=sodos_mesa_eglGetProcAddress "$OUT.tmp" "$OUT"
rm -f "$OUT.local"
rm -f "$OUT.tmp"
ls -la "$OUT"
