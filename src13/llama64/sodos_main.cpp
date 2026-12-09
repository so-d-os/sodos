// sodos_main.cpp - LLAMA64.EXE: chat com um modelo GGUF, llama.cpp no SODOS.
//
// A thread principal (CPU0, dona da janela) so cuida do teclado e da tela. O
// motor roda numa k_thread e o ggml usa as outras CPUs: assim o WIN nao para
// enquanto o modelo calcula.
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <exception>
#include <mutex>
#include <string>
#include <vector>

#include "ggml-backend.h"
#include "ggml-cpu.h"
#include "llama.h"
#include "sodos_vf.h"

extern "C" {
void k_write(const char* s, int n);
void k_dbg(const char* s, int n);
int k_trygetc(void);
int k_readline(char* buf, int max);
int k_cpu_count(void);
int k_getenv(const char* name, char* out, int max);
unsigned k_ms(void);
void k_exit(int);
void k_hminfo(uint64_t* quota, uint64_t* used, uint64_t* total);
void sodos_sleep_ms(unsigned ms);
}

// ---------------- texto: CP850 na tela, UTF-8 no modelo ----------------
static const unsigned char latin1_cp850[96] = {
  0xFF, 0xAD, 0xBD, 0x9C, 0xCF, 0xBE, 0xDD, 0xF5, 0xF9, 0xB8, 0xA6, 0xAE, 0xAA, 0xF0, 0xA9, 0xEE,
  0xF8, 0xF1, 0xFD, 0xFC, 0xEF, 0xE6, 0xF4, 0xFA, 0xF7, 0xFB, 0xA7, 0xAF, 0xAC, 0xAB, 0xF3, 0xA8,
  0xB7, 0xB5, 0xB6, 0xC7, 0x8E, 0x8F, 0x92, 0x80, 0xD4, 0x90, 0xD2, 0xD3, 0xDE, 0xD6, 0xD7, 0xD8,
  0xD1, 0xA5, 0xE3, 0xE0, 0xE2, 0xE5, 0x99, 0x9E, 0x9D, 0xEB, 0xE9, 0xEA, 0x9A, 0xED, 0xE8, 0xE1,
  0x85, 0xA0, 0x83, 0xC6, 0x84, 0x86, 0x91, 0x87, 0x8A, 0x82, 0x88, 0x89, 0x8D, 0xA1, 0x8C, 0x8B,
  0xD0, 0xA4, 0x95, 0xA2, 0x93, 0xE4, 0x94, 0xF6, 0x9B, 0x97, 0xA3, 0x96, 0x81, 0xEC, 0xE7, 0x98};
static const struct { unsigned u; const char* s; } uni_txt[] = {
  {0x2018, "'"}, {0x2019, "'"}, {0x201C, "\""}, {0x201D, "\""}, {0x2013, "-"}, {0x2014, "-"},
  {0x2026, "..."}, {0x2022, "\xFE"}, {0x2192, "->"}, {0x2190, "<-"}, {0x2264, "<="}, {0x2265, ">="},
  {0x2260, "!="}, {0x2248, "~"}, {0x221A, "raiz"}, {0x20AC, "EUR"}, {0x2500, "\xC4"}, {0x2502, "\xB3"},
  {0x2501, "\xC4"}, {0x2550, "\xCD"}, {0x2551, "\xBA"}, {0x2588, "\xDB"}, {0x2011, "-"}, {0x202F, " "}, {0x2212, "-"}};

static void to_cp850(std::string& o, unsigned c) {
  if (c < 0x80) { o += (char)c; return; }
  if (c >= 0xA0 && c <= 0xFF) { o += (char)latin1_cp850[c - 0xA0]; return; }
  for (auto& t : uni_txt) if (t.u == c) { o += t.s; return; }
  if (c != 0xFE0F && c != 0x200B && c != 0x200D) o += '?';
}
static std::string from_cp850(const char* s) {
  std::string o;
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    unsigned u = c;
    if (c >= 0x80) {
      u = '?';
      for (int i = 0; i < 96; i++) if (latin1_cp850[i] == c) { u = 0xA0u + (unsigned)i; break; }
    }
    if (u < 0x80) o += (char)u;
    else { o += (char)(0xC0 | (u >> 6)); o += (char)(0x80 | (u & 63)); }
  }
  return o;
}

