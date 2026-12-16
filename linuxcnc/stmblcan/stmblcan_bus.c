/*
 * One CAN bus of stmblcan: see stmblcan_bus.h.
 */
#include "stmblcan_bus.h"
#include <stdio.h>
#include <string.h>

#define RXMAX XCAN_FIFO  // frames read in one period at most
#define TXMAX XCAN_FIFO

// ---- the controller, whichever it is ----
static int chip_init(stmblcan_bus_t *b, uint32_t osc_hz, uint32_t bitrate, const uint16_t *ids, int nids) {
  if(b->chip == STMBLCAN_XCAN) {
    return xcan_init(&b->xcan, bitrate, ids, nids);
  }
  return mcp2515_init(&b->mcp, osc_hz, bitrate, ids, nids);
}
static int chip_read(stmblcan_bus_t *b, can_frame_t *rx) {  // rx: RXMAX frames
  return b->chip == STMBLCAN_XCAN ? xcan_read(&b->xcan, rx, RXMAX) : mcp2515_read(&b->mcp, rx);
}
static int chip_write(stmblcan_bus_t *b, const can_frame_t *tx, int ntx) {
  return b->chip == STMBLCAN_XCAN ? xcan_write(&b->xcan, tx, ntx) : mcp2515_write(&b->mcp, tx, ntx);
}
static int chip_max_tx(const stmblcan_bus_t *b) {  // frames out a period, SYNC included
  return b->chip == STMBLCAN_XCAN ? XCAN_FIFO : 3;
}
static int chip_max_rx(const stmblcan_bus_t *b) {
  return b->chip == STMBLCAN_XCAN ? XCAN_FIFO : 2;
}
int stmblcan_bus_max_nodes(const stmblcan_bus_t *b) {
  return b->chip == STMBLCAN_XCAN ? STMBLCAN_NODES : 2;
}
uint32_t stmblcan_bus_tx_late(const stmblcan_bus_t *b) {
  return b->chip == STMBLCAN_XCAN ? b->xcan.tx_late : b->mcp.tx_late;
}
uint32_t stmblcan_bus_rx_overflow(const stmblcan_bus_t *b) {
  return b->chip == STMBLCAN_XCAN ? b->xcan.rx_overflow : b->mcp.rx_overflow;
}
uint8_t stmblcan_bus_tec(const stmblcan_bus_t *b) {
  return b->chip == STMBLCAN_XCAN ? b->xcan.tec : b->mcp.tec;
}
uint8_t stmblcan_bus_rec(const stmblcan_bus_t *b) {
  return b->chip == STMBLCAN_XCAN ? b->xcan.rec : b->mcp.rec;
}

// a classic frame with an 11-bit ID, worst-case stuffing: bits on the wire
static uint32_t frame_bits(int dlc) {
  return (uint32_t)(47 + 8 * dlc + (34 + 8 * dlc - 1) / 4);
}

int stmblcan_bus_add(stmblcan_bus_t *b, const candesc_t *d) {
  if(d->stmbl) {
    if(b->nnodes >= stmblcan_bus_max_nodes(b)) {
      return -1;
    }
    b->node[b->nnodes++] = (stmblcan_node_t){.node = d->node, .vel_scale = d->vel_scale};
    return 0;
  }
  if(b->ndevs >= STMBLCAN_DEVS) {
    return -1;
  }
  stmblcan_dev_t *v = &b->dev[b->ndevs++];
  memset(v, 0, sizeof(*v));
  v->desc = *d;
  return 0;
}

static int tx_due(const stmblcan_dev_t *v, int f, uint32_t period) {
  const candesc_frame_t *fr = &v->desc.frame[f];
  return fr->dir == CD_TX && (period + v->phase[f]) % fr->every == 0;
}

