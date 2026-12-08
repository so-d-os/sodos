/* SodosWindow.h - a janela do Gecko no desktop (WIN) do SODOS.
 *
 * O primeiro HeadlessWidget de topo que aparece vira a janela canvas do
 * programa (k_gui_open); cada outra janela de topo (Ctrl+N) abre mais uma
 * janela do WIN com k_gui_win_open, num kernel que tenha. O compositor
 * (WebRender por software) desenha cada widget num buffer, a janela do WIN e a
 * composicao deles (menus e dialogos por cima) mandada com k_gui_pixels; rato
 * e teclado de cada janela do WIN voltam como eventos do widget dela.
 */
#ifndef widget_sodos_SodosWindow_h
#define widget_sodos_SodosWindow_h

#include "Units.h"
#include "mozilla/AlreadyAddRefed.h"
#include "mozilla/gfx/Rect.h"
#include "nsTArray.h"

class nsIWidget;

namespace mozilla {
namespace gfx {
class DrawTarget;
}
namespace widget {
namespace sodos {

/* Abre a janela do WIN. false: modo headless ou programa fora do WIN. */
bool Open();
bool IsOpen();
LayoutDeviceIntSize Size();

/* Avisos do HeadlessWidget. */
void WindowShown(nsIWidget* aWidget, bool aVisible, bool aTopLevel);
void WindowDestroyed(nsIWidget* aWidget);

/* Do compositor (pelo HeadlessWidget): buffer BGRX do tamanho da janela, ou nullptr se o widget nao
 * e o da janela do SODOS. */
already_AddRefed<gfx::DrawTarget> StartDrawing(nsIWidget* aWidget);
void EndDrawing(nsIWidget* aWidget, const LayoutDeviceIntRegion& aRegion);

/* G4d/J4 (docs/GPU.md): a janela de topo com o conteudo num BO da placa.
 * GpuAlvo: o widget e a janela de topo de uma janela do WIN; devolve o id dela
 * no kernel (-1 = a do k_gui_open), o tamanho e, se o BO ja esta ligado, os
 * furos (camadas por cima, que o WIN mostra da RAM) e a geracao deles. false:
 * nao e janela de topo ou o kernel nao tem a API. GpuLiga avisa que o BO foi
 * ligado (os furos passam a ir ao kernel) ou desligado. */
bool GpuAlvo(nsIWidget* aWidget, int* aId, gfx::IntSize* aTam,
             uint32_t* aGeracao, nsTArray<gfx::IntRect>* aFuros);
void GpuLiga(nsIWidget* aWidget, bool aLiga);

/* Do laco de eventos, na thread principal: le o WIN e entrega ao Gecko. */
void PumpEvents();

}  // namespace sodos
}  // namespace widget
}  // namespace mozilla

#endif