// ---------------- conversa entre as duas threads ----------------
enum { CARREGANDO, PERGUNTA, TRABALHANDO, FIM };
static std::atomic<int> g_estado{CARREGANDO};
static std::atomic<bool> g_para{false};
static std::atomic<int> g_rc{0};
static std::mutex g_mu;
static std::string g_saida, g_entrada;
static bool g_tem_entrada;
static bool g_verboso;

static void diz(const std::string& s) { std::lock_guard<std::mutex> g(g_mu); g_saida += s; }
static void dizf(const char* fmt, ...) {
  char b[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  diz(b);
}
static void log_cb(enum ggml_log_level lv, const char* t, void*) {
  static enum ggml_log_level ult = GGML_LOG_LEVEL_INFO;
  if (lv != GGML_LOG_LEVEL_CONT) ult = lv;
  if (ult != GGML_LOG_LEVEL_DEBUG) k_dbg(t, (int)strlen(t));
  if ((g_verboso && ult != GGML_LOG_LEVEL_DEBUG) || ult == GGML_LOG_LEVEL_ERROR) diz(t);
}
static void morre(int rc) {  // de qualquer thread: a principal mostra o resto e sai
  g_rc = rc;
  g_estado = FIM;
  if (pthread_self() != 0) for (;;) sodos_sleep_ms(100);
}
static void abort_cb(const char* m) {
  k_dbg(m, (int)strlen(m));
  k_dbg("\n", 1);
  dizf("\nllama64: erro interno: %s\n", m);
  morre(3);
}

// ---------------- opcoes ----------------
static struct {
  std::string modelo, p, sys, esforco = "low";
  bool tem_p = false, raw = false, strict = false, sem_repack = false;
  int n = -1, ctx = 8192, j = 0, ub = 512, seed = -1;
  float temp = -1;
} op;

// ---------------- motor ----------------
static llama_model* model;
static llama_context* ctx;
static const llama_vocab* vocab;
static llama_sampler* smpl;
static int n_past;
static llama_token t_think_fim = -1;
static bool qwen4, chatml;
static std::string resto;  // o que falta entrar no contexto antes da proxima vez
static std::string tmpl;

static std::vector<llama_token> tokeniza(const std::string& s, bool bos) {
  int n = -llama_tokenize(vocab, s.data(), (int)s.size(), nullptr, 0, bos, true);
  std::vector<llama_token> v((size_t)(n > 0 ? n : 0));
  if (n > 0) llama_tokenize(vocab, s.data(), (int)s.size(), v.data(), n, bos, true);
  return v;
}

static bool progresso(float f, void*) {
  static int ult = -1;
  int p = (int)(f * 20) * 5;
  if (p != ult) { diz(ult < 0 ? "carregando" : "."); ult = p; }
  return !g_para;
}

static float meta_f(const char* k, float d) {
  char b[64];
  return llama_model_meta_val_str(model, k, b, sizeof b) > 0 ? (float)atof(b) : d;
}

static void carrega() {
  unsigned t0 = k_ms();
  llama_model_params mp = llama_model_default_params();
  mp.load_mode = LLAMA_LOAD_MODE_NONE;
  mp.lazy_mode = LLAMA_LAZY_MODE_AUTO;  // tabelas > 4 GB (n-grams do Qwen4) ficam no SSD
  mp.use_extra_bufts = !op.sem_repack;
  mp.load_mtp = false;
  mp.progress_callback = progresso;
  model = llama_model_load_from_file(op.modelo.c_str(), mp);
  if (!model) {
    uint64_t q = 0, u = 0, t = 0;
    k_hminfo(&q, &u, &t);
    dizf("\nllama64: nao carregou %s\n", op.modelo.c_str());
    dizf("memoria alta livre para programas: %llu MB de %llu MB (SET HIMEM=pct muda o teto)\n",
         (unsigned long long)((q - u) >> 20), (unsigned long long)(q >> 20));
    morre(1);
  }
  vocab = llama_model_get_vocab(model);
  llama_context_params cp = llama_context_default_params();
  int treino = llama_model_n_ctx_train(model);
  cp.n_ctx = (uint32_t)(op.ctx < treino ? op.ctx : treino);
  cp.n_batch = 2048;
  cp.n_ubatch = (uint32_t)op.ub;
  cp.n_outputs_max = 1;
  cp.n_threads = cp.n_threads_batch = op.j;
  cp.no_perf = false;
  ctx = llama_init_from_model(model, cp);
  if (!ctx) { diz("\nllama64: nao criou o contexto (tente -c menor)\n"); morre(1); }

  ggml_threadpool_params tp = ggml_threadpool_params_default(op.j);
  for (int i = 0; i < op.j && i + 1 < k_cpu_count(); i++) tp.cpumask[i + 1] = true;  // a CPU0 e do WIN
  tp.strict_cpu = op.strict;
  ggml_threadpool* pool = ggml_threadpool_new(&tp);
  if (pool) llama_attach_threadpool(ctx, pool, nullptr);

  float temp = op.temp >= 0 ? op.temp : meta_f("general.sampling.temp", 0.7f);
  smpl = llama_sampler_chain_init(llama_sampler_chain_default_params());
  if (temp <= 0) llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
  else {
    llama_sampler_chain_add(smpl, llama_sampler_init_top_k((int)meta_f("general.sampling.top_k", 40)));
    llama_sampler_chain_add(smpl, llama_sampler_init_top_p(meta_f("general.sampling.top_p", 0.95f), 1));
    llama_sampler_chain_add(smpl, llama_sampler_init_temp(temp));
    llama_sampler_chain_add(smpl, llama_sampler_init_dist(op.seed >= 0 ? (uint32_t)op.seed : k_ms() * 2654435761u));
  }
  const char* t = llama_model_chat_template(model, nullptr);
  if (t) tmpl = t;
  qwen4 = tmpl.find("Reasoning effort is set to ") != std::string::npos;
  chatml = tmpl.find("<|im_start|>") != std::string::npos;
  auto th = tokeniza("</think>", false);
  if (th.size() == 1) t_think_fim = th[0];
  char desc[128];
  llama_model_desc(model, desc, sizeof desc);
  dizf("\n%s, contexto %u, %d threads, pronto em %.1f s\n", desc, llama_n_ctx(ctx), op.j, (k_ms() - t0) / 1000.0);
}

// Poe os tokens no contexto, em lotes. false = cheio, parado ou erro.
static bool engole(const std::vector<llama_token>& v, double* ms) {
  unsigned t0 = k_ms();
  if (n_past + (int)v.size() + 8 > (int)llama_n_ctx(ctx)) { diz("\n[contexto cheio: use /reset]\n"); return false; }
  // O ESC vale entre dois lotes: abortar um llama_decode no meio deixaria o
  // estado da atencao linear (que nao volta atras) pela metade.
  size_t lote = op.ub < 256 ? (size_t)op.ub : 256;
  for (size_t i = 0; i < v.size(); ) {
    if (g_para) return false;
    int n = (int)(v.size() - i < lote ? v.size() - i : lote);
    int rc = llama_decode(ctx, llama_batch_get_one(const_cast<llama_token*>(v.data() + i), n));
    if (rc) { dizf("\n[erro %d no llama_decode]\n", rc); return false; }
    i += (size_t)n;
    n_past += n;
  }
  if (ms) *ms = k_ms() - t0;
  return true;
}

static std::string monta(const std::string& user, bool primeira) {
  std::string s = resto;
  resto.clear();
  if (qwen4) {
    if (primeira) {
      s += "<|im_start|>system\nReasoning effort is set to " + op.esforco + ".<|im_end|>\n";
      if (!op.sys.empty()) s += "<|im_start|>system\n" + op.sys + "<|im_end|>\n";
    }
    s += "<|im_start|>user\n" + user + "<|im_end|>\n<|im_start|>assistant\n<think>";
    if (op.esforco == "off") s += "</think>";
    return s;
  }
  if (chatml) {
    if (primeira && !op.sys.empty()) s += "<|im_start|>system\n" + op.sys + "<|im_end|>\n";
    return s + "<|im_start|>user\n" + user + "<|im_end|>\n<|im_start|>assistant\n";
  }
  llama_chat_message m[2];
  int n = 0;
  if (primeira && !op.sys.empty()) m[n++] = {"system", op.sys.c_str()};
  m[n++] = {"user", user.c_str()};
  std::vector<char> b(user.size() + op.sys.size() + 1024);
  int r = tmpl.empty() ? -1 : llama_chat_apply_template(tmpl.c_str(), m, (size_t)n, true, b.data(), (int)b.size());
  if (r > 0 && r <= (int)b.size()) return s + std::string(b.data(), (size_t)r);
  return s + user + "\n";
}

static void vez(const std::string& texto, bool primeira) {
  std::string s = op.raw ? texto : monta(texto, primeira);
  std::vector<llama_token> v = tokeniza(s, primeira && llama_vocab_get_add_bos(vocab));
  double ms_p = 0;
  if (!engole(v, &ms_p)) {
    // a pergunta entrou pela metade: recomeca
    llama_memory_clear(llama_get_memory(ctx), true);
    n_past = 0;
    resto.clear();
    diz(g_para ? "\n[interrompido; conversa nova]\n" : "\n[conversa nova]\n");
    return;
  }
  bool pensa = qwen4 && op.esforco != "off";
  if (pensa) diz("(pensando)\n");
  unsigned t0 = k_ms(), n = 0, need = 0, cp = 0;
  std::string linha;
  bool eog = false;
  while (op.n < 0 || (int)n < op.n) {
    llama_token id = llama_sampler_sample(smpl, ctx, -1);
    if (llama_vocab_is_eog(vocab, id)) { eog = true; break; }
    n++;
    if (id == t_think_fim) {
      pensa = false;
      diz("\n(resposta)\n");
    } else {
      char b[256];
      int k = llama_token_to_piece(vocab, id, b, sizeof b, 0, false);
      linha.clear();
      for (int i = 0; i < k; i++) {
        unsigned char c = (unsigned char)b[i];
        if (c < 0x80) { need = 0; to_cp850(linha, c); }
        else if (c >= 0xC0) { need = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1; cp = c & (0x3Fu >> need); }
        else if (need) { cp = (cp << 6) | (c & 63u); if (--need == 0) to_cp850(linha, cp); }
      }
      if (!linha.empty()) diz(linha);
    }
    if (n_past + 1 >= (int)llama_n_ctx(ctx)) { diz("\n[contexto cheio: use /reset]\n"); break; }
    if (g_para || llama_decode(ctx, llama_batch_get_one(&id, 1))) break;
    n_past++;
  }
  if (g_para && !eog) diz("\n[interrompido]");
  unsigned ms = k_ms() - t0;
  if (qwen4 || chatml) resto = std::string(pensa ? "</think>" : "") + "<|im_end|>\n";
  dizf("\n[pergunta: %d tokens, %.1f tok/s | resposta: %u tokens, %.1f tok/s | contexto %d/%u]\n", (int)v.size(),
       ms_p > 0 ? v.size() * 1000.0 / ms_p : 0.0, n, ms ? n * 1000.0 / ms : 0.0, n_past, llama_n_ctx(ctx));
}

static void* motor(void*) {
  try {
    llama_log_set(log_cb, nullptr);
    llama_backend_init();
    carrega();
    bool primeira = true;
    if (op.tem_p) {
      g_estado = TRABALHANDO;
      vez(op.p, true);
      g_estado = FIM;
      return nullptr;
    }
    diz("Escreva e Enter. ESC interrompe; /reset limpa a conversa; /pensar off|low|high|xhigh; /sair.\n");
    for (;;) {
      g_para = false;
      g_estado = PERGUNTA;
      std::string q;
      for (;;) {
        {
          std::lock_guard<std::mutex> g(g_mu);
          if (g_tem_entrada) { q.swap(g_entrada); g_entrada.clear(); g_tem_entrada = false; break; }
        }
        sodos_sleep_ms(20);
      }
      if (q == "/sair" || q == "/exit" || q == "/bye") break;
      if (q == "/reset" || q.compare(0, 8, "/pensar ") == 0) {
        if (q[1] == 'p') {
          std::string e = q.substr(8);
          if (e != "off" && e != "low" && e != "high" && e != "xhigh") { diz("use off, low, high ou xhigh\n"); continue; }
          op.esforco = e;
        }
        llama_memory_clear(llama_get_memory(ctx), true);
        llama_sampler_reset(smpl);
        n_past = 0;
        primeira = true;
        resto.clear();
        diz("(conversa nova)\n");
        continue;
      }
      vez(q, primeira);
      primeira = n_past == 0;
    }
    g_estado = FIM;
  } catch (const std::exception& e) {
    dizf("\nllama64: %s\n", e.what());
    g_rc = 1;
    g_estado = FIM;
  }
  return nullptr;
}

// ---------------- thread principal ----------------
static bool mostra() {
  std::string s;
  {
    std::lock_guard<std::mutex> g(g_mu);
    s.swap(g_saida);
  }
  if (s.empty()) return false;
  k_write(s.data(), (int)s.size());
  return true;
}

static void uso() {
  static const char t[] =
    "uso: LLAMA64 MODELO.GGUF [opcoes]          chat com um modelo do Hugging Face\n"
    "  -p \"texto\"    uma pergunta e sai           -n N     maximo de tokens na resposta\n"
    "  -c N          contexto (padrao 8192)        -j N     threads (padrao: CPUs - 2)\n"
    "  -t T          temperatura (0 = guloso)      -s N     semente\n"
    "  -sys \"texto\"  mensagem de sistema           -pensar off|low|high|xhigh (Qwen4)\n"
    "  -raw          -p sem o formato de chat      -v       mostra o log do llama.cpp\n"
    "  -ub N         lote da pergunta (512)        -norepack  carrega sem reempacotar\n"
    "O MODELO pode ser um mapa (SODOSMAP1) de um arquivo do ext4: veja src13/llama64.\n";
  k_write(t, sizeof t - 1);
  k_exit(1);
}

// O shell do SODOS separa so por espaco: junta "varias palavras" num argumento.
static std::vector<std::string> argumentos(int argc, char** argv) {
  std::vector<std::string> v;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (!a.empty() && a[0] == '"') {
      while ((a.size() < 2 || a.back() != '"') && i + 1 < argc) a += std::string(" ") + argv[++i];
      a.erase(0, 1);
      if (!a.empty() && a.back() == '"') a.pop_back();
    }
    v.push_back(a);
  }
  return v;
}

