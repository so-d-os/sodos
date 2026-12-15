/* SodosFilePicker.cpp - "Escolher arquivo" do Gecko pelo EXPLORER.EXE.
 *
 * Antes o SODOS nao registrava @mozilla.org/parent/filepicker;1: o botao de
 * enviar arquivo (<input type=file>, o "Enviar" do Google Drive, apps em
 * Flutter) nao fazia nada. Agora:
 *   modeOpen, modeOpenMultiple  EXPLORER "/OPEN|resp|pasta|titulo|filtros|nome[|MULTI]"
 *   modeSave                    EXPLORER "/SAVE|resp|pasta|titulo|filtros|nome"
 *   modeGetFolder               EXPLORER "/PICK|resp|pasta|titulo"
 * e o Explorer grava em resp "OK <caminho>\n..." (com varios: "MAIS
 * <caminho>\n" por arquivo e "FIM\n") ou "CANCEL\n" (utils/explorer.c).
 *
 * Caminhos: o Explorer fala em D:\X (bytes CP850 do FAT); o port, em /D/X com
 * os mesmos bytes (a libc nao converte nomes). Titulo e rotulos vao em UTF-8.
 */
#include "SodosFilePicker.h"

#include "mozilla/Components.h"
#include "nsArrayEnumerator.h"
#include "nsComponentManagerUtils.h"
#include "nsIURI.h"
#include "nsXPCOM.h"
#include "nsNetUtil.h"
#include "nsReadableUtils.h"
#include "nsThreadUtils.h"
#include <stdio.h>
#include <stdlib.h>

extern "C" {
int k_win_launch_arg(const char* exe, const char* arg);
int k_fsize(const char* path);
int k_fread(const char* path, unsigned offset, char* buf, int len);
int k_fsave(const char* path, const char* data, int size);
int k_fdelete(const char* path);
unsigned k_ms(void);
}

using namespace mozilla;

// Pasta da ultima escolha: o proximo dialogo abre nela (como o GTK).
static nsCString sLastDir;

// Limites do Explorer (pick_args): 8 filtros, rotulo 72, padroes 64 bytes.
static const int kMaxFilters = 8;
static const uint32_t kMaxLabel = 71;
static const uint32_t kMaxPatterns = 63;

/* "/D/USER/x" (port) -> "D:\USER\x" (Explorer) */
static void ToDos(const nsACString& aPath, nsACString& aOut) {
  const char* s = aPath.BeginReading();
  aOut.Truncate();
  if (s[0] == '/' && ((s[1] | 32) >= 'a' && (s[1] | 32) <= 'z') &&
      (s[2] == '/' || s[2] == 0)) {
    aOut.Append(char(s[1] >= 'a' ? s[1] - 32 : s[1]));
    aOut.Append(':');
    s += 2;
    if (!*s) aOut.Append('\\');
  }
  for (; *s; s++) aOut.Append(*s == '/' ? '\\' : *s);
}

/* "D:\USER\x" (Explorer) -> "/D/USER/x" (port); pasta sem a barra do fim */
static void FromDos(const nsACString& aPath, nsACString& aOut) {
  const char* s = aPath.BeginReading();
  aOut.Truncate();
  if (((s[0] | 32) >= 'a' && (s[0] | 32) <= 'z') && s[1] == ':') {
    aOut.Append('/');
    aOut.Append(char(s[0] >= 'a' ? s[0] - 32 : s[0]));
    s += 2;
  }
  for (; *s; s++) aOut.Append(*s == '\\' ? '/' : *s);
  if (aOut.Length() > 3 && aOut.Last() == '/') aOut.Truncate(aOut.Length() - 1);
  if (aOut.Length() == 2) aOut.Append('/');  // "/D" -> "/D/"
}

/* Texto para um campo do argumento: sem '|' (separa campos) e sem quebra. */
static void Field(const nsAString& aIn, nsACString& aOut, uint32_t aMax) {
  CopyUTF16toUTF8(aIn, aOut);
  for (uint32_t i = 0; i < aOut.Length(); i++) {
    char c = aOut.CharAt(i);
    if (c == '|' || c == '\r' || c == '\n') aOut.SetCharAt(' ', i);
  }
  if (aOut.Length() > aMax) aOut.Truncate(aMax);
}

NS_IMPL_ISUPPORTS(nsFilePicker, nsIFilePicker, nsITimerCallback)

nsFilePicker::nsFilePicker() = default;

nsFilePicker::~nsFilePicker() {
  if (mTimer) mTimer->Cancel();
}

void nsFilePicker::InitNative(nsIWidget* aParent, const nsAString& aTitle) {
  mTitle = aTitle;
}

