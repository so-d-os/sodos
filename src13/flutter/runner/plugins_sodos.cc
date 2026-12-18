// plugins_sodos.cc - plugins nativos do FLUTTER.EXE (F6).
//
// Os plugins do Flutter para Linux tem duas partes: a do Dart (dartPluginClass,
// registrada pelo dart_plugin_registrant que o FLUTC compila junto) e, em
// alguns, uma parte nativa em C++/GTK que fala com o Dart por canais (Pigeon,
// StandardMessageCodec). No SODOS a parte nativa e este arquivo:
//
//   url_launcher_linux    http/https abrem no Firefox do SODOS
//                         (FLUTTER_NAVEGADOR, padrao D:\APPS\FIREFOX\FIREFOX.EXE);
//                         file: e caminhos abrem como o duplo clique
//                         (k_win_open_doc, LINKEXT.CFG)
//   file_selector_linux   abrir, abrir varios, salvar e escolher pasta pelo
//                         Explorer, como o "Escolher arquivo" do Firefox
//                         (firefox/sodos/widget/SodosFilePicker.cpp)
//
// Os plugins so de Dart (path_provider, shared_preferences) precisam do
// ambiente: o Dart le o Platform.environment do "environ", que a libc do port
// deixa vazio (o setenv guarda numa tabela propria). plugins_ambiente monta o
// environ com HOME, TMPDIR, as pastas do XDG e o FLUTTER_APP_ID.
//
// Um plugin novo: uma funcao com a assinatura de Tratador e uma linha em
// kPlugins (o nome do canal do Pigeon e "dev.flutter.pigeon.<pacote>.<Api>.<metodo>").
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "flutter/shell/platform/embedder/embedder.h"

extern "C" {
int k_win_launch_arg(const char* exe, const char* arg);
int k_fsize(const char* path);
int k_fread(const char* path, unsigned offset, char* buf, int len);
int k_fsave(const char* path, const char* data, int size);
int k_fdelete(const char* path);
int k_getenv(const char* name, char* out, int max);
unsigned k_ms(void);
void* k_dl_sym(int handle, const char* name, const void* caller);
int k_mkdir(const char* path);
}

// fstat de pasta. No port do Dart (dart/port/sodos_dart_libc.c) uma pasta
// aberta com O_DIRECTORY vira um fd falso (sodos_dirfd_new), que o fstat da
// libc nao conhece. O fml::IsDirectory do engine faz fstat no fd da pasta
// flutter_assets, e sem isto o DirectoryAssetBundle fica invalido: nenhum
// asset carrega (nem a fonte dos icones). O build-engine.sh troca o fstat do
// engine por este (objcopy --redefine-sym fstat=sodos_flutter_fstat; o
// --wrap do ld nao serve: o fstat vem da libc do SODOS pelo nome).
#include <sys/stat.h>
extern "C" {
const char* sodos_dirfd_path(int fd);
int sodos_flutter_fstat(int fd, struct stat* st) {
  const char* p = sodos_dirfd_path(fd);
  return p ? stat(p, st) : fstat(fd, st);
}
}

static FLUTTER_API_SYMBOL(FlutterEngine) p_engine = nullptr;
static void (*p_diz)(const char*, ...) = nullptr;

#define DIZ(...) \
  do {           \
    if (p_diz) p_diz(__VA_ARGS__); \
  } while (0)

// ---------------------------------------------------------------- codec
// StandardMessageCodec (flutter/services/message_codecs.dart): tipo num byte;
// tamanhos em 1, 3 ou 5 bytes; double e listas tipadas alinhados pela posicao
// no buffer. Tipos >= 128 sao os do Pigeon (enum, classe): uma marca e o valor
// de dentro (a classe vira uma lista dos campos).

struct Valor {
  enum Tipo { Nulo, Sim, Nao, Int, Dbl, Txt, Bytes, Lista, Mapa, Marca, Outro } t = Nulo;
  int64_t i = 0;
  double d = 0;
  std::string s;               // Txt (UTF-8); Bytes e Outro (dados crus)
  int marca = 0;               // Marca: tipo do Pigeon; Outro: tipo do codec
  std::vector<Valor> l;        // Lista; Marca: l[0] e o valor
  std::vector<std::pair<Valor, Valor>> m;

