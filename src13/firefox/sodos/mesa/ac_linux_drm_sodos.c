/*
 * ac_linux_drm_sodos.c - o src/amd/common/ac_linux_drm.c do Mesa 25 sobre o
 * k_gpu do SODOS (etapa G2e, src13/docs/GPU.md). O build-mesa.sh copia este
 * arquivo por cima do ac_linux_drm.c quando o radeonsi entra no build.
 *
 * No Linux cada funcao vira um ioctl do amdgpu. Aqui:
 * - ac_drm_device (um fd aberto) = um contexto do k_gpu (KG_CTX: VMID e
 *   tabela de 4 GB proprios). Os "contextos" do cs_ctx_create2 sao so
 *   numeros dentro dele, como no Linux (o VM e do fd, nao do contexto).
 * - handle de BO ("kms") = id do k_gpu. VRAM: KG_VRAM sem VA (todo BO tem
 *   ponteiro da CPU: o BAR0 inteiro esta mapeado, G2a). GTT: memoria do
 *   proprio programa, alinhada, mapeada com KG_RAM.
 * - VA: o gerenciador da libdrm (amdgpu_vamgr.c, no programa), com a faixa
 *   de 1 MB a 4 GB; bo_va_op vira KG_MAPEIA / KG_DESMAPEIA.
 * - Envio: os chunks do amdgpu_cs viram um KG_ENVIA_CS (IBs + user fence).
 *   Lista de BOs e dependencias nao servem (tudo residente, uma fila so).
 * - Syncobjs: numeros de fence (o seq do envio que os sinaliza), numa
 *   tabela deste arquivo. Sem sync_file entre processos.
 * - Info: DEV_INFO, memoria, IPs e firmwares montados com o KG_PLACA (G2c)
 *   e com as constantes do Linux 6.12 para a Polaris 10 (gfx_v8_0.c,
 *   amdgpu_kms.c).
 *
 * Fora: fila de usuario (gfx11+), video (UVD/VCE), sensores, sparse (PRT),
 * importar/exportar BO entre processos.
 */
#include "ac_linux_drm.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <xf86drm.h>
#include <so.h>

/* 3.27 e o minimo do ac_query_gpu_info. Nao subir sem conferir o que o Mesa
 * liga por versao (ex.: >= 41 video caps, >= 48 ip_discovery_version). */
#define SODOS_DRM_MINOR 42
#define SODOS_VA_INI 0x00100000ull         /* G3_VA_INI do driver */
#define SODOS_VA_FIM 0x100000000ull        /* tabela de 4 GB por contexto */
#define SODOS_GTT_TOTAL (2ull << 30)       /* o que o Mesa ve de GTT: RAM do programa */
#define SODOS_MAX_BO 4096
#define SODOS_MAX_SYNCOBJ 4096

struct amdgpu_bo {                         /* o amdgpu_bo_handle da libdrm, aqui so nosso */
   struct ac_drm_device *dev;
   uint32_t id;                            /* handle do k_gpu = "kms handle" */
   uint64_t tam;
   uint64_t alinhamento;
   uint32_t heap;                          /* AMDGPU_GEM_DOMAIN_* */
   uint64_t flags;
   void *cpu;
   void *ram;                              /* GTT: bloco do malloc (0 = memoria do usuario) */
   struct amdgpu_bo_metadata meta;
   int importado;                          /* J3: BO do programa (k_gpu), o Mesa nao solta */
};

/* G4d, etapa J3 (docs/GPU.md): o programa cria um BO pelo k_gpu (KG_VRAM) e
 * o entrega ao GL como memory object (GL_EXT_memory_object_fd) com o "fd"
 * SODOS_FD_KGPU + id. Nao e um fd de verdade: o import so o traduz no id. O
 * Mesa fecha o fd depois (o close de um numero desses so devolve EBADF). */
#define SODOS_FD_KGPU 7000

struct ac_drm_device {
   int fd;
   unsigned ctx;                           /* KG_CTX */
   amdgpu_va_manager_handle vamgr;
   struct k_gpu_placa placa;
   uint32_t prox_ctx;
   uint32_t ultimo_seq;
   uint64_t vram_usado, gtt_usado;
};

static pthread_mutex_t trava = PTHREAD_MUTEX_INITIALIZER;
static struct amdgpu_bo *bos[SODOS_MAX_BO];   /* por id do k_gpu */

struct syncobj {
   int usado;
   int sinalizado;                         /* criado sinalizado ou sinalizado a mao */
   uint32_t seq;                           /* envio que o sinaliza; 0 = nenhum */
   uint64_t ponto;                         /* timeline: ultimo ponto */
};
static struct syncobj syncobjs[SODOS_MAX_SYNCOBJ];

/* ---------- auxiliares ---------- */

static uint32_t feito(void)
{
   struct k_gpu g;
   memset(&g, 0, sizeof(g));
   if (k_gpu(KG_FEITO, &g) < 0)
      return 0;
   return g.seq;
}

static int seq_passou(uint32_t seq)
{
   return (int)(feito() - seq) >= 0;
}

