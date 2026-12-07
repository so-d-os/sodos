# C++ no cc: caminho até compilar o Notepad++

O objetivo é compilar o Notepad++ dentro do SODOS com o `cc`, sem gcc. Os fontes
estão em `develop/npp` (fora do git do SODOS, veja o fim deste arquivo). Este
documento diz quanto C++ o Notepad++ usa, o que o `cc` já aceita e as etapas
que faltam.

## O que o Notepad++ 8.9.9.1 usa

| Parte | Linhas | Arquivos |
|---|---|---|
| `PowerEditor/src` (o programa) | 186.700 | 288 |
| `scintilla/src` + `win32` (o editor) | 49.400 | 88 |
| `lexilla` (realce de sintaxe) | 78.200 | 158 |
| `boostregex` (busca com regex) | 41.600 | 184 |

Contagem nos fontes do programa, do Scintilla e do Lexilla (sem o Boost):

| Recurso | Usos | | Recurso | Usos |
|---|---|---|---|---|
| `std::` | 5.005 | | `template <` | 184 |
| casts nomeados | 4.772 | | `unique_ptr` | 184 |
| `noexcept` | 2.509 | | `try` / `throw` | 150 / 160 |
| `wstring` | 2.479 | | lambdas | 108 |
| `override` | 1.243 | | `enum class` | 79 |
| `auto` | 1.227 | | `std::thread`, `mutex`, `atomic` | 48 |
| `constexpr` | 1.112 | | `std::regex` | 22 |
| `operator` | 491 | | `std::filesystem` | 18 |
| `virtual` | 428 | | `dynamic_cast` | 11 |
| `for (x : lista)` | 413 | | | |

Headers padrão mais incluídos: `string` (240 vezes), `string_view` (173),
`vector` (127), `algorithm` (86), `memory` (65), `map` (62), `stdexcept` (59),
`functional` (28), `optional` (27). Do Windows: `windows.h` (130), `commctrl.h`
(28), `shlwapi.h` (23), e Direct2D/DirectWrite no Scintilla (dá para desligar:
ele também desenha por GDI).

## Etapas

| # | Etapa | Estado |
|---|---|---|
| 1 | Sobrecarga de função, método e construtor; valor padrão de parâmetro; lista de inicialização do construtor (`: Base(a), campo(b)`); `virtual`, virtual puro, `override`, `final`, destrutor virtual; `Base::metodo()`; `const` e `noexcept` depois dos parâmetros; `explicit` | feito (06/12/2026) |
| 2a | `struct` com método; membro `static` (função e variável); `operator` (binários, unários, `=`, `+=`..., `[]`, `()`, `->`, `++`/`--`); `enum class` e `Enum::NOME`; `using` (apelido, `using namespace`, `using a::b`); `auto`; `for (x : v)`; `static_cast`/`reinterpret_cast`/`const_cast` e `int(x)`; `constexpr`; namespace aninhado e anônimo; `extern "C"` com `__cplusplus`; `T&` de retorno, `const T&` com valor temporário, `T&&`; `Classe(args)` temporário; `T x = valor`; `true`/`false`/`wchar_t` embutidos; `friend` (ignorado) | feito (06/12/2026) |
| 2b | Objeto e referência como membro (construtor e destrutor implícitos, na ordem certa); construtor de cópia e `operator=` implícitos; objeto por valor em parâmetro e retorno, com cópia; destrutor de temporário no fim da expressão; conversão pelo construtor (`f("abc")` com `f(const Str&)`) e por `operator tipo()`; `f()` e `f() const` como duas funções; `L"..."` e `L'x'` | feito (06/12/2026) |
| 2c | O que falta sem template: herança múltipla, campo de bits, `const` no tipo (sobrecarga por `const` do argumento), `dynamic_cast`/`typeid`, objeto global com construtor, array de objetos, escopo próprio para tipos de dentro da classe | a fazer |
| 3a | Templates de classe (parâmetros de tipo e de valor, valor padrão, membros definidos fora, `static`, herança de instância, `Classe<T>::Tipo`, `typename T::tipo`) e de função (dedução pelos argumentos, `f<int>(x)`); corpos de método só compilados se usados; `>>` fechando dois templates | feito (06/12/2026) |
| 3b | Especialização completa e parcial de classe (`X<const T>`, `X<T*>`, `X<T, T>`, `X<true, T>`), apelido de template (`template <...> using`), `decltype`, `inline namespace`, `#include_next`; `const` no tipo (sobrecarga `f(char*)`/`f(const char*)`, `T&`/`const T&`/`T&&`); `char`, `signed char`, `wchar_t`, `char16_t`, `char32_t` e `long double` como tipos distintos | feito (06/12/2026) |
| 3c | Templates dentro de classe (apelido, classe aninhada, função `static`, método e construtor); parâmetros variádicos de tipo (`class... Ts`, `X<Ts...>`, `sizeof...`); template como parâmetro; SFINAE (tentativa de instanciar que falha só descarta o candidato); casamento de especialização em duas fases (`decltype` e `X<T>::tipo` no molde); perguntas de tipo (`__is_class`, `__is_base_of`, `__is_constructible`...); `__has_feature` e companhia no pré-processador; escopo próprio para o corpo da classe; objeto global com construtor; `new` de posição; `= default` / `= delete`; tipo de retorno no fim (`auto f() -> T`); `constexpr` avaliado para funções de um `return` só | feito (06/12/2026) |
| 3d | O que falta em templates: pacote de parâmetros de **função** (`Args&&... args`, `f(args...)`), operadores que são templates soltos (parte funciona), template de método não `static` chamado por `obj.f<T>()`, variável template, `constexpr` com argumentos | a fazer |
| 4 | Exceções (`try`/`catch`/`throw`), `dynamic_cast` e `typeid`, lambdas, `&&` e `std::move`, `initializer_list` | a fazer |
| 5 | Biblioteca padrão escrita para o cc: `string`, `wstring`, `string_view`, `vector`, `map`, `set`, `memory`, `algorithm`, `functional`, `optional`, `mutex`, `chrono`, `filesystem`, `regex` | a fazer |
| 6 | Windows: headers (`windows.h`, `commctrl.h`...), EXE que chama a `WINE.DLL` (ou saída em PE), e um compilador de recursos para os `.rc` (diálogos, menus e ícones do Notepad++) | a fazer |
| 7 | Compilar na ordem: Lexilla, Scintilla, PowerEditor | a fazer |