  static Valor texto(const std::string& x) {
    Valor v;
    v.t = Txt;
    v.s = x;
    return v;
  }
  static Valor booleano(bool b) {
    Valor v;
    v.t = b ? Sim : Nao;
    return v;
  }
  static Valor lista(std::vector<Valor> x) {
    Valor v;
    v.t = Lista;
    v.l = std::move(x);
    return v;
  }
  // Marca do Pigeon -> o valor de dentro; Nulo se o indice nao existir.
  const Valor& sem_marca() const { return t == Marca && !l.empty() ? l[0] : *this; }
  const Valor& at(size_t k) const {
    static const Valor nulo;
    const Valor& v = sem_marca();
    return v.t == Lista && k < v.l.size() ? v.l[k].sem_marca() : nulo;
  }
  bool verdade() const { return sem_marca().t == Sim; }
};

struct Leitor {
  const uint8_t* p;
  size_t n, pos = 0;
  bool ok = true;
  bool tem(size_t k) {
    if (pos + k > n) ok = false;
    return ok;
  }
  uint8_t u8() { return tem(1) ? p[pos++] : 0; }
  uint32_t tamanho() {
    uint8_t b = u8();
    if (b < 254) return b;
    if (b == 254) {
      if (!tem(2)) return 0;
      uint16_t v;
      std::memcpy(&v, p + pos, 2);
      pos += 2;
      return v;
    }
    if (!tem(4)) return 0;
    uint32_t v;
    std::memcpy(&v, p + pos, 4);
    pos += 4;
    return v;
  }
  void alinha(size_t a) {
    size_t r = pos % a;
    if (r) pos += a - r;
  }
  Valor valor(int fundo = 0) {
    Valor v;
    if (fundo > 64) {
      ok = false;
      return v;
    }
    uint8_t t = u8();
    if (!ok) return v;
    switch (t) {
      case 0: v.t = Valor::Nulo; break;
      case 1: v.t = Valor::Sim; break;
      case 2: v.t = Valor::Nao; break;
      case 3: {
        int32_t x = 0;
        if (tem(4)) std::memcpy(&x, p + pos, 4), pos += 4;
        v.t = Valor::Int;
        v.i = x;
        break;
      }
      case 4: {
        int64_t x = 0;
        if (tem(8)) std::memcpy(&x, p + pos, 8), pos += 8;
        v.t = Valor::Int;
        v.i = x;
        break;
      }
      case 6: {
        alinha(8);
        if (tem(8)) std::memcpy(&v.d, p + pos, 8), pos += 8;
        v.t = Valor::Dbl;
        break;
      }
      case 5:  // inteiro grande, em texto hexadecimal
      case 7: {
        uint32_t k = tamanho();
        if (tem(k)) v.s.assign((const char*)p + pos, k), pos += k;
        v.t = Valor::Txt;
        break;
      }
      case 8: {
        uint32_t k = tamanho();
        if (tem(k)) v.s.assign((const char*)p + pos, k), pos += k;
        v.t = Valor::Bytes;
        break;
      }
      case 9:
      case 10:
      case 11:
      case 14: {  // listas tipadas: guardadas cruas
        uint32_t k = tamanho();
        size_t e = t == 9 || t == 14 ? 4 : 8;
        alinha(e);
        if (tem(k * e)) v.s.assign((const char*)p + pos, k * e), pos += k * e;
        v.t = Valor::Outro;
        v.marca = t;
        break;
      }
      case 12: {
        uint32_t k = tamanho();
        v.t = Valor::Lista;
        for (uint32_t j = 0; j < k && ok; j++) v.l.push_back(valor(fundo + 1));
        break;
      }
      case 13: {
        uint32_t k = tamanho();
        v.t = Valor::Mapa;
        for (uint32_t j = 0; j < k && ok; j++) {
          Valor a = valor(fundo + 1);
          Valor b = valor(fundo + 1);
          v.m.emplace_back(std::move(a), std::move(b));
        }
        break;
      }
      default:
        if (t >= 128) {
          v.t = Valor::Marca;
          v.marca = t;
          v.l.push_back(valor(fundo + 1));
        } else {
          ok = false;
        }
    }
    return v;
  }
};

