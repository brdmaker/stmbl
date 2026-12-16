/*
 * linuxcnc/stmblcan on the Zynq's own CAN controllers, without the board:
 * the xcan.c driver and one bus's period exchange against a simulated
 * Zynq PS CAN controller (xcan_sim.c) and simulated drives on a simulated
 * bus (mcp2515_sim.c). Prints TAP.
 */
#include "stmblcan_bus.h"
#include "xcan_sim.h"
#include "candesc.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int n, fails;
static void ok(int c, const char *name, double got) {
  n++;
  fails += !c;
  printf("%s %d - xcan: %s\n", c ? "ok" : "not ok", n, name);
  if(!c) {
    printf("#   got %g\n", got);
  }
}

// ---- a drive: applies the newest command at SYNC, answers it (as test_stmblcan) ----
typedef struct {
  sim_node_t sn;
  int node;
  canp_cmd_t cmd, applied;
  int have_cmd;
  float slots[CANP_SLOTS];
} drive_t;

static void drive_rx(sim_node_t *s, const can_frame_t *f) {
  drive_t *d = s->ctx;
  if(f->id == CANP_CMD_ID(d->node)) {
    canp_cmd_decode(f, &d->cmd, 100.0f);
    d->have_cmd = 1;
  } else if(f->id == CANP_DESC_REQ_ID(d->node) && f->d[0] == CANP_DESC_READ) {
    char text[96];
    int len = canp_desc_text(text, sizeof(text), 100000);
    can_frame_t fr;
    canp_desc_chunk(&fr, d->node, text, len + 1, f->d[1]);
    sim_node_send(&d->sn, &fr);
  } else if(f->id == CANP_SYNC_ID && f->dlc == 1) {
    if(d->have_cmd) {
      d->applied = d->cmd;
    }
    canp_fb_t fb = {.pos = d->applied.pos, .vel = d->applied.vel, .in = d->applied.out};
    can_frame_t fr;
    canp_fb_encode(&fr, d->node, &fb, 100.0f, f->d[0], d->slots);
    sim_node_send(&d->sn, &fr);
  }
}

static void drive_init(drive_t *d, sim_bus_t *bus, int node) {
  memset(d, 0, sizeof(*d));
  d->node   = node;
  d->sn.rx  = drive_rx;
  d->sn.ctx = d;
  bus->node[bus->nnode++] = &d->sn;
}

// a foreign device: per_sync frames of flood_id after every SYNC
static uint16_t flood_id;
static uint8_t flood_dlc = 8;
typedef struct {
  sim_node_t sn;
  int per_sync;
} flood_t;
static void flood_rx(sim_node_t *s, const can_frame_t *f) {
  flood_t *fl = s->ctx;
  if(f->id == CANP_SYNC_ID) {
    for(int i = 0; i < fl->per_sync; i++) {
      can_frame_t fr = {.id = flood_id, .dlc = flood_dlc};
      sim_node_send(&fl->sn, &fr);
    }
  }
}

static void wait_bus(void *ctx, int us) {
  sim_bus_run((sim_bus_t *)ctx, us);
}

// the board's side: a bus on a simulated controller, nodes 1..nn
static void bus_setup(stmblcan_bus_t *b, xcan_sim_t *xs, int nn, uint32_t clk) {
  memset(b, 0, sizeof(*b));
  b->chip        = STMBLCAN_XCAN;
  b->xcan.rd     = xcan_sim_rd;
  b->xcan.wr     = xcan_sim_wr;
  b->xcan.ctx    = xs;
  b->xcan.clk_hz = clk;
  for(int i = 0; i < nn; i++) {
    candesc_t d = {.stmbl = 1, .node = i + 1, .vel_scale = 100.0f};
    stmblcan_bus_add(b, &d);
  }
}

static void run(stmblcan_bus_t *b, sim_bus_t *sb, int periods) {
  for(int k = 0; k < periods; k++) {
    stmblcan_bus_cycle(b);
    sim_bus_run(sb, 1000.0);
  }
}

