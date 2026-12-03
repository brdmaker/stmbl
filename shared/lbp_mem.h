/*
 * A smart-serial (Mesa LBP) remote's tables, as RW requests see them: the
 * bootloader's lbp_dev.c and the application's parser (src/comps/sserial.c).
 *
 * hostmot2 reads the discovery tables by address (strings byte by byte up
 * to their NUL), and an address in a request whose CRC is not checked can be
 * anything up to 0xffff: a read past the table answers zeros, never reads
 * past it. A write lands only if all of it fits.
 */
#pragma once
#include <stdint.h>

static inline void lbp_mem_read(const uint8_t *mem, uint32_t size, uint32_t addr, uint8_t *out, int n) {
  for(int i = 0; i < n; i++) {
    out[i] = addr + (uint32_t)i < size ? mem[addr + (uint32_t)i] : 0;
  }
}

// 1: written; 0: (part of it) outside the table, nothing written
static inline int lbp_mem_write(uint8_t *mem, uint32_t size, uint32_t addr, const uint8_t *data, int n) {
  if(n < 0 || addr > size || (uint32_t)n > size - addr) {
    return 0;
  }
  for(int i = 0; i < n; i++) {
    mem[addr + (uint32_t)i] = data[i];
  }
  return 1;
}