struct Escritor {
  std::vector<uint8_t> b;
  void tamanho(uint32_t k) {
    if (k < 254) {
      b.push_back((uint8_t)k);
    } else if (k <= 0xffff) {
      b.push_back(254);
      uint16_t x = (uint16_t)k;
      b.insert(b.end(), (uint8_t*)&x, (uint8_t*)&x + 2);
    } else {
      b.push_back(255);
      b.insert(b.end(), (uint8_t*)&k, (uint8_t*)&k + 4);
    }
  }
  void alinha(size_t a) {
    while (b.size() % a) b.push_back(0);
  }
  void valor(const Valor& v) {
    switch (v.t) {
      case Valor::Nulo: b.push_back(0); break;
      case Valor::Sim: b.push_back(1); break;
      case Valor::Nao: b.push_back(2); break;
      case Valor::Int:
        if (v.i >= INT32_MIN && v.i <= INT32_MAX) {
          int32_t x = (int32_t)v.i;
          b.push_back(3);
          b.insert(b.end(), (uint8_t*)&x, (uint8_t*)&x + 4);
        } else {
          b.push_back(4);
          b.insert(b.end(), (uint8_t*)&v.i, (uint8_t*)&v.i + 8);
        }
        break;
      case Valor::Dbl:
        b.push_back(6);
        alinha(8);
        b.insert(b.end(), (uint8_t*)&v.d, (uint8_t*)&v.d + 8);
        break;
      case Valor::Txt:
        b.push_back(7);
        tamanho((uint32_t)v.s.size());
        b.insert(b.end(), v.s.begin(), v.s.end());
        break;
      case Valor::Bytes:
        b.push_back(8);
        tamanho((uint32_t)v.s.size());
        b.insert(b.end(), v.s.begin(), v.s.end());
        break;
      case Valor::Lista:
        b.push_back(12);
        tamanho((uint32_t)v.l.size());
        for (const Valor& x : v.l) valor(x);
        break;
      case Valor::Mapa:
        b.push_back(13);
        tamanho((uint32_t)v.m.size());
        for (const auto& kv : v.m) valor(kv.first), valor(kv.second);
        break;
      case Valor::Marca:
        b.push_back((uint8_t)v.marca);
        valor(v.sem_marca());
        break;
      case Valor::Outro: {
        size_t e = v.marca == 9 || v.marca == 14 ? 4 : 8;
        b.push_back((uint8_t)v.marca);
        tamanho((uint32_t)(v.s.size() / e));
        alinha(e);
        b.insert(b.end(), v.s.begin(), v.s.end());
        break;
      }
    }
  }
};

// Respostas do Pigeon: [resultado] ou [codigo, mensagem, detalhes].
static std::vector<uint8_t> pigeon_ok(const Valor& r) {
  Escritor e;
  e.valor(Valor::lista({r}));
  return e.b;
}
static std::vector<uint8_t> pigeon_erro(const std::string& cod, const std::string& msg) {
  Escritor e;
  e.valor(Valor::lista({Valor::texto(cod), Valor::texto(msg), Valor()}));
  return e.b;
}

// ---------------------------------------------------------------- respostas
// Threads dos plugins (a espera do Explorer) nao respondem direto: a resposta
// entra na fila e a thread principal a entrega no plugins_tick.

static std::mutex g_resp_mu;
static std::deque<std::pair<const FlutterPlatformMessageResponseHandle*, std::vector<uint8_t>>>
    g_resp;

static void responde(const FlutterPlatformMessageResponseHandle* h, std::vector<uint8_t> dados) {
  if (!h) return;
  std::lock_guard<std::mutex> lk(g_resp_mu);
  g_resp.emplace_back(h, std::move(dados));
}

// ---------------------------------------------------------------- abrir no WIN
// k_win_launch_arg e k_win_open_doc recusam chamada de thread (kt_in_thread):
// so a thread principal abre programas. E o WIN atende um pedido por vez
// (ocupado = -1/-2): o pedido fica na fila e o plugins_tick tenta a cada volta
// do laco, por ate 5 s. fim(true) quando o WIN aceitou.

