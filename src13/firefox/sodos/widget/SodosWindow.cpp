/* SodosWindow.cpp - janela, pintura e entrada do Gecko sobre k_gui_*. */
#include "SodosWindow.h"
#include "SodosDragService.h"

#include "mozilla/MouseEvents.h"
#include "mozilla/StaticMutex.h"
#include "mozilla/TextEvents.h"
#include "mozilla/UniquePtr.h"
#include "mozilla/UniquePtrExtensions.h"
#include "mozilla/mozalloc.h"
#include "mozilla/gfx/2D.h"
#include "mozilla/gfx/Swizzle.h"
#include "nsIWidget.h"
#include "nsIWidgetListener.h"
#include "nsIRollupListener.h"
#include "nsIAppWindow.h"
#include "nsIDocShell.h"
#include "nsPIDOMWindow.h"
#include "mozilla/dom/Document.h"
#include "nsCOMPtr.h"
#include "nsISupportsImpl.h"
#include "nsTArray.h"
#include "mozilla/widget/InitData.h"
#include "nsThreadUtils.h"
#include "prenv.h"
#include <stdio.h>
#if __has_include("SodosBuild.h")
#  include "SodosBuild.h"  // gerado por build-browser64.sh (build do kernel)
#endif
#ifndef SODOS_FIREFOX_TITLE
#  define SODOS_FIREFOX_TITLE "Firefox"
#endif

extern "C" {
int k_gui_open(const char* title);
void k_gui_size(int* w, int* h);
void k_gui_pixels(int x, int y, int w, int h, const void* rgba, int stride);
void k_gui_present(void);
int k_gui_event(int* ev, int timeout_ms);
int k_gui_clip(int on);
void* k_dl_sym(int handle, const char* name, const void* caller);
}

/* gui.h do SODOS */
#define GUI_EV_DOWN 1
#define GUI_EV_KEY 2
#define GUI_EV_CLOSE 3
#define GUI_EV_UP 4
#define GUI_EV_DRAG 5
#define GUI_EV_WHEEL 6
#define GUI_EV_DROP 10  // soltaram um arquivo/pasta; o caminho em k_gui_dnd(3)
#define GUI_KEY_UP 0x101
#define GUI_KEY_DOWN 0x102
#define GUI_KEY_LEFT 0x103
#define GUI_KEY_RIGHT 0x104
#define GUI_KEY_PGUP 0x105
#define GUI_KEY_PGDN 0x106
#define GUI_KEY_HOME 0x107
#define GUI_KEY_END 0x108
#define GUI_KEY_DEL 0x109

using namespace mozilla::gfx;
using mozilla::widget::WindowType;

namespace mozilla {
namespace widget {
namespace sodos {

/* Duas threads entram aqui: a principal (WindowShown, WindowDestroyed,
 * PumpEvents) e a do compositor (StartDrawing/EndDrawing, chamadas pelo
 * RenderCompositorSWGL na thread "Renderer"). sLock guarda a tabela de
 * camadas, as superficies, a faixa do Compose e o tamanho das janelas. Com
 * ele na mao nao se chama nada do Gecko que possa voltar para ca (Resize,
 * Move, SetFocus, eventos): a trava nao e recursiva. Funcoes que recebem um
 * "const Lock&" exigem a trava ja presa. */
static StaticMutex sLock MOZ_UNANNOTATED;
using Lock = StaticMutexAutoLock;

static bool sOpen;
static nsIWidget* sMain;  // a janela de topo da superficie 0; sem referencia
static UniquePtr<uint8_t[]> sRow;  // faixa RGBA mandada ao WIN (sLock)
static int sRowW;
static LayoutDeviceIntPoint sMouse;  // coordenadas da superficie do evento

/* Superficies: janelas do WIN. A 0 e a do k_gui_open (a API de sempre); cada
 * outra janela de topo do Gecko (Ctrl+N, window.open) abre mais uma com
 * k_gui_win_open (kernels de 2026-12-03 em diante). Sem essa API todas as
 * janelas de topo ficam empilhadas na 0, como camadas. Em cada superficie a
 * janela de topo fica em 0,0 nas coordenadas de tela do Gecko, entao a
 * posicao de um menu na tela do Gecko e a posicao dele na superficie. */
static const int kMaxFuros = 8;  // = SUP_FUROS do visual.c
struct Surf {
  bool used;
  int id;  // numero da janela no kernel (-1 na 0: API de sempre)
  int w, h;  // escritos so pela principal, com sLock
  bool dirty;  // ha pixels novos esperando o present (sLock)
  // Tela cheia: o ultimo estado visto do WIN (F11) e do Gecko (-1: nenhum).
  // So a principal mexe.
  int winFull, geckoFull;
  // G4d/J4: o conteudo vem de um BO na VRAM (RenderCompositorSodos). gpuW e
  // a janela de topo dona do BO; as camadas acima dela sao furos, que o WIN
  // mostra da RAM (o Compose de sempre).
  nsIWidget* gpuW;
  int nfuros;
  int furos[4 * kMaxFuros];
  uint32_t geracao;  // muda a cada troca dos furos
};
static const int kMaxSurfs = 8;
static Surf sSurfs[kMaxSurfs];  // sLock
static int sActive;  // superficie em uso (o ultimo evento veio dela)

/* k_gui_win_* (kernel novo): nulos num kernel antigo. */
static struct {
  int (*open)(const char*);
  int (*close)(int);
  int (*size)(int, int*, int*);
  int (*pixels)(int, int, int, int, int, const void*, int);
  int (*present)(int);
  int (*clip)(int, int);
  int (*event)(int, int*);
  int (*full)(int, int);  // k_gui_full (tela cheia do F11)
  int (*furos)(int, const int*, int);  // k_gui_win_gpu_furos (G4d/J4)
} sWin;

static bool Multi() {
  return sWin.open && sWin.close && sWin.size && sWin.pixels &&
         sWin.present && sWin.event;
}

/* Pixels de uma camada. Contados porque o compositor desenha neles fora da
 * trava: o DrawTarget do StartDrawing segura uma referencia, e a janela pode
 * ser destruida (ou mudar de tamanho) com o quadro pela metade. */
/* Alinhado a 4 KB e com tamanho multiplo de 4 KB: o RenderCompositorSodos
 * registra o buffer na placa (GL_AMD_pinned_memory -> KG_RAM, que so aceita
 * paginas inteiras) e o glReadPixels escreve aqui direto (docs/GPU.md, G4d). */
struct Pixels {
  NS_INLINE_DECL_THREADSAFE_REFCOUNTING(Pixels)
  explicit Pixels(size_t aBytes) {
    size_t tam = (std::max<size_t>(aBytes, 1) + 4095) & ~size_t(4095);
    data.reset(static_cast<uint8_t*>(moz_xmemalign(4096, tam)));
    memset(data.get(), 0, tam);
  }
  UniqueFreePtr<uint8_t> data;

