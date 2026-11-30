#ifndef FASTCOPY_H
#define FASTCOPY_H
#include <stdint.h>
void copy_out(uint8_t *dst,const volatile uint8_t *src,unsigned n);
void copy_in(volatile uint8_t *dst,const uint8_t *src,unsigned n);
uint32_t hash_bytes(uint32_t hash,const uint8_t *p,unsigned n);
#endif
