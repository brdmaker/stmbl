/*
 * The Zynq-7000's own CAN controllers (PS CAN0 / CAN1, "CANPS"), driven
 * directly from LinuxCNC's realtime thread on the board's ARM, as the
 * MCP2515 driver does on the Pi (docs/can_support.md, "Zynq: the PS CAN
 * controllers"). Polled once per servo period, no interrupts, no SocketCAN
 * in the loop: the kernel's xilinx_can driver is unbound first
 * (zcan_takeover.sh), stmblcan maps the registers through /dev/mem.
 *
 * Register access goes through two callbacks: the mapped registers on
 * the board, a simulated controller in the host tests (host/xcan_sim.c).
 *
 * Per period, at the start of the servo thread (xcan_read):
 *   - everything in the RX FIFO (up to max frames): ID, DLC, DW1, DW2
 *     each, then RXNEMP cleared (it stays set while frames are left)
 * and at its end (xcan_write):
 *   - if last period's frames are not all out (TXFEMP not set since):
 *     counted late (all of them), the controller reset and set up again:
 *     the TX FIFO has no abort, and a stale command must not go out later
 *   - the frames into the TX FIFO, in this order (the FIFO sends them in
 *     order: SYNC last), TXFEMP cleared
 * Receive: the expected identifiers only, on the 4 acceptance filters
 * (more than 4: no filter, the FIFO takes 64 and stmblcan reads all).
 *
 * Registers: Zynq-7000 TRM (UG585) ch. 18 and appendix B.5; the same map
 * as the kernel's drivers/net/can/xilinx_can.c (xcan_zynq_data).
 */
#pragma once
#include <stdint.h>
#include "canproto.h"

typedef uint32_t (*xcan_rd_fn)(void *ctx, uint32_t off);
typedef void (*xcan_wr_fn)(void *ctx, uint32_t off, uint32_t val);

#define XCAN_FIFO 64  // TX and RX FIFO depth (CANPS)
#define XCAN_FILTERS 4

typedef struct {
  xcan_rd_fn rd;
  xcan_wr_fn wr;
  void *ctx;
  uint32_t clk_hz;  // the CAN reference clock (SLCR CAN_CLK_CTRL)
  // the set-up, kept for a reset after a late period
  uint32_t brpr, btr, afr, afmr[XCAN_FILTERS], afir[XCAN_FILTERS];
  int sent;  // frames written last period
  // counters
  uint32_t rd_calls, wr_calls;  // register accesses, all time
  uint32_t rx_frames, tx_frames;
  uint32_t tx_late;      // frames not all out a period later (reset)
  uint32_t rx_overflow;  // RXOFLW seen: frames lost
  uint32_t resets;       // controller resets after a late period
  uint8_t tec, rec;      // the last error counters read
  uint32_t sr;           // SR at the last xcan_errors
} xcan_t;

// registers
#define XCAN_SRR 0x00
#define XCAN_MSR 0x04
#define XCAN_BRPR 0x08
#define XCAN_BTR 0x0C
#define XCAN_ECR 0x10
#define XCAN_ESR 0x14
#define XCAN_SR 0x18
#define XCAN_ISR 0x1C
#define XCAN_IER 0x20
#define XCAN_ICR 0x24
#define XCAN_TXFIFO 0x30  // ID, DLC, DW1, DW2 (writing DW2 queues the frame)
#define XCAN_RXFIFO 0x50  // ID, DLC, DW1, DW2
#define XCAN_AFR 0x60
#define XCAN_AFMR(i) (0x64 + 8 * (i))
#define XCAN_AFIR(i) (0x68 + 8 * (i))
// bits
#define XCAN_SRR_CEN 0x2
#define XCAN_SRR_SRST 0x1
#define XCAN_MSR_LBACK 0x2
#define XCAN_SR_CONFIG 0x01
#define XCAN_SR_NORMAL 0x08
#define XCAN_SR_ESTAT 0x180  // 01 error active, 10 bus off, 11 error passive
#define XCAN_SR_TXFLL 0x400
#define XCAN_IXR_TXFEMP 0x4000
#define XCAN_IXR_BSOFF 0x0200
#define XCAN_IXR_ERROR 0x0100
#define XCAN_IXR_RXNEMP 0x0080
#define XCAN_IXR_RXOFLW 0x0040
#define XCAN_IXR_TXOK 0x0002
#define XCAN_IXR_ALL 0x7FFF
#define XCAN_IDR_ID1_SHIFT 21
#define XCAN_IDR_ID1 0xFFE00000u
#define XCAN_IDR_IDE 0x00080000u
#define XCAN_DLCR_SHIFT 28

// BRPR and BTR for clk_hz and bitrate: 8..20 time quanta (TS1 <= 16,
// TS2 <= 8), sample point ~75 % as the MCP2515 driver's; 0 ok, -1 not possible
int xcan_timing(uint32_t clk_hz, uint32_t bitrate, uint32_t *brpr, uint32_t *btr);
// reset, timing, filters (ids: up to 4 exact; more, or nids 0: any frame),
// interrupts off (polled), normal mode. 0 ok; -1 timing, -2 no config
// mode after the reset, -3 the registers do not read back (no controller),
// -4 not in normal mode (bus held dominant? no transceiver?)
int xcan_init(xcan_t *x, uint32_t bitrate, const uint16_t *ids, int nids);
// the frames received since the last read, up to max: the number
int xcan_read(xcan_t *x, can_frame_t *rx, int max);
// up to XCAN_FIFO frames to send, in this order; 0 ok, -1 the FIFO is full
int xcan_write(xcan_t *x, const can_frame_t *tx, int ntx);
// the error counters and state into x (every few hundred periods)
int xcan_errors(xcan_t *x);
