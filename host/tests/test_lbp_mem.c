/*
 * shared/lbp_mem.h: an LBP remote's tables as RW requests see them (the
 * application's sserial parser and the bootloader's lbp_dev). Prints TAP.
 *
 * The application's parser read slave[address] for any 16-bit address (the
 * bound check was commented out), wrote only if address + n < size (the last
 * byte never), and stored writes without checking their CRC
 * (DEBUGNOTES 2026-12-03).
 */
#include "lbp_mem.h"
#include "crc8.h"
#include <stdio.h>
#include <string.h>

static int n, fails;

static void ok(int c, const char *name) {
  n++;
  fails += !c;
  printf("%s %d - lbp_mem: %s\n", c ? "ok" : "not ok", n, name);
}

int main(void) {
  // the table sits in front of other data: nothing may read or write it
  struct {
    uint8_t mem[16];
    uint8_t guard[16];
  } t;
  memset(t.guard, 0xa5, sizeof(t.guard));
  for(int i = 0; i < 16; i++) {
    t.mem[i] = (uint8_t)(i + 1);
  }
  uint8_t out[8];

  lbp_mem_read(t.mem, 16, 4, out, 4);
  ok(out[0] == 5 && out[3] == 8, "read inside the table");

  memset(out, 0xee, sizeof(out));
  lbp_mem_read(t.mem, 16, 14, out, 4);
  ok(out[0] == 15 && out[1] == 16 && out[2] == 0 && out[3] == 0, "read across the end: zeros past it");

  memset(out, 0xee, sizeof(out));
  lbp_mem_read(t.mem, 16, 0xffff, out, 8);
  int z = 1;
  for(int i = 0; i < 8; i++) {
    z &= out[i] == 0;
  }
  ok(z, "read at 0xffff: zeros, no access");

  uint8_t d[4] = {0xd0, 0xd1, 0xd2, 0xd3};
  ok(lbp_mem_write(t.mem, 16, 12, d, 4) == 1 && t.mem[12] == 0xd0 && t.mem[15] == 0xd3,
     "write that ends on the last byte (was refused: < instead of <=)");
  ok(lbp_mem_write(t.mem, 16, 15, d, 1) == 1 && t.mem[15] == 0xd0, "write the last byte alone");
  ok(lbp_mem_write(t.mem, 16, 14, d, 4) == 0 && t.mem[14] == 0xd2, "write across the end: refused, nothing written");
  ok(lbp_mem_write(t.mem, 16, 0xfffe, d, 4) == 0, "write at 0xfffe: refused");
  ok(lbp_mem_write(t.mem, 16, 17, d, 0) == 0, "write starting past the end: refused");
  int g = 1;
  for(int i = 0; i < 16; i++) {
    g &= t.guard[i] == 0xa5;
  }
  ok(g, "nothing past the table touched");

  // the application acknowledges a remote write with a bare 0x00, lbp_dev
  // with the CRC of no data: the same byte
  ok(crc8_finalize(crc8_init()) == 0x00, "the write ack 0x00 is the CRC of no data");

  printf("1..%d\n", n);
  return fails != 0;
}
