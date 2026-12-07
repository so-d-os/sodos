/*
 * teste_ac_drm.c - GPUACDRM.EXE: a camada ac_linux_drm_sodos.c (G2e) na
 * RX 570, sem o resto do Mesa, na ordem em que o winsys amdgpu a usa
 * (etapa G2f, src13/docs/GPU.md). Monta com sodos/scripts/build-teste-acdrm.sh.
 *
 * 1. device_initialize, query_gpu_info, query_info (DEV_INFO, MEMORY, MAX_IBS),
 *    hw_ip_info, firmwares, sw_info, drmGetCap (pelo redirecionamento);
 * 2. BOs: VRAM 64 KB, GTT 64 KB (IB + user fence), VRAM 1 MB;
 * 3. VA pelo gerenciador da libdrm (faixa de 32 bits e comum) e bo_va_op MAP;
 * 4. cs_ctx_create2, syncobj, submit_raw2 com BO_HANDLES, FENCE, IB e
 *    SYNCOBJ_OUT, como o amdgpu_cs_submit_ib;
 * 5. query_fence_status, syncobj_wait, user fence; os valores pela CPU;
 * 6. UNMAP, va_range_free, bo_free, syncobj, ctx, deinitialize.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <xf86drm.h>
#include "ac_linux_drm.h"

int ac_sodos_drm_get_cap(int fd, uint64_t capability, uint64_t *value);

#define PKT3(op, n) (3u << 30 | ((unsigned)(op) & 0xFFu) << 8 | ((unsigned)(n) & 0x3FFFu) << 16)

static int erros;
static FILE *logf;

/* tudo vai para a tela e para /d//TEMP//GPUACDRM.TXT (a janela pode ficar escondida) */
#include <stdarg.h>
static void diz(const char *fmt, ...)
{
   va_list ap;
   va_start(ap, fmt);
   vprintf(fmt, ap);
   va_end(ap);
   if (logf) {
      va_start(ap, fmt);
      vfprintf(logf, fmt, ap);
      va_end(ap);
      fflush(logf);
   }
}
#define printf diz

static void confere(const char *o_que, uint64_t lido, uint64_t certo)
{
   int ok = lido == certo;
   printf("  %-40s %llX %s\n", o_que, (unsigned long long)lido, ok ? "ok" : "ERRADO");
   if (!ok)
      erros++;
}

static void conf_r(const char *o_que, int r)
{
   printf("  %-40s %d %s\n", o_que, r, r == 0 ? "ok" : "ERRADO");
   if (r)
      erros++;
}

static uint32_t *wd(uint32_t *p, uint64_t a, uint32_t v)
{
   p[0] = PKT3(0x37, 3);          /* WRITE_DATA */
   p[1] = 5u << 8 | 1u << 20;     /* memoria, WR_CONFIRM */
   p[2] = (uint32_t)a;
   p[3] = (uint32_t)(a >> 32);
   p[4] = v;
   return p + 5;
}

static uint32_t *cd(uint32_t *p, uint64_t de, uint64_t para)
{
   p[0] = PKT3(0x40, 4);          /* COPY_DATA memoria -> memoria */
   p[1] = 1u | 5u << 8 | 1u << 20;
   p[2] = (uint32_t)de;
   p[3] = (uint32_t)(de >> 32);
   p[4] = (uint32_t)para;
   p[5] = (uint32_t)(para >> 32);
   return p + 6;
}

/* BO + VA reservado + MAP, como o amdgpu_create_bo do winsys */
struct bo {
   ac_drm_bo bo;
   uint32_t handle;
   uint64_t va;
   amdgpu_va_handle vah;
   void *cpu;
};