struct Abrir {
  bool doc;          // true: k_win_open_doc(alvo); false: k_win_launch_arg(alvo, arg)
  std::string alvo, arg;
  uint64_t ate_ms;
  std::function<void(bool)> fim;
};
static std::deque<Abrir> g_abrir;  // so a thread principal mexe

static uint64_t agora_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

static void abre_no_win(bool doc, const std::string& alvo, const std::string& arg,
                        std::function<void(bool)> fim) {
  g_abrir.push_back(Abrir{doc, alvo, arg, agora_ms() + 5000, std::move(fim)});
}

static void abrir_tick() {
  if (g_abrir.empty()) return;
  Abrir& a = g_abrir.front();
  int r;
  if (a.doc) {
    static auto abre = (int (*)(const char*))k_dl_sym(0, "k_win_open_doc", 0);
    r = abre ? abre(a.alvo.c_str()) : -9;
  } else {
    r = k_win_launch_arg(a.alvo.c_str(), a.arg.c_str());
  }
  if (r == 0 || r == -9 || agora_ms() > a.ate_ms) {
    if (r != 0) DIZ("WIN: nao abriu %s (%d)\n", a.alvo.c_str(), r);
    Abrir feito = std::move(a);
    g_abrir.pop_front();
    if (feito.fim) feito.fim(r == 0);
  }
}

void plugins_tick() {
  abrir_tick();
  for (;;) {
    std::pair<const FlutterPlatformMessageResponseHandle*, std::vector<uint8_t>> r;
    {
      std::lock_guard<std::mutex> lk(g_resp_mu);
      if (g_resp.empty()) return;
      r = std::move(g_resp.front());
      g_resp.pop_front();
    }
    FlutterEngineSendPlatformMessageResponse(p_engine, r.first, r.second.data(), r.second.size());
  }
}

// ---------------------------------------------------------------- caminhos
// O port fala em /D/X (o Dart acha que esta no Linux); o WIN, em D:\X.

static std::string para_dos(const std::string& s) {
  std::string o;
  size_t i = 0;
  if (s.size() >= 2 && s[0] == '/' && std::isalpha((unsigned char)s[1]) &&
      (s.size() == 2 || s[2] == '/')) {
    o += (char)std::toupper((unsigned char)s[1]);
    o += ':';
    i = 2;
    if (s.size() == 2) o += '\\';
  }
  for (; i < s.size(); i++) o += s[i] == '/' ? '\\' : s[i];
  return o;
}

static std::string do_dos(const std::string& s) {
  std::string o;
  size_t i = 0;
  if (s.size() >= 2 && std::isalpha((unsigned char)s[0]) && s[1] == ':') {
    o += '/';
    o += (char)std::toupper((unsigned char)s[0]);
    i = 2;
  }
  for (; i < s.size(); i++) o += s[i] == '\\' ? '/' : s[i];
  if (o.size() > 3 && o.back() == '/') o.pop_back();
  if (o.size() == 2) o += '/';
  return o;
}

static std::string sem_pct(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%' && i + 2 < s.size() && std::isxdigit((unsigned char)s[i + 1]) &&
        std::isxdigit((unsigned char)s[i + 2])) {
      o += (char)std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
      i += 2;
    } else {
      o += s[i];
    }
  }
  return o;
}

// So o ambiente do sistema (SET, ENV.TXT): o getenv da libc do port ja traz o
// HOME/TMPDIR que o codigo do Firefox monta (FIREFOX_WORKSPACE), que nao
// servem para um app Flutter.
static std::string ambiente_sodos(const char* nome) {
  char v[300];
  int n = k_getenv(nome, v, (int)sizeof v);
  if (n > 0 && n < (int)sizeof v) return std::string(v, (size_t)n);
  return "";
}

// ---------------------------------------------------------------- ambiente

extern "C" char** environ;
static std::vector<std::string> g_env_txt;
static std::vector<char*> g_env_ptr;

static void env_poe(const std::string& nome, const std::string& valor) {
  for (std::string& s : g_env_txt)
    if (s.compare(0, nome.size() + 1, nome + "=") == 0) {
      s = nome + "=" + valor;
      return;
    }
  g_env_txt.push_back(nome + "=" + valor);
}

