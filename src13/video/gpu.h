/* gpu.h - Driver de placa de video (docs/GPU.md).
 * A primeira metade e o contrato com o DLL do driver (compilado a parte,
 * gcc -m64 + link64 /dll). A segunda e o que visual.c chama.
 *
 * Regra: sem driver ativo, o kernel nao gasta nada alem de gpu_drv (um
 * ponteiro) e dos testes listados na tabela de custo de docs/GPU.md. */
#pragma once
#include <stdint.h>

#define GPU_ABI 1

/* O que o kernel oferece ao driver. Nada de libc nem k_*: so isto. */
struct gpu_kapi {
  int abi;
  void (*log)(const char* s);
  void (*log_hex)(uint32_t v);
  uint32_t (*pci_read32)(uint32_t bus, uint32_t dev, uint32_t fun, uint32_t off);
  void (*pci_write32)(uint32_t bus, uint32_t dev, uint32_t fun, uint32_t off, uint32_t v);
  /* memoria com endereco fisico = virtual; align potencia de 2 (0 = 16) */
  void* (*alloc)(uint32_t bytes, uint32_t align);
  void (*free)(void* p);
  uint32_t (*ms)(void);   /* relogio em ms, para timeouts */
  /* Extensao (2026-11-17), so com ext == GPU_KAPI_EXT. O GPU_ABI continua 1:
   * os DLLs antigos nao olham estes campos, e um DLL novo num kernel antigo
   * ve ext != GPU_KAPI_EXT e passa sem eles. */
  uint32_t ext;
  /* Firmware da placa em X:\SODOS\FW\<nome> (X = unidade do SODOS.CFG, ou
   * D:). fw_size: bytes, <0 se nao ha. fw_read: bytes lidos (ate max). */
  int (*fw_size)(const char* nome);
  int (*fw_read)(const char* nome, void* buf, uint32_t max);
  /* Extensao 2 (2026-12-07), so com ext2 == GPU_KAPI_EXT2: grava o GPU.LOG
   * ja, no meio do init. Para passos que podem derrubar a maquina (o PC
   * reinicia sozinho e o log, so em RAM, se perdia). Um DLL num kernel sem
   * ela le ext2 depois do fim da tabela (so leitura) e nao acha a marca. */
  uint32_t ext2;
  void (*log_save)(void);
  /* Extensao 3 (2026-12-07), so com ext3 == GPU_KAPI_EXT3: mapeia o BAR da
   * placa acima de 512 GB na identidade, write-combining (o boot so mapeia
   * 64 MB do framebuffer). Devolve os bytes mapeados a partir de phys. */
  uint32_t ext3;
  uint64_t (*map_bar)(uint64_t phys, uint64_t size);
};
#define GPU_KAPI_EXT 0x44525746u    /* "FWRD" */
#define GPU_KAPI_EXT2 0x5653474Cu   /* "LGSV" */
#define GPU_KAPI_EXT3 0x52414D42u   /* "BMAR" */

/* Placa achada e quadro que o kernel ja usa. */
struct gpu_mode {
  uint32_t w, h;
  uint32_t pitch;          /* bytes por linha de back */
  void* back;              /* back buffer em RAM (gfx_back), 32 bpp */
  volatile uint8_t* fb;    /* framebuffer linear (LFB) */
  uint32_t fb_pitch;
  uint32_t pci_id;         /* vendor << 16 | device */
  uint32_t pci_bus, pci_dev, pci_fun;
};

struct gpu_rect { int32_t x, y, w, h; };

#define GPU_CAP_PRESENT  1u   /* apresenta o back buffer (obrigatorio) */
#define GPU_CAP_DAMAGE   2u   /* aceita so as areas alteradas */
#define GPU_CAP_CURSOR   4u   /* cursor por hardware */
#define GPU_CAP_FILL     8u   /* reservado: preenchimento na placa */
#define GPU_CAP_BLIT    16u   /* reservado: copia na placa */
#define GPU_CAP_TELAS   32u   /* duas telas: o campo telas existe (2026-11-18) */

/* Duas telas (docs/GPU.md, etapa M). CONSULTA: o driver diz quantas telas
 * tem e o tamanho da area estendida (w x h, a segunda comeca em x2) e onde
 * fica a imagem larga (fb, fb_pitch). ESTENDE: o driver passa a mostrar a
 * imagem larga (cada tela uma parte) e adota o modo m (back buffer largo).
 * UMA: volta a uma tela so (a segunda em espelho ou apagada), com o fb do
 * GOP; o kernel ja voltou o modo para o de antes e o entrega em m. */
