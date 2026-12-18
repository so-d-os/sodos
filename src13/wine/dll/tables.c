/*
 * tables.c - DLLs do sistema embutidas no WINE.DLL.
 *
 * Um nome desta lista nunca e procurado em disco: LoadLibrary devolve um
 * modulo embutido e as funcoes saem das tabelas *_syms (uma por arquivo). Os
 * nomes nao se repetem entre as DLLs do Windows que importam aqui, entao a
 * busca e uma so, em todas as tabelas. Funcao que falta: GetProcAddress
 * devolve 0 e um import vira stub que diz o nome se for chamado.
 */
#include <string.h>
#include "wine_int.h"

static const char* const known[] = {
    "kernel32", "kernelbase", "ntdll", "ucrtbase", "msvcrt", "user32", "gdi32", "advapi32",
    "shell32", "ole32", "combase", "oleaut32", "ws2_32", "mswsock", "winmm", "bcryptprimitives",
    "bcrypt", "crypt32", "version", "userenv", "psapi", "iphlpapi", "dnsapi", "secur32", "sechost",
    "netapi32", "winhttp", "wintrust", "wtsapi32", "setupapi", "cfgmgr32", "dwmapi", "comctl32",
    "shlwapi", "uxtheme", "imm32", "powrprof", "shcore", "rpcrt4", "msimg32", "gdiplus",
    "vcruntime140", "vcruntime140_1", "msvcp140", "dwrite", "dxgi", "d3d11", "dcomp", "oleacc", "uiautomationcore", "propsys", "mpr", "ncrypt", "wevtapi",
    /* fontconfig do Inkscape: LoadLibrary("shfolder.dll") + SHGetFolderPathA */
    "shfolder", "mscms", "comdlg32",
    /* .NET Framework: o mscoree repassa ao mscoreei.dll real (pe.c) */
    "mscoree",
    /* WIC (wic.c): as imagens do WPF e de quem usa o WindowsCodecs */
    "windowscodecs", "windowscodecsext",
    /* RichEdit: o Inno Setup 5 faz LoadLibrary("RICHED20.DLL") antes de criar
     * o quadro da licenca; sem ela a pagina nao era montada (sem texto e sem
     * "I accept"). A classe RichEdit20W ja vira um Edit (user.c). */
    "riched20", "riched32", "msftedit",
    /* layout de teclado do GDK (kbd.c) */
    "kbdbr", "kbdus",
    /* carga atrasada do Claude Code (claude.exe/Bun): sem estas o LoadLibrary
     * falhava e o delay-load lancava 0xC06D007E logo na partida */
    "wsock32", "dbghelp", "tdh", "fwpuclnt",
    /* Restart Manager (fill.c): o ClickToRun do Office */
    "rstrtmgr",
    /* Media Foundation da webcam (mf.c): o Chrome so usa a camera se estas carregam */
    "mf", "mfplat", "mfreadwrite", "mfcaptureengine",
    /* IE embutido (mshtml.c): o wxWebView liga recursos do IE pelo urlmon */
    "urlmon",
    /* wininet (misc.c): falha como sem rede; stubs davam lixo no InternetReadFile */
    "wininet",
    /* OpenGL por software (ogl.c, TinyGL) */
    "opengl32", "glu32", "dsound",
    /* Compression API (cabinet.c): o C8x_clinica.exe descompacta o app com LZMS */
    /* ninput, bcp47langs, xmllite, rometadata, d3dcompiler_47 (o windowscodecs
     * agora e o wic.c, acima):
     * nao sao nucleo do Windows, viram DLLs PE em /d//WINE//SYSTEM32 (sysdll/) */
    "cabinet",
    /* Windows Installer sem produtos (fill.c): o OfficeSetup.exe pede por
     * ordinal na carga atrasada */
    "msi",
    /* Windows Web Services (fill.c): ainda so falha com E_NOTIMPL */
    "webservices",
    /* Windows Overlay Filter (fill.c): o servico do Office (repoman.dll) pergunta
     * se comprime os binarios; sem a DLL a instalacao parava no "streaming" */
    "wofutil",
    /* Acesso remoto (fill.c): sem conexoes RAS; o proxy padrao do .NET
     * Framework pergunta por elas antes de qualquer HttpWebRequest */
    "rasapi32",
    /* Direct3D 10 (fill.c, "sem suporte"): a janela de progresso do Office
     * (OfficeC2RClient.exe) pega o D3D10CreateDevice1 por carga atrasada; o
     * modulo vazio devolvia 0 = S_OK sem dispositivo e ela caia */
    "d3d10_1", "d3d10", 0};