As etapas 3 e 5 são as grandes: quase tudo no Notepad++ passa por `std::`.
O Lexilla é o primeiro alvo de verdade, porque não depende do Windows.

## Como a etapa 1 funciona

- **Sobrecarga** só em fonte `.cpp`, `.cc` ou `.cxx` (`opt_cpp`). Num `.c`, dois
  protótipos do mesmo nome continuam sendo a mesma função. A primeira função
  declarada com um nome fica com o símbolo de sempre (`f`, `Classe_metodo`,
  `Classe__ctor`); as outras levam os parâmetros no símbolo (`f__Pc`,
  `Classe_metodo__ii`). Por isso todos os arquivos têm que ver as declarações
  na mesma ordem, o que o header comum garante. As letras são as do
  `sig_type` em `cc/parse.c`.
- O cc não guarda `const` no tipo: `f(char*)` e `f(const char*)` são a mesma função.
- A escolha (`resolve_overload`) soma uma nota por argumento (igual 5, promoção
  ou classe derivada 4, conversões 3 a 1) e fica com a maior; no empate, vale
  a declarada primeiro. Não há erro de ambiguidade.
- **Valor padrão**: o parâmetro guarda onde o valor começa no fonte e ele é
  lido de novo em cada chamada que o omite.
- **Virtual**: a primeira classe da cadeia com método virtual ganha o campo
  `__vptr`, depois da base (que continua no offset 0). A vtable é um vetor
  estático de ponteiros, criado em cada arquivo que compila um construtor da
  classe; virtual puro fica 0. O construtor grava o `__vptr` depois de chamar
  o da base, e o destrutor grava de novo no começo. Classe sem construtor, mas
  com vtable ou com base que tem construtor, ganha um construtor vazio
  (`static`, um por arquivo).
- Dentro de um método, o nome de um membro agora vem antes de um global de
  mesmo nome.

Teste: `c_compiler/tests/t_over.cpp` (49 verificações), no `make test`.

## Como a etapa 2a funciona

- **`struct`** num `.cpp` passa pelo mesmo caminho de `class` (tudo público) só
  quando tem base, método, construtor, `virtual`, `static` ou seção de acesso
  (`struct_is_class`). Struct de C puro continua no `struct_decl`, que conhece
  `packed` e `aligned`. Num `.cpp` o nome de struct, class e enum já é um tipo.
- **Membro `static`**: a função não recebe `this`; a variável é uma global
  `Classe_nome` (com valor na classe, uma cópia `static` por arquivo).
- **Operadores**: `a + b` vira a chamada de `operator_add` (método
  `Classe_operator_add` ou função solta), escolhida como qualquer sobrecarga;
  sem nenhuma que sirva, vale o operador comum. O parser só procura depois que
  o arquivo declarou algum `operator` (`have_ops`). `operator tipo()` é aceito
  na declaração, mas ainda não é chamado sozinho.
