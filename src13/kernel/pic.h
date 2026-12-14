/* pic.h - 8259 PIC: remap, EOI, máscaras */
#pragma once
#include <stdint.h>

void pic_remap(uint8_t offset1, uint8_t offset2);
void pic_send_eoi(uint8_t irq);
void pic_mask_all(void);
void pic_unmask(uint8_t irq);
void pic_mask_irq(uint8_t irq);
/* IRQs em servico (ISR dos dois 8259: mestre nos bits 0..7, escravo 8..15). */
uint16_t pic_in_service(void);
/* Mascaras atuais (IMR, mesmo layout). */
uint16_t pic_masks(void);
/* Mascaras que o kernel pediu (o IMR pode ter sido zerado por um ICW1 de fora). */
uint16_t pic_masks_wanted(void);
/* Refaz ICW1..ICW4 com as bases dadas e volta as mascaras que o kernel pediu. */
void pic_reinit(uint8_t offset1, uint8_t offset2);
/* 1 se rip e logo depois de um in/out do proprio pic.c (breakpoint da 0x21). */
int pic_io_rip(uint64_t rip);