int stmblcan_bus_check(stmblcan_bus_t *b, char *err, int errlen) {
  // stagger the generic tx frames that are not sent every period
  int k = 0;
  for(int i = 0; i < b->ndevs; i++) {
    for(int f = 0; f < b->dev[i].desc.nframes; f++) {
      b->dev[i].phase[f] = (uint8_t)(b->dev[i].desc.frame[f].every > 1 ? k++ % b->dev[i].desc.frame[f].every : 0);
    }
  }
  int worst_tx = 0, worst_rx = 0;
  uint32_t worst_bits = 0;
  for(uint32_t p = 0; p < 2520; p++) {  // 2520: every period pattern of every 1..10 repeats
    int tx = b->nnodes + (b->nnodes ? 1 : 0), rx = b->nnodes;
    uint32_t bits = (uint32_t)b->nnodes * 2 * frame_bits(8) + (b->nnodes ? frame_bits(1) : 0);
    for(int i = 0; i < b->ndevs; i++) {
      for(int f = 0; f < b->dev[i].desc.nframes; f++) {
        const candesc_frame_t *fr = &b->dev[i].desc.frame[f];
        int due = fr->dir == CD_TX ? tx_due(&b->dev[i], f, p) : (p % fr->every) == 0;  // rx: assume they meet
        if(fr->dir == CD_TX) {
          tx += due;
        } else {
          rx += due;
        }
        bits += due ? frame_bits(fr->dlc) : 0;
      }
    }
    worst_tx   = tx > worst_tx ? tx : worst_tx;
    worst_rx   = rx > worst_rx ? rx : worst_rx;
    worst_bits = bits > worst_bits ? bits : worst_bits;
  }
  const char *chip = b->chip == STMBLCAN_XCAN ? "the Zynq CAN controller" : "the MCP2515";
  if(worst_tx > chip_max_tx(b)) {
    snprintf(err, (size_t)errlen, "%d frames to send in one period: %s has %d transmit buffers (SYNC included)",
             worst_tx, chip, chip_max_tx(b));
    return -1;
  }
  if(worst_rx > chip_max_rx(b)) {
    snprintf(err, (size_t)errlen, "%d frames to receive in one period: %s has %d receive buffers", worst_rx, chip,
             chip_max_rx(b));
    return -1;
  }
  if(b->bitrate && b->period_us) {
    uint32_t us = (uint32_t)((uint64_t)worst_bits * 1000000u / b->bitrate);
    if(us > b->period_us) {
      snprintf(err, (size_t)errlen, "%d frames out and %d in take up to %u us of bus time at %u bit/s: the period is %u us",
               worst_tx, worst_rx, us, b->bitrate, b->period_us);
      return -1;
    }
  }
  return 0;
}

// the identifiers to accept: the stmbl feedback, the generic rx frames
static int rx_ids(const stmblcan_bus_t *b, uint16_t *ids, int max) {
  int n = 0;
  for(int i = 0; i < b->nnodes && n < max; i++) {
    ids[n++] = (uint16_t)CANP_FB_ID(b->node[i].node);
  }
  for(int i = 0; i < b->ndevs; i++) {
    for(int f = 0; f < b->dev[i].desc.nframes && n < max; f++) {
      if(b->dev[i].desc.frame[f].dir == CD_RX) {
        ids[n++] = b->dev[i].desc.frame[f].id;
      }
    }
  }
  return n;
}

int stmblcan_bus_discover(stmblcan_bus_t *b, uint32_t osc_hz, uint32_t bitrate, int node, char *buf, int len,
                          void (*wait)(void *ctx, int us), void *ctx) {
  uint16_t id = (uint16_t)CANP_DESC_RSP_ID(node);
  if(chip_init(b, osc_hz, bitrate, &id, 1) < 0) {
    return -1;
  }
  int n = 0;
  for(uint8_t blk = 0; blk < 40; blk++) {
    can_frame_t rq = {.id = (uint16_t)CANP_DESC_REQ_ID(node), .dlc = 2, .d = {CANP_DESC_READ, blk}};
    can_frame_t rx[RXMAX];
    int got = 0;
    for(int tries = 0; tries < 3 && !got; tries++) {
      chip_read(b, rx);  // drop anything stale
      if(chip_write(b, &rq, 1) < 0) {
        return -1;
      }
      for(int t = 0; t < 10 && !got; t++) {  // up to 10 ms for an answer
        wait(ctx, 1000);
        int nr = chip_read(b, rx);
        for(int r = 0; r < nr; r++) {
          if(rx[r].id == id && rx[r].dlc == 8 && rx[r].d[0] == blk) {
            for(int i = 0; i < CANP_DESC_CHUNK && n < len - 1; i++) {
              buf[n++] = (char)rx[r].d[1 + i];
            }
            got = 1;
          }
        }
      }
    }
    if(!got) {
      buf[n < len ? n : len - 1] = 0;
      return -2;
    }
    if(memchr(buf + (n > CANP_DESC_CHUNK ? n - CANP_DESC_CHUNK : 0), 0, (size_t)(n > CANP_DESC_CHUNK ? CANP_DESC_CHUNK : n))) {
      return 0;  // the ending 0 came
    }
  }
  buf[len - 1] = 0;
  return 0;
}

