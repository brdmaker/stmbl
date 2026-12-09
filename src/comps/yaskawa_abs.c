/*
 * yaskawa_abs: feedback driver for Yaskawa Sigma-II serial absolute encoders
 * (the 16-bit absolute of an SGMAH-xxA1..., 20 bits per turn and a signed
 * 16-bit turn count in its reply; found on the bench 2026-11-10, brdmot
 * yaskawa.md). The decoding and the state are shared/yaskawa_abs.c, tested
 * on recorded frames by host/tests/test_yaskawa_abs.c. The old `yaskawa`
 * comp stays for the encoders it was written for.
 *
 * Every rt cycle: the capture of the last reply is stopped, the next
 * request goes out on FB0's Z pair (TIM8 update -> DMA2 stream 1 ch 7
 * writes GPIO BSRR words, a chip of 125 ns, ~14 us; TX enable PD15), and
 * the last reply is decoded (below; Manchester at 4 Mbit/s from the
 * edge times, HDLC flag and bit stuffing, CRC-16). When the request is out
 * the DMA's interrupt (priority 0, above frt) turns the line around and
 * TIM4 CH3 captures the reply's edges (DMA1 stream 7 ch 2) into the other
 * of two buffers. Bench (2026-11-10, pid and pmsm loaded): 47 us of rt.
 *
 * Decoding outside rt (dec_irq = 1, the default; 2026-12-07): the
 * turnaround also pends a software interrupt below rt (HASH_RNG's vector,
 * unused here, priority 4). It runs in rt's idle time, waits for the reply's
 * end (no edge for 2 us), decodes, and publishes the result with the
 * request's number. The next rt takes it if it belongs to the last request,
 * else decodes inline as before (dec_late counts those). The latency is
 * the same: the reply was always decoded by the next rt. rt was 46 us of
 * this comp's 200 us cycle, 39 us of it the decode.
 * Load no other FB0 encoder comp with it.
 */
#include "yaskawa_abs_comp.h"
#include "commands.h"
#include "hal.h"
#include "math.h"
#include "defines.h"
#include "angle.h"
#include "stm32f4xx_conf.h"
#include "hw/hw.h"
#include "yaskawa_abs.h"
#include <stdio.h>

HAL_COMP(yaskawa_abs);

HAL_PIN(enable);     // 0: stop polling (default 1)
HAL_PIN(max_err);    // bad polls in a row before error (default 4)

HAL_PIN(pos);        // rad, -pi..pi, position in the turn
HAL_PIN(abs_pos);    // the same
HAL_PIN(mpos);       // rad, turns * 2pi + position
HAL_PIN(turns);      // signed 16 bits
HAL_PIN(raw_pos);    // 0 .. 2^20-1
HAL_PIN(state);      // 0 none / error, 3 good
HAL_PIN(error);

HAL_PIN(ok);
HAL_PIN(crc_er);
HAL_PIN(frame_er);   // no sync, not Manchester, no flag, too short
HAL_PIN(noreply);
HAL_PIN(edges);      // edges in the last capture
HAL_PIN(res);        // the last poll: 0 ok, 1 no reply, < 0 a YAB_ error
HAL_PIN(bat_status); // the battery status bits (header byte 1 & 0x1f): 24 (0x18) OK, 4 the battery was lost
HAL_PIN(bat_fail);   // bat_status not OK (to fault0.mot_fb_bat): latched by the encoder until its power is cycled
HAL_PIN(bat_low);    // the battery is low (below ~2.75 V; the turns are lost below ~2.3 V): a warning