 private:
  ~Pixels() = default;
};
static UserDataKey sPixelsKey;

/* Camadas: cada widget do Gecko que aparece (janela de topo, dialogo, menu,
 * lista do <select>, dica) desenha no proprio buffer, e cada superficie e a
 * composicao das camadas dela, de baixo para cima: janelas pela ordem de
 * ativacao, popups por cima. */
struct Layer {
  nsIWidget* w;  // sem referencia: WindowDestroyed tira daqui
  RefPtr<Pixels> buf;  // BGRA (popups e dialogos) ou BGRX (topo)
  IntSize size;
  bool shown;
  bool painted;
  bool popup;
  int surf;  // superficie (-1: janela de topo ainda sem janela do WIN)
  uint32_t seq;  // ordem de empilhamento
};
static const int kMaxLayers = 24;
static Layer sLayers[kMaxLayers];  // sLock
static uint32_t sSeq;  // sLock
static nsIWidget* sCapture;  // quem recebeu o botao (arrasto e soltura)

// Marcos na serial (COM1): poucos, para acompanhar a partida da janela.
static void Mark(const char* aText, long aA = 0, long aB = 0) {
  fprintf(stderr, "[sodos-win] %s %ld %ld\n", aText, aA, aB);
}

static void SurfSize(int aSurf, int* aW, int* aH) {
  *aW = *aH = 0;
  if (aSurf == 0) {
    k_gui_size(aW, aH);
  } else if (sSurfs[aSurf].used) {
    sWin.size(sSurfs[aSurf].id, aW, aH);
  }
}

bool Open() {
  if (sOpen) {
    return true;
  }
  if (PR_GetEnv("MOZ_HEADLESS") || k_gui_open(SODOS_FIREFOX_TITLE) != 0) {
    return false;
  }
  int w = 0, h = 0;
  k_gui_size(&w, &h);
  if (w < 64 || h < 64) {
    return false;
  }
  sSurfs[0].used = true;
  sSurfs[0].id = -1;
  sSurfs[0].w = w;
  sSurfs[0].h = h;
  sSurfs[0].winFull = sSurfs[0].geckoFull = -1;
  sOpen = true;
  // Ctrl+V chega como tecla (22) e o Gecko cola do SodosClipboard, que ja e a
  // area do kernel: o WIN nao digita o texto por nos (perderia as linhas).
  k_gui_clip(1);
  sWin.open = (int (*)(const char*))k_dl_sym(0, "k_gui_win_open", 0);
  sWin.close = (int (*)(int))k_dl_sym(0, "k_gui_win_close", 0);
  sWin.size = (int (*)(int, int*, int*))k_dl_sym(0, "k_gui_win_size", 0);
  sWin.pixels = (int (*)(int, int, int, int, int, const void*, int))k_dl_sym(
      0, "k_gui_win_pixels", 0);
  sWin.present = (int (*)(int))k_dl_sym(0, "k_gui_win_present", 0);
  sWin.clip = (int (*)(int, int))k_dl_sym(0, "k_gui_win_clip", 0);
  sWin.event = (int (*)(int, int*))k_dl_sym(0, "k_gui_win_event", 0);
  sWin.full = (int (*)(int, int))k_dl_sym(0, "k_gui_full", 0);
  sWin.furos =
      (int (*)(int, const int*, int))k_dl_sym(0, "k_gui_win_gpu_furos", 0);
  Mark("janela aberta", w, Multi() ? h : -h);
  return true;
}

bool IsOpen() { return sOpen; }

LayoutDeviceIntSize Size() {
  return LayoutDeviceIntSize(sSurfs[0].w, sSurfs[0].h);
}

/* Abre mais uma janela do WIN. -1: sem a API ou sem vaga. */
static int OpenSurf(const Lock&) {
  if (!Multi()) {
    return -1;
  }
  for (int s = 1; s < kMaxSurfs; s++) {
    if (sSurfs[s].used) {
      continue;
    }
    int id = sWin.open(SODOS_FIREFOX_TITLE);
    if (id < 0) {
      Mark("janela nova recusada", id);
      return -1;
    }
    int w = 0, h = 0;
    sWin.size(id, &w, &h);
    if (w < 64 || h < 64) {
      sWin.close(id);
      return -1;
    }
    if (sWin.clip) {
      sWin.clip(id, 1);
    }
    sSurfs[s].used = true;
    sSurfs[s].id = id;
    sSurfs[s].w = w;
    sSurfs[s].h = h;
    sSurfs[s].dirty = false;
    sSurfs[s].winFull = sSurfs[s].geckoFull = -1;
    Mark("janela nova", s, id);
    return s;
  }
  return -1;
}

static void CloseSurf(int aSurf, const Lock&) {
  if (aSurf <= 0 || !sSurfs[aSurf].used) {
    return;
  }
  sWin.close(sSurfs[aSurf].id);
  sSurfs[aSurf].used = false;
  sSurfs[aSurf].gpuW = nullptr;
  sSurfs[aSurf].nfuros = 0;
  sSurfs[aSurf].dirty = false;
  if (sActive == aSurf) {
    sActive = 0;
  }
  Mark("janela fechada", aSurf);
}

static Layer* Find(nsIWidget* aWidget, const Lock&) {
  for (Layer& l : sLayers) {
    if (l.w && l.w == aWidget) {
      return &l;
    }
  }
  return nullptr;
}

static Layer* Add(nsIWidget* aWidget, const Lock& aLock) {
  if (Layer* l = Find(aWidget, aLock)) {
    return l;
  }
  for (Layer& l : sLayers) {
    if (!l.w) {
      l.w = aWidget;
      l.shown = false;
      l.painted = false;
      l.popup = aWidget->GetWindowType() == WindowType::Popup;
      // Janela de topo: a superficie sai no WindowShown (so a principal abre
      // janelas do WIN). Menus e dialogos: na janela em uso.
      if (aWidget->GetWindowType() == WindowType::TopLevel) {
        l.surf = (!sMain || !Multi()) ? 0 : -1;
      } else {
        l.surf = sActive;
      }
      l.seq = ++sSeq;
      return &l;
    }
  }
  return nullptr;
}

/* Janelas de topo (nao dialogos) ocupam a superficie toda. */
static bool FullWindow(nsIWidget* aWidget) {
  return aWidget->GetWindowType() == WindowType::TopLevel;
}

static IntSize LayerSurfSize(const Layer& l) {
  int s = l.surf >= 0 && sSurfs[l.surf].used ? l.surf : 0;
  return IntSize(sSurfs[s].w, sSurfs[s].h);
}

/* Retangulo da camada na superficie dela. */
static IntRect LayerRect(const Layer& l, const Lock&) {
  if (FullWindow(l.w)) {
    IntSize s = LayerSurfSize(l);
    return IntRect(0, 0, s.width, s.height);
  }
  LayoutDeviceIntRect b = l.w->GetBounds();
  return IntRect(b.x, b.y, l.size.width, l.size.height);
}

/* Camadas visiveis da superficie, de baixo para cima. */
static int Stack(int aSurf, Layer** aOut, const Lock&) {
  int n = 0;
  for (Layer& l : sLayers) {
    if (l.w && l.shown && l.painted && l.buf && l.surf == aSurf) {
      aOut[n++] = &l;
    }
  }
  // poucas camadas: insercao. Popups sempre acima das janelas.
  for (int i = 1; i < n; i++) {
    Layer* x = aOut[i];
    int j = i - 1;
    while (j >= 0 && (aOut[j]->popup > x->popup ||
                      (aOut[j]->popup == x->popup && aOut[j]->seq > x->seq))) {
      aOut[j + 1] = aOut[j];
      j--;
    }
    aOut[j + 1] = x;
  }
  return n;
}

/* Janela de topo (ou dialogo) mais alta da superficie: recebe o teclado e o
 * fechar do WIN. */
static nsIWidget* Top(int aSurf, const Lock&) {
  Layer* best = nullptr;
  for (Layer& l : sLayers) {
    if (l.w && l.shown && !l.popup && l.surf == aSurf &&
        (!best || l.seq > best->seq)) {
      best = &l;
    }
  }
  return best ? best->w : (aSurf == 0 ? sMain : nullptr);
}

static nsIWidget* Top(int aSurf) {
  Lock lock(sLock);
  return Top(aSurf, lock);
}

/* O widget ainda tem camada (nao foi destruido). */
static bool Known(nsIWidget* aWidget) {
  Lock lock(sLock);
  return !!Find(aWidget, lock);
}

static void SendPixels(int aSurf, int aX, int aY, int aW, int aH,
                       const void* aRgba, int aStride) {
  if (aSurf == 0) {
    k_gui_pixels(aX, aY, aW, aH, aRgba, aStride);
  } else {
    sWin.pixels(sSurfs[aSurf].id, aX, aY, aW, aH, aRgba, aStride);
  }
}

/* Altura da faixa do Compose: cada faixa e um k_gui_pixels (que pega a trava
 * do kernel). 256 linhas = 4 chamadas por quadro de 1080 (eram 16 com 64) e
 * 2 MB de faixa numa janela de 1920. */
static const int kFaixa = 256;

/* G4d/J4: furos da superficie com BO: as camadas pintadas acima da janela
 * dona do BO (menus, dialogos, outra janela de topo). Mais de kMaxFuros: os
 * ultimos viram um retangulo so. Manda ao kernel quando mudam. */
static void AtualizaFuros(int aSurf, const Lock& aLock) {
  Surf& sf = sSurfs[aSurf];
  if (!sf.gpuW || !sWin.furos) {
    return;
  }
  Layer* st[kMaxLayers];
  int n = Stack(aSurf, st, aLock), k = 0, nf = 0;
  while (k < n && st[k]->w != sf.gpuW) {
    k++;
  }
  IntRect fr[kMaxFuros];
  const IntRect sup(0, 0, sf.w, sf.h);
  for (k++; k < n; k++) {
    IntRect r = LayerRect(*st[k], aLock).Intersect(sup);
    if (r.IsEmpty()) {
      continue;
    }
    if (nf < kMaxFuros) {
      fr[nf++] = r;
    } else {
      fr[kMaxFuros - 1] = fr[kMaxFuros - 1].Union(r);
    }
  }
  int v[4 * kMaxFuros];
  for (int i = 0; i < nf; i++) {
    v[4 * i] = fr[i].x;
    v[4 * i + 1] = fr[i].y;
    v[4 * i + 2] = fr[i].width;
    v[4 * i + 3] = fr[i].height;
  }
  if (nf == sf.nfuros && !memcmp(v, sf.furos, sizeof(int) * 4 * nf)) {
    return;
  }
  memcpy(sf.furos, v, sizeof(int) * 4 * nf);
  sf.nfuros = nf;
  sf.geracao++;
  sWin.furos(sf.id, v, nf);
}

/* Recompoe um retangulo da superficie e manda ao WIN. A trava fica presa ate
 * o k_gui_pixels: a faixa e uma so e duas composicoes do mesmo lugar tem de
 * chegar ao WIN na ordem. Uma camada que o compositor esta desenhando pode
 * sair pela metade; o EndDrawing dela recompoe a regiao que mudou. */
static void Compose(int aSurf, IntRect aRect, const Lock& aLock) {
  if (aSurf < 0 || aSurf >= kMaxSurfs || !sSurfs[aSurf].used) {
    return;
  }
  const int sw = sSurfs[aSurf].w, sh = sSurfs[aSurf].h;
  aRect = aRect.Intersect(IntRect(0, 0, sw, sh));
  if (aRect.IsEmpty()) {
    return;
  }
  // os furos antes dos pixels: um menu novo tem de estar furado quando o WIN
  // apresentar o que vai abaixo
  AtualizaFuros(aSurf, aLock);
  Layer* st[kMaxLayers];
  int n = Stack(aSurf, st, aLock);
  if (!sRow || sRowW < aRect.width) {
    int w = std::max(aRect.width, sSurfs[0].w);
    sRow = MakeUnique<uint8_t[]>(size_t(w) * kFaixa * 4);
    sRowW = w;
  }
  for (int y = aRect.y; y < aRect.YMost(); y += kFaixa) {
    int rows = std::min(kFaixa, aRect.YMost() - y);
    IntRect band(aRect.x, y, aRect.width, rows);
    // Caminho rapido: uma camada so, a janela inteira (opaca, sem popup), que
    // cobre a faixa toda (o video em tela cheia, uma pagina sem menu aberto):
    // so trocar B e R e por o alfa em 255, com o SwizzleData (SSE2), sem o
    // cinza e sem a mistura pixel a pixel.
    if (n == 1 && !st[0]->popup && FullWindow(st[0]->w)) {
      Layer* l = st[0];
      IntRect lr = LayerRect(*l, aLock);
      IntRect cobre =
          lr.Intersect(IntRect(lr.x, lr.y, l->size.width, l->size.height));
      if (cobre.Contains(band)) {
        const uint8_t* src =
            l->buf->data.get() +
            (size_t(band.y - lr.y) * l->size.width + (band.x - lr.x)) * 4;
        SwizzleData(src, l->size.width * 4, SurfaceFormat::B8G8R8X8,
                    sRow.get(), aRect.width * 4, SurfaceFormat::R8G8B8A8,
                    band.Size());
        SendPixels(aSurf, aRect.x, y, aRect.width, rows, sRow.get(),
                   aRect.width * 4);
        continue;
      }
    }
    // fundo cinza onde nenhuma camada cobre
    for (int j = 0; j < rows; j++) {
      uint32_t* d = (uint32_t*)(sRow.get() + size_t(j) * aRect.width * 4);
      for (int i = 0; i < aRect.width; i++) {
        d[i] = 0xff606060u;
      }
    }
    for (int k = 0; k < n; k++) {
      Layer* l = st[k];
      IntRect lr = LayerRect(*l, aLock);
      IntRect r = band.Intersect(lr).Intersect(
          IntRect(lr.x, lr.y, l->size.width, l->size.height));
      if (r.IsEmpty()) {
        continue;
      }
      bool blend = l->popup || !FullWindow(l->w);
      for (int j = r.y; j < r.YMost(); j++) {
        const uint8_t* s =
            l->buf->data.get() +
            (size_t(j - lr.y) * l->size.width + (r.x - lr.x)) * 4;
        uint8_t* d =
            sRow.get() + (size_t(j - y) * aRect.width + (r.x - aRect.x)) * 4;
        for (int i = 0; i < r.width; i++, s += 4, d += 4) {
          if (!blend || s[3] == 255) {
            d[0] = s[2];
            d[1] = s[1];
            d[2] = s[0];
          } else if (s[3]) {
            // BGRA pre-multiplicado sobre o que ja esta na faixa
            unsigned ia = 255 - s[3];
            d[0] = uint8_t(s[2] + (d[0] * ia + 127) / 255);
            d[1] = uint8_t(s[1] + (d[1] * ia + 127) / 255);
            d[2] = uint8_t(s[0] + (d[2] * ia + 127) / 255);
          }
          d[3] = 255;
        }
      }
    }
    SendPixels(aSurf, aRect.x, y, aRect.width, rows, sRow.get(),
               aRect.width * 4);
  }
  sSurfs[aSurf].dirty = true;
}

static void FitMain() {
  // O Resize avisa o layout: fora da trava.
  AutoTArray<std::pair<RefPtr<nsIWidget>, IntSize>, 4> fit;
  {
    Lock lock(sLock);
    for (Layer& l : sLayers) {
      if (!l.w || !l.shown || l.surf < 0 || !FullWindow(l.w)) {
        continue;
      }
      IntSize s = LayerSurfSize(l);
      if (!l.w->GetBounds().IsEqualEdges(
              LayoutDeviceIntRect(0, 0, s.width, s.height))) {
        fit.AppendElement(std::make_pair(RefPtr<nsIWidget>(l.w), s));
      }
    }
  }
  for (auto& f : fit) {
    f.first->Resize(DesktopRect(0, 0, f.second.width, f.second.height), true);
  }
}

/* Dialogo fora da tela (o Gecko centraliza pela tela que acha que tem): traz
 * para dentro da superficie. */
static void KeepInside(nsIWidget* aWidget) {
  IntSize s;
  {
    Lock lock(sLock);
    Layer* l = Find(aWidget, lock);
    if (!l) {
      return;
    }
    s = LayerSurfSize(*l);
  }
  LayoutDeviceIntRect b = aWidget->GetBounds();
  int x = std::max(0, std::min(b.x, s.width - b.width));
  int y = std::max(0, std::min(b.y, s.height - b.height));
  if (x != b.x || y != b.y) {
    aWidget->Move(DesktopPoint(x, y));
  }
}

void WindowShown(nsIWidget* aWidget, bool aVisible, bool aTopLevel) {
  (void)aTopLevel;
  if (!sOpen || aWidget->GetWindowType() == WindowType::Invisible) {
    return;
  }
  Lock lock(sLock);
  Layer* l = aVisible ? Add(aWidget, lock) : Find(aWidget, lock);
  if (!l) {
    return;
  }
  if (l->shown == aVisible) {
    return;
  }
  IntRect before = l->shown && l->painted ? LayerRect(*l, lock) : IntRect();
  int beforeSurf = l->surf;
  l->shown = aVisible;
  if (aVisible) {
    l->seq = ++sSeq;  // aparece por cima
    if (aWidget->GetWindowType() == WindowType::TopLevel) {
      if (!sMain) {
        sMain = aWidget;
        l->surf = 0;
        Mark("widget principal");
      } else if (l->surf < 0 || (l->surf == 0 && aWidget != sMain)) {
        // Outra janela de topo (Ctrl+N): janela propria no WIN.
        int s = OpenSurf(lock);
        l->surf = s >= 0 ? s : 0;
        Mark("outra janela", l->surf, aWidget->GetBounds().width);
      }
      sActive = l->surf;  // o WIN da o foco a janela nova
    } else {
      // Menu ou dialogo: na janela em uso.
      l->surf = sActive;
      if (!l->popup) {
        Mark("dialogo", l->surf, aWidget->GetBounds().width);
      }
    }
    if (FullWindow(aWidget)) {
      // Fora do Show(): o redimensionamento avisa o layout.
      NS_DispatchToMainThread(
          NS_NewRunnableFunction("sodos::FitMain", [] { FitMain(); }));
    } else if (!l->popup) {
      NS_DispatchToMainThread(NS_NewRunnableFunction(
          "sodos::KeepInside", [w = RefPtr<nsIWidget>(aWidget)] {
            if (Known(w) && w->IsVisible()) {
              KeepInside(w);
            }
          }));
    }
    if (l->painted) {
      Compose(l->surf, LayerRect(*l, lock), lock);
    }
  } else {
    if (sCapture == aWidget) {
      sCapture = nullptr;
    }
    // o que estava embaixo ja esta nos buffers das outras camadas
    Compose(beforeSurf, before, lock);
  }
}

/* A superficie aSurf ainda tem janela de topo? */
static bool SurfHasTop(int aSurf, const Lock&) {
  for (Layer& l : sLayers) {
    if (l.w && l.surf == aSurf && FullWindow(l.w)) {
      return true;
    }
  }
  return false;
}

void WindowDestroyed(nsIWidget* aWidget) {
  Lock lock(sLock);
  Layer* l = Find(aWidget, lock);
  if (sCapture == aWidget) {
    sCapture = nullptr;
  }
  int surf = -1;
  if (l) {
    IntRect before = l->shown && l->painted ? LayerRect(*l, lock) : IntRect();
    surf = l->surf;
    l->w = nullptr;
    // Se o compositor esta no meio de um quadro desta janela, os pixels
    // vivem ate o DrawTarget dele ser solto.
    l->buf = nullptr;
    l->shown = false;
    l->painted = false;
    l->surf = -1;
    for (Surf& sf : sSurfs) {
      if (sf.gpuW == aWidget) {
        sf.gpuW = nullptr;  // o compositor solta o BO no destrutor
      }
    }
    Compose(surf, before, lock);
  }
  // A ultima janela de topo de uma janela a mais do WIN: fecha a do WIN (o
  // que sobrou nela, dialogo ou menu, vai para a principal).
  if (surf > 0 && FullWindow(aWidget) && !SurfHasTop(surf, lock)) {
    for (Layer& o : sLayers) {
      if (o.w && o.surf == surf) {
        o.surf = 0;
      }
    }
    CloseSurf(surf, lock);
  }
  if (sMain == aWidget) {
    sMain = nullptr;
    // outra janela de topo na janela principal do WIN vira a principal
    for (Layer& o : sLayers) {
      if (o.w && o.shown && o.surf == 0 &&
          o.w->GetWindowType() == WindowType::TopLevel) {
        sMain = o.w;
        break;
      }
    }
    // Senao, uma que esta numa janela a mais muda para a principal (o X da
    // principal fecha so aquela janela do Firefox, nao o programa): o
    // FitMain da proxima volta ajusta o tamanho.
    if (!sMain) {
      for (Layer& o : sLayers) {
        if (!o.w || !o.shown || o.surf <= 0 || !FullWindow(o.w)) {
          continue;
        }
        int from = o.surf;
        for (Layer& m : sLayers) {
          if (m.w && m.surf == from) {
            m.surf = 0;
          }
        }
        CloseSurf(from, lock);
        sMain = o.w;
        sActive = 0;
        Mark("janela principal trocada", from);
        Compose(0, IntRect(0, 0, sSurfs[0].w, sSurfs[0].h), lock);
        break;
      }
    }
  }
}

already_AddRefed<DrawTarget> StartDrawing(nsIWidget* aWidget) {
  if (!sOpen || aWidget->GetWindowType() == WindowType::Invisible) {
    return nullptr;
  }
  bool full = FullWindow(aWidget);
  RefPtr<Pixels> px;
  IntSize size;
  {
    Lock lock(sLock);
    Layer* l = Add(aWidget, lock);
    if (!l) {
      return nullptr;
    }
    IntSize ss = LayerSurfSize(*l);
    if (full) {
      size = ss;
    } else {
      LayoutDeviceIntSize b = aWidget->GetBounds().Size();
      size = IntSize(std::max(1, std::min(b.width, ss.width)),
                     std::max(1, std::min(b.height, ss.height)));
    }
    if (!l->buf || l->size != size) {
      l->buf = new Pixels(size_t(size.width) * size.height * 4);
      l->size = size;
      l->painted = false;
    }
    px = l->buf;
  }
  // O compositor desenha sem a trava; o DrawTarget leva uma referencia aos
  // pixels, solta quando ele morre (depois do EndDrawing).
  RefPtr<DrawTarget> dt = Factory::CreateDrawTargetForData(
      BackendType::SKIA, px->data.get(), size, size.width * 4,
      full ? SurfaceFormat::B8G8R8X8 : SurfaceFormat::B8G8R8A8);
  if (!dt) {
    return nullptr;
  }
  dt->AddUserData(&sPixelsKey, px.forget().take(),
                  [](void* aPx) { static_cast<Pixels*>(aPx)->Release(); });
  return dt.forget();
}

void EndDrawing(nsIWidget* aWidget, const LayoutDeviceIntRegion& aRegion) {
  if (!sOpen) {
    return;
  }
  static int sFrames;  // so a thread do compositor
  if (sFrames++ < 3) {
    Mark(NS_IsMainThread() ? "quadro (thread principal)" : "quadro",
         aRegion.GetBounds().width, aRegion.GetBounds().height);
  }
  Lock lock(sLock);
  // Janela destruida no meio do quadro: nao ha mais camada.
  Layer* l = Find(aWidget, lock);
  if (!l || !l->buf) {
    return;
  }
  bool first = !l->painted;
  l->painted = true;
  if (!l->shown || l->surf < 0) {
    return;
  }
  IntRect lr = LayerRect(*l, lock);
  if (first) {
    Compose(l->surf, lr, lock);
    return;
  }
  for (auto iter = aRegion.RectIter(); !iter.Done(); iter.Next()) {
    IntRect r = iter.Get().ToUnknownRect();
    Compose(l->surf, IntRect(r.x + lr.x, r.y + lr.y, r.width, r.height), lock);
  }
}

/* G4d/J4 (docs/GPU.md): ver SodosWindow.h. */
bool GpuAlvo(nsIWidget* aWidget, int* aId, IntSize* aTam, uint32_t* aGeracao,
             nsTArray<IntRect>* aFuros) {
  if (!sOpen || !aWidget || !FullWindow(aWidget)) {
    return false;
  }
  Lock lock(sLock);
  Layer* l = Find(aWidget, lock);
  if (!l || !l->shown || l->surf < 0 || !sSurfs[l->surf].used) {
    return false;
  }
  Surf& sf = sSurfs[l->surf];
  *aId = sf.id;
  *aTam = IntSize(sf.w, sf.h);
  if (sf.gpuW == aWidget) {
    *aGeracao = sf.geracao;
    if (aFuros) {
      aFuros->Clear();
      for (int i = 0; i < sf.nfuros; i++) {
        aFuros->AppendElement(IntRect(sf.furos[4 * i], sf.furos[4 * i + 1],
                                      sf.furos[4 * i + 2], sf.furos[4 * i + 3]));
      }
    }
  } else {
    *aGeracao = 0;
    if (aFuros) {
      aFuros->Clear();
    }
  }
  return !!sWin.furos;
}

void GpuLiga(nsIWidget* aWidget, bool aLiga) {
  Lock lock(sLock);
  Layer* l = Find(aWidget, lock);
  if (!l || l->surf < 0 || !sSurfs[l->surf].used) {
    return;
  }
  Surf& sf = sSurfs[l->surf];
  if (aLiga) {
    sf.gpuW = aWidget;
    sf.nfuros = -1;  // forca o envio
    AtualizaFuros(l->surf, lock);
  } else if (sf.gpuW == aWidget) {
    sf.gpuW = nullptr;
    sf.nfuros = 0;
    sf.geracao++;
  }
}

/* Popup visivel mais alto sob o ponto da superficie. */
static nsIWidget* PopupAt(int aSurf, LayoutDeviceIntPoint aPt) {
  Lock lock(sLock);
  Layer* st[kMaxLayers];
  int n = Stack(aSurf, st, lock);
  for (int k = n - 1; k >= 0; k--) {
    if (st[k]->popup && LayerRect(*st[k], lock).Contains(aPt.x, aPt.y)) {
      return st[k]->w;
    }
  }
  return nullptr;
}

/* Janela (de topo ou dialogo) mais alta sob o ponto da superficie. */
static nsIWidget* WindowAt(int aSurf, LayoutDeviceIntPoint aPt) {
  Lock lock(sLock);
  Layer* st[kMaxLayers];
  int n = Stack(aSurf, st, lock);
  for (int k = n - 1; k >= 0; k--) {
    if (!st[k]->popup && LayerRect(*st[k], lock).Contains(aPt.x, aPt.y)) {
      return st[k]->w;
    }
  }
  return Top(aSurf, lock);
}

static bool InWidget(nsIWidget* aWidget, int aSurf, LayoutDeviceIntPoint aPt) {
  Lock lock(sLock);
  Layer* l = Find(aWidget, lock);
  return l && l->shown && l->surf == aSurf &&
         LayerRect(*l, lock).Contains(aPt.x, aPt.y);
}

/* Clique (ou roda) fora do menu aberto fecha o menu, como o GTK faz em
 * CheckForRollup. true: o evento foi consumido pelo fechamento. Um clique em
 * outra janela do WIN fica fora do menu. */
static bool CheckRollup(int aSurf, LayoutDeviceIntPoint aPt, bool aWheel) {
  nsIRollupListener* rl = nsIWidget::GetActiveRollupListener();
  nsCOMPtr<nsIWidget> rw = rl ? rl->GetRollupWidget() : nullptr;
  if (!rw || InWidget(rw, aSurf, aPt)) {
    return false;
  }
  bool consume = false;
  if (aWheel) {
    consume = rl->ShouldConsumeOnMouseWheelEvent();
    if (!rl->ShouldRollupOnMouseWheelEvent()) {
      return consume;
    }
  }
  nsIRollupListener::RollupOptions opts;
  AutoTArray<nsIWidget*, 5> chain;
  uint32_t same = rl->GetSubmenuWidgetChain(&chain);
  for (uint32_t i = 0; i < chain.Length(); i++) {
    if (InWidget(chain[i], aSurf, aPt)) {
      if (i < same) {
        return consume;
      }
      opts.mCount = same;
      break;
    }
  }
  if (!aWheel) {
    opts.mPoint = &aPt;
  }
  if (rl->Rollup(opts)) {
    consume = true;
  }
  return consume;
}

/* Widget que recebe o evento de rato neste ponto. */
static nsIWidget* MouseTarget(int aSurf, LayoutDeviceIntPoint aPt) {
  if (nsIWidget* p = PopupAt(aSurf, aPt)) {
    return p;
  }
  return WindowAt(aSurf, aPt);
}

static void Mouse(nsIWidget* aWidget, nsIWidget::NativeMouseMessage aMsg,
                  int aButton) {
  if (!aWidget) {
    return;
  }
  nsCOMPtr<nsIWidget> grip(aWidget);
  aWidget->SynthesizeNativeMouseEvent(
      sMouse, aMsg, aButton == 2 ? MouseButton::eSecondary : MouseButton::ePrimary,
      nsIWidget::NativeModifiers::NO_MODIFIERS, nullptr);
}

/* Ativa (traz para cima) a janela de topo dona do widget. */
static void Raise(nsIWidget* aWidget) {
  if (!aWidget) {
    return;
  }
  nsIWidget* top = aWidget->GetWindowType() == WindowType::Popup
                       ? nullptr
                       : aWidget->GetTopLevelWidget();
  if (!top) {
    return;
  }
  {
    Lock lock(sLock);
    if (Layer* l = Find(top, lock)) {
      if (l->seq != sSeq) {
        l->seq = ++sSeq;
        if (l->painted && l->shown) {
          Compose(l->surf, LayerRect(*l, lock), lock);
        }
      }
    }
  }
  nsCOMPtr<nsIWidget> grip(top);
  top->SetFocus(nsIWidget::Raise::Yes, mozilla::dom::CallerType::System);
}

// O WIN manda as teclas em CP850 (a fonte dele): ç = 0x87, é = 0x82,
// ã = 0xC6. O Gecko quer Unicode.
static const char16_t kCp850[128] = {
  0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
  0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
  0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
  0x00FF, 0x00D6, 0x00DC, 0x00F8, 0x00A3, 0x00D8, 0x00D7, 0x0192,
  0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
  0x00BF, 0x00AE, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
  0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x00C1, 0x00C2, 0x00C0,
  0x00A9, 0x2563, 0x2551, 0x2557, 0x255D, 0x00A2, 0x00A5, 0x2510,
  0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x00E3, 0x00C3,
  0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x00A4,
  0x00F0, 0x00D0, 0x00CA, 0x00CB, 0x00C8, 0x0131, 0x00CD, 0x00CE,
  0x00CF, 0x2518, 0x250C, 0x2588, 0x2584, 0x00A6, 0x00CC, 0x2580,
  0x00D3, 0x00DF, 0x00D4, 0x00D2, 0x00F5, 0x00D5, 0x00B5, 0x00FE,
  0x00DE, 0x00DA, 0x00DB, 0x00D9, 0x00FD, 0x00DD, 0x00AF, 0x00B4,
  0x00AD, 0x00B1, 0x2017, 0x00BE, 0x00B6, 0x00A7, 0x00F7, 0x00B8,
  0x00B0, 0x00A8, 0x00B7, 0x00B9, 0x00B3, 0x00B2, 0x25A0, 0x00A0,
};

// aWinMods: ev[1] do GUI_EV_KEY (bit 0 Shift, 1 Ctrl, 2 Alt). O WIN manda nas
// teclas especiais (Delete, setas, Home...) e no Ctrl+letra; nas outras vem 0
// (o Shift ja esta no caractere). Sem isto Ctrl+Shift+Del (limpar dados) e
// Ctrl+Shift+letra chegavam sem os modificadores.
static void Key(int aSurf, int aKey, int aWinMods) {
  uint32_t keyCode = 0;
  char16_t ch = 0;
  KeyNameIndex name = KEY_NAME_INDEX_USE_STRING;
  Modifiers mods = MODIFIER_NONE;
  // Ctrl+H, I, J e M chegam como 0x140 + letra (senao seriam Backspace, Tab
  // e Enter): voltam a ser Ctrl+letra.
  if (aKey > 0x140 && aKey <= 0x140 + 26) {
    aKey -= 0x140;
  }
  switch (aKey) {
    case '\r':
    case '\n':
      keyCode = NS_VK_RETURN;
      name = KEY_NAME_INDEX_Enter;
      break;
    case 8:
      keyCode = NS_VK_BACK;
      name = KEY_NAME_INDEX_Backspace;
      break;
    case 9:
      keyCode = NS_VK_TAB;
      name = KEY_NAME_INDEX_Tab;
      break;
    case 27:
      keyCode = NS_VK_ESCAPE;
      name = KEY_NAME_INDEX_Escape;
      break;
    case GUI_KEY_UP:
      keyCode = NS_VK_UP;
      name = KEY_NAME_INDEX_ArrowUp;
      break;
    case GUI_KEY_DOWN:
      keyCode = NS_VK_DOWN;
      name = KEY_NAME_INDEX_ArrowDown;
      break;
    case GUI_KEY_LEFT:
      keyCode = NS_VK_LEFT;
      name = KEY_NAME_INDEX_ArrowLeft;
      break;
    case GUI_KEY_RIGHT:
      keyCode = NS_VK_RIGHT;
      name = KEY_NAME_INDEX_ArrowRight;
      break;
    case GUI_KEY_PGUP:
      keyCode = NS_VK_PAGE_UP;
      name = KEY_NAME_INDEX_PageUp;
      break;
    case GUI_KEY_PGDN:
      keyCode = NS_VK_PAGE_DOWN;
      name = KEY_NAME_INDEX_PageDown;
      break;
    case GUI_KEY_HOME:
      keyCode = NS_VK_HOME;
      name = KEY_NAME_INDEX_Home;
      break;
    case GUI_KEY_END:
      keyCode = NS_VK_END;
      name = KEY_NAME_INDEX_End;
      break;
    case GUI_KEY_DEL:
      keyCode = NS_VK_DELETE;
      name = KEY_NAME_INDEX_Delete;
      break;
    default:
      if (aKey >= 1 && aKey <= 26) {
        // Ctrl+letra chega como caractere de controle.
        ch = char16_t('a' + aKey - 1);
        mods = MODIFIER_CONTROL;
      } else if (aKey >= 0x80 && aKey < 256) {
        ch = kCp850[aKey - 0x80];
      } else if (aKey >= 32 && aKey < 0x80) {
        ch = char16_t(aKey);
      } else {
        return;
      }
      if (ch >= 'a' && ch <= 'z') {
        keyCode = ch - 'a' + 'A';
      } else if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                 ch == ' ') {
        keyCode = ch;
      }
      break;
  }
  if (aWinMods & 1) mods |= MODIFIER_SHIFT;
  // Ctrl+Shift+letra (Ctrl+Shift+P: janela privada): o caractere maiusculo,
  // como no GTK.
  if ((aWinMods & 1) && (mods & MODIFIER_CONTROL) && ch >= 'a' && ch <= 'z') {
    ch = char16_t(ch - 'a' + 'A');
  }
  if (aWinMods & 2) mods |= MODIFIER_CONTROL;
  if (aWinMods & 4) mods |= MODIFIER_ALT;
  static const EventMessage kMsgs[] = {eKeyDown, eKeyPress, eKeyUp};
  for (EventMessage msg : kMsgs) {
    nsCOMPtr<nsIWidget> top = Top(aSurf);
    if (!top) {
      return;
    }
    WidgetKeyboardEvent event(true, msg, top);
    event.mModifiers = mods;
    event.mKeyNameIndex = name;
    if (name == KEY_NAME_INDEX_USE_STRING) {
      event.mKeyValue.Assign(ch);
    }
    event.mCodeNameIndex = CODE_NAME_INDEX_UNKNOWN;
    event.mLocation = eKeyLocationStandard;
    if (msg == eKeyPress && ch) {
      event.mCharCode = ch;
    } else {
      event.mKeyCode = keyCode;
    }
    event.AssignEventTime(WidgetEventTime());
    top->DispatchInputEvent(&event);
  }
}

/* Um evento do WIN vindo da superficie aSurf. */
static void HandleEvent(int aSurf, int aType, const int* ev) {
  switch (aType) {
    case GUI_EV_DOWN: {
      sActive = aSurf;
      sMouse = LayoutDeviceIntPoint(ev[1], ev[2]);
      // clique fora do menu aberto: fecha o menu (e pode consumir o clique)
      if (CheckRollup(aSurf, sMouse, false)) {
        sCapture = nullptr;
        break;
      }
      nsCOMPtr<nsIWidget> target = MouseTarget(aSurf, sMouse);
      // O WIN so entrega eventos a janela que o usuario esta usando: ela tem
      // de ser a ativa do Gecko, ou o foco (e o teclado) fica com a ultima
      // janela de topo mostrada. Popups nao mudam a janela ativa.
      if (target && target->GetWindowType() != WindowType::Popup) {
        Raise(target);
        target = MouseTarget(aSurf, sMouse);
      }
      sCapture = target;
      Mouse(target, nsIWidget::NativeMouseMessage::Move, 0);
      if (sCapture == target) {
        Mouse(target, nsIWidget::NativeMouseMessage::ButtonDown, ev[3]);
      }
      // Botao direito: menu de contexto ao apertar, como no GTK.
      if (ev[3] == 2 && target && sCapture == target && Known(target)) {
        WidgetPointerEvent cm(true, eContextMenu, target);
        cm.mRefPoint = sMouse - target->WidgetToScreenOffset();
        cm.AssignEventTime(WidgetEventTime());
        target->DispatchInputEvent(&cm);
      }
      break;
    }
    case GUI_EV_UP: {
      sMouse = LayoutDeviceIntPoint(ev[1], ev[2]);
      nsCOMPtr<nsIWidget> target =
          sCapture ? sCapture : MouseTarget(aSurf, sMouse);
      sCapture = nullptr;
      Mouse(target, nsIWidget::NativeMouseMessage::ButtonUp, ev[3]);
      break;
    }
    case GUI_EV_DRAG: {
      sMouse = LayoutDeviceIntPoint(ev[1], ev[2]);
      nsCOMPtr<nsIWidget> target =
          sCapture ? sCapture : MouseTarget(aSurf, sMouse);
      Mouse(target, nsIWidget::NativeMouseMessage::Move, 0);
      break;
    }
    case GUI_EV_WHEEL: {
      // O WIN manda a posicao do ponteiro: rola o que esta embaixo dele, e
      // nao o ultimo lugar clicado (o WIN nao manda movimento sem botao).
      sMouse = LayoutDeviceIntPoint(ev[1], ev[2]);
      if (CheckRollup(aSurf, sMouse, true)) {
        break;
      }
      nsCOMPtr<nsIWidget> target = MouseTarget(aSurf, sMouse);
      Mouse(target, nsIWidget::NativeMouseMessage::Move, 0);
      if (!target || !Known(target)) {
        break;
      }
      // ev[3] > 0 desce; o HeadlessWidget inverte o sinal do delta
      // (patch 0012: linhas, 3 por passo, como no GTK).
      target->SynthesizeNativeMouseScrollEvent(
          sMouse, 0, 0, -double(ev[3]), 0,
          nsIWidget::NativeModifiers::NO_MODIFIERS, 0, nullptr);
      break;
    }
    case GUI_EV_KEY: {
      sActive = aSurf;
      nsCOMPtr<nsIWidget> top = Top(aSurf);
      if (top) {
        top->SetFocus(nsIWidget::Raise::Yes, mozilla::dom::CallerType::System);
      }
      Key(aSurf, ev[3], ev[1]);
      break;
    }
    case GUI_EV_DROP: {
      // Arquivo ou pasta arrastado do Explorer ou do desktop: vai para a
      // pagina sob o ponto como um arrastar e soltar (SodosDragService.cpp).
      static int (*dnd)(int, char*, int) =
          (int (*)(int, char*, int))k_dl_sym(0, "k_gui_dnd", 0);
      char path[320];
      path[0] = 0;
      if (!dnd || dnd(3, path, int(sizeof(path)) - 1) < 0 || !path[0]) {
        break;
      }
      path[sizeof(path) - 1] = 0;
      sActive = aSurf;
      sMouse = LayoutDeviceIntPoint(ev[1], ev[2]);
      nsCOMPtr<nsIWidget> target = MouseTarget(aSurf, sMouse);
      if (!target || !Known(target) ||
          target->GetWindowType() == WindowType::Popup) {
        break;
      }
      Raise(target);
      ::SodosDropFile(target, sMouse - target->WidgetToScreenOffset(), path);
      break;
    }
    case GUI_EV_CLOSE: {
      // O X do WIN fecha a janela de cima daquela janela do WIN; a ultima
      // janela do Firefox fechando fecha o programa.
      nsCOMPtr<nsIWidget> top = Top(aSurf);
      if (top) {
        if (nsIWidgetListener* l = top->GetWidgetListener()) {
          l->RequestWindowClose(top);
        }
      }
      break;
    }
    default:
      break;
  }
}

/* Tela cheia do Gecko (window.fullScreen: some com as abas e a barra de
 * endereco) na janela de topo aWidget. Sair tambem sai da tela cheia de um
 * video (requestFullscreen). */
static void GeckoFullscreen(nsIWidget* aWidget, bool aFull) {
  nsIWidgetListener* l = aWidget->GetWidgetListener();
  nsIAppWindow* app = l ? l->GetAppWindow() : nullptr;
  if (!app) {
    return;
  }
  nsCOMPtr<nsIDocShell> ds;
  app->GetDocShell(getter_AddRefs(ds));
  nsCOMPtr<nsPIDOMWindowOuter> win = ds ? ds->GetWindow() : nullptr;
  if (!win) {
    return;
  }
  if (!aFull) {
    dom::Document* doc = win->GetExtantDoc();
    if (doc && doc->Fullscreen()) {
      dom::Document::AsyncExitFullscreen(doc);
      return;
    }
  }
  win->SetFullscreenInternal(FullscreenReason::ForFullscreenMode, aFull);
}

/* O F11 e do WIN: ele tira o titulo da janela e a barra de tarefas. Aqui o
 * Gecko acompanha (e some com as barras dele). Ao contrario tambem: a tela
 * cheia pedida pelo Gecko (video, menu Tela cheia) vira a do WIN. Cada lado
 * so e copiado quando muda, entao o que demora a aplicar nao volta atras. */
static void SyncFullscreen() {
  if (!sWin.full) {
    return;
  }
  for (int s = 0; s < kMaxSurfs; s++) {
    int id;
    {
      Lock lock(sLock);
      if (!sSurfs[s].used) {
        continue;
      }
      id = sSurfs[s].id;
    }
    // A janela de topo mais alta (um dialogo por cima nao conta).
    nsCOMPtr<nsIWidget> top;
    {
      Lock lock(sLock);
      Layer* best = nullptr;
      for (Layer& l : sLayers) {
        if (l.w && l.shown && !l.popup && l.surf == s && FullWindow(l.w) &&
            (!best || l.seq > best->seq)) {
          best = &l;
        }
      }
      top = best ? best->w : nullptr;
    }
    if (!top) {
      continue;
    }
    int wf = sWin.full(id, -1);
    if (wf < 0) {
      continue;
    }
    int gf = top->SizeMode() == nsSizeMode_Fullscreen ? 1 : 0;
    Surf& sf = sSurfs[s];
    if (sf.winFull < 0) {
      sf.winFull = wf;
      sf.geckoFull = gf;
    }
    if (wf != sf.winFull) {
      sf.winFull = wf;
      sf.geckoFull = gf;
      if (gf != wf) {
        Mark("tela cheia do WIN", s, wf);
        GeckoFullscreen(top, wf != 0);
      }
    } else if (gf != sf.geckoFull) {
      sf.geckoFull = gf;
      if (gf != wf) {
        Mark("tela cheia do Gecko", s, gf);
        sWin.full(id, gf);
      }
    }
  }
}

void PumpEvents() {
  if (!sOpen) {
    return;
  }
  // Antes do present: ele repinta a tela toda e os eventos ficariam para tras.
  int ev[4];
  for (int s = 0; s < kMaxSurfs; s++) {
    int id;
    {
      Lock lock(sLock);
      if (!sSurfs[s].used) {
        continue;
      }
      id = sSurfs[s].id;
    }
    for (int n = 0; n < 32; n++) {
      // A 0 pelo k_gui_event: ele cede a vez ao WIN quando nao ha nada.
      int type = s == 0 ? k_gui_event(ev, 0) : sWin.event(id, ev);
      if (type <= 0) {
        break;
      }
      static int sEvents;
      if (sEvents++ < 12) {
        Mark(sMain ? "evento" : "evento sem janela", type, ev[3]);
      }
      if (!Top(s)) {
        continue;
      }
      HandleEvent(s, type, ev);
      // o evento pode ter fechado esta janela do WIN
      Lock lock(sLock);
      if (!sSurfs[s].used || sSurfs[s].id != id) {
        break;
      }
    }
  }
  {
    Lock lock(sLock);
    for (int s = 0; s < kMaxSurfs; s++) {
      if (!sSurfs[s].used) {
        continue;
      }
      int w = 0, h = 0;
      SurfSize(s, &w, &h);
      if (w >= 64 && h >= 64 && (w != sSurfs[s].w || h != sSurfs[s].h)) {
        sSurfs[s].w = w;
        sSurfs[s].h = h;
      }
    }
  }
  SyncFullscreen();
  // O tamanho e o do WIN: o XUL restaura o tamanho que ele mesmo guardou.
  FitMain();
  for (int s = 0; s < kMaxSurfs; s++) {
    int id;
    {
      Lock lock(sLock);
      if (!sSurfs[s].used || !sSurfs[s].dirty) {
        continue;
      }
      sSurfs[s].dirty = false;
      id = sSurfs[s].id;
    }
    if (s == 0) {
      k_gui_present();
    } else {
      sWin.present(id);
    }
  }
}

}  // namespace sodos
}  // namespace widget
}  // namespace mozilla
