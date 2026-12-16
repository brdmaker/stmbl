/*
 * Simulated Zynq PS CAN controller: see xcan_sim.h.
 */
#include "xcan_sim.h"
#include "xcan.h"
#include <string.h>

#define FIFO 64

static void reset(xcan_sim_t *x) {
  x->srr = x->msr = x->brpr = x->btr = x->ier = x->isr = x->afr = 0;
  memset(x->afmr, 0, sizeof(x->afmr));
  memset(x->afir, 0, sizeof(x->afir));
  x->rx_head = x->rx_tail = 0;
  x->sn.ntx               = 0;
  x->config               = 1;
  x->tec = x->rec = 0;
}

static int accepts(const xcan_sim_t *x, uint16_t id) {
  if(!(x->afr & 0xF)) {
    return 1;  // no filter enabled: every frame
  }
  uint32_t idr = (uint32_t)id << XCAN_IDR_ID1_SHIFT;
  for(int i = 0; i < 4; i++) {
    if((x->afr >> i & 1) && (idr & x->afmr[i]) == (x->afir[i] & x->afmr[i])) {
      return 1;
    }
  }
  return 0;
}

static void on_frame(sim_node_t *n, const can_frame_t *f) {
  xcan_sim_t *x = n->ctx;
  if(!x->present || x->config || !accepts(x, f->id)) {
    return;
  }
  if(x->rx_head - x->rx_tail >= FIFO) {
    x->rx_lost++;
    x->isr |= XCAN_IXR_RXOFLW;
    return;
  }
  x->rx[x->rx_head++ % FIFO] = *f;
  x->isr |= XCAN_IXR_RXNEMP | 0x10;  // RXOK
}

void xcan_sim_init(xcan_sim_t *x, sim_bus_t *bus) {
  memset(x, 0, sizeof(*x));
  x->sn.rx  = on_frame;
  x->sn.ctx = x;
  x->present = 1;
  reset(x);
  bus->node[bus->nnode++] = &x->sn;
}

static uint32_t isr(const xcan_sim_t *x) {
  uint32_t v = x->isr & ~(uint32_t)(XCAN_IXR_RXNEMP | XCAN_IXR_TXFEMP);
  v |= x->rx_head != x->rx_tail ? XCAN_IXR_RXNEMP : 0;
  v |= x->sn.ntx == 0 ? XCAN_IXR_TXFEMP : 0;
  return v;
}

static const can_frame_t *rx_front(const xcan_sim_t *x) {
  return x->rx_head != x->rx_tail ? &x->rx[x->rx_tail % FIFO] : 0;
}

static uint32_t word(const can_frame_t *f, int k) {  // DW1 (k 0) or DW2 (k 1), byte 0 in bits 31..24
  return (uint32_t)f->d[4 * k] << 24 | (uint32_t)f->d[4 * k + 1] << 16 | (uint32_t)f->d[4 * k + 2] << 8 |
         f->d[4 * k + 3];
}

uint32_t xcan_sim_rd(void *ctx, uint32_t off) {
  xcan_sim_t *x = ctx;
  if(!x->present) {
    return 0;
  }
  const can_frame_t *f = rx_front(x);
  switch(off) {
    case XCAN_SRR: return x->srr;
    case XCAN_MSR: return x->msr;
    case XCAN_BRPR: return x->brpr;
    case XCAN_BTR: return x->btr;
    case XCAN_ECR: return (uint32_t)x->tec | (uint32_t)x->rec << 8;
    case XCAN_SR:
      return (x->config ? XCAN_SR_CONFIG : XCAN_SR_NORMAL | 0x80) |  // ESTAT 01: error active
             (x->sn.ntx >= FIFO ? XCAN_SR_TXFLL : 0);
    case XCAN_ISR: return isr(x);
    case XCAN_IER: return x->ier;
    case XCAN_AFR: return x->afr;
    case XCAN_RXFIFO: return f ? (uint32_t)f->id << XCAN_IDR_ID1_SHIFT : 0;
    case XCAN_RXFIFO + 4: return f ? (uint32_t)f->dlc << XCAN_DLCR_SHIFT : 0;
    case XCAN_RXFIFO + 8: return f ? word(f, 0) : 0;
    case XCAN_RXFIFO + 12:
      if(!f) {
        x->isr |= 0x20;  // RXUFLW
        return 0;
      }
      x->rx_tail++;  // reading the last word takes the frame
      return word(f, 1);
    default:
      for(int i = 0; i < 4; i++) {
        if(off == (uint32_t)XCAN_AFMR(i)) {
          return x->afmr[i];
        }
        if(off == (uint32_t)XCAN_AFIR(i)) {
          return x->afir[i];
        }
      }
      return 0;
  }
}

void xcan_sim_wr(void *ctx, uint32_t off, uint32_t v) {
  xcan_sim_t *x = ctx;
  if(!x->present) {
    return;
  }
  switch(off) {
    case XCAN_SRR:
      if(v & XCAN_SRR_SRST) {
        reset(x);
        return;
      }
      x->srr    = v & XCAN_SRR_CEN;
      x->config = !(v & XCAN_SRR_CEN);
      return;
    case XCAN_MSR:
      if(x->config) {
        x->msr = v & 3;
      }
      return;
    case XCAN_BRPR:
      if(x->config) {
        x->brpr = v & 0xFF;
      }
      return;
    case XCAN_BTR:
      if(x->config) {
        x->btr = v & 0x1FF;
      }
      return;
    case XCAN_ESR: return;
    case XCAN_IER: x->ier = v & XCAN_IXR_ALL; return;
    case XCAN_ICR: x->isr &= ~v; return;  // RXNEMP / TXFEMP: set again while their condition holds
    case XCAN_AFR: x->afr = v & 0xF; return;
    case XCAN_TXFIFO: x->tx_id = v; return;
    case XCAN_TXFIFO + 4: x->tx_dlc = v; return;
    case XCAN_TXFIFO + 8: x->tx_dw1 = v; return;
    case XCAN_TXFIFO + 12: {
      if(x->sn.ntx >= FIFO) {
        x->isr |= 0x4;  // TXFLL: the frame is lost
        return;
      }
      can_frame_t f = {.id = (uint16_t)(x->tx_id >> XCAN_IDR_ID1_SHIFT), .dlc = (uint8_t)(x->tx_dlc >> XCAN_DLCR_SHIFT)};
      for(int k = 0; k < 4; k++) {
        f.d[k]     = (uint8_t)(x->tx_dw1 >> (24 - 8 * k));
        f.d[4 + k] = (uint8_t)(v >> (24 - 8 * k));
      }
      x->sn.txq[x->sn.ntx++] = f;
      return;
    }
    default:
      for(int i = 0; i < 4; i++) {
        if(x->afr >> i & 1) {
          continue;  // only while the filter is disabled
        }
        if(off == (uint32_t)XCAN_AFMR(i)) {
          x->afmr[i] = v;
        }
        if(off == (uint32_t)XCAN_AFIR(i)) {
          x->afir[i] = v;
        }
      }
      return;
  }
}