- **Referências**: `T& f()` devolve o endereço e a chamada vale `*f()`;
  `const T&` com um valor calculado guarda o valor numa variável escondida, que
  vive até o fim da função (não até o fim da expressão, como em C++).
- **Objeto por valor**: `Classe(args)`, `T x = valor`, parâmetro e retorno de
  classe copiam os bytes; o construtor de cópia só é chamado em `T x = outro`.
  Classe com destrutor ainda não passa por valor em parâmetro.
- **Tipos, enums e `static` de dentro de uma classe ou namespace** ficam no
  escopo global: `Classe::Tipo` e `ns::Tipo` só pulam o prefixo.
- **`for (x : v)`**: array, ou classe com `begin()`/`end()` devolvendo ponteiro
  ou um iterador com `operator!=`, `operator++` e `operator*`.
- **`auto`** lê o valor inicial duas vezes (uma para saber o tipo).

Testes: `tests/t_cpp2.cpp` (70 verificações) e `tests/t_ops.cpp` (56).

## Como a etapa 2b funciona

- **Objeto membro**: o construtor chama o da base, grava o `__vptr`, constrói
  os objetos membro que a lista de inicialização não citou (antes dos citados)
  e só então roda o corpo. O destrutor desfaz os membros do último para o
  primeiro e depois a base. Classe sem construtor ou destrutor declarado, mas
  com membro que tem, ganha um vazio. Uma `struct` com objeto membro passa
  pelo caminho de `class`.
- **Construtor de cópia implícito**: escrito pelo cc quando a base ou um
  membro tem o seu, ou quando há vtable. Ele copia os bytes, refaz a base e os
  membros e regrava o `__vptr` (copiar uma derivada para a base não leva a
  vtable da derivada). O `operator=` implícito atribui a base e cada campo.
  Os dois saem de um texto montado no `class_decl` e lido pelo parser.
- **Por valor**: quem chama copia o objeto para uma variável escondida e passa
  os bytes; a função chamada destrói o parâmetro no fim. No retorno,
  `return x` com `x` local sai sem cópia nem destrutor; o resto é copiado.
- **Temporários** com destrutor entram numa lista (`temps`) e são destruídos
  no fim da expressão completa (`end_full`): comando, valor inicial, condição,
  `return`. Criados dentro de `&&`, `||` ou `?:` levam uma marca de "foi
  criado". Um temporário usado para iniciar uma variável, passado por valor ou
  devolvido muda de dono em vez de ser copiado (`temp_moved`). Preso a uma
  referência (`const T& r = f();`), vive até o fim do bloco.
- **Conversões**: nota 1 na escolha da sobrecarga; uma só por argumento.
  `explicit` não é respeitado.
- O cc não sabe se um objeto é `const`: entre `f()` e `f() const` chama a não
  `const`.
- Faltam: objeto global com construtor (precisa de inicialização antes do
  `main`), array de objetos, `new T[n]` com construtor.

Teste: `tests/t_obj.cpp` com `tests/t_obj2.h` (105 verificações; a classe
`Str` do teste é dona de memória e conta os objetos vivos).

## Como a etapa 3a funciona

- `template <...>` no topo do arquivo só **guarda os tokens** da declaração
  (`template_decl`) e pula. Um uso com argumentos novos lê esses tokens de
  novo num escopo próprio, em que cada parâmetro é um typedef (tipo) ou uma
  constante (valor).
- **Classe**: `Vetor<int>` vira a classe `Vetor_Ti` (`tmpl_key`: `_T` + a
  letra do tipo, `_V` + o valor). A instância é feita na primeira vez que o
  nome aparece e fica guardada. Dentro dela, `Vetor` sozinho é a própria
  instância.
- **Métodos de instância são `static`** (uma cópia por arquivo) e o corpo só
  é compilado no fim do arquivo, se alguém chamou o método ou se ele está na
  vtable (`run_lazies`). Um método que não serve para aquele tipo não dá erro
  se não for usado, como em C++.
- **Membros definidos fora** (`template <...> void Vetor<T>::push(...)`) ficam
  presos ao template e são declarados em cada instância; por isso precisam
  aparecer antes do primeiro uso.
- **Função**: o nome fica pendente até a chamada (`inst_fn_call`). A dedução
  lê a assinatura com cada parâmetro valendo um tipo-marca e casa com os tipos
  dos argumentos (`unify`: `T`, `T*`, `T&`, `Classe<T>`). Uma função comum de
  mesmo nome que sirva tem a preferência.
- **Tipos de dentro da classe** (`typedef`, `using`, classe aninhada) agora
  ficam registrados na classe: `Vetor<int>::iterator` e `typename C::valor`
  acham o tipo certo de cada instância.