static std::string env_le(const std::string& nome) {
  for (const std::string& s : g_env_txt)
    if (s.compare(0, nome.size() + 1, nome + "=") == 0) return s.substr(nome.size() + 1);
  return "";
}

// Certificados raiz do HTTPS (dart:io SecureSocket, BoringSSL). No Linux o
// Dart procura /etc/ssl/certs/... e, sem eles, os certificados compilados
// dentro, que este engine nao tem: todo HTTPS dava CERTIFICATE_VERIFY_FAILED.
// Aqui vale o D:\SODOS\CACERT.PEM do sistema (ou SET FLUTTER_CERTS=arquivo),
// como o "dart --root-certs-file". root_certs_file_ e o campo estatico do
// SSLCertContext (security_context.h, o setter e inline); o Dart o le ao
// criar o primeiro SecurityContext, depois do engine subir.
namespace dart {
namespace bin {
class SSLCertContext {
 public:
  static const char* root_certs_file_;
};
}  // namespace bin
}  // namespace dart

void plugins_certificados() {
  static std::string arq;
  arq = ambiente_sodos("FLUTTER_CERTS");
  if (arq.empty()) arq = "D:\\SODOS\\CACERT.PEM";
  if (k_fsize(arq.c_str()) <= 0) {
    DIZ("certificados: %s nao existe; HTTPS sem certificados raiz\n", arq.c_str());
    return;
  }
  dart::bin::SSLCertContext::root_certs_file_ = arq.c_str();
  DIZ("certificados: %s\n", arq.c_str());
}

// HOME e as pastas: as do sistema (SET), senao D:\USER\DEFAULT. As pastas do
// XDG (Documentos, Downloads...) sao as do usuario do SODOS; os dados dos
// apps (shared_preferences, path_provider) vao para HOME\.local\share\<app>.
void plugins_ambiente(const std::string& app_id) {
  static const char* const kHerda[] = {"HOME", "TMPDIR", "XDG_DATA_HOME", "XDG_CONFIG_HOME",
                                       "XDG_CACHE_HOME", "XDG_DOCUMENTS_DIR", "XDG_DOWNLOAD_DIR",
                                       "XDG_PICTURES_DIR", "XDG_VIDEOS_DIR", "XDG_DESKTOP_DIR",
                                       "XDG_MUSIC_DIR", "LANG", "TZ", "FLUTTER_APP_ID"};
  for (const char* n : kHerda) {
    std::string v = ambiente_sodos(n);
    if (!v.empty()) env_poe(n, v);
  }
  std::string home = env_le("HOME");
  if (home.empty()) home = "/D/USER/DEFAULT";
  home = do_dos(home);  // aceita D:\X no SET
  env_poe("HOME", home);
  if (env_le("TMPDIR").empty()) env_poe("TMPDIR", "/D/TEMP");
  env_poe("TMPDIR", do_dos(env_le("TMPDIR")));
  static const char* const kPastas[][2] = {{"XDG_DOCUMENTS_DIR", "DOCUMENTS"},
                                           {"XDG_DOWNLOAD_DIR", "DOWNLOADS"},
                                           {"XDG_PICTURES_DIR", "IMAGES"},
                                           {"XDG_VIDEOS_DIR", "VIDEOS"},
                                           {"XDG_DESKTOP_DIR", "DESKTOP"}};
  for (const auto& p : kPastas)
    if (env_le(p[0]).empty()) env_poe(p[0], home + "/" + p[1]);
  if (env_le("LANG").empty()) env_poe("LANG", "pt_BR.UTF-8");
  if (env_le("FLUTTER_APP_ID").empty()) env_poe("FLUTTER_APP_ID", app_id);
  g_env_ptr.clear();
  for (std::string& s : g_env_txt) g_env_ptr.push_back(&s[0]);
  g_env_ptr.push_back(nullptr);
  environ = g_env_ptr.data();
  DIZ("ambiente: HOME=%s, app %s\n", home.c_str(), env_le("FLUTTER_APP_ID").c_str());
  plugins_certificados();
}

// ---------------------------------------------------------------- url_launcher

static std::string navegador() {
  std::string n = ambiente_sodos("FLUTTER_NAVEGADOR");
  return n.empty() ? "D:\\APPS\\FIREFOX\\FIREFOX.EXE" : n;
}

