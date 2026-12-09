// llama_mmap_sodos.cpp - no lugar do src/llama-mmap.cpp (ver sodos_vf.h).
#include "llama-mmap.h"
#include "llama-impl.h"
#include "ggml.h"
#include "sodos_vf.h"
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>

struct llama_file::impl {
  sodos_vf* f = nullptr;
  size_t pos = 0;
};

// llama_mmap recebe um llama_file, e o impl dele e privado.
static std::mutex reg_mu;
static std::map<const llama_file*, sodos_vf*> reg;

llama_file::llama_file(const char* fname, const char* mode, bool) : pimpl(std::make_unique<impl>()) {
  if (strcmp(mode, "rb") != 0) throw std::runtime_error("SODOS: so leitura de modelos");
  pimpl->f = sodos_vf_open(fname);
  if (!pimpl->f) throw std::runtime_error(sodos_vf_error());
  std::lock_guard<std::mutex> g(reg_mu);
  reg[this] = pimpl->f;
}
llama_file::llama_file(FILE*) { throw std::runtime_error("SODOS: llama_file(FILE*) nao existe"); }
// O sodos_vf fica: as linhas sob demanda sao lidas dele ate o programa sair.
llama_file::~llama_file() {
  std::lock_guard<std::mutex> g(reg_mu);
  reg.erase(this);
}
size_t llama_file::tell() const { return pimpl->pos; }
size_t llama_file::size() const { return sodos_vf_size(pimpl->f); }
int llama_file::file_id() const { return -1; }
void llama_file::seek(size_t off, int whence) const {
  pimpl->pos = whence == SEEK_SET ? off : whence == SEEK_CUR ? pimpl->pos + off : size() + off;
}
void llama_file::read_raw(void* p, size_t n) {
  if (!n) return;
  if (sodos_vf_read(pimpl->f, p, n, pimpl->pos)) throw std::runtime_error(sodos_vf_error());
  pimpl->pos += n;
}
void llama_file::read_raw_unsafe(void* p, size_t n) { read_raw(p, n); }
void llama_file::read_aligned_chunk(void* p, size_t n) { read_raw(p, n); }
uint32_t llama_file::read_u32() {
  uint32_t v;
  read_raw(&v, 4);
  return v;
}
void llama_file::write_raw(const void*, size_t) const { throw std::runtime_error("SODOS: so leitura"); }
void llama_file::write_u32(uint32_t) const { throw std::runtime_error("SODOS: so leitura"); }
size_t llama_file::read_alignment() const { return 1; }
bool llama_file::has_direct_io() const { return false; }

struct llama_mmap::impl {
  void* a = nullptr;
  size_t n = 0;
};
llama_mmap::llama_mmap(struct llama_file* file, size_t, bool, const ranges&) : pimpl(std::make_unique<impl>()) {
  std::lock_guard<std::mutex> g(reg_mu);
  auto it = reg.find(file);
  if (it != reg.end()) pimpl->a = sodos_lazy_map(it->second);
  if (!pimpl->a) throw std::runtime_error("SODOS: sem mapa para o arquivo");
  pimpl->n = file->size();
}
llama_mmap::~llama_mmap() = default;
size_t llama_mmap::size() const { return pimpl->n; }
void* llama_mmap::addr() const { return pimpl->a; }
void llama_mmap::unmap_fragment(size_t, size_t) {}
const bool llama_mmap::SUPPORTED = true;

struct llama_mlock::impl {};
llama_mlock::llama_mlock() : pimpl(std::make_unique<impl>()) {}
llama_mlock::~llama_mlock() = default;
void llama_mlock::init(void*) {}
void llama_mlock::grow_to(size_t) {}
const bool llama_mlock::SUPPORTED = false;

void llama_prefetch(llama_memory_ranges) {}