#define GPU_TELAS_UMA 0
#define GPU_TELAS_CONSULTA 1
#define GPU_TELAS_ESTENDE 2
struct gpu_telas {
  uint32_t n;              /* telas ligadas */
  uint32_t w, h;           /* area estendida */
  uint32_t x2;             /* onde a segunda tela comeca */
  volatile uint8_t* fb;    /* imagem larga (CPU) */
  uint32_t fb_pitch;
};

struct gpu_drv {
  int abi;
  const char* name;
  uint32_t caps;
  /* 0 = ok. Qualquer outro valor: o kernel chama fini e descarrega. */
  int (*init)(const struct gpu_kapi* k, const struct gpu_mode* m);
  int (*selftest)(void);
  /* rects = 0 apresenta a tela inteira */
  int (*present)(const struct gpu_rect* rects, int n);
  void (*fini)(void);
  /* Opcionais. O WIN foi para o fundo (Ctrl+F1..F12): a placa devolve a tela
   * ao modo texto mas guarda o que reservou. resume volta com o modo novo.
   * Sem elas o kernel usa fini e, na volta, carrega de novo. */
  int (*suspend)(void);
  int (*resume)(const struct gpu_mode* m);
  /* Opcionais, com GPU_CAP_CURSOR: cursor desenhado pela placa por cima do
   * quadro. argb: w*h palavras 0xAARRGGBB (w, h <= 64); hot = ponta da seta. */
  int (*cursor_set)(const uint32_t* argb, int w, int h, int hot_x, int hot_y);
  int (*cursor_move)(int x, int y);
  /* So com GPU_CAP_TELAS (um DLL antigo nao tem este campo). 0 = ok. */
  int (*telas)(int op, struct gpu_telas* t, const struct gpu_mode* m);
  /* So com GPU_CAP_3D (2026-12-07; um DLL sem ela nao tem o campo): a placa
   * para os programas, pelo k_gpu (so.h). op GPU3D_*; pid = quem chamou. */
  int (*g3d)(int op, void* arg, uint32_t pid);
};

/* Etapa G1 (docs/GPU.md): BOs e IBs dos programas. As mesmas estruturas
 * estao no so.h (k_gpu); mude nos dois. Devolve >= 0 ok; -1 placa sem 3D
 * agora, -2 argumento, -3 sem lugar, -4 a placa nao andou. */
#define GPU_CAP_3D 64u
#define GPU3D_INFO 0      /* struct gpu3d_info */
#define GPU3D_VRAM 1      /* struct gpu3d: tam (bytes), flags -> va, cpu, id */
#define GPU3D_RAM 2       /* struct gpu3d: cpu, tam (paginas do programa) -> va, id */
#define GPU3D_SOLTA 3     /* struct gpu3d: id */
#define GPU3D_ENVIA 4     /* struct gpu3d: va do IB, tam em palavras -> seq */
#define GPU3D_FEITO 5     /* struct gpu3d: -> seq (ultimo fence que a placa escreveu) */
/* G2b: contexto = VMID 2..15 com tabela propria de 4 GB; o programa escolhe
 * o VA (como o amdgpu_bo_va_op do Linux). */
#define GPU3D_CTX 6       /* struct gpu3d: -> id (contexto) */
#define GPU3D_CTX_SOLTA 7 /* struct gpu3d: id (contexto) */
#define GPU3D_MAPEIA 8    /* struct gpu3d: ctx, id (BO), desloc, va, tam, flags LE/ESCREVE/EXEC */
#define GPU3D_DESMAPEIA 9 /* struct gpu3d: ctx, va, tam: tira os mapeamentos que cruzam a faixa */
/* G2c: o que o Mesa le da placa (amdgpu_query_gpu_info_init, query_info) */
#define GPU3D_REG 10      /* struct gpu3d_reg: le n registradores da lista do Linux */
#define GPU3D_PLACA 11    /* struct gpu3d_placa */
/* G2d: envio no formato do amdgpu_cs (o que o winsys do Mesa manda) */
#define GPU3D_ENVIA_CS 12 /* struct gpu3d_cs -> seq */
/* G4d, etapa J1 (docs/GPU.md): copia retangulos de um BO do programa (VRAM,
 * linear, 32 bits por pixel) para a tela, pela SDMA, e espera o fence. O
 * kernel usa no present do WIN (janela com superficie na VRAM); um programa
 * pode chamar direto pelo k_gpu (teste: o WIN redesenha por cima depois). */
#define GPU3D_COPIA_TELA 13 /* struct gpu3d_tela -> retangulos copiados */
#define GPU3D_TELA_MAX 16
/* J3: o que o Mesa precisa para importar um BO criado pelo programa (so os
 * do proprio pid): struct gpu3d com id -> tam, cpu (0 sem ponteiro), flags =
 * 1 VRAM, 2 RAM. */
