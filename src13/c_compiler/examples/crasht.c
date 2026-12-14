/* crasht.c - provoca uma excecao de proposito, para testar o CRASH.LOG.
 *   CRASHT div   divisao por zero (#DE)
 *   CRASHT ud    instrucao invalida (#UD)
 *   CRASHT gp    endereco nao canonico (#GP)
 *   CRASHT pf    endereco acima do que o kernel mapeia (#PF)
 *   CRASHT int0  vetor 0 sem divisao (int $0): como a interrupcao no vetor 0
 *                do CRASH.LOG de 12/12/2026. O kernel ignora e o programa segue.
 *   CRASHT pic0  reinicializa o 8259 mestre com base 0: o IRQ0 (relogio)
 *                passa a chegar no vetor 0, como no Claude Setup de 12/12/2026.
 *   CRASHT pic0m o mesmo, mas deixa o IMR zerado (todos os IRQs livres), como
 *                no RODACLAUDE de 13/12/2026 (IRQ4 no vetor 4, #OF falso).
 *   CRASHT picA8 base 0xA8: o IRQ0 cai num vetor sem entrada no IDT (#GP).
 *   CRASHT int4  vetor 4 sem IRQ (int $4): #OF nao existe em 64 bits; segue.
 *   CRASHT int5  vetor 5 sem IRQ (int $5): BOUND nao existe em 64 bits; segue.
 *   CRASHT inta5 INTA torto: poll do 8259 (OCW3 0x0C) deixa o IRQ0 no ISR sem
 *                EOI e vem o vetor 5 (o Lenovo, build 483). Sem o EOI o relogio,
 *                o teclado e a rede param; rodar com 1 CPU (o 8259 so na CPU0).
 *   CRASHT inta2 o mesmo com o vetor 2 (o NMI do build 484 no Lenovo).
 *   CRASHT inta3 / inta13  o mesmo com o 3 (#BP, build 485) e o 13 (#GP, que
 *                viria sem codigo de erro: o isr_stubs.asm acerta o quadro).
 *   CRASHT null  chama um ponteiro de funcao NULL (#PF com RIP 0): o kernel
 *                encerra so o CRASHT (prog_null_jump) e o sistema segue. Com o
 *                isr_stubs.asm do build 486..490 o #PF saia como interrupcao
 *                e o sistema caia (14/12/2026).
 * O SODOS para (tela azul) e grava D:\CRASH.LOG (sem D:, na unidade deste
 * EXE ou no U:; o ramdisk Z: so em ultimo caso). */
#include <stdio.h>
#include <string.h>

/* ud2 ; ret */
static unsigned char code_ud[] = { 0x0F, 0x0B, 0xC3 };
/* mov rax, 0x8000000000000000 ; mov al, [rax] ; ret */
static unsigned char code_gp[] = { 0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0x80, 0x8A, 0x00, 0xC3 };
/* mov rax, 0x0000700000000000 ; mov al, [rax] ; ret */
static unsigned char code_pf[] = { 0x48, 0xB8, 0, 0, 0, 0, 0, 0x70, 0, 0, 0x8A, 0x00, 0xC3 };
/* int 0 ; ret */
static unsigned char code_int0[] = { 0xCD, 0x00, 0xC3 };
/* pushf; cli; in al,21h; mov cl,al; ICW1..ICW4 no 8259 mestre com base 0
 * (ICW2 = 0: o IRQ0 passa a chegar no vetor 0); mascara de volta; popf; ret */
static unsigned char code_pic0[] = {
  0x9C, 0xFA, 0xE4, 0x21, 0x88, 0xC1,
  0xB0, 0x11, 0xE6, 0x20,             /* ICW1 */
  0xB0, 0x00, 0xE6, 0x21,             /* ICW2: base 0 */
  0xB0, 0x04, 0xE6, 0x21,             /* ICW3: escravo na IRQ2 */
  0xB0, 0x01, 0xE6, 0x21,             /* ICW4: 8086 */
  0x88, 0xC8, 0xE6, 0x21,             /* mascara de antes */
  0x9D, 0xC3 };
/* igual, mas com o IMR 0 no fim (o ICW1 ja zera; ninguem devolve) */
static unsigned char code_pic0m[] = {
  0x9C, 0xFA, 0xE4, 0x21, 0x88, 0xC1,
  0xB0, 0x11, 0xE6, 0x20,
  0xB0, 0x00, 0xE6, 0x21,
  0xB0, 0x04, 0xE6, 0x21,
  0xB0, 0x01, 0xE6, 0x21,
  0xB0, 0x00, 0xE6, 0x21,             /* IMR 0 */
  0x9D, 0xC3 };
/* igual ao pic0, com base 0xA8: o IRQ0 cai num vetor sem entrada no IDT
 * (#GP err 0x543, o RODACLAUDE de 13/12/2026 no build 479) */
static unsigned char code_picA8[] = {
  0x9C, 0xFA, 0xE4, 0x21, 0x88, 0xC1,
  0xB0, 0x11, 0xE6, 0x20,
  0xB0, 0xA8, 0xE6, 0x21,             /* ICW2: base 0xA8 */
  0xB0, 0x04, 0xE6, 0x21,
  0xB0, 0x01, 0xE6, 0x21,
  0x88, 0xC8, 0xE6, 0x21,
  0x9D, 0xC3 };