- A instanciação pode acontecer no meio de outra declaração ou de um corpo de
  função: o estado do parser é guardado e reposto (`st_enter`/`st_leave`), e o
  `parse_fn_body` pode ser chamado de dentro de outro.
- Em C++ `'a'` passou a ser `char` (em C continua `int`), para a sobrecarga e
  a dedução.

Teste: `tests/t_tmpl.cpp` (72 verificações).

## Bibliotecas baixadas (06/12/2026)

Em `develop/nppdeps`, fora do git do SODOS (clones parciais, só as pastas de headers):

| Pasta | O que é | Origem |
|---|---|---|
| `llvm/libcxx/include` | libc++ 11.1.0, a biblioteca padrão | `github.com/llvm/llvm-project`, tag `llvmorg-11.1.0` |
| `mingw/mingw-w64-headers` | headers do Windows (`windows.h`, `commctrl.h`...) | `github.com/mingw-w64/mingw-w64`, tag `v11.0.1` |
| `sodos/` | o que é nosso: configuração para o cc (`win/_mingw.h` gerado do `.in`) | no git |

```sh
cd /d/SOURCE/SODOS/develop/nppdeps
git clone --depth 1 --branch llvmorg-11.1.0 --filter=blob:none --sparse https://github.com/llvm/llvm-project.git llvm
git -C llvm sparse-checkout set libcxx/include libcxxabi/include
git clone --depth 1 --branch v11.0.1 --filter=blob:none --sparse https://github.com/mingw-w64/mingw-w64.git mingw
git -C mingw sparse-checkout set mingw-w64-headers
```

Primeira tentativa da libc++ com o cc (`-D__ELF__ -D__GNUC__=9 -D__LITTLE_ENDIAN__=1
-D_LIBCPP_HAS_NO_THREADS -D_LIBCPP_NO_EXCEPTIONS -D_LIBCPP_NO_RTTI`): o `<cstddef>`
já pediu, em sequência, `#include_next`, `inline namespace`, `decltype`,
`using ::nome` e especialização completa de classe (todos feitos), e parou em
`char` e `signed char` serem tipos diferentes. Nos 14 headers principais
(`type_traits`, `memory`, `vector`, `string`...; `type_traits` + `memory` +
`vector` + `string` + `algorithm` somam 23 mil linhas) aparecem: `constexpr`
1.454 vezes, `&&` 986, `__is_*`/`__has_*` embutidos do compilador 291,
`noexcept(expr)` 276, `enable_if` 230, parâmetros variádicos 211, alias de
template 170, `decltype` 152. Ou seja, a libc++ só compila quando o cc tiver
especialização parcial, `const` no tipo, variádicos, SFINAE, alias de template,
`constexpr` avaliado e os embutidos de tipo: as etapas 2c, 3b e 4 inteiras e
mais um tanto.

Segunda rodada (mesmo dia): com `const` no tipo, os tipos `char` distintos, a
especialização parcial e o apelido de template, o **`<cstddef>` compila**. O
`<type_traits>` anda até a linha 464 de 4.000 e pede template de método dentro
de classe. Como `const` funciona: num `.cpp` o `declspec` devolve uma cópia
marcada do tipo (`is_const`, com o tipo sem `const` em `origin`); as cópias de
uma struct ficam numa lista e o `sync_struct` as atualiza quando a classe fica
completa. A assinatura (`sig_type`) põe `K` antes de cada parte `const`, menos
no `const` de fora de um parâmetro. Em C nada muda.

Terceira rodada (mesmo dia): o cc passou a se apresentar à libc++ como
**clang** (`-D__clang__ -D__clang_major__=11`), que é para quem ela foi escrita:
assim ela usa as perguntas de tipo em vez dos caminhos de reserva. Com isso
**compilam e rodam certo** dois programas de teste que ficam em
`develop/nppdeps/sodos`:

- `t_traits.cpp`: 34 verificações com `<type_traits>` (`is_same`,
  `remove_const`, `add_pointer`, `is_convertible`, `is_base_of`, `decay`,
  `make_unsigned`, `conditional`, `enable_if`...);
- `t_utility.cpp`: `std::pair` (os construtores dela são templates com
  SFINAE), `make_pair`, `swap`, `move`, `forward` e a comparação de pares.

Os headers `<cstddef>`, `<type_traits>`, `<utility>`, `<limits>`,
`<initializer_list>`, `<cstring>`, `<cstdint>`, `<cstdlib>`, `<new>`,
`<exception>`, `<stdexcept>` e `<typeinfo>` passam pelo cc. Para tentar um
header: `sh develop/nppdeps/sodos/lx.sh vector`; para compilar e rodar um
programa: `sh develop/nppdeps/sodos/lr.sh arquivo.cpp` (com `CCX=-vsoft` na
frente, o cc mostra por que cada candidato de template foi descartado).