NS_IMETHODIMP
nsFilePicker::AppendFilter(const nsAString& aTitle, const nsAString& aFilter) {
  if (mNumFilters >= kMaxFilters) return NS_OK;
  // Rotulo: sem ';' e '=' (separam os filtros no argumento).
  nsAutoCString label;
  Field(aTitle, label, kMaxLabel);
  label.ReplaceChar(";=", ' ');
  // Firefox: "*.png; *.jpg" -> Explorer: "*.png,*.jpg", cortado num padrao
  // inteiro (o Explorer guarda 64 bytes).
  nsAutoCString in, pats;
  CopyUTF16toUTF8(aFilter, in);
  for (const auto& tok : in.Split(';')) {
    nsAutoCString p(tok);
    p.Trim(" \t");
    p.ReplaceChar("|=,", '_');
    if (p.IsEmpty()) continue;
    if (p.EqualsLiteral("*")) p.AssignLiteral("*.*");
    if (pats.Length() + p.Length() + 1 > kMaxPatterns) break;
    if (!pats.IsEmpty()) pats.Append(',');
    pats.Append(p);
  }
  if (pats.IsEmpty()) return NS_OK;
  if (label.IsEmpty()) label = pats;
  if (!mFilters.IsEmpty()) mFilters.Append(';');
  mFilters.Append(label);
  mFilters.Append('=');
  mFilters.Append(pats);
  mNumFilters++;
  return NS_OK;
}

NS_IMETHODIMP
nsFilePicker::SetDefaultString(const nsAString& aString) {
  mDefault = aString;
  return NS_OK;
}

NS_IMETHODIMP
nsFilePicker::GetDefaultString(nsAString& aString) {
  aString = mDefault;
  return NS_OK;
}

NS_IMETHODIMP
nsFilePicker::SetDefaultExtension(const nsAString& aExtension) {
  mDefaultExtension = aExtension;
  return NS_OK;
}

NS_IMETHODIMP
nsFilePicker::GetDefaultExtension(nsAString& aExtension) {
  aExtension = mDefaultExtension;
  return NS_OK;
}

NS_IMETHODIMP
nsFilePicker::GetFilterIndex(int32_t* aFilterIndex) {
  *aFilterIndex = mFilterIndex;
  return NS_OK;
}

NS_IMETHODIMP
nsFilePicker::SetFilterIndex(int32_t aFilterIndex) {
  mFilterIndex = aFilterIndex;
  return NS_OK;
}

NS_IMETHODIMP
nsFilePicker::GetFile(nsIFile** aFile) {
  NS_ENSURE_ARG_POINTER(aFile);
  *aFile = nullptr;
  if (mFiles.IsEmpty()) return NS_OK;
  nsCOMPtr<nsIFile> f = mFiles[0];
  f.forget(aFile);
  return NS_OK;
}

NS_IMETHODIMP
nsFilePicker::GetFileURL(nsIURI** aFileURL) {
  NS_ENSURE_ARG_POINTER(aFileURL);
  *aFileURL = nullptr;
  if (mFiles.IsEmpty()) return NS_OK;
  return NS_NewFileURI(aFileURL, mFiles[0]);
}

NS_IMETHODIMP
nsFilePicker::GetFiles(nsISimpleEnumerator** aFiles) {
  NS_ENSURE_ARG_POINTER(aFiles);
  return NS_NewArrayEnumerator(aFiles, mFiles, NS_GET_IID(nsIFile));
}

NS_IMETHODIMP
nsFilePicker::Open(nsIFilePickerShownCallback* aCallback) {
  if (MaybeBlockFilePicker(aCallback)) {
    return NS_OK;
  }
  if (mCallback) {
    return NS_ERROR_NOT_AVAILABLE;  // este ja esta aberto
  }
  mCallback = aCallback;
  mFiles.Clear();

  // Pasta inicial: a pedida pela pagina/navegador, senao a da ultima escolha.
  nsAutoCString dir;
  if (mDisplayDirectory) {
    nsAutoCString p;
    mDisplayDirectory->GetNativePath(p);
    ToDos(p, dir);
  } else if (!sLastDir.IsEmpty()) {
    dir = sLastDir;
  }
  dir.ReplaceChar('|', '_');

  char resp[40];
  snprintf(resp, sizeof(resp), "Z:\\FFPICK%u.TXT", k_ms() % 1000000u);
  mAnswer.Assign(resp);
  k_fdelete(resp);

  nsAutoCString title, name;
  Field(mTitle, title, 70);
  Field(mDefault, name, 200);
  const char* word = mMode == nsIFilePicker::modeSave        ? "SAVE"
                     : mMode == nsIFilePicker::modeGetFolder ? "PICK"
                                                             : "OPEN";
  if (title.IsEmpty()) {
    title.Assign(mMode == nsIFilePicker::modeSave        ? "Salvar como"
                 : mMode == nsIFilePicker::modeGetFolder ? "Escolher pasta"
                                                         : "Abrir");
  }
  mArg.Truncate();
  mArg.AppendPrintf("/%s|%s|%s|%s", word, resp, dir.get(), title.get());
  if (mMode != nsIFilePicker::modeGetFolder) {
    mArg.AppendPrintf("|%s|%s",
                      mFilters.IsEmpty() ? "Todos os arquivos (*.*)=*.*"
                                         : mFilters.get(),
                      name.get());
    if (mMode == nsIFilePicker::modeOpenMultiple) {
      mArg.AppendLiteral("|MULTI");
    }
  }
  // O WIN guarda so ~192 bytes de argumento: pedido maior vai num arquivo
  // ("@arquivo", o Explorer le e apaga).
  if (mArg.Length() > 180) {
    char f[40];
    snprintf(f, sizeof(f), "Z:\\FFPKA%u.TXT", k_ms() % 1000000u);
    if (k_fsave(f, mArg.get(), int(mArg.Length())) < 0) {
      Finish(false);
      return NS_OK;
    }
    mArg.Assign('@');
    mArg.Append(f);
  }

  mTries = 0;
  mLaunched = false;
  RecordLastShownTime();
  nsresult rv = NS_NewTimerWithCallback(getter_AddRefs(mTimer), this, 50,
                                        nsITimer::TYPE_REPEATING_SLACK);
  if (NS_FAILED(rv)) {
    Finish(false);
  }
  return NS_OK;
}