HAL_PIN(us_col);     // time: all of the rt function
HAL_PIN(us_dec);     // time: of that yab_decode
HAL_PIN(us_tx);      // time: starting the request (the interrupt turns the line around)
HAL_PIN(dump);       // rising edge to 1: print the next capture's edge times, result and bytes; to 2: the next bad one
// bench: another request (the encoder's other commands, brdmot yaskawa.md).
// req_n data bytes req0..req3 (as on the line, MSB first), with req_crc > 0 a
// CRC-16 after them. Default 2 bytes ff ff, no CRC: the position request.
// Any other request gets other replies: the position is lost (error) until
// it is back.
HAL_PIN(req_n);    // bench: the request's data bytes, 1..4 (2: the position request)
HAL_PIN(req0);     // bench: its first data byte, 0..255 (255)
HAL_PIN(req1);     // bench: its second data byte (255)
HAL_PIN(req2);     // bench: its third data byte (255)
HAL_PIN(req3);     // bench: its fourth data byte (255)
HAL_PIN(req_crc);  // bench: > 0: a CRC-16 after the data bytes (0)
// us: the request starts this much later in the rt cycle (TIM8's first period
// longer: no CPU, no DMA traffic): the reply away from other bus traffic at a
// fixed time (smart-serial's TX DMA on the same controller as the capture,
// 2026-12-01). 0..60
HAL_PIN(tx_delay);
HAL_PIN(dec_irq);   // 1 (default): decode in the interrupt below rt; 0: in rt
HAL_PIN(dec_late);  // rt decoded inline: the interrupt's result missing or not for the last request
HAL_PIN(late_seq);  // of those: no result for the last request (the interrupt didn't finish)
HAL_PIN(late_n);    // of those: a result with other edges (not a good frame with <= 4 trailing ones; n - the interrupt's n: late_dn)
HAL_PIN(late_dn);
HAL_PIN(no_turn);
HAL_PIN(dec_skip);  // the interrupt gave up: too little of the rt cycle left to decode (rt decodes it)   // rt found no turnaround for the last request (the capture never started)

#define YAB_RXN 600
#define YAB_TXN 128
#define ZPIN_N FB0_Z_PIN_SOURCE

// two capture buffers: one is decoded while the other takes the next reply
static volatile uint16_t rxbuf[2][YAB_RXN + 2];  // + the decoder's two sentinels
static volatile uint32_t txbuf[YAB_TXN];

struct yaskawa_abs_ctx_t {
  yab_t d;
  int txn;
  volatile int sel;      // the buffer the next capture goes to
  volatile int started;  // the turnaround interrupt started a capture
  volatile int dump_want, dump_ready;
  uint32_t req_key;  // the request txbuf holds
  int pre;           // TIM8 ticks before the first chip (tx_delay), 0: none
  int dres, dn;
  uint16_t dedges[YAB_RXN];
  uint8_t dbytes[YAB_BYTES];
  // the decode below rt: the request just sent and its capture buffer (set
  // by the turnaround), and the published result
  volatile uint32_t req_seq;  // requests sent (rt)
  volatile uint32_t cap_seq;  // the request the capture is for (turnaround)
  volatile int cap_k;         // its buffer
  volatile int dec_on;        // dec_irq, as rt last saw it
  volatile uint32_t dec_seq;  // the request the result is for (published last)
  volatile int dec_k, dec_n, dec_nb;
  volatile float dec_us;
  volatile uint32_t rt_t0;     // SysTick at this comp's rt start (early in rt)
  volatile uint32_t deadline;  // SysTick ticks after rt_t0 by which a decode must be done
  volatile uint32_t skips;     // the interrupt gave up (dec_skip)
  uint8_t dec_bytes[24];
};

static struct yaskawa_abs_ctx_t *g_ctx;

// SysTick counts down at HCLK (also used by the decode interrupt)
static inline float us_since_irq(uint32_t t0) {
  uint32_t t1 = SysTick->VAL;
  uint32_t d  = t0 >= t1 ? t0 - t1 : t0 + SysTick->LOAD + 1 - t1;
  return (float)d * 1e6f / (float)hal_get_systick_freq();
}

static inline void zpin_output(void) {
  FB0_Z_PORT->MODER &= ~(3u << (2 * ZPIN_N));
  FB0_Z_PORT->MODER |= (1u << (2 * ZPIN_N));
}

static inline void zpin_af(void) {
  FB0_Z_PORT->MODER &= ~(3u << (2 * ZPIN_N));
  FB0_Z_PORT->MODER |= (2u << (2 * ZPIN_N));
}