static bool prefixo(const std::string& s, const char* p) {
  size_t k = std::strlen(p);
  if (s.size() < k) return false;
  for (size_t i = 0; i < k; i++)
    if (std::tolower((unsigned char)s[i]) != p[i]) return false;
  return true;
}

static void url_pode(const Valor& args, const FlutterPlatformMessageResponseHandle* h) {
  const std::string& u = args.at(0).s;
  bool ok = prefixo(u, "http://") || prefixo(u, "https://") || prefixo(u, "file:");
  responde(h, pigeon_ok(Valor::booleano(ok)));
}

static void url_abre(const Valor& args, const FlutterPlatformMessageResponseHandle* h) {
  std::string u = args.at(0).s;
  auto fim = [u, h](const std::string& erro) {
    DIZ("url_launcher: %s%s%s\n", u.c_str(), erro.empty() ? "" : ": ", erro.c_str());
    // launchUrl devolve null (ok) ou o texto do erro
    responde(h, pigeon_ok(erro.empty() ? Valor() : Valor::texto(erro)));
  };
  if (prefixo(u, "http://") || prefixo(u, "https://")) {
    if (u.find_first_of(" \t\r\n\"") != std::string::npos || u.size() > 180) {
      fim("endereco com espacos ou longo demais para o WIN");
      return;
    }
    std::string nav = navegador();
    abre_no_win(false, nav, u, [fim, nav](bool ok) { fim(ok ? "" : "o WIN nao abriu " + nav); });
  } else if (prefixo(u, "file:")) {
    std::string p = sem_pct(u.substr(5));
    while (p.size() > 1 && p[0] == '/' && p[1] == '/') p.erase(0, 1);
    std::string dos = para_dos(p);
    abre_no_win(true, dos, "", [fim, dos](bool ok) { fim(ok ? "" : "o WIN nao abriu " + dos); });
  } else {
    fim("esquema nao suportado no SODOS");
  }
}

// ---------------------------------------------------------------- file_selector
// EXPLORER "/OPEN|resp|pasta|titulo|filtros|nome[|MULTI]", "/SAVE|..." ou
// "/PICK|resp|pasta|titulo"; o Explorer grava em resp "OK <caminho>\n" (varios:
// "MAIS <caminho>\n" por arquivo e "FIM\n") ou "CANCEL\n" (utils/explorer.c).

static std::string g_ultima_pasta;
static std::mutex g_fs_mu;

static std::string campo(const std::string& s, size_t max) {
  std::string o;
  for (char c : s) o += c == '|' || c == '\r' || c == '\n' ? ' ' : c;
  if (o.size() > max) o.resize(max);
  return o;
}

// PlatformTypeGroup [label, extensions, mimeTypes] -> "rotulo=*.png,*.jpg"
static std::string filtros(const Valor& grupos) {
  std::string out;
  int n = 0;
  const Valor& g = grupos.sem_marca();
  if (g.t != Valor::Lista) return out;
  for (const Valor& x : g.l) {
    if (n >= 8) break;
    std::string rot = campo(x.at(0).s, 71), pats;
    for (char& c : rot)
      if (c == ';' || c == '=') c = ' ';
    const Valor& ext = x.at(1);
    if (ext.t == Valor::Lista) {
      for (const Valor& e : ext.l) {
        std::string p = e.sem_marca().s;
        while (!p.empty() && (p[0] == '*' || p[0] == '.')) p.erase(0, 1);
        for (char& c : p)
          if (c == '|' || c == '=' || c == ',' || c == ';') c = '_';
        p = p.empty() ? "*.*" : "*." + p;
        if (pats.size() + p.size() + 1 > 63) break;
        if (!pats.empty()) pats += ',';
        pats += p;
      }
    }
    if (pats.empty()) continue;  // so tipos MIME: o Explorer nao filtra por eles
    if (rot.empty()) rot = pats;
    if (!out.empty()) out += ';';
    out += rot + "=" + pats;
    n++;
  }
  return out;
}

// Fim de uma escolha: erro (texto) ou os caminhos no estilo /d/... (vazio =
// cancelou). Chamado na thread que espera o Explorer.
typedef std::function<void(const std::string& erro, const std::vector<std::string>& caminhos)> FimEscolha;
static void espera_explorer2(const std::string& resp_s, int tipo, FimEscolha fim);