/* Le a resposta do Explorer. true = terminou (escolheu ou cancelou). */
bool nsFilePicker::ReadAnswer() {
  int n = k_fsize(mAnswer.get());
  if (n <= 0) return false;
  nsAutoCString b;
  if (!b.SetLength(n, fallible)) return false;
  if (k_fread(mAnswer.get(), 0, b.BeginWriting(), n) != n) return false;
  // Ainda sendo gravada? Uma resposta completa termina em '\n' e, com varios
  // arquivos, em "\nFIM\n".
  if (b.Last() != '\n') return false;
  if (FindInReadable("\nMAIS "_ns, b) && !StringEndsWith(b, "\nFIM\n"_ns)) {
    return false;
  }
  k_fdelete(mAnswer.get());
  if (!StringBeginsWith(b, "OK "_ns)) {
    Finish(false);
    return true;
  }
  for (const auto& line : b.Split('\n')) {
    nsAutoCString dos;
    if (StringBeginsWith(line, "OK "_ns) || StringBeginsWith(line, "MAIS "_ns)) {
      dos = Substring(line, line.FindChar(' ') + 1);
    } else if (StringBeginsWith(line, "FILTRO "_ns)) {
      mFilterIndex = atoi(nsAutoCString(Substring(line, 7)).get());
      continue;
    } else {
      continue;
    }
    dos.Trim("\r");
    if (dos.IsEmpty()) continue;
    nsAutoCString path;
    FromDos(dos, path);
    nsCOMPtr<nsIFile> file;
    if (NS_SUCCEEDED(NS_NewNativeLocalFile(path, getter_AddRefs(file)))) {
      mFiles.AppendObject(file);
    }
    if (mFiles.Count() == 1) {
      // a pasta da escolha (ou a propria, no /PICK) para o proximo dialogo
      int32_t slash = dos.RFindChar('\\');
      sLastDir = mMode == nsIFilePicker::modeGetFolder || slash < 0
                     ? dos
                     : nsAutoCString(Substring(dos, 0, slash));
    }
  }
  Finish(!mFiles.IsEmpty());
  return true;
}

NS_IMETHODIMP
nsFilePicker::Notify(nsITimer* aTimer) {
  if (!mLaunched) {
    // O WIN atende um pedido de cada vez: -1 = ocupado, tenta de novo (~5 s).
    if (k_win_launch_arg("D:\\EXPLORER.EXE", mArg.get()) == 0) {
      mLaunched = true;
      mTimer->SetDelay(150);
    } else if (++mTries > 100) {
      if (mArg.First() == '@') k_fdelete(mArg.get() + 1);
      Finish(false);
    }
    return NS_OK;
  }
  ReadAnswer();
  return NS_OK;
}

void nsFilePicker::Finish(bool aOk) {
  if (mTimer) {
    mTimer->Cancel();
    mTimer = nullptr;
  }
  nsCOMPtr<nsIFilePickerShownCallback> cb = std::move(mCallback);
  if (!cb) return;
  nsIFilePicker::ResultCode result = nsIFilePicker::returnCancel;
  if (aOk) {
    result = nsIFilePicker::returnOK;
    bool exists = false;
    if (mMode == nsIFilePicker::modeSave &&
        NS_SUCCEEDED(mFiles[0]->Exists(&exists)) && exists) {
      result = nsIFilePicker::returnReplace;
    }
  }
  cb->Done(result);
}
