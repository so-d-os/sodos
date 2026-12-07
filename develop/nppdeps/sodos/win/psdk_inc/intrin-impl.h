/* SODOS: os intrinsecos do mingw-w64 (asm embutido do gcc) nao entram; o que
 * for preciso (Interlocked*, etc.) e declarado em _sodos_win.h. */
#ifndef _SODOS_INTRIN_IMPL
#define _SODOS_INTRIN_IMPL
#define __buildmemorybarrier() {}
#define __buildpause() ((void)0)
/* a familia Interlocked: funcoes da biblioteca de apoio do SODOS (uma thread
 * por vez dentro do programa; ver develop/nppdeps/sodos/win) */
#ifdef __cplusplus
extern "C" {
#endif
long _InterlockedIncrement(long volatile* p);
long _InterlockedDecrement(long volatile* p);
long _InterlockedExchange(long volatile* p, long v);
long _InterlockedExchangeAdd(long volatile* p, long v);
long _InterlockedCompareExchange(long volatile* p, long x, long cmp);
long _InterlockedAnd(long volatile* p, long v);
long _InterlockedOr(long volatile* p, long v);
long _InterlockedXor(long volatile* p, long v);
short _InterlockedIncrement16(short volatile* p);
short _InterlockedDecrement16(short volatile* p);
short _InterlockedCompareExchange16(short volatile* p, short x, short cmp);
long long _InterlockedIncrement64(long long volatile* p);
long long _InterlockedDecrement64(long long volatile* p);
long long _InterlockedExchange64(long long volatile* p, long long v);
long long _InterlockedExchangeAdd64(long long volatile* p, long long v);
long long _InterlockedCompareExchange64(long long volatile* p, long long x, long long cmp);
long long _InterlockedAnd64(long long volatile* p, long long v);
long long _InterlockedOr64(long long volatile* p, long long v);
long long _InterlockedXor64(long long volatile* p, long long v);
void* _InterlockedExchangePointer(void* volatile* p, void* v);
void* _InterlockedCompareExchangePointer(void* volatile* p, void* x, void* cmp);
unsigned char _bittest(long const* base, long off);
unsigned char _bittestandset(long* base, long off);
unsigned char _bittestandreset(long* base, long off);
unsigned char _bittestandcomplement(long* base, long off);
unsigned char _interlockedbittestandset(long volatile* base, long off);
unsigned char _interlockedbittestandreset(long volatile* base, long off);
unsigned char _BitScanForward(unsigned long* idx, unsigned long mask);
unsigned char _BitScanReverse(unsigned long* idx, unsigned long mask);
#ifdef __cplusplus
}
#endif
#endif