static void nrt_init(void *ctx_ptr, hal_pin_inst_t *pin_ptr) {
  struct yaskawa_abs_ctx_t *ctx      = (struct yaskawa_abs_ctx_t *)ctx_ptr;
  struct yaskawa_abs_pin_ctx_t *pins = (struct yaskawa_abs_pin_ctx_t *)pin_ptr;
  PIN(enable)  = 1;
  PIN(max_err) = 4;
  PIN(req_n)   = 2;
  PIN(req0) = PIN(req1) = PIN(req2) = PIN(req3) = 255;
  PIN(error)   = 1;
  yab_init(&ctx->d, 4);
  ctx->started = 0;
  ctx->sel     = 0;
  PIN(dec_irq) = 1;
  ctx->req_seq = 0;
  ctx->cap_seq = 0;
  ctx->dec_seq = 0xffffffffu;
}

static void hw_init(void *ctx_ptr, hal_pin_inst_t *pin_ptr) {
  struct yaskawa_abs_ctx_t *ctx = (struct yaskawa_abs_ctx_t *)ctx_ptr;
  GPIO_InitTypeDef GPIO_InitStruct;

  GPIO_InitStruct.GPIO_Pin   = FB0_Z_TXEN_PIN;  // TX enable, off
  GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_OUT;
  GPIO_InitStruct.GPIO_OType = GPIO_OType_PP;
  GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
  GPIO_InitStruct.GPIO_PuPd  = GPIO_PuPd_NOPULL;
  GPIO_Init(FB0_Z_TXEN_PORT, &GPIO_InitStruct);
  GPIO_ResetBits(FB0_Z_TXEN_PORT, FB0_Z_TXEN_PIN);

  GPIO_InitStruct.GPIO_Pin  = FB0_Z_PIN;  // AF (TIM4 CH3 capture), output while sending
  GPIO_InitStruct.GPIO_Mode = GPIO_Mode_AF;
  GPIO_InitStruct.GPIO_PuPd = GPIO_PuPd_UP;
  GPIO_Init(FB0_Z_PORT, &GPIO_InitStruct);
  GPIO_PinAFConfig(FB0_Z_PORT, FB0_Z_PIN_SOURCE, FB0_ENC_TIM_AF);

  RCC_APB1PeriphClockCmd(FB0_ENC_TIM_RCC, ENABLE);  // RX: 84 MHz, both edges
  FB0_ENC_TIM->CR1   = 0;
  FB0_ENC_TIM->SMCR  = 0;
  FB0_ENC_TIM->PSC   = 0;
  FB0_ENC_TIM->ARR   = 65535;
  FB0_ENC_TIM->CCMR2 = TIM_CCMR2_CC3S_0;
  FB0_ENC_TIM->CCER  = 0;
  FB0_ENC_TIM->DIER  = TIM_DIER_CC3DE;

  RCC_APB2PeriphClockCmd(RCC_APB2Periph_TIM8, ENABLE);  // TX: a chip every 168 / 21 MHz = 125 ns
  TIM8->CR1  = 0;
  TIM8->PSC  = 0;
  TIM8->ARR  = 20;
  TIM8->DIER = TIM_DIER_UDE;

  RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_DMA1 | RCC_AHB1Periph_DMA2, ENABLE);

  uint8_t chips[YAB_TXN];
  int n = yab_request_chips(chips, YAB_TXN);
  for(int i = 0; i < n; i++) {
    txbuf[i] = chips[i] ? FB0_Z_PIN : ((uint32_t)FB0_Z_PIN << 16);  // BSRR: set / reset
  }
  ctx->txn = n;

  g_ctx = ctx;
  NVIC_InitTypeDef nv;  // the turnaround, when the request is out
  nv.NVIC_IRQChannel                   = DMA2_Stream1_IRQn;
  nv.NVIC_IRQChannelPreemptionPriority = 0;  // above frt (1): see below and src/setup.c
  nv.NVIC_IRQChannelSubPriority        = 0;
  nv.NVIC_IRQChannelCmd                = ENABLE;
  NVIC_Init(&nv);

  // the decode, pended by software: HASH_RNG's vector (no hash or RNG
  // here), priority 4, below rt (3): it runs in rt's idle time
  nv.NVIC_IRQChannel                   = HASH_RNG_IRQn;
  nv.NVIC_IRQChannelPreemptionPriority = 4;
  nv.NVIC_IRQChannelSubPriority        = 0;
  nv.NVIC_IRQChannelCmd                = ENABLE;
  NVIC_Init(&nv);
}

