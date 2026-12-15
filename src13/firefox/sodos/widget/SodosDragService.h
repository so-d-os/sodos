/* SodosDragService.h - soltar no Gecko um arquivo arrastado do Explorer. */
#ifndef SodosDragService_h__
#define SodosDragService_h__

#include "Units.h"
#include "nsBaseDragService.h"
#include "nsCOMPtr.h"
#include "nsIFile.h"

class nsIWidget;

/* Sessao de um arrasto que veio de fora (o WIN): leva um arquivo ou pasta,
 * como application/x-moz-file (dataTransfer.files) e text/x-moz-url. */
class nsDragSessionSodos final : public nsBaseDragSession {
 public:
  NS_IMETHOD GetData(nsITransferable* aTransferable, uint32_t aItem) override;
  NS_IMETHOD GetNumDropItems(uint32_t* aNumItems) override;
  NS_IMETHOD IsDataFlavorSupported(const char* aDataFlavor,
                                   bool* _retval) override;

  void SetFile(nsIFile* aFile) {
    mFile = aFile;
    mDataTransfer = nullptr;
  }

 protected:
  ~nsDragSessionSodos() override = default;

  // Arrastar de dentro do Gecko para fora ainda nao existe: recusar faz a
  // base encerrar a sessao (nsBaseDragSession::InvokeDragSession).
  MOZ_CAN_RUN_SCRIPT nsresult
  InvokeDragSessionImpl(nsIWidget* aWidget, nsIArray* aTransferableArray,
                        const mozilla::Maybe<mozilla::CSSIntRegion>& aRegion,
                        uint32_t aActionType) override {
    return NS_ERROR_NOT_IMPLEMENTED;
  }

  MOZ_CAN_RUN_SCRIPT nsresult
  EndDragSessionImpl(bool aDoneDrag, uint32_t aKeyModifiers) override;

 private:
  nsCOMPtr<nsIFile> mFile;
};

class nsDragServiceSodos final : public nsBaseDragService {
 public:
  static already_AddRefed<nsDragServiceSodos> GetInstance();

 protected:
  ~nsDragServiceSodos() override = default;
  already_AddRefed<nsIDragSession> CreateDragSession() override;
};

/* GUI_EV_DROP do WIN: aDosPath (D:\..., CP850) caiu em aPoint (coordenadas
 * do widget aWidget). Faz dragenter, dragover e, se a pagina aceitar, drop. */
MOZ_CAN_RUN_SCRIPT_BOUNDARY void SodosDropFile(
    nsIWidget* aWidget, const mozilla::LayoutDeviceIntPoint& aPoint,
    const char* aDosPath);

#endif