// O nucleo do seletor, comum ao file_selector (Pigeon) e ao file_picker
// (canal sodos/file_picker): tipo 0 abrir, 1 pasta, 2 salvar; flt no formato
// do Explorer ("rotulo=*.png,*.jpg;...", vazio = todos).
static void escolhe_arquivos(int tipo, std::string pasta, const std::string& titulo_in,
                             const std::string& flt, const std::string& nome, bool varios,
                             FimEscolha fim) {
  {
    std::lock_guard<std::mutex> lk(g_fs_mu);
    if (pasta.empty()) pasta = g_ultima_pasta;
  }
  char resp[40];
  std::snprintf(resp, sizeof resp, "Z:\\FLPICK%u.TXT", k_ms() % 1000000u);
  k_fdelete(resp);
  const char* palavra = tipo == 2 ? "SAVE" : tipo == 1 ? "PICK" : "OPEN";
  std::string titulo = campo(titulo_in, 70);
  if (titulo.empty()) titulo = tipo == 2 ? "Salvar como" : tipo == 1 ? "Escolher pasta" : "Abrir";
  std::string arg = std::string("/") + palavra + "|" + resp + "|" + campo(pasta, 200) + "|" + titulo;
  if (tipo != 1) {
    arg += "|" + (flt.empty() ? std::string("Todos os arquivos (*.*)=*.*") : flt);
    arg += "|" + campo(nome, 200);
    if (tipo == 0 && varios) arg += "|MULTI";
  }
  std::string resp_s = resp;
  // O WIN guarda ~192 bytes de argumento: pedido maior vai num arquivo.
  std::string arq_arg;
  if (arg.size() > 180) {
    char f[40];
    std::snprintf(f, sizeof f, "Z:\\FLPKA%u.TXT", k_ms() % 1000000u);
    if (k_fsave(f, arg.data(), (int)arg.size()) < 0) {
      fim("nao gravou o pedido em Z:", {});
      return;
    }
    arq_arg = f;
    arg = "@" + arq_arg;
  }
  abre_no_win(false, "D:\\EXPLORER.EXE", arg, [resp_s, arq_arg, tipo, fim](bool ok) {
    if (!ok) {
      if (!arq_arg.empty()) k_fdelete(arq_arg.c_str());
      fim("o WIN nao abriu o D:\\EXPLORER.EXE", {});
      return;
    }
    std::thread([resp_s, tipo, fim] { espera_explorer2(resp_s, tipo, fim); }).detach();
  });
}

static void arquivos_escolhe(const Valor& args, const FlutterPlatformMessageResponseHandle* h) {
  int tipo = (int)args.at(0).i;  // 0 abrir, 1 pasta, 2 salvar
  const Valor& op = args.at(1);
  std::string pasta = op.at(1).s.empty() ? "" : para_dos(op.at(1).s);
  escolhe_arquivos(tipo, pasta, op.at(3).s, tipo == 1 ? std::string() : filtros(op.at(0)), op.at(2).s,
                   op.at(4).verdade(), [h](const std::string& erro, const std::vector<std::string>& cs) {
                     if (!erro.empty()) {
                       responde(h, pigeon_erro("sodos", erro.c_str()));
                       return;
                     }
                     std::vector<Valor> l;
                     for (const std::string& c : cs) l.push_back(Valor::texto(c));
                     responde(h, pigeon_ok(Valor::lista(std::move(l))));  // vazio = cancelou
                   });
}