// the request out by DMA (~14 us)
static void transmit(struct yaskawa_abs_ctx_t *ctx) {
  if(ctx->pre) {
    FB0_Z_PORT->BSRRL = FB0_Z_PIN;  // high: the idle chips first (tx_delay)
  } else {
    FB0_Z_PORT->BSRRH = FB0_Z_PIN;  // low, as the request starts (chip 0)
  }
  zpin_output();
  FB0_Z_TXEN_PORT->BSRRL = FB0_Z_TXEN_PIN;

  // the reply's capture made ready now (the DMA enabled, the timer stopped
  // and not requesting): the turnaround interrupt only has to start it
  FB0_ENC_TIM->CR1  = 0;
  FB0_ENC_TIM->DIER = 0;
  FB0_ENC_TIM->CCER = 0;
  DMA1_Stream7->CR &= ~DMA_SxCR_EN;
  while(DMA1_Stream7->CR & DMA_SxCR_EN) {
  }
  DMA1->HIFCR        = DMA_HIFCR_CTCIF7 | DMA_HIFCR_CHTIF7 | DMA_HIFCR_CTEIF7 | DMA_HIFCR_CDMEIF7 | DMA_HIFCR_CFEIF7;
  DMA1_Stream7->CR   = DMA_Channel_2 | DMA_DIR_PeripheralToMemory | DMA_MemoryInc_Enable |
                     DMA_PeripheralDataSize_HalfWord | DMA_MemoryDataSize_HalfWord | DMA_Priority_VeryHigh;
  DMA1_Stream7->PAR  = (uint32_t)&FB0_ENC_TIM->CCR3;
  DMA1_Stream7->M0AR = (uint32_t)rxbuf[ctx->sel];
  DMA1_Stream7->NDTR = YAB_RXN;
  DMA1_Stream7->FCR  = 0;
  DMA1_Stream7->CR |= DMA_SxCR_EN;
  FB0_ENC_TIM->CNT   = 0;
  FB0_ENC_TIM->CCMR2 = TIM_CCMR2_CC3S_0;

  DMA2_Stream1->CR &= ~DMA_SxCR_EN;
  while(DMA2_Stream1->CR & DMA_SxCR_EN) {
  }
  DMA_ClearFlag(DMA2_Stream1, DMA_FLAG_TCIF1 | DMA_FLAG_HTIF1 | DMA_FLAG_TEIF1 | DMA_FLAG_DMEIF1 | DMA_FLAG_FEIF1);
  DMA2_Stream1->CR   = DMA_Channel_7 | DMA_DIR_MemoryToPeripheral | DMA_MemoryInc_Enable |
                     DMA_PeripheralDataSize_Word | DMA_MemoryDataSize_Word | DMA_Priority_VeryHigh | DMA_SxCR_TCIE;
  DMA2_Stream1->PAR  = (uint32_t)&FB0_Z_PORT->BSRRL;
  DMA2_Stream1->M0AR = (uint32_t)txbuf;
  DMA2_Stream1->NDTR = ctx->txn;
  DMA2_Stream1->FCR  = 0;
  TIM8->CR1 = 0;
  if(ctx->pre) {
    // the first update (the first chip's DMA request) after pre ticks, then a chip
    // every 21: ARR preloaded. No DMA traffic meanwhile (idle chips through the
    // DMA kept DMA2 busy and starved smart-serial's RX DMA: CMD_ERROR, 2026-12-01)
    TIM8->DIER = 0;
    TIM8->ARR  = (uint32_t)ctx->pre;
    TIM8->EGR  = TIM_EGR_UG;  // load it now, no DMA request (UDE off)
    TIM8->CR1  = TIM_CR1_ARPE;
    TIM8->ARR  = 20;          // from the first update on
    TIM8->SR   = 0;
    TIM8->DIER = TIM_DIER_UDE;
  } else {
    TIM8->ARR = 20;
  }
  TIM8->CNT = 0;
  TIM8->SR  = 0;
  DMA2_Stream1->CR |= DMA_SxCR_EN;
  TIM8->CR1 |= TIM_CR1_CEN;
}

