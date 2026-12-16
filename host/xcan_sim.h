/*
 * A simulated Zynq PS CAN controller (register level), on the simulated
 * CAN bus of mcp2515_sim.h as one of its nodes, for testing
 * linuxcnc/stmblcan's xcan.c without the board. Models what the driver
 * uses: reset (SRST) into configuration mode, CEN into normal mode,
 * BRPR/BTR written only in configuration mode, the 4 acceptance filters
 * (written only while disabled), the 64-frame TX FIFO (writing DW2 queues
 * a frame; sent in order; a frame nobody acknowledges stays and is
 * retried), the 64-frame RX FIFO (reading DW2 takes the frame; RXOFLW when
 * full), ISR / ICR (RXNEMP stays set while frames are left, TXFEMP while
 * the TX FIFO is empty), ECR. Not modelled: bus errors, bus-off, sleep,
 * loopback, timestamps, extended frames.
 */
#pragma once
#include <stdint.h>
#include "mcp2515_sim.h"

typedef struct {
  sim_node_t sn;    // its place on the bus (sn.txq is the TX FIFO)
  int present;      // 0: no controller at that address (reads 0, writes ignored)
  int config;       // configuration mode
  uint32_t srr, msr, brpr, btr, ier, isr, afr, afmr[4], afir[4];
  uint32_t tx_id, tx_dlc, tx_dw1;  // the frame being written
  can_frame_t rx[64];
  uint32_t rx_head, rx_tail;
  uint8_t tec, rec;
  uint32_t rx_lost;  // frames that found the RX FIFO full
} xcan_sim_t;

void xcan_sim_init(xcan_sim_t *x, sim_bus_t *bus);
uint32_t xcan_sim_rd(void *ctx, uint32_t off);           // xcan_rd_fn, ctx = xcan_sim_t*
void xcan_sim_wr(void *ctx, uint32_t off, uint32_t val);  // xcan_wr_fn