No caminho apareceu um erro antigo do pré-processador, já corrigido: uma macro
vazia no fim de uma linha fazia a diretiva da linha seguinte (`#ifndef`) não
ser reconhecida.

Quarta rodada (mesmo dia): as definições que apresentam o cc à libc++
passaram para `develop/nppdeps/sodos/cxx/__config`, que fica na frente do
`__config` dela e termina com `#include_next`; a linha de comando é só
`cc -I .../sodos/cxx -I .../llvm/libcxx/include arquivo.cpp`, e o teste do
`std::pair` foi compilado e rodado **dentro do SODOS** assim. Entraram no cc:
herança múltipla (bases extras como subobjetos com deslocamento; virtual só
na primeira base; teste `tests/t_mi.cpp`), templates de mesmo nome em
namespaces diferentes, `operator new`/`delete` declarados pelo usuário,
chamada de operador pelo nome (`operator==(x)`), `::nome`, `explicit` e
`mutable`, `if (T x = valor)`, `static_assert` em classe, `int x(valor)` e
`int x{valor}`, `extern template`, base e tipo herdado visíveis no corpo da
classe, e `'<'` de comparação dentro de lista de template.

Headers da libc++ que passam pelo cc: `cstddef`, `type_traits`, `utility`,
`limits`, `initializer_list`, `cstring`, `cstdint`, `cstdlib`, `new`,
`exception`, `stdexcept`, `typeinfo`, `iterator`, `algorithm`, `tuple`,
`memory`, `functional`, `vector`, `map`, `set`, `unordered_map`, `list`,
`deque`, `array`, `optional`, `string_view`. Passar pelo cc é só a leitura:
um template só é testado de verdade quando um programa o usa, como nos dois
testes acima. Faltam `string` (parou em `iterator_traits` de um iterador
embrulhado), `chrono`/`mutex` (`common_type`) e `sstream`/`iostream`.

O `windows.h` parou na configuração do alvo (`_mingw.h` quer `_WIN32` e
afins); falta montar as definições e ver o que os headers pedem do cc.

Quinta rodada (06/12, tarde): **primeiros fontes do Notepad++ compilando**.
O Notepad++ é C++17, então o cc ganhou `-std=c++14` e `-std=c++17` (mudam o
`__cplusplus`; sem a opção continua C++11). Com `-std=c++17` passam pelo cc
os 27 headers da lista acima e mais o `string`.

Programas que compilam, ligam e rodam certo com a libc++ (ficam em
`develop/nppdeps/sodos/progs`, com a saída esperada em `.out`;
`sh develop/nppdeps/sodos/progs.sh` roda todos): `std::string` (construir,
`+=`, `push_back`, `assign`, comparar com outra string e com `const char*`),
`std::string_view`, `std::vector` de `int` e de `string` (`push_back`,
`assign`), `std::unique_ptr` e `make_unique` (objeto e vetor), `std::sort`,
`lower_bound`, `std::end`, `std::map` com chave `int` ou `string`
(`operator[]`, `find`, iteradores, `for (auto& kv : m)`) e
`map<string, string, less<>>` com busca por `const char*`.

O que entrou no cc nessa rodada, com teste em `tests/t_cpp3.cpp` e
`tests/t_cpp4.cpp`:

- templates: pacotes de parâmetros de função (inclusive vazios), template de
  variável (`x_v<T>` como constante, ou objeto vazio com `{}`), método-template
  chamado num objeto (`obj.f(a)`, `obj.f<T>()`) concorrendo com o método comum
  de mesmo nome, argumentos escritos lidos para cada candidato (`get<0>` e
  `get<T>`), parâmetro que é template dentro do padrão de uma especialização
  (`F<Ts...>` casa com `X<a, b>`), dedução de pacotes e valores de dentro de
  `X<Ts...>`/`X<N>`, `T (&a)[N]`, `const T` sem carregar o `const`, pacote
  escrito na chamada (`f<A, B>()`), expansão de pacote na lista de bases do
  construtor, `typename X::tipo` inexistente como erro (é o que faz o SFINAE
  funcionar), `decltype(...)::tipo`, parâmetros visíveis no tipo de retorno
  escrito no fim;
- instanciação: `typedef X<A> nome;` dentro de uma classe não instancia `X<A>`
  na hora (a libc++ depende disso no `__tree`); o tipo é preenchido no primeiro
  uso (`want`). Cada instância de método-template e de construtor-template tem
  nome próprio (antes, duas com os mesmos parâmetros viravam a mesma função);
  as escolhas de template já feitas ficam guardadas (`call_memo`);
