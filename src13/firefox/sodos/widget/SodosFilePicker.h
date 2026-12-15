/* SodosFilePicker.h - "Escolher arquivo" do Gecko pelo EXPLORER.EXE do SODOS. */
#ifndef SodosFilePicker_h__
#define SodosFilePicker_h__

#include "nsBaseFilePicker.h"
#include "nsCOMArray.h"
#include "nsCOMPtr.h"
#include "nsIFile.h"
#include "nsITimer.h"
#include "nsString.h"

/* O <input type=file>, o "Salvar como" e o "Escolher pasta" abrem o Explorer
 * como dialogo (utils/explorer.c, os mesmos /OPEN, /SAVE e /PICK do WINE em
 * wine/dll/picker.c). Um timer na thread principal espera o arquivo de
 * resposta; o Gecko continua desenhando enquanto o usuario escolhe. */
class nsFilePicker final : public nsBaseFilePicker, public nsITimerCallback {
 public:
  nsFilePicker();

  NS_DECL_ISUPPORTS
  NS_DECL_NSITIMERCALLBACK

  // nsIFilePicker
  NS_IMETHOD Open(nsIFilePickerShownCallback* aCallback) override;
  NS_IMETHOD AppendFilter(const nsAString& aTitle,
                          const nsAString& aFilter) override;
  NS_IMETHOD SetDefaultString(const nsAString& aString) override;
  NS_IMETHOD GetDefaultString(nsAString& aString) override;
  NS_IMETHOD SetDefaultExtension(const nsAString& aExtension) override;
  NS_IMETHOD GetDefaultExtension(nsAString& aExtension) override;
  NS_IMETHOD GetFilterIndex(int32_t* aFilterIndex) override;
  NS_IMETHOD SetFilterIndex(int32_t aFilterIndex) override;
  NS_IMETHOD GetFile(nsIFile** aFile) override;
  NS_IMETHOD GetFileURL(nsIURI** aFileURL) override;
  NS_IMETHOD GetFiles(nsISimpleEnumerator** aFiles) override;

 protected:
  void InitNative(nsIWidget* aParent, const nsAString& aTitle) override;

 private:
  ~nsFilePicker() override;

  void Finish(bool aOk);
  bool ReadAnswer();

  nsString mTitle;
  nsString mDefault;
  nsString mDefaultExtension;
  nsCString mFilters;  // "Rotulo=*.a,*.b;..." (UTF-8)
  int32_t mFilterIndex = 0;
  int mNumFilters = 0;

  nsCString mArg;     // o argumento do Explorer
  nsCString mAnswer;  // Z:\FFPICKn.TXT
  int mTries = 0;     // tentativas de abrir o Explorer (o WIN ocupado)
  bool mLaunched = false;
  nsCOMPtr<nsITimer> mTimer;
  nsCOMPtr<nsIFilePickerShownCallback> mCallback;
  nsCOMArray<nsIFile> mFiles;
};

#endif