#define GPU3D_BO_INFO 14
/* GPU3D_LE_BO (kernel, prtsc): um retangulo de um BO (VRAM) do pid vai para
 * dst (memoria do kernel, dst_pitch pixels por linha) pela SDMA, por uma area
 * de passagem na RAM. A janela da CPU na VRAM nao e cacheada (~1 us por
 * palavra: 2 s num quadro de 1080); assim leva milissegundos. -1: a SDMA nao
 * escreve na RAM nesta placa (o autoteste da primeira vez falhou) ou parada. */
#define GPU3D_LE_BO 15
struct gpu3d_le {
  int32_t id;              /* BO (VRAM) do programa */
  uint32_t pitch, alt;     /* pixels por linha e linhas do BO */
  int32_t sx, sy, w, h;    /* retangulo no BO */
  uint32_t* dst;
  uint32_t dst_pitch;      /* pixels por linha em dst */
  uint32_t pad;
};
struct gpu3d_tela {
  int32_t id;              /* BO (VRAM) do programa */
  uint32_t pitch, alt;     /* pixels por linha e linhas do BO */
  uint32_t n;              /* retangulos em r */
  struct {
    int32_t sx, sy;        /* no BO */
    int32_t dx, dy;        /* na tela */
    int32_t w, h;
  } r[GPU3D_TELA_MAX];
};
#define GPU3D_IB_PREAMBULO 1u
#define GPU3D_FIM_PID 100 /* so o kernel: o programa pid acabou (arg = 0) */
#define GPU3D_CPU 1u      /* flags de GPU3D_VRAM: com ponteiro da CPU (sem o BAR inteiro, so 8 MB) */
#define GPU3D_SEM_VA 2u   /* GPU3D_VRAM/RAM: nao mapeia no VMID 1 (va = 0; so GPU3D_MAPEIA) */
#define GPU3D_LE 0x10u    /* GPU3D_MAPEIA; nenhum dos tres = os tres */
#define GPU3D_ESCREVE 0x20u
#define GPU3D_EXEC 0x40u
struct gpu3d {
  uint64_t va;            /* endereco na placa (VMID 1, ou do contexto) */
  uint64_t cpu;           /* endereco para a CPU; 0 = so a placa enxerga */
  uint64_t tam;
  uint32_t flags;
  int32_t id;
  uint32_t seq;
  uint32_t ctx;           /* GPU3D_MAPEIA/DESMAPEIA/ENVIA: contexto; 0 = VMID 1 */
  uint64_t desloc;        /* GPU3D_MAPEIA: deslocamento dentro do BO */
  uint32_t pad[2];
};
struct gpu3d_reg {
  uint32_t reg;           /* em palavras (como o amdgpu_read_mm_registers) */
  uint32_t n;             /* 1..64 */
  uint32_t se, sh;        /* 0xFFFFFFFF = todos (broadcast) */
  uint32_t v[64];
};
struct gpu3d_placa {
  uint32_t pci_id, pci_rev;      /* vendor << 16 | device; revisao do PCI */
  uint32_t rev_id, ext_rev;      /* PCIE_EFUSE4; Polaris 10: rev_id + 0x50 */
  uint32_t familia;              /* AMDGPU_FAMILY_VI = 130 */
  uint32_t n_se, sh_por_se, cu_max_por_sh, rb_por_se, tile_pipes;
  uint32_t cu_ativos, cu_ao_mask;
  uint32_t cu_bitmap[4];         /* por SE (um SH por SE) */
  uint32_t rb_mascara, n_rb;
  uint32_t gb_addr_config, mc_arb_ramcfg;
  uint32_t vram_mb, vram_cpu_mb;
  uint32_t ce_ram, hw_ctx;
  uint32_t fw_ver[4], fw_feat[4];  /* RLC, CE, PFP, ME (MEC: nao carregado, 0) */
  uint32_t constantes;           /* 1 = o init da G2c rodou (tiling etc.) */
  uint32_t pad[7];
};
struct gpu3d_cs {
  uint32_t ctx;           /* contexto (VMID); 0 = VMID 1 */
  uint32_t n_ib;          /* 1..4, na ordem */
  struct {
    uint64_t va;
    uint32_t palavras;
    uint32_t flags;       /* GPU3D_IB_PREAMBULO (so informativo: sempre roda) */
  } ib[4];
  int32_t fence_bo;       /* user fence: BO onde a placa escreve o seq em 64 bits; 0 = sem */
  uint32_t pad0;
  uint64_t fence_desloc;  /* bytes, alinhado em 8 */
  uint32_t seq;           /* devolvido */
  uint32_t pad[3];
};
struct gpu3d_info {
  uint32_t versao;        /* 1 */
  uint32_t vram_mb;
  uint64_t va_ini, va_fim;
  uint64_t vram_livre;    /* bytes, VRAM so da placa */
  uint64_t vis_livre;     /* bytes, VRAM que a CPU enxerga */
  uint32_t seq_enviado, seq_feito;
  uint32_t bos;
  uint32_t vram_cpu_mb;   /* VRAM que a CPU enxerga (BAR0 mapeado), a partir do 0 */
  uint32_t ctx_livres;    /* contextos (VMIDs) livres; 0 sem o BAR inteiro */
  uint32_t pad[5];
};