int main(void) {
  // 1. bit timing
  uint32_t brpr, btr;
  int t1 = xcan_timing(8000000, 1000000, &brpr, &btr);
  ok(t1 == 0 && brpr == 0 && btr == 0x14,
     "8 MHz (the SLCR's reset value), 1 Mbit/s: 8 quanta, TS1 5, TS2 2, SJW 1 (BRPR 0, BTR 0x14)", btr);
  int t2 = xcan_timing(100000000, 1000000, &brpr, &btr);
  ok(t2 == 0 && brpr == 4 && btr == 0xCD, "100 MHz, 1 Mbit/s: 20 quanta of 50 ns, TS1 14, TS2 5, SJW 2", btr);
  ok(xcan_timing(33333333, 1000000, &brpr, &btr) < 0 && xcan_timing(40000000, 500000, &brpr, &btr) == 0,
     "33.3 MHz cannot make 1 Mbit/s; 40 MHz makes 500 kbit/s", 0);

  // 2. three drives on one bus at 1 kHz (the MCP2515 takes two)
  static sim_bus_t sb;
  static xcan_sim_t xs;
  static drive_t drv[8];
  memset(&sb, 0, sizeof(sb));
  xcan_sim_init(&xs, &sb);
  for(int i = 0; i < 3; i++) {
    drive_init(&drv[i], &sb, i + 1);
  }
  static stmblcan_bus_t b;
  bus_setup(&b, &xs, 3, 8000000);
  b.bitrate   = 1000000;
  b.period_us = 1000;
  char err[160];
  int ck = stmblcan_bus_check(&b, err, sizeof(err));
  int in = stmblcan_bus_init(&b, 0, 1000000);
  ok(ck == 0 && in == 0 && xs.brpr == 0 && xs.btr == 0x14 && !xs.config && (xs.afr & 0xF) == 0x7,
     "init: timing written in configuration mode, a filter per drive's feedback, normal mode", in);
  double max_err = 0, max_busy = 0;
  float prev[3] = {0};
  uint32_t rd0 = b.xcan.rd_calls, wr0 = b.xcan.wr_calls;
  for(int k = 0; k < 1000; k++) {
    for(int j = 0; j < 3; j++) {
      stmblcan_node_t *nd = &b.node[j];
      if(k > 2) {
        max_err = fmax(max_err, fabs(nd->fb.pos - prev[j]));
      }
      prev[j]        = nd->cmd.pos;
      nd->cmd.pos    = (float)(10.0 * sin(k * 0.01 + j));
      nd->cmd.enable = 1;
      nd->cmd.out    = (uint8_t)((k >> 4) & 15);
    }
    stmblcan_bus_cycle(&b);
    double before = sb.busy_us;
    sim_bus_run(&sb, 1000.0);
    max_busy = fmax(max_busy, sb.busy_us - before);
  }
  int present = b.node[0].present + b.node[1].present + b.node[2].present;
  uint32_t missed = b.node[0].missed + b.node[1].missed + b.node[2].missed;
  ok(present == 3 && missed == 0 && stmblcan_bus_tx_late(&b) == 0 && b.foreign == 0 && b.xcan.resets == 0,
     "3 drives, 1000 periods: every feedback received, nothing late or foreign", missed);
  ok(max_err == 0.0, "feedback position = the command of one period before, exactly", max_err);
  ok(drv[2].applied.out == ((999 >> 4) & 15) && drv[2].applied.enable, "flags and outputs reach the drive",
     drv[2].applied.out);
  ok(max_busy < 1000.0, "bus time per period: SYNC + 3 commands + 3 feedbacks within 1 ms", max_busy);
  double rds = (b.xcan.rd_calls - rd0) / 1000.0, wrs = (b.xcan.wr_calls - wr0) / 1000.0;
  printf("# bus time %.0f us a period; registers a period: %.1f reads, %.1f writes\n", max_busy, rds, wrs);
  ok(rds <= 3 + 5 * 3 + 0.1 && wrs <= 3 + 4 * 4 + 1 + 0.1,
     "registers a period: ISR, then 5 reads a frame in; 4 writes a frame out, one ICR", rds);

  // 3. the budget: bus time, not buffers
  static stmblcan_bus_t bb;
  bus_setup(&bb, &xs, 4, 8000000);
  bb.bitrate   = 1000000;
  bb.period_us = 1000;
  int c4 = stmblcan_bus_check(&bb, err, sizeof(err));
  printf("#   %s\n", err);
  int why4 = strstr(err, "1145 us") != 0;
  bb.period_us = 2000;
  int c4b = stmblcan_bus_check(&bb, err, sizeof(err));
  bus_setup(&bb, &xs, 8, 8000000);
  int c8 = stmblcan_bus_check(&bb, err, sizeof(err));  // no bit rate: only the FIFOs
  candesc_t extra = {.stmbl = 1, .node = 9, .vel_scale = 100.0f};
  ok(c4 < 0 && why4 && c4b == 0 && c8 == 0 && stmblcan_bus_add(&bb, &extra) < 0,
     "budget: 4 drives need 1145 us (worst case) of a 1 ms period: refused; at 2 ms fine; 8 drives a bus at most", c4);

  // 4. a foreign device flooding at higher priority than the feedback: filtered out
  static flood_t fl;
  fl.sn.rx    = flood_rx;
  fl.sn.ctx   = &fl;
  fl.per_sync = 1;
  flood_id    = 0x050;
  flood_dlc   = 0;  // 55 us: with the period's 875 us still under 1 ms
  sb.node[sb.nnode++] = &fl.sn;
  uint32_t m0 = b.node[0].missed + b.node[1].missed + b.node[2].missed;
  run(&b, &sb, 200);
  ok(b.node[0].missed + b.node[1].missed + b.node[2].missed == m0 && b.foreign == 0 && xs.rx_lost == 0,
     "a foreign device, a frame a period at 0x050: the filters keep it out, no feedback lost", b.foreign);
  sb.nnode--;
  flood_dlc = 8;

  // 5. more identifiers than filters: no filter, the FIFO takes everything
  static sim_bus_t sb2;
  static xcan_sim_t xs2;
  static drive_t d2[5];
  memset(&sb2, 0, sizeof(sb2));
  xcan_sim_init(&xs2, &sb2);
  for(int i = 0; i < 5; i++) {
    drive_init(&d2[i], &sb2, i + 1);
  }
  static stmblcan_bus_t b2;
  bus_setup(&b2, &xs2, 5, 8000000);
  int i2 = stmblcan_bus_init(&b2, 0, 1000000);
  static flood_t fl2;
  fl2 = (flood_t){.sn = {.rx = flood_rx}, .per_sync = 1};
  fl2.sn.ctx = &fl2;
  sb2.node[sb2.nnode++] = &fl2.sn;
  flood_id = 0x300;
  for(int k = 0; k < 100; k++) {
    stmblcan_bus_cycle(&b2);
    sim_bus_run(&sb2, 2000.0);  // 5 drives: a 2 ms period
  }
  uint32_t m2 = 0;
  for(int i = 0; i < 5; i++) {
    m2 += b2.node[i].missed + !b2.node[i].present;
  }
  ok(i2 == 0 && (xs2.afr & 0xF) == 0 && m2 == 0 && b2.foreign >= 98,
     "5 drives (more than 4 filters): no filter; every feedback, the foreign frames read and counted", b2.foreign);

  // 6. nobody to acknowledge: the frames stay, the controller is reset each period
  int keep = sb.nnode;
  sb.nnode = 1;  // only the controller itself
  uint32_t late0 = stmblcan_bus_tx_late(&b), res0 = b.xcan.resets;
  run(&b, &sb, 20);
  ok(stmblcan_bus_tx_late(&b) - late0 >= 19 * 4 && b.xcan.resets - res0 >= 19 && !b.node[0].present,
     "an empty bus: last period's frames late, the controller reset (no stale command later), drives not present",
     stmblcan_bus_tx_late(&b) - late0);
  sb.nnode = keep;
  run(&b, &sb, 20);
  ok(b.node[0].present && b.node[1].present && b.node[2].present && xs.afr == 0x7 && !xs.config,
     "  ...the drives back: present again, the filters set up again after the resets", b.node[0].present);

  // 7. the FIFO overflows when nobody reads: counted
  static sim_bus_t sb3;
  static xcan_sim_t xs3;
  static flood_t fl3;
  memset(&sb3, 0, sizeof(sb3));
  xcan_sim_init(&xs3, &sb3);
  fl3 = (flood_t){.sn = {.rx = flood_rx}, .per_sync = 7};
  fl3.sn.ctx = &fl3;
  sb3.node[sb3.nnode++] = &fl3.sn;
  static stmblcan_bus_t b3;
  bus_setup(&b3, &xs3, 0, 8000000);
  stmblcan_bus_init(&b3, 0, 1000000);
  can_frame_t sync;
  for(int k = 0; k < 12; k++) {  // SYNCs sent, nothing read: ~76 frames (the bus is full) for a 64-frame FIFO
    canp_sync(&sync, (uint8_t)k);
    xcan_write(&b3.xcan, &sync, 1);
    sim_bus_run(&sb3, 1000.0);
  }
  can_frame_t rx[XCAN_FIFO];
  int got = xcan_read(&b3.xcan, rx, XCAN_FIFO);
  ok(got == 64 && b3.xcan.rx_overflow == 1 && xs3.rx_lost > 0, "nobody reading: 64 frames kept, the overflow counted",
     got);

  // 8. discovery through the Zynq controller
  static sim_bus_t sb4;
  static xcan_sim_t xs4;
  static drive_t d4;
  memset(&sb4, 0, sizeof(sb4));
  xcan_sim_init(&xs4, &sb4);
  drive_init(&d4, &sb4, 7);
  static stmblcan_bus_t b4;
  bus_setup(&b4, &xs4, 0, 8000000);
  char text[128];
  int dr = stmblcan_bus_discover(&b4, 0, 1000000, 7, text, sizeof(text), wait_bus, &sb4);
  candesc_t found;
  ok(dr == 0 && candesc_parse(&found, text, err, sizeof(err)) == 0 && found.stmbl && fabsf(found.vel_scale - 100.0f) < 1e-3f,
     "discovery: node 7 answers with its description", dr);
  ok(stmblcan_bus_discover(&b4, 0, 1000000, 8, text, sizeof(text), wait_bus, &sb4) == -2,
     "discovery of an absent node: no answer (-2)", 0);

  // 9. no controller (or a wrong address): init fails
  static sim_bus_t sb5;
  static xcan_sim_t none;
  memset(&sb5, 0, sizeof(sb5));
  xcan_sim_init(&none, &sb5);
  none.present = 0;
  static stmblcan_bus_t b5;
  bus_setup(&b5, &none, 1, 8000000);
  ok(stmblcan_bus_init(&b5, 0, 1000000) == -2, "no controller: init fails (no configuration mode after the reset)", 0);
  printf("1..%d\n# %d/%d passed\n", n, n - fails, n);
  return fails ? 1 : 0;
}