// the request is out: the line turned around, the capture started
void DMA2_Stream1_IRQHandler(void) {
  DMA2->LIFCR = DMA_LIFCR_CTCIF1 | DMA_LIFCR_CHTIF1 | DMA_LIFCR_CTEIF1 | DMA_LIFCR_CDMEIF1 | DMA_LIFCR_CFEIF1;
  DMA2_Stream1->CR &= ~DMA_SxCR_EN;
  TIM8->SR = 0;  // the last chip its full time
  for(int i = 0; i < 100 && !(TIM8->SR & TIM_SR_UIF); i++) {
  }
  TIM8->CR1 = 0;

  // The encoder answers at once: when the capture starts, its preamble is
  // nearly over, and a capture ~2 us late misses the flag. At priority 1
  // this interrupt waited whenever frt (then priority 0, 2.1 us) ran: 1-74 %
  // frame errors, depending only on where the code sat and so where the
  // turnaround fell against frt (2026-11-19). Now priority 0, the capture
  // prepared in transmit(), and the timer counting before the capture is
  // armed (armed first, an edge before CEN got the time 0).
  struct yaskawa_abs_ctx_t *ctx = g_ctx;
  FB0_Z_TXEN_PORT->BSRRH = FB0_Z_TXEN_PIN;
  zpin_af();
  FB0_ENC_TIM->CR1  = TIM_CR1_CEN;
  FB0_ENC_TIM->CCER = TIM_CCER_CC3E | TIM_CCER_CC3P | TIM_CCER_CC3NP;
  FB0_ENC_TIM->DIER = TIM_DIER_CC3DE;
  ctx->started       = 1;
  ctx->cap_k         = ctx->sel;
  ctx->cap_seq       = ctx->req_seq;
  if(ctx->dec_on) {
    NVIC_SetPendingIRQ(HASH_RNG_IRQn);
  }
}

// 2 us without an edge, once the reply has started, is its end (Manchester
// has one every bit, 250 ns); at most 150 us. In SysTick ticks (HCLK)
#define YAB_US_TICKS (168)
#define YAB_POLL_TICKS (1 * YAB_US_TICKS)
#define YAB_QUIET_SYSTICKS (2 * YAB_US_TICKS)
#define YAB_WAIT_SYSTICKS (150 * YAB_US_TICKS)
#define YAB_DEC_RESERVE_US 65.0f  // a decode (~33 us, ~40 with interrupts), rt_t0 ~10 us into rt, a margin

static inline uint32_t ticks_since(uint32_t t0) {  // SysTick counts down
  uint32_t t1 = SysTick->VAL;
  return t0 >= t1 ? t0 - t1 : t0 + SysTick->LOAD + 1 - t1;
}

// The decode only where it can be done before the next rt. Under load it
// started too late, rt preempted it and decoded inline (longer), the next
// one started later still and was thrown away too: the interrupt took all of
// rt's idle time, the main loop starved and the watchdog reset the drive
// (soak, 20 min, 2026-12-09). Past the deadline it gives up (dec_skip) and
// rt decodes inline, as before the interrupt.
static inline int yab_past_deadline(struct yaskawa_abs_ctx_t *ctx) {
  return ticks_since(ctx->rt_t0) > ctx->deadline;
}

