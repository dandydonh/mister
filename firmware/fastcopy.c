/* PERF: hot bulk helpers, built -O1 (gcc -Os rewrites the shift-add hash multiply back into a ~35-clock soft mul). */
#include <stdint.h>
#include "fastcopy.h"
/* PERF: bulk copy helpers. Word path when everything is 4-byte aligned (SDRAM costs ~10 clocks per access, so
 * one 32-bit access instead of four byte accesses; the byte image is identical either way). */
void copy_out(uint8_t *dst,const volatile uint8_t *src,unsigned n) {
  if(!(((uintptr_t)dst|(uintptr_t)src)&3)) {
    uint32_t *d=(uint32_t*)dst;const volatile uint32_t *s=(const volatile uint32_t*)src;
    for(;n>=4;n-=4)*d++=*s++;
    dst=(uint8_t*)d;src=(const volatile uint8_t*)s;
  }
  while(n--)*dst++=*src++;
}
void copy_in(volatile uint8_t *dst,const uint8_t *src,unsigned n) {
  if(!(((uintptr_t)dst|(uintptr_t)src)&3)) {
    volatile uint32_t *d=(volatile uint32_t*)dst;const uint32_t *s=(const uint32_t*)src;
    for(;n>=4;n-=4)*d++=*s++;
    dst=(volatile uint8_t*)d;src=(const uint8_t*)s;
  }
  while(n--)*dst++=*src++;
}

/* FNV-1a. PERF: the multiply by 16777619 (= 1+2+16+128+256+(1<<24)) is done with shifts; the soft CPU's multiplier takes ~35 clocks. */
uint32_t hash_bytes(uint32_t hash,const uint8_t *p,unsigned n) {
#ifndef NO_FAST_MUL_HW
  while(n--)hash=(hash^*p++)*16777619U;   /* single hardware multiply (RTL parameter FAST_MUL=1 makes it ~5 clocks; with FAST_MUL=0 it is ~35 clocks but still correct) */
#else
  while(n--){uint32_t t=hash^*p++;hash=t+(t<<1)+(t<<4)+(t<<7)+(t<<8)+(t<<24);}
#endif
  return hash;
}