/* int 4 ; ret */
static unsigned char code_int4[] = { 0xCD, 0x04, 0xC3 };
static unsigned char code_int5[] = { 0xCD, 0x05, 0xC3 };
/* cli; espera o IRR0 (OCW3 0x0A); poll (OCW3 0x0C) = INTA; sti; int 5; ret */
static unsigned char code_inta5[] = { 0xFA, 0xB0, 0x0A, 0xE6, 0x20, 0xE4, 0x20, 0xA8, 0x01, 0x74, 0xF6,
                                      0xB0, 0x0C, 0xE6, 0x20, 0xE4, 0x20, 0xFB, 0xCD, 0x05, 0xC3 };
static unsigned char code_inta3[] = { 0xFA, 0xB0, 0x0A, 0xE6, 0x20, 0xE4, 0x20, 0xA8, 0x01, 0x74, 0xF6,
                                      0xB0, 0x0C, 0xE6, 0x20, 0xE4, 0x20, 0xFB, 0xCD, 0x03, 0xC3 };
static unsigned char code_inta13[] = { 0xFA, 0xB0, 0x0A, 0xE6, 0x20, 0xE4, 0x20, 0xA8, 0x01, 0x74, 0xF6,
                                       0xB0, 0x0C, 0xE6, 0x20, 0xE4, 0x20, 0xFB, 0xCD, 0x0D, 0xC3 };
static unsigned char code_inta2[] = { 0xFA, 0xB0, 0x0A, 0xE6, 0x20, 0xE4, 0x20, 0xA8, 0x01, 0x74, 0xF6,
                                      0xB0, 0x0C, 0xE6, 0x20, 0xE4, 0x20, 0xFB, 0xCD, 0x02, 0xC3 };

static int fundo(int n, int z) {
  if (n > 0) return fundo(n - 1, z) + 1;
  return 100 / z;
}

int main(int argc, char** argv) {
  void (*fn)(void) = 0;
  if (argc < 2) {
    printf("uso: CRASHT div | ud | gp | pf | null | int0 | int4 | int5 | inta5 | inta2 | inta3 | inta13 | pic0 | pic0m | picA8\n");
    return 1;
  }
  if (!strcmp(argv[1], "null")) {
    void (*volatile nulo)(void) = 0;
    printf("CRASHT null: chamando NULL; so este programa deve ser encerrado\n");
    nulo();
    printf("nao houve excecao?\n");
    return 2;
  }
  if (!strcmp(argv[1], "int0")) {
    /* o RIP do quadro fica depois do int (no ret), como numa interrupcao */
    ((void (*)(void))code_int0)();
    printf("CRASHT int0: vetor 0 sem divisao ignorado, o sistema seguiu\n");
    return 0;
  }
  if (!strcmp(argv[1], "inta3") || !strcmp(argv[1], "inta13")) {
    if (argv[1][5]) ((void (*)(void))code_inta13)();
    else ((void (*)(void))code_inta3)();
    printf("CRASHT %s: IRQ0 preso no ISR + vetor de excecao; o relogio deve seguir\n", argv[1]);
    return 0;
  }
  if (!strcmp(argv[1], "inta2")) {
    ((void (*)(void))code_inta2)();
    printf("CRASHT inta2: IRQ0 preso no ISR + vetor 2; o relogio deve seguir (veja RELOGIO)\n");
    return 0;
  }
  if (!strcmp(argv[1], "inta5")) {
    ((void (*)(void))code_inta5)();
    printf("CRASHT inta5: IRQ0 preso no ISR + vetor 5; o relogio deve seguir (veja RELOGIO)\n");
    return 0;
  }
  if (!strcmp(argv[1], "int5")) {
    ((void (*)(void))code_int5)();
    printf("CRASHT int5: vetor 5 sem IRQ ignorado, o sistema seguiu\n");
    return 0;
  }
  if (!strcmp(argv[1], "int4")) {
    ((void (*)(void))code_int4)();
    printf("CRASHT int4: vetor 4 sem IRQ ignorado, o sistema seguiu\n");
    return 0;
  }
  if (!strcmp(argv[1], "picA8")) {
    ((void (*)(void))code_picA8)();
    printf("CRASHT picA8: 8259 mestre com base 0xA8; o IRQ0 cai num vetor sem IDT (veja RELOGIO)\n");
    return 0;
  }
  if (!strcmp(argv[1], "pic0m")) {
    ((void (*)(void))code_pic0m)();
    printf("CRASHT pic0m: 8259 mestre com base 0 e IMR 0 (veja RELOGIO e o serial)\n");
    return 0;
  }
  if (!strcmp(argv[1], "pic0")) {
    ((void (*)(void))code_pic0)();
    printf("CRASHT pic0: 8259 mestre com base 0; o IRQ0 vem no vetor 0 (veja RELOGIO)\n");
    return 0;
  }
  printf("CRASHT %s: o SODOS vai parar e gravar CRASH.LOG\n", argv[1]);
  if (!strcmp(argv[1], "div")) return fundo(3, argc - argc);
  if (!strcmp(argv[1], "ud")) fn = (void (*)(void))code_ud;
  if (!strcmp(argv[1], "gp")) fn = (void (*)(void))code_gp;
  if (!strcmp(argv[1], "pf")) fn = (void (*)(void))code_pf;
  if (!fn) {
    printf("tipo desconhecido: %s\n", argv[1]);
    return 1;
  }
  fn();
  printf("nao houve excecao?\n");
  return 2;
}