/* sec_syms primeiro: substitui os stubs antigos de seguranca (sys, shell, compat) */
extern const struct wine_sym ntio_syms[]; /* ntio.c */
extern const struct wine_sym sspi_syms[]; /* sspi.c */
static const struct wine_sym* const tables[] = {
                                                sspi_syms, /* sspi.c: SChannel (TLS do secur32); o
                                                            * SslStream do .NET Framework de 32 bits
                                                            * tambem (ZLauncher) */
#ifndef __i386__
                                                ntio_syms, /* ntio.c: E/S assincrona pela ntdll */
                                                wrpc_syms, wsvc_syms, /* RPC local e servicos */
                                                ucrt_syms, /* ucrt.c: arquivos de verdade no lugar do stdio do crt.c */
#endif
                                                picker_syms, sec_syms, map_syms, nt_syms, pipe_syms, k32_syms, vm_syms,  obj_syms, exc_syms, file_syms, cabinet_syms, winhttp_syms, wcab_syms,
                                                crt_syms, sys_syms, reg_syms, net_syms, gui_syms, misc_syms, crypt_syms, winrt_syms, proc_syms, sig_syms, compat_syms, gdi_syms, dlg_syms, shell_syms, uimisc_syms, procmisc_syms, safearray_syms, dwrite_syms, fill_syms, wic_syms, mf_syms, mshtml_syms, ogl_syms, ogl_gen_syms, oglu_syms,
#ifdef __i386__
                                                dotnet_syms, /* dotnet.c: o CLR do .NET Framework 4.8 (32) */
                                                winapp_syms, /* winapp.c: threadpool (o WPF do .NET Framework) */
                                                api32_syms, /* api32.c: so o WINE32 */
                                                api64_syms, /* e o que estava so no x64 (RegisterClassA, LoadCursorA...):
                                                             * o firebird.tmp ANSI parava em "Error creating window class" */
                                                ucrt_syms,  /* ucrt.c por ultimo: so completa o que falta
                                                             * (fopen/fread/_setjmp do msvcrt para a SDL e a
                                                             * libpng do AssaultCube) sem trocar o crt.c */
#else
                                                dotnet_syms, /* dotnet.c: o que o runtime do .NET 8 pede */
                                                winapp_syms, /* winapp.c: o que o Windows App SDK pede */
                                                winui_syms,  /* winui.c: o que o WinUI 3 nativo pede */
                                                alpc_syms,   /* alpc.c: ALPC do ntdll, dentro do processo */
                                                api64_syms, /* api32.c: o pedaco que o x64 tambem usa */
                                                kbd_syms,   /* kbd.c: KBDBR.DLL */
                                                /* por ultimo (so o que nenhuma outra tem): as versoes A do
                                                 * api32.c tambem servem ao x64. O fbserver.exe x64 do
                                                 * Firebird 2.5 (VS2005, ANSI) caia em FindFirstFileA,
                                                 * lstrcpyA, LoadIconA... como "devolve 0". */
                                                api32_syms,
#endif
                                                0};

static int starts(const char* s, const char* p) {
  while (*p && *s == *p) {
    s++;
    p++;
  }
  return *p == 0;
}

int builtin_known(const char* n) {
  int i;
  if (starts(n, "api-ms-win-") || starts(n, "ext-ms-win-")) return 1;
  for (i = 0; known[i]; i++)
    if (wstreq(n, known[i])) return 1;
  return 0;
}

void* crt_proc_data(const char* name); /* crt.c: __argv, _environ... por processo */
void* builtin_lookup(const char* name) {
  int t;
  void* pd = crt_proc_data(name);
  if (pd) return pd;
  for (t = 0; tables[t]; t++) {
    const struct wine_sym* s;
    for (s = tables[t]; s->name; s++)
      if (s->name[0] == name[0] && strcmp(s->name, name) == 0) return s->fn;
  }
  /* api-ms-win-crt-private: _o_X e a X da ucrt (o VCRuntime/WinAppSDK
   * importa _o__initialize_onexit_table, _o_malloc, _o_free...) */
  if (name[0] == '_' && name[1] == 'o' && name[2] == '_' && name[3]) return builtin_lookup(name + 3);
  return 0;
}
