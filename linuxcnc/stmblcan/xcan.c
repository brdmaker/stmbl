/*
 * Zynq PS CAN controller from the servo thread: see xcan.h.
 */
#include "xcan.h"
#include <string.h>

#define RD(r) (x->rd_calls++, x->rd(x->ctx, (r)))
#define WR(r, v) (x->wr_calls++, x->wr(x->ctx, (r), (v)))

int xcan_timing(uint32_t clk_hz, uint32_t bitrate, uint32_t *brpr, uint32_t *btr) {
  if(!bitrate) {
    return -1;
  }
  for(uint32_t nq = 20; nq >= 8; nq--) {  // the most quanta that divide the clock
    uint64_t per = (uint64_t)bitrate * nq;
    if(clk_hz % per) {
      continue;
    }
    uint32_t brp = (uint32_t)(clk_hz / per);
    if(brp < 1 || brp > 256) {
      continue;
    }
    uint32_t ts2 = nq - (nq * 3 + 2) / 4;  // sample point ~75 %
    uint32_t ts1 = nq - 1 - ts2;
    if(ts1 < 1 || ts1 > 16 || ts2 < 1 || ts2 > 8) {
      continue;
    }
    uint32_t sjw = ts2 / 2 ? ts2 / 2 : 1;
    sjw          = sjw > 4 ? 4 : sjw;
    *brpr        = brp - 1;
    *btr         = (ts1 - 1) | (ts2 - 1) << 4 | (sjw - 1) << 7;
    return 0;
  }
  return -1;
}

// reset and set up from x's registers, CEN last; wait: polls for normal mode
static int setup(xcan_t *x, int wait) {
  WR(XCAN_SRR, XCAN_SRR_SRST);
  int t;
  for(t = 0; t < 1000 && !(RD(XCAN_SR) & XCAN_SR_CONFIG); t++) {
  }
  if(t == 1000) {
    return -2;
  }
  WR(XCAN_BRPR, x->brpr);
  WR(XCAN_BTR, x->btr);
  if((RD(XCAN_BRPR) & 0xFF) != x->brpr || (RD(XCAN_BTR) & 0x1FF) != x->btr) {
    return -3;
  }
  WR(XCAN_AFR, 0);  // the filters change only while disabled
  for(int i = 0; i < XCAN_FILTERS; i++) {
    WR(XCAN_AFMR(i), x->afmr[i]);
    WR(XCAN_AFIR(i), x->afir[i]);
  }
  WR(XCAN_AFR, x->afr);
  WR(XCAN_IER, 0);  // polled
  WR(XCAN_ICR, XCAN_IXR_ALL);
  WR(XCAN_MSR, 0);  // normal (not loopback, not sleep)
  WR(XCAN_SRR, XCAN_SRR_CEN);
  if(!wait) {
    return 0;
  }
  // normal mode once it has seen 11 recessive bits
  for(t = 0; t < 100000 && !(RD(XCAN_SR) & XCAN_SR_NORMAL); t++) {
  }
  return t == 100000 ? -4 : 0;
}

int xcan_init(xcan_t *x, uint32_t bitrate, const uint16_t *ids, int nids) {
  if(xcan_timing(x->clk_hz, bitrate, &x->brpr, &x->btr)) {
    return -1;
  }
  x->afr = 0;
  memset(x->afmr, 0, sizeof(x->afmr));
  memset(x->afir, 0, sizeof(x->afir));
  if(nids > 0 && nids <= XCAN_FILTERS) {
    for(int i = 0; i < nids; i++) {
      x->afmr[i] = XCAN_IDR_ID1 | XCAN_IDR_IDE;  // the 11-bit ID, standard frames only
      x->afir[i] = (uint32_t)(ids[i] & 0x7FF) << XCAN_IDR_ID1_SHIFT;
      x->afr |= 1u << i;
    }
  }
  x->sent = 0;
  return setup(x, 1);
}

int xcan_read(xcan_t *x, can_frame_t *rx, int max) {
  int n         = 0;
  uint32_t isr  = RD(XCAN_ISR);
  if(isr & XCAN_IXR_RXOFLW) {
    x->rx_overflow++;
    WR(XCAN_ICR, XCAN_IXR_RXOFLW);
  }
  for(int k = 0; k < XCAN_FIFO && n < max && (isr & XCAN_IXR_RXNEMP); k++) {
    uint32_t id  = RD(XCAN_RXFIFO);
    uint32_t dlc = RD(XCAN_RXFIFO + 4) >> XCAN_DLCR_SHIFT;
    uint32_t d1  = RD(XCAN_RXFIFO + 8);
    uint32_t d2  = RD(XCAN_RXFIFO + 12);  // the last word: the frame leaves the FIFO
    WR(XCAN_ICR, XCAN_IXR_RXNEMP);        // stays set while frames are left
    if(!(id & XCAN_IDR_IDE)) {            // extended frames are not ours
      can_frame_t *f = &rx[n++];
      f->id          = (uint16_t)(id >> XCAN_IDR_ID1_SHIFT);
      f->dlc         = (uint8_t)(dlc > 8 ? 8 : dlc);
      for(int i = 0; i < 4; i++) {
        f->d[i]     = (uint8_t)(d1 >> (24 - 8 * i));
        f->d[4 + i] = (uint8_t)(d2 >> (24 - 8 * i));
      }
      x->rx_frames++;
    }
    isr = RD(XCAN_ISR);
  }
  return n;
}

int xcan_write(xcan_t *x, const can_frame_t *tx, int ntx) {
  if(ntx > XCAN_FIFO) {
    return -1;
  }
  if(x->sent > 0 && !(RD(XCAN_ISR) & XCAN_IXR_TXFEMP)) {
    // last period's frames are not all out (no ACK, a full bus): the FIFO
    // has no abort, so start over rather than send stale commands later
    x->tx_late += (uint32_t)x->sent;
    x->resets++;
    setup(x, 0);
  }
  for(int i = 0; i < ntx; i++) {
    const can_frame_t *f = &tx[i];
    uint32_t d1 = 0, d2 = 0;
    for(int k = 0; k < 4; k++) {
      d1 |= (uint32_t)f->d[k] << (24 - 8 * k);
      d2 |= (uint32_t)f->d[4 + k] << (24 - 8 * k);
    }
    WR(XCAN_TXFIFO, (uint32_t)(f->id & 0x7FF) << XCAN_IDR_ID1_SHIFT);
    WR(XCAN_TXFIFO + 4, (uint32_t)(f->dlc > 8 ? 8 : f->dlc) << XCAN_DLCR_SHIFT);
    WR(XCAN_TXFIFO + 8, d1);
    WR(XCAN_TXFIFO + 12, d2);  // queues the frame
  }
  if(ntx) {
    WR(XCAN_ICR, XCAN_IXR_TXFEMP);  // set again once all of them are out
  }
  x->sent = ntx;
  x->tx_frames += (uint32_t)ntx;
  return 0;
}

int xcan_errors(xcan_t *x) {
  uint32_t ecr = RD(XCAN_ECR);
  x->tec       = (uint8_t)(ecr & 0xFF);
  x->rec       = (uint8_t)((ecr >> 8) & 0xFF);
  x->sr        = RD(XCAN_SR);
  WR(XCAN_ESR, 0x1F);  // write 1 to clear
  WR(XCAN_ICR, XCAN_IXR_ERROR | XCAN_IXR_BSOFF);
  return 0;
}
