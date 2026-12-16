/*
 * One CAN bus of stmblcan, LinuxCNC's side, without HAL: the servo
 * period's exchange on one CAN controller (shared/canproto.h frames): an
 * MCP2515 on SPI (the Pi) or a Zynq PS CAN controller (xcan.h). The HAL
 * component wraps this; the host tests run it against simulated chips.
 *
 * Per period:
 *   - stmblcan_bus_read, at the start of the servo thread: the feedback
 *     received since the last period, answering the last SYNC
 *   - stmblcan_bus_write, at its end: the commands and a SYNC with the
 *     next counter, commands first, SYNC last (MCP2515: TXB0, TXB1,
 *     TXB2; Zynq: in this order through the TX FIFO). The
 *     drives apply the newest command at SYNC and answer it with their
 *     feedback.
 * A node that has not answered for `timeout` periods is not present.
 */
#pragma once
#include <stdint.h>
#include "canproto.h"
#include "mcp2515.h"
#include "xcan.h"
#include "sscon.h"
#include "candesc.h"

#define STMBLCAN_NODES 8  // per bus at most (the MCP2515: 2, its receive buffers)
#define STMBLCAN_DEVS 2   // generic (described) devices per bus

typedef struct {
  int node;         // CAN node ID 1..127
  float vel_scale;  // full scale of vel_cmd / vel_fb
  canp_cmd_t cmd;   // to send (the HAL pins)
  canp_fb_t fb;     // received
  float slots[CANP_SLOTS];
  int present;
  uint32_t age;      // periods since the last feedback
  uint32_t fb_frames, missed;
  uint8_t sent_index;   // index_enable in the command sent last period
  uint8_t index_found;  // this period: the drive answered that command with
                        // the index no longer armed (it found it): LinuxCNC's
                        // index-enable goes false, as hm2 does
  sscon_t con;       // this drive's console (LinuxCNC's end), if con_internal
  int con_internal;  // 0: cmd.con / fb.con are handled outside (HAL pins, sserialterm)
} stmblcan_node_t;

// a device without our firmware, from its description (candesc.h): its
// frames' fields as values (the HAL pins)
typedef struct {
  candesc_t desc;
  float val[CANDESC_FRAMES][CANDESC_FIELDS];
  uint8_t phase[CANDESC_FRAMES];  // tx frames with every > 1: staggered
  int present;
  uint32_t age, rx_frames, missed;
} stmblcan_dev_t;

enum { STMBLCAN_MCP2515 = 0, STMBLCAN_XCAN = 1 };

typedef struct {
  int chip;        // STMBLCAN_MCP2515 (mcp) or STMBLCAN_XCAN (xcan)
  mcp2515_t mcp;
  xcan_t xcan;
  uint32_t bitrate, period_us;  // for the bus-time check (0: not checked)
  stmblcan_node_t node[STMBLCAN_NODES];
  int nnodes;
  stmblcan_dev_t dev[STMBLCAN_DEVS];
  int ndevs;
  uint8_t counter;   // the SYNC counter of the last period
  uint32_t periods, timeout;
  uint32_t foreign;  // frames received that belong to no node
} stmblcan_bus_t;

// drives a bus can take: the MCP2515 2 (its receive buffers), the Zynq 8
int stmblcan_bus_max_nodes(const stmblcan_bus_t *b);
// the controller's counters, whichever it is
uint32_t stmblcan_bus_tx_late(const stmblcan_bus_t *b);
uint32_t stmblcan_bus_rx_overflow(const stmblcan_bus_t *b);
uint8_t stmblcan_bus_tec(const stmblcan_bus_t *b);
uint8_t stmblcan_bus_rec(const stmblcan_bus_t *b);
// add a described device (a file, or what discovery found): a stmbl
// profile becomes a node, anything else a generic device. 0 ok, < 0 full
int stmblcan_bus_add(stmblcan_bus_t *b, const candesc_t *d);
// does a period fit the controller? MCP2515: at most 3 frames out (SYNC
// included) and 2 in, in the worst period; Zynq: its 64-frame FIFOs. With
// bitrate and period_us set, also the bus time: every frame of the worst
// period (worst-case stuffing) within the period. Generic tx frames with
// every > 1 are staggered. 0 ok, else -1 with the reason in err
int stmblcan_bus_check(stmblcan_bus_t *b, char *err, int errlen);
// MCP2515: osc_hz its crystal; Zynq: unused (xcan.clk_hz).
// 0 ok, < 0 the chip did not initialise (mcp2515_init, xcan_init)
int stmblcan_bus_init(stmblcan_bus_t *b, uint32_t osc_hz, uint32_t bitrate);
// discovery, before stmblcan_bus_init: ask node for its description. The
// chip is set up for it and left so (stmblcan_bus_init sets it up again).
// wait(ctx, us) lets the bus run (a sleep on the Pi, the simulated bus in
// tests). 0 ok (text in buf), -1 no chip, -2 no answer
int stmblcan_bus_discover(stmblcan_bus_t *b, uint32_t osc_hz, uint32_t bitrate, int node, char *buf, int len,
                          void (*wait)(void *ctx, int us), void *ctx);
// < 0 on an SPI error
int stmblcan_bus_read(stmblcan_bus_t *b);
int stmblcan_bus_write(stmblcan_bus_t *b);
int stmblcan_bus_cycle(stmblcan_bus_t *b);  // both (tests)