static int novo_bo(ac_drm_device *dev, uint32_t heap, uint64_t tam, uint64_t va_flags, struct bo *b)
{
   struct amdgpu_bo_alloc_request req;
   int r;
   memset(&req, 0, sizeof(req));
   req.alloc_size = tam;
   req.phys_alignment = 4096;
   req.preferred_heap = heap;
   req.flags = heap == AMDGPU_GEM_DOMAIN_VRAM ? AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED | AMDGPU_GEM_CREATE_VRAM_CLEARED
                                              : AMDGPU_GEM_CREATE_CPU_GTT_USWC;
   if ((r = ac_drm_bo_alloc(dev, &req, &b->bo)))
      return r;
   if ((r = ac_drm_bo_export(dev, b->bo, amdgpu_bo_handle_type_kms, &b->handle)))
      return r;
   if ((r = ac_drm_va_range_alloc(dev, amdgpu_gpu_va_range_general, tam, 4096, 0, &b->va, &b->vah, va_flags)))
      return r;
   if ((r = ac_drm_bo_va_op_raw(dev, b->handle, 0, tam, b->va,
                                AMDGPU_VM_PAGE_READABLE | AMDGPU_VM_PAGE_WRITEABLE | AMDGPU_VM_PAGE_EXECUTABLE,
                                AMDGPU_VA_OP_MAP)))
      return r;
   return ac_drm_bo_cpu_map(dev, b->bo, &b->cpu);
}

static void solta_bo(ac_drm_device *dev, struct bo *b, uint64_t tam)
{
   ac_drm_bo_va_op_raw(dev, b->handle, 0, tam, b->va, 0, AMDGPU_VA_OP_UNMAP);
   ac_drm_va_range_free(b->vah);
   ac_drm_bo_free(dev, b->bo);
}