// the decode, below rt (see the top). rt may preempt it; a result for an
// older request is never taken (seq)
void HASH_RNG_IRQHandler(void) {
  struct yaskawa_abs_ctx_t *ctx = g_ctx;
  __disable_irq();
  uint32_t seq = ctx->cap_seq;
  int k        = ctx->cap_k;
  __enable_irq();
  if(ctx->req_seq != seq || !ctx->started) {
    return;  // rt has sent the next request already
  }
  if(ctx->dump_want && !ctx->dump_ready) {
    return;  // a dump wants the edges as captured: rt copies, then decodes
  }
  if(yab_past_deadline(ctx)) {
    ctx->skips++;
    return;
  }
  // the reply's end: the edge count steady for 2 us. Timed by SysTick (the
  // core's own, no bus traffic), NDTR looked at once a microsecond: polling
  // DMA1 and TIM4 back to back delayed the capture DMA while the reply came
  // in, and edges were lost (9-15 frame errors in 311 000 polls against 0
  // decoding in rt, bench 2026-12-07)
  uint32_t t_start = SysTick->VAL, t_change = t_start, t_poll = t_start;
  uint32_t nd = DMA1_Stream7->NDTR;
  for(int it = 0;; it++) {
    if(ticks_since(t_poll) < YAB_POLL_TICKS) {
      continue;  // SysTick only
    }
    t_poll = SysTick->VAL;
    // rt stopped the capture (it preempted this, enable 0): never wait on it
    if(!ctx->started || ctx->req_seq != seq || !(FB0_ENC_TIM->CR1 & TIM_CR1_CEN) || it > 400000) {
      return;
    }
    if(yab_past_deadline(ctx)) {
      ctx->skips++;
      return;
    }
    uint32_t nd2 = DMA1_Stream7->NDTR;
    if(nd2 != nd) {
      nd       = nd2;
      t_change = t_poll;
    } else if(ticks_since(t_change) >= YAB_QUIET_SYSTICKS && YAB_RXN - (int)nd >= 16) {
      break;  // quiet after the reply started (16 edges), not before it
    }
    if(ticks_since(t_start) >= YAB_WAIT_SYSTICKS) {
      break;
    }
  }
  if(yab_past_deadline(ctx)) {  // the decode can't be cut short: check before it
    ctx->skips++;
    return;
  }
  int n = YAB_RXN - (int)nd;
  uint8_t bytes[24] = {0};
  int nb = YAB_NOREPLY;
  uint32_t t0 = SysTick->VAL;
  if(n >= 16) {
    nb = yab_decode((uint16_t *)rxbuf[k], n, 21, bytes, sizeof(bytes));
  }
  float us = us_since_irq(t0);
  if(ctx->req_seq != seq) {
    return;  // rt went on meanwhile: it decoded this one itself
  }
  for(int i = 0; i < 24; i++) {
    ctx->dec_bytes[i] = bytes[i];
  }
  ctx->dec_k  = k;
  ctx->dec_n  = n;
  ctx->dec_nb = nb;
  ctx->dec_us = us;
  __DMB();
  ctx->dec_seq = seq;
}

// SysTick counts down at HCLK
static inline float us_since(uint32_t t0) {
  uint32_t t1 = SysTick->VAL;
  uint32_t d  = t0 >= t1 ? t0 - t1 : t0 + SysTick->LOAD + 1 - t1;
  return (float)d * 1e6f / (float)hal_get_systick_freq();
}

