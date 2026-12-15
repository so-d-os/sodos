/* SodosDragService.cpp - soltar no Gecko um arquivo arrastado do Explorer.
 *
 * O WIN so avisa o soltar (GUI_EV_DROP, um caminho por vez em k_gui_dnd(3);
 * video/visual.c), sem os eventos de passar por cima. Antes o SODOS nao tinha
 * drag service e o evento se perdia: arrastar um arquivo para o Google Drive
 * ou para a area de "solte aqui" de um app nao fazia nada. Agora o soltar
 * vira, de uma vez, dragenter + dragover na pagina e, se ela aceitar
 * (preventDefault no dragover, que poe canDrop), drop; senao dragexit. O
 * arquivo vai como application/x-moz-file (dataTransfer.files) e, escondido,
 * text/x-moz-url, como no GTK. Sem pagina que aceite, o proprio Firefox abre
 * o arquivo numa aba (o drop da aba e do navegador).
 */
#include "SodosDragService.h"

#include "mozilla/ClearOnShutdown.h"
#include "mozilla/MouseEvents.h"
#include "mozilla/StaticPtr.h"
#include "mozilla/TimeStamp.h"
#include "nsComponentManagerUtils.h"
#include "nsIURI.h"
#include "nsIWidget.h"
#include "nsISupportsPrimitives.h"
#include "nsITransferable.h"
#include "nsNetUtil.h"
#include "nsXPCOM.h"

using namespace mozilla;

static StaticRefPtr<nsDragServiceSodos> sDragService;

/* static */
already_AddRefed<nsDragServiceSodos> nsDragServiceSodos::GetInstance() {
  if (!sDragService) {
    sDragService = new nsDragServiceSodos();
    ClearOnShutdown(&sDragService);
  }
  RefPtr<nsDragServiceSodos> s = sDragService.get();
  return s.forget();
}

already_AddRefed<nsIDragSession> nsDragServiceSodos::CreateDragSession() {
  RefPtr<nsDragSessionSodos> s = new nsDragSessionSodos();
  return s.forget();
}

NS_IMETHODIMP
nsDragSessionSodos::GetNumDropItems(uint32_t* aNumItems) {
  *aNumItems = mFile ? 1 : 0;
  return NS_OK;
}

NS_IMETHODIMP
nsDragSessionSodos::IsDataFlavorSupported(const char* aDataFlavor,
                                          bool* _retval) {
  *_retval = mFile && aDataFlavor &&
             (!strcmp(aDataFlavor, kFileMime) || !strcmp(aDataFlavor, kURLMime));
  return NS_OK;
}

NS_IMETHODIMP
nsDragSessionSodos::GetData(nsITransferable* aTransferable, uint32_t aItem) {
  if (!aTransferable) return NS_ERROR_INVALID_ARG;
  if (!mFile || aItem != 0) return NS_ERROR_FAILURE;
  nsTArray<nsCString> flavors;
  nsresult rv = aTransferable->FlavorsTransferableCanImport(flavors);
  if (NS_FAILED(rv)) return rv;
  for (const auto& flavor : flavors) {
    if (flavor.EqualsLiteral(kFileMime)) {
      return aTransferable->SetTransferData(kFileMime, mFile);
    }
    if (flavor.EqualsLiteral(kURLMime)) {
      // "url\ntitulo"
      nsCOMPtr<nsIURI> uri;
      if (NS_FAILED(NS_NewFileURI(getter_AddRefs(uri), mFile))) continue;
      nsAutoCString spec;
      uri->GetSpec(spec);
      nsAutoString text, leaf;
      CopyUTF8toUTF16(spec, text);
      mFile->GetLeafName(leaf);
      text.Append('\n');
      text.Append(leaf);
      nsCOMPtr<nsISupportsString> str =
          do_CreateInstance(NS_SUPPORTS_STRING_CONTRACTID);
      if (!str) continue;
      str->SetData(text);
      return aTransferable->SetTransferData(kURLMime, str);
    }
  }
  return NS_ERROR_FAILURE;
}

nsresult nsDragSessionSodos::EndDragSessionImpl(bool aDoneDrag,
                                                uint32_t aKeyModifiers) {
  nsresult rv = nsBaseDragSession::EndDragSessionImpl(aDoneDrag, aKeyModifiers);
  mFile = nullptr;
  return rv;
}

/* "D:\USER\x" (WIN) -> "/D/USER/x" (port); pasta sem a barra do fim */
static void DropDosToPort(const char* s, nsACString& aOut) {
  aOut.Truncate();
  if (((s[0] | 32) >= 'a' && (s[0] | 32) <= 'z') && s[1] == ':') {
    aOut.Append('/');
    aOut.Append(char(s[0] >= 'a' ? s[0] - 32 : s[0]));
    s += 2;
  }
  for (; *s; s++) aOut.Append(*s == '\\' ? '/' : *s);
  if (aOut.Length() > 3 && aOut.Last() == '/') aOut.Truncate(aOut.Length() - 1);
  if (aOut.Length() == 2) aOut.Append('/');
}

static void DispatchDrag(nsIWidget* aWidget, EventMessage aMsg,
                         const LayoutDeviceIntPoint& aPoint) {
  WidgetDragEvent event(true, aMsg, aWidget);
  event.mRefPoint = aPoint;
  event.mTimeStamp = TimeStamp::Now();
  aWidget->DispatchInputEvent(&event);
}

void SodosDropFile(nsIWidget* aWidget, const LayoutDeviceIntPoint& aPoint,
                   const char* aDosPath) {
  if (!aWidget || !aDosPath || !aDosPath[0]) return;
  nsAutoCString path;
  DropDosToPort(aDosPath, path);
  nsCOMPtr<nsIFile> file;
  if (NS_FAILED(NS_NewNativeLocalFile(path, getter_AddRefs(file)))) return;
  nsCOMPtr<nsIWidget> widget = aWidget;
  RefPtr<nsDragServiceSodos> service = nsDragServiceSodos::GetInstance();
  RefPtr<nsDragSessionSodos> session =
      static_cast<nsDragSessionSodos*>(service->StartDragSession(widget));
  if (!session) return;
  session->SetFile(file);
  session->SetDragAction(nsIDragService::DRAGDROP_ACTION_COPY);
  session->SetCanDrop(false);
  session->SetDragEndPoint(aPoint + widget->WidgetToScreenOffset());
  DispatchDrag(widget, eDragEnter, aPoint);
  DispatchDrag(widget, eDragOver, aPoint);
  bool canDrop = false;
  session->GetCanDrop(&canDrop);
  if (canDrop) {
    DispatchDrag(widget, eDrop, aPoint);
    session->EndDragSession(true, 0);
  } else {
    DispatchDrag(widget, eDragExit, aPoint);
    session->EndDragSession(false, 0);
  }
}