// file_picker (remendado pelo pacotes.py: o FilePickerLinux chama zenity,
// e um app do SODOS nao roda processos). Canal sodos/file_picker, JSON:
// {"method":"escolhe","args":{"tipo":0,"titulo":"","pasta":"","nome":"",
// "varios":false,"extensoes":["png","jpg"]}} -> [["/d/..."]] (lista vazia =
// cancelou) ou ["erro","mensagem",null].
void plugins_file_picker(int tipo, const std::string& titulo, const std::string& pasta,
                         const std::string& nome, bool varios, const std::vector<std::string>& exts,
                         std::function<void(const std::string&, const std::vector<std::string>&)> fim) {
  std::string flt, pats;
  for (std::string p : exts) {
    while (!p.empty() && (p[0] == '*' || p[0] == '.')) p.erase(0, 1);
    for (char& c : p)
      if (c == '|' || c == '=' || c == ',' || c == ';') c = '_';
    if (p.empty()) continue;
    if (pats.size() + p.size() + 3 > 63) break;
    if (!pats.empty()) pats += ',';
    pats += "*." + p;
  }
  if (!pats.empty()) flt = pats + "=" + pats + ";Todos os arquivos (*.*)=*.*";
  escolhe_arquivos(tipo, pasta.empty() ? "" : para_dos(pasta), titulo, flt, nome, varios, fim);
}

// Espera a resposta do Explorer (sem limite curto: o usuario pode demorar).
static void espera_explorer2(const std::string& resp_s, int tipo, FimEscolha fim) {
  {
    std::vector<std::string> escolhidos;
    for (int t = 0; t < 12000; t++) {  // 30 min
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      int n = k_fsize(resp_s.c_str());
      if (n <= 0) continue;
      std::string b((size_t)n, '\0');
      if (k_fread(resp_s.c_str(), 0, &b[0], n) != n) continue;
      if (b.back() != '\n') continue;  // ainda gravando
      if (b.find("\nMAIS ") != std::string::npos &&
          (b.size() < 5 || b.compare(b.size() - 5, 5, "\nFIM\n") != 0))
        continue;
      k_fdelete(resp_s.c_str());
      if (b.compare(0, 3, "OK ") == 0) {
        size_t i = 0;
        while (i < b.size()) {
          size_t f = b.find('\n', i);
          std::string linha = b.substr(i, f == std::string::npos ? std::string::npos : f - i);
          i = f == std::string::npos ? b.size() : f + 1;
          std::string dos;
          if (linha.compare(0, 3, "OK ") == 0)
            dos = linha.substr(3);
          else if (linha.compare(0, 5, "MAIS ") == 0)
            dos = linha.substr(5);
          while (!dos.empty() && dos.back() == '\r') dos.pop_back();
          if (dos.empty()) continue;
          escolhidos.push_back(do_dos(dos));
          if (escolhidos.size() == 1) {
            size_t barra = dos.find_last_of('\\');
            std::lock_guard<std::mutex> lk(g_fs_mu);
            g_ultima_pasta = tipo == 1 || barra == std::string::npos ? dos : dos.substr(0, barra);
          }
        }
      }
      break;
    }
    DIZ("seletor de arquivos: %d escolhido(s)\n", (int)escolhidos.size());
    fim("", escolhidos);
  }
}

// ---------------------------------------------------------------- tabela

typedef void (*Tratador)(const Valor& args, const FlutterPlatformMessageResponseHandle* h);

static const struct {
  const char* canal;
  Tratador f;
} kPlugins[] = {
    {"dev.flutter.pigeon.url_launcher_linux.UrlLauncherApi.canLaunchUrl", url_pode},
    {"dev.flutter.pigeon.url_launcher_linux.UrlLauncherApi.launchUrl", url_abre},
    {"dev.flutter.pigeon.file_selector_linux.FileSelectorApi.showFileChooser", arquivos_escolhe},
};

void plugins_inicia(FLUTTER_API_SYMBOL(FlutterEngine) engine, void (*diz)(const char*, ...)) {
  p_engine = engine;
  p_diz = diz;
}

// true se o canal e de um plugin daqui (e ja respondeu ou vai responder).
bool plugins_mensagem(const FlutterPlatformMessage* msg) {
  const char* c = msg->channel ? msg->channel : "";
  for (const auto& p : kPlugins) {
    if (std::strcmp(c, p.canal) != 0) continue;
    Leitor l{msg->message, msg->message_size};
    Valor args = l.valor();
    if (!l.ok) {
      DIZ("plugin %s: mensagem que o codec nao entendeu (%zu bytes)\n", c, msg->message_size);
      responde(msg->response_handle, pigeon_erro("sodos", "mensagem invalida"));
      return true;
    }
    p.f(args, msg->response_handle);
    return true;
  }
  return false;
}