// the reply in buffer k, n edges
static void collect(struct yaskawa_abs_ctx_t *ctx, struct yaskawa_abs_pin_ctx_t *pins, uint16_t *buf, int n, uint32_t last) {
  PIN(edges) = n;
  int res    = YAB_NOREPLY;
  yab_frame_t f;
  uint8_t bytes[24] = {0};
  // a dump shows the edges as captured: the decoder puts lost edges back in place
  int dumping = ctx->dump_want && !ctx->dump_ready;
  if(dumping) {
    for(int i = 0; i < n; i++) {
      ctx->dedges[i] = buf[i];
    }
  }
  // the decode interrupt's result, if it is for this capture (the last
  // request, this buffer, the same edges); else decode here as before.
  // The capture may have gained an edge or two after the interrupt's 2 us
  // of quiet: the line released after the closing flag (6 % of polls,
  // bench 2026-12-07). Past the frame's end, so a good frame stands; a bad
  // one is decoded again here with all the edges (the quiet may have been
  // inside the reply: 7 frame errors in 164 000 polls taking it as it was).
  int k = (buf == (uint16_t *)rxbuf[0]) ? 0 : 1;
  int dn = n - ctx->dec_n;
  if(!dumping && ctx->dec_on && ctx->dec_seq == last && ctx->dec_k == k &&
     (dn == 0 || (dn > 0 && dn <= 4 && ctx->dec_nb >= YAB_BYTES))) {
    __DMB();
    int nb = ctx->dec_nb;
    for(int i = 0; i < 24; i++) {
      bytes[i] = ctx->dec_bytes[i];
    }
    PIN(us_dec) = ctx->dec_us;
    if(n >= 16) {
      res = nb >= YAB_BYTES ? yab_frame(bytes, nb, &f) : (nb < 0 ? nb : YAB_LEN);
    }
  } else if(n >= 16) {
    if(ctx->dec_on) {
      PIN(dec_late) += 1.0f;
      if(ctx->dec_seq != last) {
        PIN(late_seq) += 1.0f;
      } else {
        PIN(late_n) += 1.0f;
        PIN(late_dn) = (float)(n - ctx->dec_n);
      }
    }
    uint32_t t0 = SysTick->VAL;
    int nb      = yab_decode(buf, n, 21, bytes, sizeof(bytes));
    PIN(us_dec) = us_since(t0);
    res    = nb >= YAB_BYTES ? yab_frame(bytes, nb, &f) : (nb < 0 ? nb : YAB_LEN);
  }
  ctx->d.max_err = PIN(max_err) < 1.0f ? 1 : (int)PIN(max_err);
  yab_poll(&ctx->d, res, &f);
  yab_t *d = &ctx->d;
  if(d->have) {
    float p      = (float)d->f.pos * (2.0f * (float)M_PI / 1048576.0f);  // 0 .. 2pi
    PIN(pos)     = p > (float)M_PI ? p - 2.0f * (float)M_PI : p;
    PIN(abs_pos) = PIN(pos);
    PIN(turns)   = d->f.turns;
    PIN(mpos)    = (float)d->f.turns * 2.0f * (float)M_PI + p;
    PIN(raw_pos) = d->f.pos;
    PIN(bat_status) = d->f.bat_status;
    PIN(bat_fail)   = d->bat_fail;
    PIN(bat_low)    = d->bat_low;
  }
  PIN(state)    = d->state;
  PIN(error)    = d->error;
  PIN(ok)       = d->ok;
  PIN(crc_er)   = d->crc_er;
  PIN(frame_er) = d->frame_er;
  PIN(noreply)  = d->noreply;
  PIN(res) = res;
  // dump_want 2: only a capture that didn't decode (rare errors, 2026-11-26)
  if(dumping && (ctx->dump_want == 1 || res != YAB_OK)) {
    for(int i = 0; i < YAB_BYTES; i++) {
      ctx->dbytes[i] = bytes[i];
    }
    ctx->dn   = n;
    ctx->dres = res;
    ctx->dump_want  = 0;
    ctx->dump_ready = 1;
  }
}