int main(int argc, char** argv) {
  std::vector<std::string> a = argumentos(argc, argv);
  for (size_t i = 0; i < a.size(); i++) {
    const std::string& o = a[i];
    bool mais = i + 1 < a.size();
    if (o == "-p" && mais) { op.p = from_cp850(a[++i].c_str()); op.tem_p = true; }
    else if (o == "-n" && mais) op.n = atoi(a[++i].c_str());
    else if (o == "-c" && mais) op.ctx = atoi(a[++i].c_str());
    else if (o == "-j" && mais) op.j = atoi(a[++i].c_str());
    else if (o == "-ub" && mais) op.ub = atoi(a[++i].c_str());
    else if (o == "-s" && mais) op.seed = atoi(a[++i].c_str());
    else if (o == "-t" && mais) op.temp = (float)atof(a[++i].c_str());
    else if (o == "-sys" && mais) op.sys = from_cp850(a[++i].c_str());
    else if (o == "-pensar" && mais) op.esforco = a[++i];
    else if (o == "-raw") op.raw = true;
    else if (o == "-v") g_verboso = true;
    else if (o == "-pin") op.strict = true;
    else if (o == "-norepack") op.sem_repack = true;
    else if (o[0] == '-' || !op.modelo.empty()) uso();
    else op.modelo = o;
  }
  if (op.modelo.empty() || op.ctx < 64 || op.ub < 1) uso();
  int ncpu = k_cpu_count();
  // CPU0 = WIN; a ultima e a da VM do WSL.
  if (op.j <= 0) op.j = ncpu > 3 ? ncpu - 2 : 1;
  if (op.j > 31) op.j = 31;

  ggml_set_abort_callback(abort_cb);
  std::set_terminate([] { abort_cb("excecao sem tratamento"); });

  pthread_t th;
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setstacksize(&at, 8u << 20);
  if (pthread_create(&th, &at, motor, nullptr)) {
    const char m[] = "llama64: nao criou a thread\n";
    k_write(m, sizeof m - 1);
    k_exit(2);
  }
  for (;;) {
    int e = g_estado;
    bool algo = mostra();
    if (e == FIM) break;
    if (e == PERGUNTA && !algo) {
      static char b[4096];
      k_write("\n> ", 3);
      int n = k_readline(b, sizeof b);
      while (n > 0 && (b[n - 1] == '\n' || b[n - 1] == '\r')) b[--n] = 0;
      std::string q = n < 0 || (n > 0 && b[0] == 26) ? "/sair" : from_cp850(b);
      if (q.empty()) continue;
      g_estado = TRABALHANDO;
      std::lock_guard<std::mutex> g(g_mu);
      g_entrada = q;
      g_tem_entrada = true;
      continue;
    }
    int c = k_trygetc();
    if (c == 27 || c == 3) g_para = true;
    sodos_sleep_ms(algo ? 5 : 15);
  }
  mostra();
  k_exit(g_rc);
  return 0;
}