/* espera o seq ate abs_ns (CLOCK_MONOTONIC; INT64_MAX = sem limite); 0 = chegou */
static int espera_seq(uint32_t seq, int64_t abs_ns)
{
   struct timespec ts;
   for (;;) {
      if (seq_passou(seq))
         return 0;
      clock_gettime(CLOCK_MONOTONIC, &ts);
      if ((int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec >= abs_ns)
         return -ETIME;
      sched_yield();
   }
}

static int64_t agora_mais(uint64_t rel_ns)
{
   struct timespec ts;
   int64_t t;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   t = (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec;
   if (rel_ns >= (uint64_t)INT64_MAX - (uint64_t)t)
      return INT64_MAX;
   return t + (int64_t)rel_ns;
}

static struct amdgpu_bo *bo_de(uint32_t handle)
{
   return handle && handle < SODOS_MAX_BO ? bos[handle] : NULL;
}

static int le_regs(unsigned reg, unsigned n, unsigned se, uint32_t *v)
{
   struct k_gpu_reg r;
   int x;
   memset(&r, 0, sizeof(r));
   r.reg = reg;
   r.n = n;
   r.se = se;
   r.sh = 0xFFFFFFFFu;
   x = k_gpu(KG_REG, &r);
   if (x < 0)
      return -EINVAL;
   memcpy(v, r.v, n * 4);
   return 0;
}

/* a placa serve ao Mesa: AMDGFX com contextos e o BAR inteiro mapeado */
static int placa_3d(void)
{
   struct k_gpu_info in;
   memset(&in, 0, sizeof(in));
   return k_gpu(KG_INFO, &in) >= 0 && in.versao >= 4 && in.ctx_livres && in.vram_cpu_mb >= in.vram_mb;
}

/* ---------- aparelho ---------- */

int ac_drm_device_initialize(int fd, bool is_virtio, uint32_t *major_version,
                             uint32_t *minor_version, ac_drm_device **device_handle)
{
   struct k_gpu c;
   ac_drm_device *dev;
   if (is_virtio)
      return -ENODEV;
   if (!placa_3d())
      return -ENODEV;   /* sem AMDGFX com contextos e o BAR inteiro */
   dev = calloc(1, sizeof(*dev));
   if (!dev)
      return -ENOMEM;
   memset(&c, 0, sizeof(c));
   if (k_gpu(KG_CTX, &c) < 0 || k_gpu(KG_PLACA, &dev->placa) < 0) {
      if (c.id > 0)
         k_gpu(KG_CTX_SOLTA, &c);
      free(dev);
      return -ENODEV;
   }
   dev->ctx = (unsigned)c.id;
   dev->fd = fd;
   dev->prox_ctx = 1;
   dev->vamgr = amdgpu_va_manager_alloc();
   if (!dev->vamgr) {
      k_gpu(KG_CTX_SOLTA, &c);
      free(dev);
      return -ENOMEM;
   }
   amdgpu_va_manager_init(dev->vamgr, SODOS_VA_INI, SODOS_VA_FIM, 0, 0, 4096);
   *major_version = 3;
   *minor_version = SODOS_DRM_MINOR;
   *device_handle = dev;
   return 0;
}

uintptr_t ac_drm_device_get_cookie(ac_drm_device *dev)
{
   return (uintptr_t)dev;
}

void ac_drm_device_deinitialize(ac_drm_device *dev)
{
   struct k_gpu c;
   unsigned i;
   if (!dev)
      return;
   pthread_mutex_lock(&trava);
   for (i = 1; i < SODOS_MAX_BO; i++)
      if (bos[i] && bos[i]->dev == dev) {
         struct k_gpu s;
         memset(&s, 0, sizeof(s));
         s.id = (int)bos[i]->id;
         k_gpu(KG_SOLTA, &s);
         free(bos[i]->ram);
         free(bos[i]);
         bos[i] = NULL;
      }
   pthread_mutex_unlock(&trava);
   memset(&c, 0, sizeof(c));
   c.id = (int)dev->ctx;
   k_gpu(KG_CTX_SOLTA, &c);
   amdgpu_va_manager_deinit(dev->vamgr);
   free(dev->vamgr);
   free(dev);
}

int ac_drm_device_get_fd(ac_drm_device *dev)
{
   return dev->fd;
}

/* ---------- BOs ---------- */

int ac_drm_bo_alloc(ac_drm_device *dev, struct amdgpu_bo_alloc_request *req, ac_drm_bo *bo)
{
   struct amdgpu_bo *b;
   struct k_gpu g;
   uint64_t tam = (req->alloc_size + 4095u) & ~4095ull;
   uint64_t al = req->phys_alignment > 4096u ? req->phys_alignment : 4096u;
   int r;
   if (!tam)
      return -EINVAL;
   if (req->preferred_heap & ~(AMDGPU_GEM_DOMAIN_VRAM | AMDGPU_GEM_DOMAIN_GTT | AMDGPU_GEM_DOMAIN_CPU))
      return -EINVAL;   /* GDS, GWS, OA, doorbell: nao */
   b = calloc(1, sizeof(*b));
   if (!b)
      return -ENOMEM;
   memset(&g, 0, sizeof(g));
   if (req->preferred_heap & AMDGPU_GEM_DOMAIN_VRAM) {
      g.tam = tam;
      g.flags = KG_SEM_VA | KG_CPU;
      r = k_gpu(KG_VRAM, &g);
      if (r < 0 || !g.cpu) {
         free(b);
         return -ENOMEM;
      }
      b->cpu = (void *)(uintptr_t)g.cpu;
      if (req->flags & AMDGPU_GEM_CREATE_VRAM_CLEARED)
         memset(b->cpu, 0, tam);
      b->heap = AMDGPU_GEM_DOMAIN_VRAM;
   } else {
      /* GTT: RAM do programa, alinhada (o driver quer paginas inteiras) */
      char *raw = malloc(tam + al);
      if (!raw) {
         free(b);
         return -ENOMEM;
      }
      b->ram = raw;
      b->cpu = (void *)(((uintptr_t)raw + al - 1u) & ~(uintptr_t)(al - 1u));
      memset(b->cpu, 0, tam);   /* o GTT do Linux vem zerado */
      g.cpu = (uint64_t)(uintptr_t)b->cpu;
      g.tam = tam;
      g.flags = KG_SEM_VA;
      r = k_gpu(KG_RAM, &g);
      if (r < 0) {
         free(raw);
         free(b);
         return -ENOMEM;
      }
      b->heap = AMDGPU_GEM_DOMAIN_GTT;
   }
   b->dev = dev;
   b->id = (uint32_t)g.id;
   b->tam = tam;
   b->alinhamento = al;
   b->flags = req->flags;
   pthread_mutex_lock(&trava);
   if (b->id >= SODOS_MAX_BO || bos[b->id]) {
      pthread_mutex_unlock(&trava);
      k_gpu(KG_SOLTA, &g);
      free(b->ram);
      free(b);
      return -ENOMEM;
   }
   bos[b->id] = b;
   if (b->heap == AMDGPU_GEM_DOMAIN_VRAM)
      dev->vram_usado += tam;
   else
      dev->gtt_usado += tam;
   pthread_mutex_unlock(&trava);
   bo->abo = b;
   return 0;
}

int ac_drm_create_bo_from_user_mem(ac_drm_device *dev, void *cpu, uint64_t size, ac_drm_bo *bo)
{
   struct amdgpu_bo *b;
   struct k_gpu g;
   if (!cpu || ((uintptr_t)cpu & 4095u) || !size)
      return -EINVAL;
   b = calloc(1, sizeof(*b));
   if (!b)
      return -ENOMEM;
   memset(&g, 0, sizeof(g));
   g.cpu = (uint64_t)(uintptr_t)cpu;
   g.tam = (size + 4095u) & ~4095ull;
   g.flags = KG_SEM_VA;
   if (k_gpu(KG_RAM, &g) < 0) {
      free(b);
      return -EINVAL;
   }
   b->dev = dev;
   b->id = (uint32_t)g.id;
   b->tam = g.tam;
   b->alinhamento = 4096;
   b->heap = AMDGPU_GEM_DOMAIN_GTT;
   b->cpu = cpu;
   pthread_mutex_lock(&trava);
   if (b->id >= SODOS_MAX_BO || bos[b->id]) {
      pthread_mutex_unlock(&trava);
      k_gpu(KG_SOLTA, &g);
      free(b);
      return -ENOMEM;
   }
   bos[b->id] = b;
   pthread_mutex_unlock(&trava);
   bo->abo = b;
   return 0;
}

int ac_drm_bo_free(ac_drm_device *dev, ac_drm_bo bo)
{
   struct amdgpu_bo *b = bo.abo;
   struct k_gpu g;
   if (!b)
      return -EINVAL;
   memset(&g, 0, sizeof(g));
   g.id = (int)b->id;
   if (!b->importado)
      k_gpu(KG_SOLTA, &g);   /* tira tambem os mapeamentos dele */
   pthread_mutex_lock(&trava);
   if (b->id < SODOS_MAX_BO && bos[b->id] == b)
      bos[b->id] = NULL;
   if (b->importado)
      ;                      /* o dono e o programa: nao entrou na conta */
   else if (b->heap == AMDGPU_GEM_DOMAIN_VRAM)
      dev->vram_usado -= b->tam;
   else if (b->ram)
      dev->gtt_usado -= b->tam;
   pthread_mutex_unlock(&trava);
   free(b->ram);
   free(b);
   return 0;
}

int ac_drm_bo_cpu_map(ac_drm_device *dev, ac_drm_bo bo, void **cpu)
{
   (void)dev;
   if (!bo.abo || !bo.abo->cpu)
      return -EINVAL;
   *cpu = bo.abo->cpu;
   return 0;
}

int ac_drm_bo_cpu_unmap(ac_drm_device *dev, ac_drm_bo bo)
{
   (void)dev;
   (void)bo;
   return 0;
}

int ac_drm_bo_export(ac_drm_device *dev, ac_drm_bo bo, enum amdgpu_bo_handle_type type,
                     uint32_t *shared_handle)
{
   (void)dev;
   if (!bo.abo)
      return -EINVAL;
   if (type != amdgpu_bo_handle_type_kms && type != amdgpu_bo_handle_type_kms_noimport)
      return -EINVAL;   /* flink e dma-buf: so dentro do processo, por ora */
   *shared_handle = bo.abo->id;
   return 0;
}

int ac_drm_bo_import(ac_drm_device *dev, enum amdgpu_bo_handle_type type, uint32_t shared_handle,
                     struct ac_drm_bo_import_result *output)
{
   struct amdgpu_bo *b;
   if (type == amdgpu_bo_handle_type_dma_buf_fd && shared_handle >= SODOS_FD_KGPU &&
       shared_handle < SODOS_FD_KGPU + SODOS_MAX_BO) {
      /* J3: BO do programa pelo id do k_gpu */
      uint32_t id = shared_handle - SODOS_FD_KGPU;
      struct k_gpu g;
      pthread_mutex_lock(&trava);
      b = bo_de(id);
      pthread_mutex_unlock(&trava);
      if (b) {
         output->bo.abo = b;
         output->alloc_size = b->tam;
         return 0;
      }
      memset(&g, 0, sizeof(g));
      g.id = (int)id;
      if (k_gpu(KG_BO_INFO, &g) < 0 || !g.tam)
         return -EINVAL;
      b = calloc(1, sizeof(*b));
      if (!b)
         return -ENOMEM;
      b->dev = dev;
      b->id = id;
      b->tam = g.tam;
      b->alinhamento = 4096;
      b->heap = g.flags == 2u ? AMDGPU_GEM_DOMAIN_GTT : AMDGPU_GEM_DOMAIN_VRAM;
      b->cpu = (void *)(uintptr_t)g.cpu;
      b->importado = 1;
      pthread_mutex_lock(&trava);
      if (bos[id]) {
         pthread_mutex_unlock(&trava);
         free(b);
         return -EBUSY;
      }
      bos[id] = b;
      pthread_mutex_unlock(&trava);
      output->bo.abo = b;
      output->alloc_size = b->tam;
      return 0;
   }
   (void)dev;
   if (type != amdgpu_bo_handle_type_kms)
      return -EINVAL;
   pthread_mutex_lock(&trava);
   b = bo_de(shared_handle);
   pthread_mutex_unlock(&trava);
   if (!b)
      return -EINVAL;
   output->bo.abo = b;
   output->alloc_size = b->tam;
   return 0;
}

int ac_drm_bo_set_metadata(ac_drm_device *dev, uint32_t bo_handle, struct amdgpu_bo_metadata *info)
{
   struct amdgpu_bo *b;
   (void)dev;
   if (info->size_metadata > sizeof(info->umd_metadata))
      return -EINVAL;
   pthread_mutex_lock(&trava);
   b = bo_de(bo_handle);
   if (b)
      b->meta = *info;
   pthread_mutex_unlock(&trava);
   return b ? 0 : -EINVAL;
}

int ac_drm_bo_query_info(ac_drm_device *dev, uint32_t bo_handle, struct amdgpu_bo_info *info)
{
   struct amdgpu_bo *b;
   (void)dev;
   pthread_mutex_lock(&trava);
   b = bo_de(bo_handle);
   if (b) {
      memset(info, 0, sizeof(*info));
      info->alloc_size = b->tam;
      info->phys_alignment = b->alinhamento;
      info->preferred_heap = b->heap;
      info->alloc_flags = b->flags;
      info->metadata = b->meta;
   }
   pthread_mutex_unlock(&trava);
   return b ? 0 : -EINVAL;
}

/* Sem cerca por BO: espera tudo o que este aparelho ja mandou. */
int ac_drm_bo_wait_for_idle(ac_drm_device *dev, ac_drm_bo bo, uint64_t timeout_ns, bool *busy)
{
   (void)bo;
   if (!timeout_ns) {
      *busy = !seq_passou(dev->ultimo_seq);
      return 0;
   }
   *busy = espera_seq(dev->ultimo_seq, agora_mais(timeout_ns)) != 0;
   return 0;
}

/* ---------- VA ---------- */

static int va_op(ac_drm_device *dev, uint32_t bo_handle, uint64_t offset, uint64_t size,
                 uint64_t addr, uint64_t flags, uint32_t ops)
{
   struct k_gpu g;
   int r;
   if (ops != AMDGPU_VA_OP_MAP && ops != AMDGPU_VA_OP_UNMAP && ops != AMDGPU_VA_OP_REPLACE &&
       ops != AMDGPU_VA_OP_CLEAR)
      return -EINVAL;
   if (flags & AMDGPU_VM_PAGE_PRT)
      return -EINVAL;   /* texturas esparsas: nao */
   memset(&g, 0, sizeof(g));
   g.ctx = dev->ctx;
   if (ops != AMDGPU_VA_OP_MAP) {
      g.va = addr;
      g.tam = size;
      r = k_gpu(KG_DESMAPEIA, &g);
      if (r < 0)
         return -EINVAL;
      if (ops == AMDGPU_VA_OP_UNMAP || ops == AMDGPU_VA_OP_CLEAR)
         return 0;
   }
   memset(&g, 0, sizeof(g));
   g.ctx = dev->ctx;
   g.id = (int)bo_handle;
   g.desloc = offset;
   g.va = addr;
   g.tam = size;
   if (flags & AMDGPU_VM_PAGE_READABLE)
      g.flags |= KG_LE;
   if (flags & AMDGPU_VM_PAGE_WRITEABLE)
      g.flags |= KG_ESCREVE;
   if (flags & AMDGPU_VM_PAGE_EXECUTABLE)
      g.flags |= KG_EXEC;
   return k_gpu(KG_MAPEIA, &g) < 0 ? -EINVAL : 0;
}

int ac_drm_bo_va_op(ac_drm_device *dev, uint32_t bo_handle, uint64_t offset, uint64_t size,
                    uint64_t addr, uint64_t flags, uint32_t ops)
{
   (void)flags;
   size = (size + 4095u) & ~4095ull;
   return va_op(dev, bo_handle, offset, size, addr,
                AMDGPU_VM_PAGE_READABLE | AMDGPU_VM_PAGE_WRITEABLE | AMDGPU_VM_PAGE_EXECUTABLE, ops);
}

int ac_drm_bo_va_op_raw(ac_drm_device *dev, uint32_t bo_handle, uint64_t offset, uint64_t size,
                        uint64_t addr, uint64_t flags, uint32_t ops)
{
   return va_op(dev, bo_handle, offset, size, addr, flags, ops);
}

int ac_drm_bo_va_op_raw2(ac_drm_device *dev, uint32_t bo_handle, uint64_t offset, uint64_t size,
                         uint64_t addr, uint64_t flags, uint32_t ops,
                         uint32_t vm_timeline_syncobj_out, uint64_t vm_timeline_point,
                         uint64_t input_fence_syncobj_handles, uint32_t num_syncobj_handles)
{
   int r = va_op(dev, bo_handle, offset, size, addr, flags, ops);
   (void)input_fence_syncobj_handles;
   (void)num_syncobj_handles;
   /* o mapeamento e na hora: o syncobj de saida ja fica sinalizado */
   if (!r && vm_timeline_syncobj_out && vm_timeline_syncobj_out < SODOS_MAX_SYNCOBJ) {
      pthread_mutex_lock(&trava);
      syncobjs[vm_timeline_syncobj_out].sinalizado = 1;
      syncobjs[vm_timeline_syncobj_out].ponto = vm_timeline_point;
      pthread_mutex_unlock(&trava);
   }
   return r;
}

int ac_drm_va_range_alloc(ac_drm_device *dev, enum amdgpu_gpu_va_range va_range_type, uint64_t size,
                          uint64_t va_base_alignment, uint64_t va_base_required,
                          uint64_t *va_base_allocated, amdgpu_va_handle *va_range_handle,
                          uint64_t flags)
{
   return amdgpu_va_range_alloc2(dev->vamgr, va_range_type, size, va_base_alignment,
                                 va_base_required, va_base_allocated, va_range_handle, flags);
}

int ac_drm_va_range_free(amdgpu_va_handle va_range_handle)
{
   return amdgpu_va_range_free(va_range_handle);
}

/* ---------- contextos e envio ---------- */

int ac_drm_cs_ctx_create2(ac_drm_device *dev, uint32_t priority, uint32_t *ctx_id)
{
   (void)priority;
   pthread_mutex_lock(&trava);
   *ctx_id = dev->prox_ctx++;
   pthread_mutex_unlock(&trava);
   return 0;
}

int ac_drm_cs_ctx_free(ac_drm_device *dev, uint32_t ctx_id)
{
   (void)dev;
   (void)ctx_id;
   return 0;
}

int ac_drm_cs_ctx_stable_pstate(ac_drm_device *dev, uint32_t ctx_id, uint32_t op, uint32_t flags,
                                uint32_t *out_flags)
{
   (void)dev;
   (void)ctx_id;
   (void)op;
   (void)flags;
   if (out_flags)
      *out_flags = 0;
   return 0;
}

int ac_drm_cs_query_reset_state2(ac_drm_device *dev, uint32_t ctx_id, uint64_t *flags)
{
   (void)dev;
   (void)ctx_id;
   *flags = 0;   /* sem reset de GPU no SODOS */
   return 0;
}

int ac_drm_cs_submit_raw2(ac_drm_device *dev, uint32_t ctx_id, uint32_t bo_list_handle, int num_chunks,
                          struct drm_amdgpu_cs_chunk *chunks, uint64_t *seq_no)
{
   struct k_gpu_cs cs;
   uint32_t sinaliza[32];
   unsigned n_sinaliza = 0, i, j;
   (void)ctx_id;
   (void)bo_list_handle;
   memset(&cs, 0, sizeof(cs));
   cs.ctx = dev->ctx;
   for (i = 0; i < (unsigned)num_chunks; i++) {
      void *d = (void *)(uintptr_t)chunks[i].chunk_data;
      switch (chunks[i].chunk_id) {
      case AMDGPU_CHUNK_ID_IB: {
         struct drm_amdgpu_cs_chunk_ib *ib = d;
         if (ib->ip_type != AMDGPU_HW_IP_GFX || cs.n_ib >= 4)
            return -EINVAL;
         cs.ib[cs.n_ib].va = ib->va_start;
         cs.ib[cs.n_ib].palavras = ib->ib_bytes / 4;
         cs.ib[cs.n_ib].flags = (ib->flags & AMDGPU_IB_FLAG_PREAMBLE) ? KG_IB_PREAMBULO : 0;
         cs.n_ib++;
         break;
      }
      case AMDGPU_CHUNK_ID_FENCE: {
         struct drm_amdgpu_cs_chunk_fence *f = d;
         cs.fence_bo = (int)f->handle;
         cs.fence_desloc = f->offset;
         break;
      }
      case AMDGPU_CHUNK_ID_SYNCOBJ_OUT:
      case AMDGPU_CHUNK_ID_SYNCOBJ_TIMELINE_SIGNAL: {
         unsigned passo = chunks[i].chunk_id == AMDGPU_CHUNK_ID_SYNCOBJ_OUT
                             ? sizeof(struct drm_amdgpu_cs_chunk_sem) / 4
                             : sizeof(struct drm_amdgpu_cs_chunk_syncobj) / 4;
         for (j = 0; j + passo <= chunks[i].length_dw && n_sinaliza < 32; j += passo)
            sinaliza[n_sinaliza++] = ((uint32_t *)d)[j];
         break;
      }
      default:
         /* BO_HANDLES, DEPENDENCIES, SYNCOBJ_IN, TIMELINE_WAIT: uma fila so, tudo
          * residente; CP_GFX_SHADOW e gfx11 */
         break;
      }
   }
   if (!cs.n_ib)
      return -EINVAL;
   if (k_gpu(KG_ENVIA_CS, &cs) < 0)
      return -EIO;
   pthread_mutex_lock(&trava);
   dev->ultimo_seq = cs.seq;
   for (i = 0; i < n_sinaliza; i++)
      if (sinaliza[i] && sinaliza[i] < SODOS_MAX_SYNCOBJ && syncobjs[sinaliza[i]].usado) {
         syncobjs[sinaliza[i]].seq = cs.seq;
         syncobjs[sinaliza[i]].sinalizado = 0;
      }
   pthread_mutex_unlock(&trava);
   *seq_no = cs.seq;
   return 0;
}

void ac_drm_cs_chunk_fence_info_to_data(uint32_t bo_handle, uint64_t offset,
                                        struct drm_amdgpu_cs_chunk_data *data)
{
   data->fence_data.handle = bo_handle;
   data->fence_data.offset = offset * sizeof(uint64_t);
}

int ac_drm_cs_query_fence_status(ac_drm_device *dev, uint32_t ctx_id, uint32_t ip_type,
                                 uint32_t ip_instance, uint32_t ring, uint64_t fence_seq_no,
                                 uint64_t timeout_ns, uint64_t flags, uint32_t *expired)
{
   (void)dev;
   (void)ctx_id;
   (void)ip_type;
   (void)ip_instance;
   (void)ring;
   *expired = 0;
   if (!fence_seq_no) {
      *expired = 1;
      return 0;
   }
   if (seq_passou((uint32_t)fence_seq_no)) {
      *expired = 1;
      return 0;
   }
   if (!timeout_ns)
      return 0;
   if (flags & AMDGPU_QUERY_FENCE_TIMEOUT_IS_ABSOLUTE)
      *expired = espera_seq((uint32_t)fence_seq_no, (int64_t)timeout_ns) == 0;
   else
      *expired = espera_seq((uint32_t)fence_seq_no, agora_mais(timeout_ns)) == 0;
   return 0;
}

/* ---------- syncobjs ---------- */

int ac_drm_cs_create_syncobj2(int device_fd, uint32_t flags, uint32_t *handle)
{
   uint32_t i;
   (void)device_fd;
   pthread_mutex_lock(&trava);
   for (i = 1; i < SODOS_MAX_SYNCOBJ && syncobjs[i].usado; i++) {}
   if (i == SODOS_MAX_SYNCOBJ) {
      pthread_mutex_unlock(&trava);
      return -ENOMEM;
   }
   memset(&syncobjs[i], 0, sizeof(syncobjs[i]));
   syncobjs[i].usado = 1;
   syncobjs[i].sinalizado = (flags & DRM_SYNCOBJ_CREATE_SIGNALED) != 0;
   pthread_mutex_unlock(&trava);
   *handle = i;
   return 0;
}

int ac_drm_cs_create_syncobj(int device_fd, uint32_t *handle)
{
   return ac_drm_cs_create_syncobj2(device_fd, 0, handle);
}

int ac_drm_cs_destroy_syncobj(int device_fd, uint32_t handle)
{
   (void)device_fd;
   if (!handle || handle >= SODOS_MAX_SYNCOBJ)
      return -EINVAL;
   pthread_mutex_lock(&trava);
   syncobjs[handle].usado = 0;
   pthread_mutex_unlock(&trava);
   return 0;
}

/* 1 = sinalizado; 0 = ainda nao; -1 = sem envio que o sinalize */
static int syncobj_estado(uint32_t h)
{
   struct syncobj s;
   if (!h || h >= SODOS_MAX_SYNCOBJ)
      return 1;
   pthread_mutex_lock(&trava);
   s = syncobjs[h];
   pthread_mutex_unlock(&trava);
   if (!s.usado || s.sinalizado)
      return 1;
   if (!s.seq)
      return -1;
   return seq_passou(s.seq);
}

static int syncobj_espera(uint32_t *handles, unsigned n, int64_t timeout_nsec, unsigned flags,
                          uint32_t *first_signaled)
{
   unsigned i;
   for (;;) {
      unsigned prontos = 0, primeiro = n;
      int sem_envio = 0;
      struct timespec ts;
      for (i = 0; i < n; i++) {
         int e = syncobj_estado(handles[i]);
         if (e == 1) {
            prontos++;
            if (primeiro == n)
               primeiro = i;
         } else if (e < 0) {
            sem_envio = 1;
         }
      }
      if ((flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL) ? prontos == n : prontos > 0) {
         if (first_signaled)
            *first_signaled = primeiro < n ? primeiro : 0;
         return 0;
      }
      if (sem_envio && !(flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT))
         return -EINVAL;   /* como o Linux: syncobj sem cerca */
      clock_gettime(CLOCK_MONOTONIC, &ts);
      if ((int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec >= timeout_nsec)
         return -ETIME;
      sched_yield();
   }
}

int ac_drm_cs_syncobj_wait(int device_fd, uint32_t *handles, unsigned num_handles,
                           int64_t timeout_nsec, unsigned flags, uint32_t *first_signaled)
{
   (void)device_fd;
   return syncobj_espera(handles, num_handles, timeout_nsec, flags, first_signaled);
}

int ac_drm_cs_syncobj_timeline_wait(int device_fd, uint32_t *handles, uint64_t *points,
                                    unsigned num_handles, int64_t timeout_nsec, unsigned flags,
                                    uint32_t *first_signaled)
{
   (void)device_fd;
   (void)points;   /* um ponto so por syncobj: o ultimo envio */
   return syncobj_espera(handles, num_handles, timeout_nsec, flags, first_signaled);
}

int ac_drm_cs_syncobj_query2(int device_fd, uint32_t *handles, uint64_t *points, unsigned num_handles,
                             uint32_t flags)
{
   unsigned i;
   (void)device_fd;
   (void)flags;
   for (i = 0; i < num_handles; i++) {
      uint32_t h = handles[i];
      points[i] = 0;
      if (h && h < SODOS_MAX_SYNCOBJ && syncobj_estado(h) == 1) {
         pthread_mutex_lock(&trava);
         points[i] = syncobjs[h].ponto ? syncobjs[h].ponto : 1;
         pthread_mutex_unlock(&trava);
      }
   }
   return 0;
}

int ac_drm_cs_syncobj_transfer(int device_fd, uint32_t dst_handle, uint64_t dst_point,
                               uint32_t src_handle, uint64_t src_point, uint32_t flags)
{
   (void)device_fd;
   (void)src_point;
   (void)flags;
   if (!dst_handle || dst_handle >= SODOS_MAX_SYNCOBJ || !src_handle || src_handle >= SODOS_MAX_SYNCOBJ)
      return -EINVAL;
   pthread_mutex_lock(&trava);
   syncobjs[dst_handle].seq = syncobjs[src_handle].seq;
   syncobjs[dst_handle].sinalizado = syncobjs[src_handle].sinalizado;
   syncobjs[dst_handle].ponto = dst_point;
   pthread_mutex_unlock(&trava);
   return 0;
}

/* sync_file e syncobj de outro processo: nao ha no SODOS */
int ac_drm_cs_import_syncobj(int device_fd, int shared_fd, uint32_t *handle)
{
   (void)device_fd;
   (void)shared_fd;
   (void)handle;
   return -EINVAL;
}

int ac_drm_cs_syncobj_export_sync_file(int device_fd, uint32_t syncobj, int *sync_file_fd)
{
   (void)device_fd;
   (void)syncobj;
   (void)sync_file_fd;
   return -EINVAL;
}

int ac_drm_cs_syncobj_import_sync_file(int device_fd, uint32_t syncobj, int sync_file_fd)
{
   (void)device_fd;
   (void)syncobj;
   (void)sync_file_fd;
   return -EINVAL;
}

int ac_drm_cs_syncobj_export_sync_file2(int device_fd, uint32_t syncobj, uint64_t point, uint32_t flags,
                                        int *sync_file_fd)
{
   (void)device_fd;
   (void)syncobj;
   (void)point;
   (void)flags;
   (void)sync_file_fd;
   return -EINVAL;
}

/* ---------- informacao da placa ---------- */

/* gfx_v8_0_gpu_early_init (Polaris 10) e amdgpu_kms.c (AMDGPU_INFO_DEV_INFO) */
#define P10_GPU_COUNTER_KHZ 25000u          /* xclk: referencia de 25 MHz do VBIOS */
#define P10_MAX_SCLK_KHZ 1244000ull         /* RX 570 */
#define P10_MAX_MCLK_KHZ 1750000ull
#define P10_MAX_GPRS 256u
#define P10_TCC 8u
#define P10_MAX_GS_THREADS 32u
#define P10_VRAM_BITS 256u

static void dev_info(ac_drm_device *dev, struct drm_amdgpu_info_device *d)
{
   const struct k_gpu_placa *p = &dev->placa;
   unsigned i;
   memset(d, 0, sizeof(*d));
   d->device_id = p->pci_id & 0xFFFFu;
   d->chip_rev = p->rev_id;
   d->external_rev = p->ext_rev;
   d->pci_rev = p->pci_rev;
   d->family = p->familia;
   d->num_shader_engines = p->n_se;
   d->num_shader_arrays_per_engine = p->sh_por_se;
   d->gpu_counter_freq = P10_GPU_COUNTER_KHZ;
   d->max_engine_clock = d->min_engine_clock = P10_MAX_SCLK_KHZ;
   d->max_memory_clock = d->min_memory_clock = P10_MAX_MCLK_KHZ;
   d->cu_active_number = p->cu_ativos;
   d->cu_ao_mask = p->cu_ao_mask;
   for (i = 0; i < 4 && i < p->n_se; i++) {
      d->cu_bitmap[i][0] = p->cu_bitmap[i];
      d->cu_ao_bitmap[i][0] = p->cu_bitmap[i];   /* placa dedicada: todos "always on" */
   }
   d->enabled_rb_pipes_mask = p->rb_mascara;
   d->num_rb_pipes = p->rb_por_se * p->n_se;
   d->num_hw_gfx_contexts = p->hw_ctx;
   d->pcie_gen = 3;
   d->pcie_num_lanes = 16;
   d->ids_flags = 0;
   d->virtual_address_offset = SODOS_VA_INI;
   d->virtual_address_max = SODOS_VA_FIM;
   d->virtual_address_alignment = 4096;
   d->pte_fragment_size = 64 * 1024;          /* fragment_size 4 do gfx8 */
   d->gart_page_size = 4096;
   d->ce_ram_size = p->ce_ram;
   d->vram_type = AMDGPU_VRAM_TYPE_GDDR5;
   d->vram_bit_width = P10_VRAM_BITS;
   d->gc_double_offchip_lds_buf = 1;
   d->wave_front_size = 64;
   d->num_shader_visible_vgprs = P10_MAX_GPRS;
   d->num_cu_per_sh = p->cu_max_por_sh;
   d->num_tcc_blocks = P10_TCC;
   d->max_gs_waves_per_vgt = P10_MAX_GS_THREADS;
}

int ac_drm_query_info(ac_drm_device *dev, unsigned info_id, unsigned size, void *value)
{
   switch (info_id) {
   case AMDGPU_INFO_DEV_INFO: {
      struct drm_amdgpu_info_device d;
      dev_info(dev, &d);
      memcpy(value, &d, size < sizeof(d) ? size : sizeof(d));
      return 0;
   }
   case AMDGPU_INFO_MEMORY: {
      struct drm_amdgpu_memory_info m;
      struct k_gpu_info in;
      memset(&m, 0, sizeof(m));
      memset(&in, 0, sizeof(in));
      k_gpu(KG_INFO, &in);
      m.vram.total_heap_size = (uint64_t)dev->placa.vram_mb << 20;
      m.vram.usable_heap_size = in.vram_livre + dev->vram_usado;
      m.vram.heap_usage = dev->vram_usado;
      m.vram.max_allocation = m.vram.usable_heap_size * 3 / 4;
      m.cpu_accessible_vram = m.vram;
      m.cpu_accessible_vram.total_heap_size = (uint64_t)dev->placa.vram_cpu_mb << 20;
      m.gtt.total_heap_size = SODOS_GTT_TOTAL;
      m.gtt.usable_heap_size = SODOS_GTT_TOTAL;
      m.gtt.heap_usage = dev->gtt_usado;
      m.gtt.max_allocation = SODOS_GTT_TOTAL * 3 / 4;
      memcpy(value, &m, size < sizeof(m) ? size : sizeof(m));
      return 0;
   }
   case AMDGPU_INFO_MAX_IBS: {
      uint32_t ibs[AMDGPU_HW_IP_NUM];
      memset(ibs, 0, sizeof(ibs));
      ibs[AMDGPU_HW_IP_GFX] = 4;   /* KG_ENVIA_CS */
      memcpy(value, ibs, size < sizeof(ibs) ? size : sizeof(ibs));
      return 0;
   }
   }
   return -EINVAL;
}

int ac_drm_read_mm_registers(ac_drm_device *dev, unsigned dword_offset, unsigned count, uint32_t instance,
                             uint32_t flags, uint32_t *values)
{
   unsigned se = 0xFFFFFFFFu, feito_n = 0;
   (void)dev;
   (void)flags;
   if (instance != 0xFFFFFFFFu)
      se = (instance >> AMDGPU_INFO_MMR_SE_INDEX_SHIFT) & AMDGPU_INFO_MMR_SE_INDEX_MASK;
   while (feito_n < count) {
      unsigned n = count - feito_n > 64 ? 64 : count - feito_n;
      if (le_regs(dword_offset + feito_n, n, se, values + feito_n))
         return -EINVAL;
      feito_n += n;
   }
   return 0;
}

int ac_drm_query_hw_ip_count(ac_drm_device *dev, unsigned type, uint32_t *count)
{
   (void)dev;
   *count = type == AMDGPU_HW_IP_GFX ? 1 : 0;
   return 0;
}

int ac_drm_query_hw_ip_info(ac_drm_device *dev, unsigned type, unsigned ip_instance,
                            struct drm_amdgpu_info_hw_ip *info)
{
   (void)dev;
   memset(info, 0, sizeof(*info));
   if (type != AMDGPU_HW_IP_GFX || ip_instance)
      return 0;   /* so o anel GFX 0 (sem MEC, a SDMA e do present) */
   info->hw_ip_version_major = 8;
   info->hw_ip_version_minor = 0;
   info->ib_start_alignment = 32;
   info->ib_size_alignment = 32;
   info->available_rings = 1;
   return 0;
}

int ac_drm_query_firmware_version(ac_drm_device *dev, unsigned fw_type, unsigned ip_instance,
                                  unsigned index, uint32_t *version, uint32_t *feature)
{
   const struct k_gpu_placa *p = &dev->placa;
   (void)ip_instance;
   (void)index;
   *version = 0;
   *feature = 0;
   switch (fw_type) {
   case AMDGPU_INFO_FW_GFX_RLC:
      *version = p->fw_ver[0];
      return 0;
   case AMDGPU_INFO_FW_GFX_CE:
      *version = p->fw_ver[1];
      *feature = p->fw_feat[1];
      return 0;
   case AMDGPU_INFO_FW_GFX_PFP:
      *version = p->fw_ver[2];
      *feature = p->fw_feat[2];
      return 0;
   case AMDGPU_INFO_FW_GFX_ME:
      *version = p->fw_ver[3];
      *feature = p->fw_feat[3];
      return 0;
   case AMDGPU_INFO_FW_GFX_MEC:
      return 0;   /* MEC nao carregado: versao 0 */
   }
   return -EINVAL;
}

int ac_drm_query_uq_fw_area_info(ac_drm_device *dev, unsigned type, unsigned ip_instance,
                                 struct drm_amdgpu_info_uq_fw_areas *info)
{
   (void)dev;
   (void)type;
   (void)ip_instance;
   (void)info;
   return -EINVAL;
}

/* amdgpu_query_gpu_info_init da libdrm (GFX8) */
int ac_drm_query_gpu_info(ac_drm_device *dev, struct amdgpu_gpu_info *info)
{
   struct drm_amdgpu_info_device d;
   unsigned i;
   dev_info(dev, &d);
   memset(info, 0, sizeof(*info));
   info->asic_id = d.device_id;
   info->chip_rev = d.chip_rev;
   info->chip_external_rev = d.external_rev;
   info->family_id = d.family;
   info->max_engine_clk = d.max_engine_clock;
   info->max_memory_clk = d.max_memory_clock;
   info->gpu_counter_freq = d.gpu_counter_freq;
   info->enabled_rb_pipes_mask = d.enabled_rb_pipes_mask;
   info->rb_pipes = d.num_rb_pipes;
   info->ids_flags = d.ids_flags;
   info->num_hw_gfx_contexts = d.num_hw_gfx_contexts;
   info->num_shader_engines = d.num_shader_engines;
   info->num_shader_arrays_per_engine = d.num_shader_arrays_per_engine;
   info->vram_type = d.vram_type;
   info->vram_bit_width = d.vram_bit_width;
   info->ce_ram_size = d.ce_ram_size;
   info->vce_harvest_config = d.vce_harvest_config;
   info->pci_rev_id = d.pci_rev;
   for (i = 0; i < d.num_shader_engines && i < 4; i++) {
      uint32_t v[2];
      if (le_regs(0x263d, 1, i, v))   /* CC_RB_BACKEND_DISABLE */
         return -EINVAL;
      info->backend_disable[i] = (v[0] >> 16) & 0xff;
      if (le_regs(0xa0d4, 2, i, v))   /* PA_SC_RASTER_CONFIG e _1 */
         return -EINVAL;
      info->pa_sc_raster_cfg[i] = v[0];
      info->pa_sc_raster_cfg1[i] = v[1];
   }
   if (le_regs(0x263e, 1, 0xFFFFFFFFu, &info->gb_addr_cfg) ||
       le_regs(0x2644, 32, 0xFFFFFFFFu, info->gb_tile_mode) ||
       le_regs(0x2664, 16, 0xFFFFFFFFu, info->gb_macro_tile_mode) ||
       le_regs(0x9d8, 1, 0xFFFFFFFFu, &info->mc_arb_ramcfg))
      return -EINVAL;
   info->cu_active_number = d.cu_active_number;
   info->cu_ao_mask = d.cu_ao_mask;
   memcpy(&info->cu_bitmap[0][0], &d.cu_bitmap[0][0], sizeof(info->cu_bitmap));
   return 0;
}

int ac_drm_query_heap_info(ac_drm_device *dev, uint32_t heap, uint32_t flags, struct amdgpu_heap_info *info)
{
   struct drm_amdgpu_memory_info m;
   (void)flags;   /* VRAM: toda ela e visivel pela CPU */
   if (ac_drm_query_info(dev, AMDGPU_INFO_MEMORY, sizeof(m), &m))
      return -EINVAL;
   memset(info, 0, sizeof(*info));
   if (heap == AMDGPU_GEM_DOMAIN_VRAM) {
      info->heap_size = m.vram.total_heap_size;
      info->heap_usage = m.vram.heap_usage;
      info->max_allocation = m.vram.max_allocation;
   } else if (heap == AMDGPU_GEM_DOMAIN_GTT) {
      info->heap_size = m.gtt.total_heap_size;
      info->heap_usage = m.gtt.heap_usage;
      info->max_allocation = m.gtt.max_allocation;
   } else {
      return -EINVAL;
   }
   return 0;
}

int ac_drm_query_sensor_info(ac_drm_device *dev, unsigned sensor_type, unsigned size, void *value)
{
   (void)dev;
   (void)sensor_type;
   (void)size;
   (void)value;
   return -EINVAL;
}

int ac_drm_query_video_caps_info(ac_drm_device *dev, unsigned cap_type, unsigned size, void *value)
{
   (void)dev;
   (void)cap_type;
   memset(value, 0, size);
   return -EINVAL;
}

int ac_drm_query_gpuvm_fault_info(ac_drm_device *dev, unsigned size, void *value)
{
   (void)dev;
   memset(value, 0, size);
   return -EINVAL;
}

int ac_drm_vm_reserve_vmid(ac_drm_device *dev, uint32_t flags)
{
   (void)dev;
   (void)flags;
   return 0;   /* o contexto ja tem VMID proprio */
}

int ac_drm_vm_unreserve_vmid(ac_drm_device *dev, uint32_t flags)
{
   (void)dev;
   (void)flags;
   return 0;
}

const char *ac_drm_get_marketing_name(ac_drm_device *dev)
{
   (void)dev;
   return "AMD Radeon RX 570 (SODOS)";
}

int ac_drm_query_sw_info(ac_drm_device *dev, enum amdgpu_sw_info info, void *value)
{
   (void)dev;
   if (info != amdgpu_sw_info_address32_hi)
      return -EINVAL;
   *(uint32_t *)value = (uint32_t)((SODOS_VA_FIM - 1u) >> 32);   /* 0: como a libdrm com 4 GB */
   return 0;
}

/* ---------- fila de usuario (gfx11+): nao ---------- */

int ac_drm_create_userqueue(ac_drm_device *dev, uint32_t ip_type, uint32_t doorbell_handle,
                            uint32_t doorbell_offset, uint64_t queue_va, uint64_t queue_size,
                            uint64_t wptr_va, uint64_t rptr_va, void *mqd_in, uint32_t *queue_id)
{
   (void)dev;
   (void)ip_type;
   (void)doorbell_handle;
   (void)doorbell_offset;
   (void)queue_va;
   (void)queue_size;
   (void)wptr_va;
   (void)rptr_va;
   (void)mqd_in;
   (void)queue_id;
   return -EINVAL;
}

int ac_drm_free_userqueue(ac_drm_device *dev, uint32_t queue_id)
{
   (void)dev;
   (void)queue_id;
   return -EINVAL;
}

int ac_drm_userq_signal(ac_drm_device *dev, struct drm_amdgpu_userq_signal *signal_data)
{
   (void)dev;
   (void)signal_data;
   return -EINVAL;
}

int ac_drm_userq_wait(ac_drm_device *dev, struct drm_amdgpu_userq_wait *wait_data)
{
   (void)dev;
   (void)wait_data;
   return -EINVAL;
}

/* ---------- os drm* que o ac_gpu_info.c chama (o patch os redireciona) ---------- */

/* o Mesa compila com -Werror=missing-prototypes; o ac_gpu_info.c os declara
 * no mesa-0002 */
int ac_sodos_drm_get_cap(int fd, uint64_t capability, uint64_t *value);
int ac_sodos_drm_get_device2(int fd, uint32_t flags, drmDevicePtr *device);
void ac_sodos_drm_free_device(drmDevicePtr *device);

int ac_sodos_drm_get_cap(int fd, uint64_t capability, uint64_t *value)
{
   (void)fd;
   switch (capability) {
   case DRM_CAP_SYNCOBJ:
      *value = 1;
      return 0;
   case DRM_CAP_SYNCOBJ_TIMELINE:
   case DRM_CAP_ADDFB2_MODIFIERS:
      *value = 0;
      return 0;
   }
   return -EINVAL;
}

int ac_sodos_drm_get_device2(int fd, uint32_t flags, drmDevicePtr *device)
{
   (void)fd;
   (void)flags;
   (void)device;
   return -ENODEV;   /* o ac_query_gpu_info segue sem o barramento PCI */
}

void ac_sodos_drm_free_device(drmDevicePtr *device)
{
   (void)device;
}

/* ---------- o render node da RX 570 (etapa G3) ----------
 * O EGL do Mesa acha a placa como no Linux: drmGetDevices2 lista os nos,
 * loader_open_device abre o render node, loader_get_driver_for_fd le o PCI
 * (drmGetDevice2) e escolhe o radeonsi, e o radeonsi_screen_create pede o
 * drmGetVersion ("amdgpu" 3.x) antes do amdgpu_winsys_create. No SODOS nao ha
 * /dev/dri: a libdrm (patches/libdrm-0001-sodos.patch) e o loader do Mesa
 * (patches/mesa-0003-sodos-render-node.patch) chamam estes ganchos, que eles
 * declaram fracos. Este arquivo so entra nos drivers da AMD, entao no build do
 * llvmpipe (o do FIREFOX.EXE de hoje) os ganchos nao existem e tudo segue
 * como antes (sem nos, o EGL cai no swrast).
 *
 * O fd e a ponta de leitura de um pipe do port: um numero que o fcntl
 * (F_DUPFD) e o close sabem tratar. A placa e uma so, entao todo fd que chega
 * nos ganchos e o dela. Sem a placa com 3D, nenhum no aparece. */
#define SODOS_NO_RENDER "/dev/dri/renderD128"

/* chamados pela libdrm e pelo loader, que os declaram fracos */
drmVersionPtr sodos_drm_versao(int fd);
int sodos_drm_aparelho2(int fd, uint32_t flags, drmDevicePtr *device);
int sodos_drm_aparelhos2(uint32_t flags, drmDevicePtr devices[], int max_devices);
int sodos_drm_abre(const char *nome);

static drmDevicePtr novo_aparelho(void)
{
   struct bloco {                          /* um malloc so: o drmFreeDevice faz free(*device) */
      drmDevice d;
      char *nos[DRM_NODE_MAX];
      char no[sizeof(SODOS_NO_RENDER)];
      drmPciBusInfo barramento;
      drmPciDeviceInfo pci;
   } *b;
   struct k_gpu_placa p;
   memset(&p, 0, sizeof(p));
   if (!placa_3d() || k_gpu(KG_PLACA, &p) < 0)
      return NULL;
   b = calloc(1, sizeof(*b));
   if (!b)
      return NULL;
   strcpy(b->no, SODOS_NO_RENDER);
   b->nos[DRM_NODE_RENDER] = b->no;
   b->d.nodes = b->nos;
   b->d.available_nodes = 1 << DRM_NODE_RENDER;
   b->d.bustype = DRM_BUS_PCI;
   b->d.businfo.pci = &b->barramento;      /* so precisa ser igual nas duas listas */
   b->barramento.bus = 1;
   b->d.deviceinfo.pci = &b->pci;
   b->pci.vendor_id = 0x1002;
   b->pci.device_id = (uint16_t)p.pci_id;
   b->pci.revision_id = (uint8_t)p.pci_rev;
   return &b->d;
}

drmVersionPtr sodos_drm_versao(int fd)
{
   drmVersionPtr v;
   (void)fd;
   if (!placa_3d())
      return NULL;                         /* como um fd que nao e de DRM */
   v = calloc(1, sizeof(*v));
   if (!v)
      return NULL;
   v->version_major = 3;
   v->version_minor = SODOS_DRM_MINOR;
   v->name = strdup("amdgpu");
   v->date = strdup("20150101");
   v->desc = strdup("AMD GPU (SODOS k_gpu)");
   if (!v->name || !v->date || !v->desc) {
      free(v->name);
      free(v->date);
      free(v->desc);
      free(v);
      return NULL;
   }
   v->name_len = (int)strlen(v->name);
   v->date_len = (int)strlen(v->date);
   v->desc_len = (int)strlen(v->desc);
   return v;
}

int sodos_drm_aparelho2(int fd, uint32_t flags, drmDevicePtr *device)
{
   (void)fd;
   (void)flags;
   *device = novo_aparelho();
   return *device ? 0 : -ENODEV;
}

int sodos_drm_aparelhos2(uint32_t flags, drmDevicePtr devices[], int max_devices)
{
   drmDevicePtr d;
   (void)flags;
   if (!placa_3d())
      return 0;
   if (!devices)
      return 1;
   if (max_devices < 1)
      return 0;
   d = novo_aparelho();
   if (!d)
      return -ENOMEM;
   devices[0] = d;
   return 1;
}

/* -2: nao e o render node (o loader abre o arquivo como sempre) */
int sodos_drm_abre(const char *nome)
{
   int p[2];
   if (!nome || strcmp(nome, SODOS_NO_RENDER) != 0)
      return -2;
   if (!placa_3d()) {
      errno = ENOENT;
      return -1;
   }
   if (pipe(p) < 0)
      return -1;
   close(p[1]);
   return p[0];
}