static void rt_func(float period, void *ctx_ptr, hal_pin_inst_t *pin_ptr) {
  struct yaskawa_abs_ctx_t *ctx      = (struct yaskawa_abs_ctx_t *)ctx_ptr;
  struct yaskawa_abs_pin_ctx_t *pins = (struct yaskawa_abs_pin_ctx_t *)pin_ptr;
  uint32_t t0 = SysTick->VAL;
  ctx->rt_t0  = t0;
  // the decode interrupt must be done this long after rt started: a period
  // less what a decode takes (~33 us, with interrupts ~40) and a margin
  {
    float lim = period * 1e6f - YAB_DEC_RESERVE_US;
    ctx->deadline = lim > 0.0f ? (uint32_t)(lim * (float)YAB_US_TICKS) : 0;
  }
  // the last capture stopped (the reply long over: ~35 us of the 200)
  int had = ctx->started;
  if(!had && ctx->req_seq > 0 && PIN(enable) > 0.0f) {
    PIN(no_turn) += 1.0f;
  }
  int n   = had ? YAB_RXN - (int)DMA1_Stream7->NDTR : 0;
  int k   = ctx->sel;
  DMA1_Stream7->CR &= ~DMA_SxCR_EN;
  FB0_ENC_TIM->CR1 &= ~TIM_CR1_CEN;
  FB0_ENC_TIM->CCER = 0;
  ctx->started      = 0;
  // another request asked for: txbuf anew (the last request is long out)
  // TIM8 ticks (168 MHz) before the first chip: 0, or 1..60 us
  int pre      = PIN(tx_delay) > 0.0f ? CLAMP((int)(PIN(tx_delay) * 168.0f + 0.5f), 21, 60 * 168) : 0;
  int rn       = CLAMP((int)PIN(req_n), 1, 4);
  uint8_t rq[4] = {(uint8_t)PIN(req0), (uint8_t)PIN(req1), (uint8_t)PIN(req2), (uint8_t)PIN(req3)};
  uint32_t key  = ((uint32_t)rq[0] << 24 | (uint32_t)rq[1] << 16 | (uint32_t)rq[2] << 8 | rq[3]) ^
                 ((uint32_t)rn << 4 | (PIN(req_crc) > 0.0f ? 1u : 0u)) * 0x9e3779b1u;
  if(key != ctx->req_key) {
    static uint8_t chips[YAB_TXN];  // not on rt's stack (256 bytes: replies came short, 2026-11-19)
    int m = yab_request_data_chips(rq, rn, PIN(req_crc) > 0.0f, chips, YAB_TXN);
    if(m > 0) {
      for(int i = 0; i < m; i++) {
        txbuf[i] = chips[i] ? FB0_Z_PIN : ((uint32_t)FB0_Z_PIN << 16);
      }
      ctx->txn = m;
    }
    ctx->req_key = key;
  }
  ctx->pre = pre;
  // the next request out now, into the other buffer; decoding meanwhile
  ctx->dec_on   = PIN(dec_irq) > 0.0f;
  PIN(dec_skip) = (float)ctx->skips;
  uint32_t last = ctx->req_seq;  // the request the capture in buffer k is for
  if(PIN(enable) > 0.0f) {
    ctx->sel = k ^ 1;
    ctx->req_seq++;  // the next one: the turnaround and the decode interrupt tag it
    transmit(ctx);
  } else {
    FB0_Z_TXEN_PORT->BSRRH = FB0_Z_TXEN_PIN;
    zpin_af();
  }
  PIN(us_tx) = us_since(t0);
  if(had) {
    collect(ctx, pins, (uint16_t *)rxbuf[k], n, last);
  }
  PIN(us_col) = us_since(t0);
}

static void rt_stop(void *ctx_ptr, hal_pin_inst_t *pin_ptr) {
  DMA2_Stream1->CR &= ~(DMA_SxCR_EN | DMA_SxCR_TCIE);
  TIM8->CR1 = 0;
  FB0_Z_TXEN_PORT->BSRRH = FB0_Z_TXEN_PIN;
  zpin_af();
}

static void nrt_func(void *ctx_ptr, hal_pin_inst_t *pin_ptr) {
  struct yaskawa_abs_ctx_t *ctx      = (struct yaskawa_abs_ctx_t *)ctx_ptr;
  struct yaskawa_abs_pin_ctx_t *pins = (struct yaskawa_abs_pin_ctx_t *)pin_ptr;
  if(RISING_EDGE(PIN(dump))) {
    ctx->dump_want = PIN(dump) >= 2.0f ? 2 : 1;
  }
  if(ctx->dump_ready) {
    printf("yab res=%d n=%d edges", ctx->dres, ctx->dn);
    for(int i = 0; i < ctx->dn; i++) {
      printf(" %u", ctx->dedges[i]);
    }
    printf("\nyab bytes");
    for(int i = 0; i < YAB_BYTES; i++) {
      printf(" %02x", ctx->dbytes[i]);
    }
    printf("\n");
    ctx->dump_ready = 0;
  }
}

hal_comp_t yaskawa_abs_comp_struct = {
    .name      = "yaskawa_abs",
    .nrt       = nrt_func,
    .rt        = rt_func,
    .frt       = 0,
    .nrt_init  = nrt_init,
    .hw_init   = hw_init,
    .rt_start  = 0,
    .frt_start = 0,
    .rt_stop   = rt_stop,
    .frt_stop  = 0,
    .ctx_size  = sizeof(struct yaskawa_abs_ctx_t),
    .pin_count = sizeof(struct yaskawa_abs_pin_ctx_t) / sizeof(struct hal_pin_inst_t),
};
