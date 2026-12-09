#!/bin/bash
# build.sh - compila o llama.cpp (so CPU, AVX2) e liga o LLAMA64.EXE.
# Objetos em $W/obj, saida em $W/out. Antes: runtime.sh (libc++ com excecoes).
. "$(dirname "$0")/env.sh"
L=$W/llama.cpp; O=$W/obj/llama; mkdir -p $O $W/gen $W/out; fail=0
python3 $L64/adapta.py $L || exit 1
[ -f $W/gen/llama-version.h ] || echo '#define LLAMA_VERSION "1.1.1-sodos"
#define LLAMA_COMMIT "1579b02"' > $W/gen/llama-version.h
[ -f $W/gen/ggml-version.h ] || echo '#define GGML_VERSION "1.2.0"
#define GGML_COMMIT "1579b02"
#define GGML_VERSION_MAJOR (1)
#define GGML_VERSION_MINOR (2)
#define GGML_VERSION_PATCH (0)' > $W/gen/ggml-version.h
I="-I$W/gen -I$L64 -I$L/ggml/include -I$L/ggml/src -I$L/ggml/src/ggml-cpu -I$L/include -I$L/src"
D="-w -fno-math-errno -DNDEBUG -D_GNU_SOURCE -U__gnu_linux__ -DGGML_USE_CPU -DGGML_USE_CPU_REPACK -DGGML_SCHED_MAX_COPIES=1"
SIMD="-O3 -mavx -mavx2 -mfma -mf16c -mbmi -mbmi2 -msse4.2 -mpopcnt"
C="gcc $CFLAGS -std=gnu11 $SIMD"
X="g++ $CXXFLAGS -std=c++17"
comp() { # nome fonte comando...
  local n=$1 s=$2; shift 2
  [ $O/$n.o -nt $s ] && [ -z "$FORCE" ] && return
  if "$@" $D $I -c $s -o $O/$n.o 2>$O/$n.err; then rm -f $O/$n.err; echo "ok $n"
  else echo "ERRO $s"; grep error $O/$n.err | head -${NERR:-6}; rm -f $O/$n.o; fail=1; fi
}
cd $L/ggml/src
for f in ggml ggml-alloc ggml-quants; do comp g_$f $PWD/$f.c $C; done
for f in ggml ggml-backend ggml-backend-meta ggml-backend-reg ggml-backend-dl ggml-opt ggml-threading gguf; do comp gx_$f $PWD/$f.cpp $X; done
cd ggml-cpu
for f in ggml-cpu quants arch/x86/quants; do comp gc_${f//\//_} $PWD/$f.c $C; done
for f in ggml-cpu repack hbm traits amx/amx amx/mmq tiled/tiled tiled/tiled-kernel binary-ops unary-ops vec ops arch/x86/repack; do comp gcx_${f//\//_} $PWD/$f.cpp $X $SIMD; done
cd $L/src
for f in *.cpp; do [ $f = llama-mmap.cpp ] || comp l_${f%.cpp} $PWD/$f $X; done
# modelos em lotes de 16, na ordem do UNITY_BUILD do CMakeLists de la
python3 - $PWD $W/gen <<'E'
import glob, os, sys
src, gen = sys.argv[1:]
fs = sorted(glob.glob(src + "/models/*.cpp"))
for i in range(0, len(fs), 16):
    t = "".join('#include "%s"\n' % f for f in fs[i:i + 16])
    p = "%s/u_%02d.cpp" % (gen, i // 16)
    if not os.path.exists(p) or open(p).read() != t:
        open(p, "w").write(t)
E
for u in $W/gen/u_*.cpp; do comp m_$(basename $u .cpp) $u $X -I$L/src/models; done
for f in sodos_vf llama_mmap_sodos sodos_main; do comp s_$f $L64/$f.cpp $X; done
echo "build: $(ls $O/*.o | wc -l) objetos, falha=$fail"
[ $fail = 0 ] && bash $L64/link.sh $W/out/LLAMA64.EXE $O/*.o
