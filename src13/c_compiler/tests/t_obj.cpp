/* C++ etapa 2b: objeto e referencia como membro, copia, temporarios,
 * conversoes, L"...", metodo const sobrecarregado. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int fails;
static int count;

#define CHECK(expect, e) check_ll((long long)(expect), (long long)(e), #e, __LINE__)

static void check_ll(long long want, long long got, const char* what, int line) {
  count++;
  if (want != got) {
    printf("FALHOU linha %d: %s => %lld (esperava %lld)\n", line, what, got, want);
    fails++;
  }
}

/* registro da ordem de construcao e destruicao */
static char reg[128];
static int nreg;
static void anota(char c) {
  if (nreg < 126) reg[nreg++] = c;
  reg[nreg] = 0;
}
static void limpa() {
  nreg = 0;
  reg[0] = 0;
}
static int vivos;

class Peca {
public:
  char nome;
  Peca() : nome('p') { anota('p'); vivos++; }
  Peca(char c) : nome(c) { anota(c); vivos++; }
  ~Peca() { anota(nome - 32); vivos--; }   /* maiuscula ao morrer */
};

class Base {
public:
  Base() { anota('b'); }
  ~Base() { anota('B'); }
};

class Carro : public Base {
public:
  Peca motor;
  Peca roda;
  int ano;
  Carro() : roda('r'), ano(2026) { anota('c'); }
  Carro(int a) : motor('m'), roda('r'), ano(a) { anota('c'); }
  ~Carro() { anota('C'); }
};

/* sem construtor nem destrutor declarados: o cc escreve os dois */
class Caixa {
public:
  Peca a;
  Peca b;
  int n;
};

class Fora {
public:
  Caixa cx;
  Peca solta;
  Fora() : solta('s') {}
};

/* membro referencia */
class Olho {
public:
  int& alvo;
  const Peca& peca;
  Olho(int& a, const Peca& p) : alvo(a), peca(p) {}
  void soma(int v) { alvo += v; }
  char nome() const { return peca.nome; }
};

/* metodo const e nao const com o mesmo nome */
class Vetor {
public:
  int d[4];
  Vetor() { d[0] = 1; d[1] = 2; d[2] = 3; d[3] = 4; }
  int& at(int i) { return d[i]; }
  const int& at(int i) const { return d[i]; }
  int soma() const { return d[0] + d[1] + d[2] + d[3]; }
};

/* operator bool e operator int */
class Opc {
public:
  int v;
  Opc(int x) : v(x) {}
  explicit operator bool() const { return v != 0; }
};
class Num {
public:
  int v;
  Num(int x) : v(x) {}
  operator int() const { return v; }
};

#include "t_obj2.h"

static int wlen(const wchar_t* s) {
  int n = 0;
  while (s[n]) n++;
  return n;
}

int main(void) {
  /* objetos membro: ordem de construcao e destruicao */
  limpa();
  {
    Carro c;
    CHECK(0, strcmp(reg, "bprc"));
    CHECK(2026, c.ano);
    CHECK('p', c.motor.nome);
    CHECK('r', c.roda.nome);
    CHECK(2, vivos);
  }
  CHECK(0, strcmp(reg, "bprcCRPB"));
  CHECK(0, vivos);
  limpa();
  {
    Carro* c = new Carro(1999);
    CHECK(0, strcmp(reg, "bmrc"));
    CHECK(1999, c->ano);
    delete c;
    CHECK(0, strcmp(reg, "bmrcCRMB"));
  }
  limpa();
  {
    Caixa cx;
    cx.n = 3;
    CHECK(0, strcmp(reg, "pp"));
    CHECK(2, vivos);
  }
  CHECK(0, strcmp(reg, "ppPP"));
  limpa();
  {
    Fora f;
    CHECK(0, strcmp(reg, "pps"));
    CHECK('s', f.solta.nome);
    CHECK('p', f.cx.b.nome);
  }
  CHECK(0, strcmp(reg, "ppsSPP"));
  CHECK(0, vivos);

  /* membro referencia */
  {
    int alvo = 10;
    Peca p('k');
    Olho o(alvo, p);
    o.soma(5);
    o.alvo += 1;
    CHECK(16, alvo);
    CHECK('k', o.nome());
    CHECK('k', o.peca.nome);
  }

  /* const e nao const */
  {
    Vetor v;
    v.at(2) = 30;
    CHECK(30, v.d[2]);
    CHECK(37, v.soma());
    CHECK(4, v.at(3));
  }

  /* conversoes em condicao */
  {
    Opc sim(5);
    Opc nao(0);
    Num sete(7);
    int n = 0;
    if (sim) n += 1;
    if (nao) n += 10;
    if (!nao) n += 100;
    if (sim && !nao) n += 1000;
    CHECK(1101, n);
    CHECK(1, sim ? 1 : 2);
    CHECK(2, nao ? 1 : 2);
    n = 0;
    while (nao) n++;
    CHECK(0, n);
    if (sete) n = 1;
    CHECK(1, n);
  }

  /* L"..." */
  {
    const wchar_t* w = L"abc";
    wchar_t buf[] = L"xyz!";
    wchar_t c = L'q';
    CHECK(3, wlen(w));
    CHECK('b', w[1]);
    CHECK(2, sizeof(w[0]));
    CHECK(10, sizeof(buf));
    CHECK('!', buf[3]);
    CHECK(0, buf[4]);
    CHECK('q', c);
    CHECK(5, wlen(L"ab" L"cde"));
    CHECK(0xE9, L"\xe9"[0]);
  }

  testa_copia();

  if (fails) {
    printf("%d de %d falharam\n", fails, count);
    return 1;
  }
  printf("ok %d\n", count);
  return 0;
}
