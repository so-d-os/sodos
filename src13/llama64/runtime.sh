#!/bin/bash
# runtime.sh - libc++ 18 COM excecoes (libc++abi + libunwind do LLVM) para o SODOS.
. "$(dirname "$0")/env.sh"
O=$W/obj/rt; mkdir -p $O; cd $W
fail=0
comp() { # saida fonte flags...
  local o=$O/$1.o s=$2; shift 2
  [ $o -nt $s ] && [ -z "$FORCE" ] && return
  "$@" -c $s -o $o 2>$O/err.txt || { echo "ERRO $s"; grep -E 'error|undefined' $O/err.txt | head -${NERR:-6}; rm -f $o; fail=1; }
}
X="$CXXFLAGS -std=c++23 -w -DNDEBUG -D_LIBCPP_BUILDING_LIBRARY -DLIBCXX_BUILDING_LIBCXXABI -I$SDK/libcxx/src"
for f in algorithm any bind call_once charconv chrono condition_variable condition_variable_destructor error_category exception \
 fstream functional future hash ios ios.instantiations iostream legacy_pointer_safety locale memory mutex mutex_destructor new new_handler new_helpers \
 optional ostream random regex shared_mutex stdexcept string system_error thread typeinfo valarray variant vector verbose_abort; do
  comp cxx_$f $SDK/libcxx/src/$f.cpp g++ $X
done
for f in $(cd $SDK/libcxx/src/ryu && ls *.cpp); do comp ryu_${f%.cpp} $SDK/libcxx/src/ryu/$f g++ $X; done
A="$CXXFLAGS -std=c++23 -w -DNDEBUG -D_LIBCXXABI_BUILDING_LIBRARY -D_LIBCPP_BUILDING_LIBRARY -DHAS_THREAD_LOCAL -D_LIBCPP_ENABLE_CXX17_REMOVED_UNEXPECTED_FUNCTIONS -I$SDK/libcxx/src -I$SDK/libcxxabi/src -I$SDK/libunwind/include"
for f in abort_message cxa_aux_runtime cxa_default_handlers cxa_demangle cxa_exception cxa_exception_storage cxa_guard cxa_handlers \
 cxa_personality cxa_vector cxa_virtual fallback_malloc private_typeinfo stdlib_exception stdlib_stdexcept stdlib_typeinfo; do
  comp abi_$f $SDK/libcxxabi/src/$f.cpp g++ $A
done
U="-w -DNDEBUG -D_LIBUNWIND_IS_BAREMETAL -D_LIBUNWIND_HAS_NO_THREADS -I$SDK/libunwind/include"
comp unw_libunwind $SDK/libunwind/src/libunwind.cpp g++ $CXXFLAGS -fno-exceptions -fno-rtti -std=c++17 $U
for f in UnwindLevel1 UnwindLevel1-gcc-ext; do comp unw_$f $SDK/libunwind/src/$f.c gcc $CFLAGS -std=gnu11 -fexceptions $U; done
for f in UnwindRegistersRestore UnwindRegistersSave; do comp unw_$f $SDK/libunwind/src/$f.S gcc $CFLAGS $U; done
comp sodos_rt $L64/sodos_rt.cpp g++ $CXXFLAGS -std=c++17
# O port do Firefox prepara o perfil dele na partida (cria pastas e, com o perfil
# no Z:, apaga o de uma execucao interrompida): aqui essa rotina nao pode rodar.
F=$(cd $L64/../firefox && pwd)
sed -e 's/^__attribute__((constructor(102))) static void sodos_default_env/__attribute__((unused)) static void sodos_default_env/' \
    -e 's/FIREFOX\.LOG/LLAMA64.LOG/g' $F/sodos/port/sodos_linux_abi.c > $W/gen/sodos_linux_abi.c.new
grep -q 'unused)) static void sodos_default_env' $W/gen/sodos_linux_abi.c.new || { echo "sodos_default_env mudou"; exit 1; }
cmp -s $W/gen/sodos_linux_abi.c.new $W/gen/sodos_linux_abi.c || mv $W/gen/sodos_linux_abi.c.new $W/gen/sodos_linux_abi.c
comp sodos_linux_abi $W/gen/sodos_linux_abi.c sh $F/sodos/sodos-cc64 -O2 -g -I $F/sodos/port -I $F/sodos/include -I $L64/../c_compiler/include
[ $fail = 0 ] && echo "runtime OK: $(ls $O/*.o | wc -l) objetos"
exit $fail
