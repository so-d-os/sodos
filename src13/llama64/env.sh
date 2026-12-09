# Ambiente do port do llama.cpp (64 bits). Uso: . env.sh
# O build fica no ext4 (o /d pelo 9p e lento). Ver README.md.
L64=${L64:-/d/SOURCE/SODOS/src13/llama64}
W=${LLAMA_WORK:-/mnt/linux/sodos-build/llama}
SDK=$W/sdk
export PATH=/mnt/linux/sodos-build/home/ffsrc/gcc-13/bin:$PATH
export LD_LIBRARY_PATH=/mnt/linux/sodos-build/home/ffsrc/gcc-13/lib64
export TMPDIR=/mnt/linux/sodos-build/tmp
GI=$(gcc -print-file-name=include)
# PIE no modelo small: o ld -pie liga em 0 e o elf2sox2.py converte. Sem red
# zone (programa em ring 0: as interrupcoes usam a mesma pilha).
BASE="-m64 -O2 -fPIE -ftls-model=local-exec -mno-red-zone -fno-stack-protector -fcf-protection=none
 -fno-jump-tables -nostdinc -D__SODOS__ -fasynchronous-unwind-tables -ffunction-sections -fdata-sections"
CINC="-isystem $SDK/inc -isystem $SDK/cinc -isystem $GI"
CXXINC="-nostdinc++ -isystem $SDK/site -isystem $SDK/libcxxabi/include -isystem $SDK/libcxx/include -isystem $SDK/fcxx $CINC"
CFLAGS="$BASE $CINC"
CXXFLAGS="$BASE $CXXINC -fexceptions -frtti -D_LIBCPP_PSTL_CPU_BACKEND_SERIAL -D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS"
