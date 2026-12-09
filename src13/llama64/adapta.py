#!/usr/bin/env python3
"""adapta.py PASTA_DO_LLAMA_CPP - aplica no llama.cpp 1.1.1 as mudancas do SODOS.

Cada troca confere que o trecho original existe (uma versao nova do llama.cpp
para aqui com o nome do trecho). Rodar de novo nao faz nada.
"""
import os
import sys

os.chdir(sys.argv[1])
if os.path.exists(".sodos-ok"):
    sys.exit(0)


def sub(path, *pairs):
    s = open(path).read()
    for old, new in pairs:
        if s.count(old) != 1:
            sys.exit("adapta.py: %s: %d vezes: %r" % (path, s.count(old), old[:70]))
        s = s.replace(old, new)
    open(path, "w").write(s)


# Memoria: blocos grandes acima de 4 GB (k_hmalloc).
sub("ggml/src/ggml.c",
    ("void * ggml_aligned_malloc(size_t size) {\n", """#if defined(__SODOS__)
#include "sodos_vf.h"
#endif
void * ggml_aligned_malloc(size_t size) {
#if defined(__SODOS__)
    if (size == 0) return NULL;
    void * sodos_p = sodos_aligned_malloc(size, 64);
    if (sodos_p == NULL) GGML_LOG_ERROR("%s: sem memoria (%6.2f MB)\\n", __func__, size/(1024.0*1024.0));
    return sodos_p;
#endif
"""),
    ("void ggml_aligned_free(void * ptr, size_t size) {\n    GGML_UNUSED(size);\n",
     """void ggml_aligned_free(void * ptr, size_t size) {
    GGML_UNUSED(size);
#if defined(__SODOS__)
    sodos_aligned_free(ptr);
    return;
#endif
"""))

# Cabecalho GGUF pelo sodos_vf (arquivo comum ou mapa do ext4).
sub("ggml/src/gguf.cpp",
    ("struct gguf_context * gguf_init_from_file(const char * fname, struct gguf_init_params params) {\n",
     """#if defined(__SODOS__)
#include "sodos_vf.h"
static size_t gguf_sodos_callback(void * userdata, void * output, uint64_t offset, size_t len) {
    return sodos_vf_read_cached((sodos_vf *) userdata, output, len, offset) == 0 ? len : 0;
}
#endif
struct gguf_context * gguf_init_from_file(const char * fname, struct gguf_init_params params) {
#if defined(__SODOS__)
    {
        sodos_vf * vf = sodos_vf_open(fname);
        if (!vf) {
            GGML_LOG_ERROR("%s\\n", sodos_vf_error());
            return nullptr;
        }
        struct gguf_context * r = gguf_init_from_callback(gguf_sodos_callback, vf, 0, sodos_vf_size(vf), params);
        sodos_vf_close(vf);
        return r;
    }
#endif
"""))

# Pesos em blocos de ate 2 GB: um so de 24 GB pediria memoria alta contigua.
p = "ggml/src/ggml-backend.cpp"
sub(p, ("ggml_backend_buffer_type_t ggml_backend_cpu_buffer_type(void) {\n",
        """#if defined(__SODOS__)
static size_t ggml_backend_cpu_sodos_max_size(ggml_backend_buffer_type_t buft) { GGML_UNUSED(buft); return (size_t) 2 << 30; }
#else
#define ggml_backend_cpu_sodos_max_size NULL
#endif
ggml_backend_buffer_type_t ggml_backend_cpu_buffer_type(void) {
"""))
s = open(p).read()
i = s.index("ggml_backend_buffer_type_t ggml_backend_cpu_buffer_type(void) {")
old = "/* .get_max_size        = */ NULL, // defaults to SIZE_MAX"
assert old in s[i:i + 1500]
s = s[:i] + s[i:].replace(old, "/* .get_max_size        = */ ggml_backend_cpu_sodos_max_size,", 1)
open(p, "w").write(s)
sub("ggml/src/ggml-cpu/repack.cpp",
    ("ggml_backend_buffer_type_t ggml_backend_cpu_repack_buffer_type(void) {\n",
     """#if defined(__SODOS__)
static size_t sodos_repack_max_size(ggml_backend_buffer_type_t) { return (size_t) 2 << 30; }
#else
#define sodos_repack_max_size nullptr
#endif
ggml_backend_buffer_type_t ggml_backend_cpu_repack_buffer_type(void) {
"""),
    ("/* .get_max_size         = */ nullptr,  // defaults to SIZE_MAX",
     "/* .get_max_size         = */ sodos_repack_max_size,"))

# get_rows: a tabela de n-grams do Qwen4 (11,5 GB) fica no SSD.
p = "ggml/src/ggml-cpu/ops.cpp"
s = open(p).read()
old = "((char *) src0->data + i01*nb01 + i11*nb02 + i12*nb03)"
new = "SODOS_ROW((char *) src0->data + i01*nb01 + i11*nb02 + i12*nb03, nb01)"
for f in ("q", "f16", "bf16", "f32"):
    i = s.index("static void ggml_compute_forward_get_rows_%s(" % f)
    j = s.index("\n}", i)
    assert s[i:j].count(old) == 1, f
    s = s[:i] + s[i:j].replace(old, new) + s[j:]
open(p, "w").write("""#if defined(__SODOS__)
#include "sodos_vf.h"
#define SODOS_ROW(p, n) ((char *) (sodos_is_lazy(p) ? sodos_lazy_row((p), (n)) : (const void *) (p)))
#else
#define SODOS_ROW(p, n) (p)
#endif
""" + s)

# Threads: afinidade por k_thread_affinity e pilha de 2 MB.
sub("ggml/src/ggml-cpu/ggml-cpu.c",
    ("#elif defined(__linux__)\n// TODO: this may not work on BSD, to be verified\n",
     """#elif defined(__SODOS__)
static bool ggml_thread_apply_affinity(const bool * mask) { sodos_set_affinity(mask, GGML_MAX_N_THREADS); return true; }
static bool ggml_thread_apply_priority(int32_t prio) { UNUSED(prio); return true; }

#elif defined(__linux__)
// TODO: this may not work on BSD, to be verified
"""),
    ("ggml_thread_create(&workers[j].thrd, NULL,", "SODOS_THREAD_CREATE(&workers[j].thrd, NULL,"),
    ("typedef pthread_cond_t     ggml_cond_t;", """#if defined(__SODOS__)
#include "sodos_vf.h"
#define SODOS_THREAD_CREATE sodos_big_thread
#else
#define SODOS_THREAD_CREATE ggml_thread_create
#endif
typedef pthread_cond_t     ggml_cond_t;"""))

# Sem plugins de backend: a busca deles puxaria o std::filesystem inteiro.
sub("ggml/src/ggml-backend-reg.cpp",
    ("static ggml_backend_reg_t ggml_backend_load_best(const char * name, bool silent, const char * user_search_path) {\n",
     """#if defined(__SODOS__)
static ggml_backend_reg_t ggml_backend_load_best(const char *, bool, const char *) { return nullptr; }
#endif
[[maybe_unused]] static ggml_backend_reg_t ggml_backend_load_best(const char * name, bool silent, const char * user_search_path, int) {
"""))

open(".sodos-ok", "w").write("ok\n")
print("llama.cpp adaptado")