- classes: classe de dentro de instâncias diferentes com nome próprio
  (`link_name`: o `__rep` de `basic_string<char>` não é o de
  `basic_string<wchar_t>`), `using Base::Base;`, construtor delegante, chaves
  chamando o construtor (`T x{a, b}`, `T{}`, `new T{}`, `: campo{}`), `return
  {a, b};`, `f({a, b})`, `Agregado{a, b}`, `T v[N]{}`, método `constexpr` (não
  é mais tratado como `static`), `= default` fora da classe (construtor vazio e
  destrutor), `p->~T()`, `friend` com corpo (vira função comum), conversão por
  `operator Classe()` ao construir, valor padrão de parâmetro lido no escopo
  da classe, tipos de dentro de bases que não são a primeira, `Classe::Enum::valor`;
- operadores que são templates soltos ou de método (`string == "x"`,
  `a < b`, `a + b`), `operator()` template, `operator "" sufixo` (só a
  declaração);
- o resto: `if (inicio; cond)` e `switch (inicio; v)`, `if constexpr` (os dois
  lados são compilados), `namespace A::B {`, `60'000`, enum com nome como tipo
  próprio na sobrecarga, `nullptr_t` só aceita `nullptr`, rótulo seguido de
  declaração, `::new`, `new T[n]()`, `tipo()`, cast para referência usando a
  mesma memória;
- `try`/`catch`/`throw` **provisórios**: sem exceções de verdade, o bloco do
  `try` roda direto, os `catch` são pulados e `throw` chama `abort`;
- `friend`: a classe que declara algum deixa de conferir o acesso de fora (o
  cc não guarda quem é amigo);
- o `.OBJ` de um `.cpp` só leva o que é alcançado a partir do que o arquivo
  exporta (`prune_unused`): funções inline, métodos escritos na classe,
  instâncias de template e vtables que ninguém usa ficam de fora. Sem isso o
  link pedia símbolos da parte compilada da libc++, que não existe aqui.

Para depurar: `cc -vsoft` mostra as tentativas descartadas, o motivo de cada
candidato de template recusado com os tipos dos argumentos, as raízes da poda,
as funções sem corpo e quem as usa e, na VM, a pilha do cc no erro final
(`addr2line -f -e build/cc`).

Sexta rodada (06/12, fim da tarde), com teste em `tests/t_cpp5.cpp`:

- **lambdas**: `[capturas](parâmetros) -> tipo { corpo }` vira uma classe
  escrita pelo cc (`lambda_expr`): cada captura é um campo (cópia, referência,
  `[x = expr]`, `this`), o corpo é o `operator()`, e a expressão vale um objeto
  dessa classe. Dentro do corpo, `this` e os membros da classe de fora passam
  por um ponteiro guardado (`__this->`). Faltam: `auto` nos parâmetros
  (lambda genérica), lambda dentro de lambda capturando o que a de fora
  capturou, e conversão para ponteiro de função;
- **retorno `auto`** sem `-> tipo`: o tipo sai do primeiro `return` (`ty_auto`);
- vetor de objetos como membro (construtor e destrutor em cada elemento);
- **base com métodos virtuais que não é a primeira**: o subobjeto tem a sua
  vtable dentro da classe, com funções de ajuste (`__xthN`) que voltam ao
  começo do objeto e chamam o método da classe (`xbase_vtables`). `delete`
  por um ponteiro para a base extra ainda libera o endereço errado;
- agregado que é classe (só construtores implícitos): `T x{a, b}`,
  `return {a, b}`, `x = {a, b}`, `f({a, b})` rodam o construtor sem argumentos
  e depois dão valor a cada campo citado (`agg_class_init`);
- campo de bits num `.cpp`: a largura é lida e **ignorada** (o campo ocupa o
  tipo inteiro; o layout não é o dos outros compiladores);
- `dynamic_cast` **provisório**: vale como `static_cast`, sem conferir o tipo;
- objeto global com construtor dentro de namespace (cada um é iniciado numa
  função lida no namespace dele), classes de mesmo nome em namespaces
  diferentes (`ns_dup_find`; o namespace entra no nome dos símbolos, menos
  `std`), `Tipo Classe::Nome()` quando `Nome` também é um tipo,
  `if (Classe x = valor)`, `constexpr` local de classe, `f(...) = delete`,
  `(Base2*)derivada` ajustando o ponteiro;
- os corpos que o cc escreve (construtor de cópia, `operator=`, construtor e
  destrutor vazios) só são compilados se forem usados, como já era nos
  templates; `typedef`/traço de tipo avaliado no meio de uma conversão não
  fica mais gravado como falso (`conv_busy`).

