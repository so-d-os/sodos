// exception_sodos.cpp - o src/exception.cpp do libc++ 18 para o port LP64.
// Adaptado do support/runtime/exception_fallback.ipp e do
// exception_pointer_unimplemented.ipp do libc++ (Apache-2.0 WITH
// LLVM-exception, firefox/vendor/libcxx-18.1.8).
//
// Sem biblioteca de ABI (libc++abi/libsupc++/libcxxrt), o exception.cpp cai
// nesses dois .ipp, que chamam abort() em:
//   - ~exception_ptr e na copia: todo std::promise/std::future guarda um
//     exception_ptr no estado compartilhado, e o primeiro estado destruido
//     derrubava o programa ("exception_ptr not yet implemented"); numa thread
//     do engine do Flutter isso virava uma trava;
//   - uncaught_exceptions(), que destrutores chamam para saber se ha excecao
//     em voo.
//
// O port compila tudo com -fno-exceptions e nao tem desenrolador: nenhuma
// excecao chega a existir. O exception_ptr e sempre nulo (um ponteiro so
// copiado), current_exception() devolve nulo, uncaught_exceptions() devolve 0
// e rethrow_exception() aborta. terminate() sem handler vai direto ao abort().
#include <exception>
#include <new>
#include <typeinfo>

#include <stdio.h>
#include <stdlib.h>

#include "include/atomic_support.h"

namespace std {

static constinit std::terminate_handler __terminate_handler = nullptr;
static constinit std::unexpected_handler __unexpected_handler = nullptr;

unexpected_handler set_unexpected(unexpected_handler func) noexcept {
  return __libcpp_atomic_exchange(&__unexpected_handler, func);
}

unexpected_handler get_unexpected() noexcept { return __libcpp_atomic_load(&__unexpected_handler); }

_LIBCPP_NORETURN void unexpected() {
  unexpected_handler h = get_unexpected();
  if (h) h();
  terminate();
}

terminate_handler set_terminate(terminate_handler func) noexcept {
  return __libcpp_atomic_exchange(&__terminate_handler, func);
}

terminate_handler get_terminate() noexcept { return __libcpp_atomic_load(&__terminate_handler); }

_LIBCPP_NORETURN void terminate() noexcept {
  terminate_handler h = get_terminate();
  if (h) {
    h();
    fprintf(stderr, "terminate_handler unexpectedly returned\n");
  }
  ::abort();
}

bool uncaught_exception() noexcept { return false; }

int uncaught_exceptions() noexcept { return 0; }

exception::~exception() noexcept {}

const char* exception::what() const noexcept { return "std::exception"; }

bad_exception::~bad_exception() noexcept {}

const char* bad_exception::what() const noexcept { return "std::bad_exception"; }

bad_alloc::bad_alloc() noexcept {}

bad_alloc::~bad_alloc() noexcept {}

const char* bad_alloc::what() const noexcept { return "std::bad_alloc"; }

bad_array_new_length::bad_array_new_length() noexcept {}

bad_array_new_length::~bad_array_new_length() noexcept {}

const char* bad_array_new_length::what() const noexcept { return "bad_array_new_length"; }

bad_cast::bad_cast() noexcept {}

bad_typeid::bad_typeid() noexcept {}

bad_cast::~bad_cast() noexcept {}

const char* bad_cast::what() const noexcept { return "std::bad_cast"; }

bad_typeid::~bad_typeid() noexcept {}

const char* bad_typeid::what() const noexcept { return "std::bad_typeid"; }

// ---- exception_ptr: sempre nulo ----

exception_ptr::~exception_ptr() noexcept {}

exception_ptr::exception_ptr(const exception_ptr& other) noexcept : __ptr_(other.__ptr_) {}

exception_ptr& exception_ptr::operator=(const exception_ptr& other) noexcept {
  __ptr_ = other.__ptr_;
  return *this;
}

exception_ptr exception_ptr::__from_native_exception_pointer(void* e) noexcept {
  exception_ptr p;
  p.__ptr_ = e;
  return p;
}

nested_exception::nested_exception() noexcept : __ptr_(current_exception()) {}

nested_exception::~nested_exception() noexcept {}

_LIBCPP_NORETURN void nested_exception::rethrow_nested() const {
  fprintf(stderr, "rethrow_nested: o port do SODOS nao tem excecoes\n");
  ::abort();
}

exception_ptr current_exception() noexcept { return exception_ptr(); }

_LIBCPP_NORETURN void rethrow_exception(exception_ptr) {
  fprintf(stderr, "rethrow_exception: o port do SODOS nao tem excecoes\n");
  ::abort();
}

}  // namespace std
