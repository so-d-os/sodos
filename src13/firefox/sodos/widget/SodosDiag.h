/* SodosDiag.h - medidas de tempo para o FIREFOX.LOG (docs/GPU.md, G4: por
 * que o compositor recebe so ~11 quadros/s). Cada ponto medido guarda
 * contagens e tempos de uma janela de ~3 s e, quando a janela fecha, manda
 * uma linha "gfx: ..." pelo sodos_log (INFO: so no FIREFOX.LOG). Cada objeto e
 * de uma thread so (o vsync na thread dele, o refresh driver na principal).
 * Incluido pelo patch 0022 (diagnostico, temporario). */
#ifndef SODOS_DIAG_H
#define SODOS_DIAG_H

#include <stdint.h>

#include "mozilla/TimeStamp.h"

extern "C" void sodos_log(int level, const char* fmt, ...);

namespace mozilla::sodos_diag {

struct Medida {
  uint32_t n = 0;
  double soma = 0, max = 0;
  void Soma(double aMs) {
    n++;
    soma += aMs;
    if (aMs > max) max = aMs;
  }
  double Media() const { return n ? soma / n : 0; }
};

/* Janela de ~3 s: Fechou() diz quando mandar a linha e devolve os segundos. */
struct Janela {
  TimeStamp ini;
  double Fechou(const TimeStamp& aAgora) {
    if (ini.IsNull()) {
      ini = aAgora;
      return 0;
    }
    double seg = (aAgora - ini).ToSeconds();
    if (seg < 3.0) return 0;
    ini = aAgora;
    return seg;
  }
};

}  // namespace mozilla::sodos_diag

#endif