int stmblcan_bus_init(stmblcan_bus_t *b, uint32_t osc_hz, uint32_t bitrate) {
  b->counter = 0;
  b->periods = 0;
  if(b->timeout == 0) {
    b->timeout = 10;
  }
  for(int i = 0; i < b->nnodes; i++) {
    stmblcan_node_t *n = &b->node[i];
    n->present         = 0;
    n->age             = b->timeout;
    sscon_reset(&n->con);
  }
  for(int i = 0; i < b->ndevs; i++) {
    b->dev[i].present = 0;
    b->dev[i].age     = b->timeout;
  }
  uint16_t ids[STMBLCAN_NODES + STMBLCAN_DEVS * CANDESC_FRAMES];
  int nids = rx_ids(b, ids, b->chip == STMBLCAN_XCAN ? (int)(sizeof(ids) / sizeof(ids[0])) : 6);
  return chip_init(b, osc_hz, bitrate, ids, nids);
}

int stmblcan_bus_read(stmblcan_bus_t *b) {
  can_frame_t rx[RXMAX];
  int nrx = chip_read(b, rx);
  if(nrx < 0) {
    return nrx;
  }
  int got[STMBLCAN_NODES] = {0};
  for(int r = 0; r < nrx; r++) {
    int known = 0;
    for(int i = 0; i < b->nnodes; i++) {
      stmblcan_node_t *n = &b->node[i];
      // the feedback in the chip answers the last SYNC sent (b->counter)
      if(rx[r].id == CANP_FB_ID(n->node) && !canp_fb_decode(&rx[r], &n->fb, n->vel_scale, b->counter, n->slots)) {
        got[i] = known = 1;
        n->fb_frames++;
      }
    }
    for(int i = 0; i < b->ndevs && !known; i++) {
      stmblcan_dev_t *v = &b->dev[i];
      for(int f = 0; f < v->desc.nframes; f++) {
        const candesc_frame_t *fr = &v->desc.frame[f];
        if(fr->dir == CD_RX && rx[r].id == fr->id && rx[r].dlc >= fr->dlc) {
          candesc_decode(fr, &rx[r], v->val[f]);
          v->rx_frames++;
          v->age     = 0;
          v->present = 1;
          known      = 1;
        }
      }
    }
    if(!known) {
      b->foreign++;
    }
  }
  for(int i = 0; i < b->ndevs; i++) {
    stmblcan_dev_t *v = &b->dev[i];
    if(v->age > 0 || v->rx_frames == 0) {  // nothing from it this period
      if(++v->age >= b->timeout + 10) {      // (its frames may come every few periods)
        v->present = 0;
      }
    }
  }
  for(int i = 0; i < b->nnodes; i++) {
    stmblcan_node_t *n = &b->node[i];
    n->index_found = got[i] && n->sent_index && !n->fb.index;
    if(got[i]) {
      n->age     = 0;
      n->present = 1;
    } else {
      if(b->periods > 0 && n->present) {
        n->missed++;
      }
      if(++n->age >= b->timeout) {
        n->present = 0;
      }
    }
  }
  b->periods++;
  if((b->periods & 255) == 0) {
    if(b->chip == STMBLCAN_XCAN) {
      xcan_errors(&b->xcan);
    } else {
      mcp2515_errors(&b->mcp);
    }
  }
  return 0;
}

int stmblcan_bus_write(stmblcan_bus_t *b) {
  can_frame_t tx[TXMAX];
  int ntx = 0, max = chip_max_tx(b);
  b->counter++;
  for(int i = 0; i < b->nnodes && ntx < max - 1; i++) {
    stmblcan_node_t *n = &b->node[i];
    if(n->con_internal) {
      n->cmd.con = sscon_frame(&n->con, n->fb.con);  // the drive's last field in, ours out
    }
    canp_cmd_encode(&tx[ntx++], n->node, &n->cmd, n->vel_scale);
    n->sent_index = n->cmd.index_enable;
  }
  for(int i = 0; i < b->ndevs; i++) {
    stmblcan_dev_t *v = &b->dev[i];
    for(int f = 0; f < v->desc.nframes && ntx < max - (b->nnodes ? 1 : 0); f++) {
      if(tx_due(v, f, b->periods)) {
        candesc_encode(&v->desc.frame[f], v->val[f], &tx[ntx++]);
      }
    }
  }
  if(b->nnodes) {
    canp_sync(&tx[ntx++], b->counter);  // last: the drives apply what came before it
  }
  return chip_write(b, tx, ntx);
}

int stmblcan_bus_cycle(stmblcan_bus_t *b) {
  int r = stmblcan_bus_read(b);
  return r < 0 ? r : stmblcan_bus_write(b);
}