**A parte compilada da libc++** (`llvm/libcxx/src`, baixada do mesmo LLVM
11.1.0): `sh develop/nppdeps/sodos/libcxx.sh` compila os `.cpp` com o cc e
junta em `develop/nppdeps/sodos/out/LIBCXX.LIB`; o `lr.sh` liga com ela
quando existe. Compilam `memory`, `exception`, `typeinfo`, `utility`,
`optional`, `vector`, `charconv` e `algorithm`; faltam `stdexcept`, `hash`,
`string` e `new` (este não é preciso: o `operator new` é nosso). Com isso
`std::shared_ptr`/`make_shared` ligam e rodam.

## Os fontes do Notepad++: até onde compila

`sh develop/nppdeps/sodos/trynpp.sh pasta...` tenta cada fonte com
`-std=c++17` e resume os erros. Em 06/12:

| Pasta | Compilam | Falta |
|---|---|---|
| `lexilla/lexlib` | 12 de 12 | |
| `lexilla/src` + `scintilla/src` | 34 de 34 | `Document.cxx` com `-DNO_CXX11_REGEX` |
| `lexilla/lexers` | 128 de 128 | |
| `scintilla/win32` | 7 de 7 | |
| `PowerEditor` (123 `.cpp`, 26 `.rc`) | poucos | ver "Windows e PowerEditor" abaixo |

Estado em 07/12 (`trynpp.sh`, com `-std=c++17`): 181 unidades compilam — tudo menos o `PowerEditor`.

### Windows e PowerEditor (07/12)

`#include <windows.h>` compila inteiro com os headers do mingw-w64
(`develop/nppdeps/mingw`). O que é do SODOS fica em `develop/nppdeps/sodos/win`,
na frente no caminho de include:

- `_mingw.h` (gerado do `_mingw.h.in`, com `__CRT_UUID_DECL`/`__uuidof` por
  especialização de classe) e `_sodos_win.h`, que ele inclui: o cc se apresenta
  como gcc 4.2, define `_WIN32` e `_X86_`, e **as convenções de chamada
  (`__stdcall`, `__cdecl`, `__declspec`) viram nada** — isso terá de ser
  decidido no link com o WINE;
- `vadefs.h` (o `va_list` do cc), `intrin.h` e `psdk_inc/intrin-impl.h` (sem o
  asm embutido; a família `Interlocked*` é só declarada), `memory.h`,
  `process.h`, e cópias dos `_mingw_*.h`, `corecrt.h`, `crtdefs.h`, `sec_api`.
  Os headers de C continuam sendo os do SODOS (o `crt/` do mingw não entra).
- `cxx/__config` esconde o `_WIN32` da libc++ (a biblioteca de C é a do SODOS).

Scripts: `tw.sh arquivo [n] [opções]` compila um fonte com esses caminhos;
`trynpp.sh` já os usa e aceita `PowerEditor/src` (cada pasta vira `-I`; o cc
aceita até 160). **Uma rodada por vez**: os headers de DirectX levam o cc a
mais de 1 GB e a VM tem 2 GB (duas rodadas juntas morrem com "Killed").

Entrou no cc por causa disso: `typedef enum {...} Nome;` como tipo próprio,
atribuição como lvalue (`(E&)(a |= b)`, `int& r = (x += y)`), `namespace A::B`
enxergando os nomes de `A`, `throw()` depois dos parâmetros, tipo de namespace
escondendo função global (`Scintilla::Rectangle` e `Rectangle()`), `::nome`
ignorando o membro da classe, `T x{};` global e `static constexpr T x{...}` na
classe, `constexpr` local que não é constante, `if (std::optional<T> x = f())`,
`Base<T>::campo` dentro de método, valores padrão da declaração quando o
construtor-template é definido fora (`shared_ptr<Derivada>` para
`shared_ptr<Base>`), `L"..."` como `const wchar_t[]`, `class De_fora::De_dentro {`,
tipos da segunda base no corpo da classe, BOM e `\uXXXX` no léxico,
`__sodos_typeof`.

O que a primeira passada no `PowerEditor` mostrou (ainda não compila quase nada):

1. **`<locale>`, `<sstream>`, `<fstream>`, `<filesystem>` da libc++** — incluídos
   pelo `Common.h`, que quase todo arquivo usa. O `<locale>` para em
   especialização explícita de template de função (`locale:807`). O uso real é
   pequeno (`std::locale::classic()`, `tolower(c, loc)`, meia dúzia de
   `stringstream`, um `ofstream`, três `filesystem::path`): avaliar headers
   reduzidos nossos em `sodos/cxx`, como foi feito com `atomic`/`mutex`.