int main(void)
{
   ac_drm_device *dev;
   uint32_t maj = 0, min = 0, ctx = 0, syncobj = 0, expired = 0, ibs[AMDGPU_HW_IP_NUM];
   struct amdgpu_gpu_info gi;
   struct drm_amdgpu_info_device di;
   struct drm_amdgpu_memory_info mem;
   struct drm_amdgpu_info_hw_ip ip;
   struct drm_amdgpu_cs_chunk ch[4];
   struct drm_amdgpu_cs_chunk_ib ib;
   struct drm_amdgpu_cs_chunk_data fdata;
   struct drm_amdgpu_cs_chunk_sem sem;
   struct bo v1, gtt, v2;
   uint32_t ver, feat, a32 = 7, *p, *ibp;
   uint64_t cap = 0, seq = 0, *uf;
   volatile uint32_t *vc, *dst;
   struct timespec ts;
   int r;

   logf = fopen("D:\\TEMP\\GPUACDRM.TXT", "w");
   printf("GPUACDRM: a ac_linux_drm do SODOS (G2e) na placa\n");
   r = ac_drm_device_initialize(3, false, &maj, &min, &dev);
   if (r) {
      printf("device_initialize: %d (precisa do WIN pelo WINGFX, AMDGFX da G2d)\n", r);
      return 1;
   }
   printf("DRM %u.%u, cookie %llX\n", maj, min, (unsigned long long)ac_drm_device_get_cookie(dev));

   /* 1. informacao, como o ac_query_gpu_info */
   conf_r("drmGetCap(SYNCOBJ)", ac_sodos_drm_get_cap(3, DRM_CAP_SYNCOBJ, &cap) || cap != 1);
   conf_r("query_gpu_info", ac_drm_query_gpu_info(dev, &gi));
   printf("  familia %u externa %X; gb_addr %08X tile0 %08X macro0 %08X; raster SE0 %08X/%08X; RB off %X %X %X %X\n",
          gi.family_id, gi.chip_external_rev, gi.gb_addr_cfg, gi.gb_tile_mode[0], gi.gb_macro_tile_mode[0],
          gi.pa_sc_raster_cfg[0], gi.pa_sc_raster_cfg1[0], gi.backend_disable[0], gi.backend_disable[1],
          gi.backend_disable[2], gi.backend_disable[3]);
   confere("familia VI", gi.family_id, 130);
   confere("Polaris 10 (externa 0x50..0x59)", gi.chip_external_rev >= 0x50 && gi.chip_external_rev < 0x5A, 1);
   conf_r("query_info DEV_INFO", ac_drm_query_info(dev, AMDGPU_INFO_DEV_INFO, sizeof(di), &di));
   printf("  device %04X, %u CUs, %u RBs, VA %llX..%llX, contador %u kHz\n", di.device_id, di.cu_active_number,
          di.num_rb_pipes, (unsigned long long)di.virtual_address_offset,
          (unsigned long long)di.virtual_address_max, di.gpu_counter_freq);
   conf_r("query_info MEMORY", ac_drm_query_info(dev, AMDGPU_INFO_MEMORY, sizeof(mem), &mem));
   printf("  VRAM %llu MB (CPU %llu MB), GTT %llu MB\n", (unsigned long long)(mem.vram.total_heap_size >> 20),
          (unsigned long long)(mem.cpu_accessible_vram.total_heap_size >> 20),
          (unsigned long long)(mem.gtt.total_heap_size >> 20));
   confere("VRAM toda visivel", mem.cpu_accessible_vram.total_heap_size == mem.vram.total_heap_size, 1);
   conf_r("query_info MAX_IBS", ac_drm_query_info(dev, AMDGPU_INFO_MAX_IBS, sizeof(ibs), ibs));
   conf_r("hw_ip_info GFX", ac_drm_query_hw_ip_info(dev, AMDGPU_HW_IP_GFX, 0, &ip));
   confere("anel GFX", ip.available_rings, 1);
   conf_r("firmware ME", ac_drm_query_firmware_version(dev, AMDGPU_INFO_FW_GFX_ME, 0, 0, &ver, &feat));
   printf("  ME %u/%u\n", ver, feat);
   conf_r("sw_info address32_hi", ac_drm_query_sw_info(dev, amdgpu_sw_info_address32_hi, &a32));
   confere("address32_hi", a32, 0);

   /* 2/3. BOs com VA, como o winsys */
   memset(&v1, 0, sizeof(v1));
   memset(&gtt, 0, sizeof(gtt));
   memset(&v2, 0, sizeof(v2));
   conf_r("BO VRAM 64 KB (VA de 32 bits)", novo_bo(dev, AMDGPU_GEM_DOMAIN_VRAM, 65536, AMDGPU_VA_RANGE_32_BIT, &v1));
   conf_r("BO GTT 64 KB", novo_bo(dev, AMDGPU_GEM_DOMAIN_GTT, 65536, AMDGPU_VA_RANGE_HIGH, &gtt));
   conf_r("BO VRAM 1 MB", novo_bo(dev, AMDGPU_GEM_DOMAIN_VRAM, 1 << 20, AMDGPU_VA_RANGE_HIGH, &v2));
   if (erros) {
      printf("GPUACDRM: %d ERRO(S) antes do envio\n", erros);
      return 1;
   }
   printf("  VAs: VRAM %llX, GTT %llX, VRAM 1 MB %llX; cpu %llX %llX %llX\n", (unsigned long long)v1.va,
          (unsigned long long)gtt.va, (unsigned long long)v2.va, (unsigned long long)(uintptr_t)v1.cpu,
          (unsigned long long)(uintptr_t)gtt.cpu, (unsigned long long)(uintptr_t)v2.cpu);
   vc = (volatile uint32_t *)v1.cpu;
   vc[256] = 0x44444444u;
   ibp = (uint32_t *)gtt.cpu;                       /* IB no inicio do GTT */
   dst = (volatile uint32_t *)gtt.cpu + 4096;       /* destino em +16 KB */
   uf = (uint64_t *)((char *)gtt.cpu + 32768);      /* user fences em +32 KB */
   dst[0] = dst[1] = dst[2] = 0x11111111u;

   /* 4. envio como o amdgpu_cs_submit_ib */
   p = wd(ibp, v1.va, 0xE1E1E1E1u);                          /* VRAM pelo VA */
   p = cd(p, v1.va + 1024, gtt.va + 16384);                  /* VRAM -> GTT */
   p = wd(p, v2.va + 512 * 1024, 0xE3E3E3E3u);               /* meio do BO de 1 MB */
   p = cd(p, v2.va + 512 * 1024, gtt.va + 16384 + 4);
   p = wd(p, gtt.va + 16384 + 8, 0xE5E5E5E5u);               /* GTT pelo VA */
   while ((p - ibp) & 7)
      *p++ = 0xFFFF1000u;                                    /* NOP tipo 3, padding de 8 */
   conf_r("cs_ctx_create2", ac_drm_cs_ctx_create2(dev, AMDGPU_CTX_PRIORITY_NORMAL, &ctx));
   conf_r("syncobj", ac_drm_cs_create_syncobj2(3, 0, &syncobj));
   memset(&ib, 0, sizeof(ib));
   ib.va_start = gtt.va;
   ib.ib_bytes = (uint32_t)((p - ibp) * 4);
   ib.ip_type = AMDGPU_HW_IP_GFX;
   memset(&fdata, 0, sizeof(fdata));
   ac_drm_cs_chunk_fence_info_to_data(gtt.handle, 32768 / 8, &fdata);   /* em qwords, como o Mesa */
   memset(&sem, 0, sizeof(sem));
   sem.handle = syncobj;
   memset(ch, 0, sizeof(ch));
   ch[0].chunk_id = AMDGPU_CHUNK_ID_BO_HANDLES;   /* nao serve aqui, mas o Mesa manda */
   ch[0].length_dw = 0;
   ch[1].chunk_id = AMDGPU_CHUNK_ID_FENCE;
   ch[1].length_dw = sizeof(struct drm_amdgpu_cs_chunk_fence) / 4;
   ch[1].chunk_data = (uintptr_t)&fdata;
   ch[2].chunk_id = AMDGPU_CHUNK_ID_IB;
   ch[2].length_dw = sizeof(ib) / 4;
   ch[2].chunk_data = (uintptr_t)&ib;
   ch[3].chunk_id = AMDGPU_CHUNK_ID_SYNCOBJ_OUT;
   ch[3].length_dw = sizeof(sem) / 4;
   ch[3].chunk_data = (uintptr_t)&sem;
   conf_r("cs_submit_raw2", ac_drm_cs_submit_raw2(dev, ctx, 0, 4, ch, &seq));
   printf("  seq %llu, IB de %u palavras\n", (unsigned long long)seq, ib.ib_bytes / 4);

   /* 5. esperas, como o winsys */
   conf_r("query_fence_status (1 s)",
          ac_drm_cs_query_fence_status(dev, ctx, AMDGPU_HW_IP_GFX, 0, 0, seq, 1000000000ull, 0, &expired));
   confere("fence chegou", expired, 1);
   clock_gettime(CLOCK_MONOTONIC, &ts);
   conf_r("syncobj_wait", ac_drm_cs_syncobj_wait(3, &syncobj, 1, (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec +
                                                 1000000000ll, 0, NULL));
   confere("user fence = seq", uf[0], seq);
   confere("VRAM pelo VA (CPU le)", vc[0], 0xE1E1E1E1u);
   confere("VRAM -> GTT (COPY_DATA)", dst[0], 0x44444444u);
   confere("meio do BO de 1 MB -> GTT", dst[1], 0xE3E3E3E3u);
   confere("GTT pelo VA", dst[2], 0xE5E5E5E5u);
   confere("BO de 1 MB pela CPU", ((volatile uint32_t *)v2.cpu)[128 * 1024], 0xE3E3E3E3u);

   /* 6. desfaz */
   ac_drm_cs_destroy_syncobj(3, syncobj);
   ac_drm_cs_ctx_free(dev, ctx);
   solta_bo(dev, &v1, 65536);
   solta_bo(dev, &gtt, 65536);
   solta_bo(dev, &v2, 1 << 20);
   ac_drm_device_deinitialize(dev);
   printf(erros ? "GPUACDRM: %d ERRO(S)\n" : "GPUACDRM: TUDO CERTO\n", erros);
   return erros ? 1 : 0;
}
