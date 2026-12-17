// fontes.cc - FONTES.EXE: confere as fontes que o engine do Flutter acha no
// SODOS: lista D:\SODOS\FONTS pela libc do port (opendir/readdir/stat) e
// pergunta ao gerenciador de fontes da Skia (o mesmo do txt::GetDefault
// FontManager) quais familias ele carregou. Saida em D:\TEMP\FONTES.LOG.
#include <dirent.h>
#include <sys/stat.h>

#include <cstdio>

#include "third_party/skia/include/core/SkFontMgr.h"
#include "third_party/skia/include/core/SkStream.h"
#include "third_party/skia/include/core/SkString.h"
#include "third_party/skia/include/core/SkTypeface.h"
#include "third_party/skia/include/ports/SkFontMgr_directory.h"

int main() {
  FILE* f = std::fopen("D:\\TEMP\\FONTES.LOG", "w");
  if (!f) return 1;
  const char* dir = "/d/SODOS/FONTS/";
  DIR* d = opendir(dir);
  std::fprintf(f, "opendir(%s): %s\n", dir, d ? "ok" : "falhou");
  if (d) {
    while (dirent* e = readdir(d)) {
      char p[512];
      std::snprintf(p, sizeof(p), "%s%s", dir, e->d_name);
      struct stat st;
      int r = stat(p, &st);
      std::fprintf(f, "  %s  stat=%d modo=%o tam=%lld\n", e->d_name, r, r == 0 ? (unsigned)st.st_mode : 0u,
                   r == 0 ? (long long)st.st_size : -1LL);
    }
    closedir(d);
  }
  std::fflush(f);
  sk_sp<SkFontMgr> m = SkFontMgr_New_Custom_Directory(dir);
  int n = m ? m->countFamilies() : -1;
  std::fprintf(f, "Skia: %d familias\n", n);
  for (int i = 0; i < n; i++) {
    SkString s;
    m->getFamilyName(i, &s);
    std::fprintf(f, "  %s\n", s.c_str());
  }
  // Uma fonte direto: o arquivo pela Skia e o FreeType.
  const char* roboto = "/d/SODOS/FONTS/ROBOTO.TTF";
  std::unique_ptr<SkStreamAsset> st = SkStream::MakeFromFile(roboto);
  std::fprintf(f, "SkStream::MakeFromFile: %s, %zu bytes\n", st ? "ok" : "falhou",
               st ? st->getLength() : (size_t)0);
  if (st) {
    unsigned char cab[4] = {0, 0, 0, 0};
    size_t lidos = st->read(cab, 4);
    std::fprintf(f, "  primeiros bytes (%zu): %02x %02x %02x %02x\n", lidos, cab[0], cab[1], cab[2],
                 cab[3]);
  }
  sk_sp<SkTypeface> tf = m ? m->makeFromFile(roboto) : nullptr;
  SkString fam;
  if (tf) tf->getFamilyName(&fam);
  std::fprintf(f, "makeFromFile: %s %s\n", tf ? "ok" : "falhou", fam.c_str());
  std::fprintf(f, "FIM\n");
  std::fclose(f);
  return 0;
}