2. **C++20**: o Notepad++ é compilado com `-std=c++20` (`requires`, `concept`,
   `std::same_as`, `starts_with`/`ends_with`, `consteval`). O cc só tem até
   `-std=c++17`.
3. Exceções de verdade (`try`/`catch`/`throw` em dezenas de pontos).
4. Pendências menores: `using F = auto (*)(...) -> T;`, `obj->Base::metodo()`,
   classe aninhada com o nome de uma global (`shared_ptr::__nat`) em
   construtor-template (só aparece no link).

### Segunda passada no PowerEditor (07/12, tarde)

Alvo: `MISC/Common/Common.cpp` (o `Common.h` entra em quase todo arquivo).
Para compilar um arquivo do PowerEditor com todas as pastas dele no include:

```sh
cd /d/SOURCE/SODOS/develop/npp/PowerEditor/src
W=""; for d in $(find . -type d); do W="$W -I $d"; done
WINC="$W" sh /d/SOURCE/SODOS/develop/nppdeps/sodos/tw.sh MISC/Common/Common.cpp 8
```

Entrou no cc, com teste em `tests/t_cpp9.cpp` (19 verificações):

- **especialização explícita de função-template** (`template <> float
  __do_strtod<float>(...)`): os tokens ficam guardados sem o `<args>`
  (`FnSpec`) e, quando a instância pedida tem a mesma chave, o `inst_fn` lê a
  especialização no lugar do template. Com isso o `<locale>` passa;
- **`static` local com valor calculado** (`static const auto& loc =
  std::locale::classic();`, `static T x(args)`): o que dá para calcular vira
  dado, como antes; o resto vira `if (!marca) { marca = 1; valor }` na
  primeira passada. O destrutor desses objetos não roda na saída, e não há
  trava entre threads;
- **lambda genérica** (`[](auto c)`, `const auto&`): cada `auto` dos
  parâmetros vira um parâmetro de template do `operator()`;
- **retorno `auto` de corpo adiado** (método de template, lambda genérica): o
  `build_call` compila o corpo na hora (`force_body`), porque quem chama
  precisa do tipo. Antes, `q.f(1.5)` com `auto f(T v) { return v * 2; }`
  devolvia lixo (o tipo ficava `int`);
- **valor padrão que cita os parâmetros do template** (`string(const
  _Allocator& __a = _Allocator())` no `<filesystem>`): a instância guarda o
  escopo dos argumentos (`Obj.tscope`) e o valor padrão é lido nele;
- `struct X final {` passa pelo caminho de classe;
- `#pragma once` compara o caminho normalizado (`./`, `dir/..`, barras e
  maiúsculas): `Common.h` chegava como `MISC/Common/Common.h` e
  `./MISC/Common/Common.h` e era lido duas vezes;
- `#include` não aceita mais uma **pasta**: no disco FAT, `-I MISC` com
  `#include <exception>` achava a pasta `MISC/Exception`.

Onde o `Common.cpp` para agora: `std::wstringstream` (linha 74). Os streams
da libc++ (`basic_istream`, `basic_ostream`) têm `basic_ios` como **base
virtual**, e o cc não tem herança virtual: `std::stringstream s;` dá "tipo
incompleto", e as definições de fora da classe (`ostream:299`) falham ao
instanciar. O PowerEditor usa `stringstream` em 6 arquivos, `ifstream`/
`ofstream` em 2, e o `pugixml` usa `basic_istream`/`basic_ostream` (este
desliga com `PUGIXML_NO_STL`).

Também apareceu: `Classe().metodo<T>()` (temporário seguido de
método-template com argumentos escritos) não é lido; a libc do SODOS não tem
`wmemcpy` (o `std::wstring` liga com ela).

Para o `progs.sh` comparar de verdade, falta o `llvm/libcxx/src` (para a
`LIBCXX.LIB`): sem ela `r1` e `sp` (`shared_ptr`) não ligam.

Compilar não é ligar: nenhum `.obj` do Notepad++ foi ligado ainda, e os
métodos virtuais de `exception`, `logic_error` etc. (a parte compilada da
libc++) ainda não existem.

## Os fontes do Notepad++

```sh
cd /d/SOURCE/SODOS/develop
git clone --depth 1 --branch v8.9.9.1 https://github.com/notepad-plus-plus/notepad-plus-plus.git npp
```

A pasta tem o `.git` do Notepad++ e está no `.gitignore` do SODOS, como o
`tree/` do NetSurf em `src13/vendor`. O que for escrito para o port (biblioteca
padrão, headers, scripts de build) deve ficar fora dela.
