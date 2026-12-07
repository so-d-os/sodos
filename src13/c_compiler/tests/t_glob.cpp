/* C++: objetos globais com construtor (rodam antes do main) e new de posicao. */
#include <stdio.h>
#include <string.h>
static int ordem;
struct Reg {
  int n;
  int quando;
  char nome[8];
  Reg() : n(1) { quando = ++ordem; strcpy(nome, "vazio"); }
  Reg(int v, const char* s) : n(v) { quando = ++ordem; strcpy(nome, s); }
  Reg(int v) : n(v) { quando = ++ordem; strcpy(nome, "um"); }
};
struct Nada { Nada() = default; int x; };
Reg a;
Reg b(7, "sete");
Reg c = 9;
Nada z;
constexpr Nada zz = Nada();
namespace ns { Reg d(4, "ns"); }
int main(void) {
  char* p = new char[sizeof(Reg)];
  Reg* r = new (p) Reg(5, "lugar");
  int* q = new int(42);
  char got[128];
  sprintf(got, "%d %d %s | %d %d %s | %d %d %s | %d %s | %d %s %d | %d %d", a.n, a.quando, a.nome, b.n, b.quando, b.nome,
          c.n, c.quando, c.nome, ns::d.n, ns::d.nome, r->n, r->nome, (char*)r == p, *q, z.x);
  if (strcmp(got, "1 1 vazio | 7 2 sete | 9 3 um | 4 ns | 5 lugar 1 | 42 0") != 0) {
    printf("FALHOU: %s\n", got);
    return 1;
  }
  printf("ok t_glob\n");
  return 0;
}