/* Unico simbolo que o DLL exporta. */
typedef const struct gpu_drv* (*gpu_driver_fn)(void);
#define GPU_DRIVER_SYM "gpu_driver"

/* ---------- lado do kernel (gpu.c) ---------- */

/* Driver ativo; 0 = a CPU desenha tudo (o caminho de sempre). */
extern const struct gpu_drv* gpu_drv;

/* Uma linha do VIDEO.CFG que comeca com "gpu" (gpu=0, gpudrv=X.DLL).
 * line = 0 volta ao padrao (chamado no inicio da leitura do arquivo). */
void gpu_cfg_line(const char* line, int n);
/* 1 se vale tentar um driver: placa na tabela (ou gpudrv=) e gpu=0 ausente.
 * Roda so na troca de modo. */
int gpu_wanted(void);
/* Carrega, inicia e testa o driver. 0 = ativo. Falhou: tudo liberado. */
int gpu_start(const struct gpu_mode* m);
/* Desliga e descarrega o driver (fim do WIN, erro). Sem driver, nada. */
void gpu_stop(const char* why);
/* Fim do WIN: gpu_stop sem marcar falha. */
void gpu_close(void);
/* WIN para o fundo / volta. Sem driver, nada. gpu_resume: 0 = ativo de novo;
 * outro valor: o driver foi descarregado e o quadro volta a CPU. */
void gpu_suspend(void);
/* Tela de crash: placa no layout do GOP, sem log nem disco. */
void gpu_crash_text(void);
int gpu_resume(const struct gpu_mode* m);
/* 1 se ha driver carregado, parado com o WIN ao fundo. */
int gpu_suspended(void);
/* Apresenta o back buffer. rects = 0 (ou n = 0): a tela inteira; senao so
 * essas areas (ja recortadas na tela). 0 = ok; outro valor: o driver ja foi
 * desligado e quem chamou tem que mostrar o quadro pela CPU. */
int gpu_present(const struct gpu_rect* rects, int n);
/* 1 = a placa desenha o cursor: o kernel nao o poe no quadro e so manda a
 * posicao. Volta a 0 quando o driver para. */
extern int gpu_hwcur;
/* Entrega a imagem do cursor; liga gpu_hwcur se o driver aceitar. */
void gpu_cursor_set(const uint32_t* argb, int w, int h, int hot_x, int hot_y);
/* 0 = ok; outro valor: o driver caiu e o quadro volta a CPU. */
int gpu_cursor_move(int x, int y);
/* Placa de video no PCI (vendor << 16 | device), seguindo as pontes; 0 se
 * nao achou. Nome dela no SODOS.CFG (nome=), ou 0. */
uint32_t gpu_find_display(void);
const char* gpu_card_name(void);
/* telas= do [video] do SODOS.CFG: 1 = estendida, 0 = espelho (o padrao). */
int gpu_telas_cfg(void);
int gpu_areas_juntas(void);   /* areas=juntas no [video] do SODOS.CFG */
/* Repassa ao driver ativo (GPU_TELAS_*); -1 se ele nao tem duas telas.
 * Se o driver falhar, ele e desligado e o quadro volta a CPU. */
int gpu_telas(int op, struct gpu_telas* t, const struct gpu_mode* m);
/* k_gpu: repassa ao driver ativo (GPU3D_*); -1 sem driver com GPU_CAP_3D. */
int gpu_3d(int op, void* arg, uint32_t pid);
/* Fim do programa pid (exec_release, antes de soltar a memoria dele): o
 * driver desmapeia os BOs dele. Sem driver, nada. */
void gpu_pid_gone(uint32_t pid);
/* Para o TOP (k_vram): nome do driver ativo e KB que ele reservou. */
const char* gpu_name(void);
uint32_t gpu_mem_kb(void);
