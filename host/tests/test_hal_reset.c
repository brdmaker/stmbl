/*
 * shared/hal.c: `hal reset` (hal_term_print_info "reset") starts the timing
 * maxima again: rt, frt, nrt and each function's. The max since start held
 * start-up's peak (the smart-serial link start, ~182 us of 200), so the
 * running worst case could not be seen (DEBUGNOTES 2026-10-14 "rt worst
 * case", update 2026-12-14). Plain `hal` must not reset them. Prints TAP.
 */
#include "../../shared/hal.c"

uint32_t hal_get_systick_value() {
  return 0;
}
uint32_t hal_get_systick_reload() {
  return 1;
}
uint32_t hal_get_systick_freq() {
  return 1000000;
}
volatile int32_t cmd_active = -1;
uint32_t call_cmd(char *s) {
  (void)s;
  return 0;
}

static void t_rt(float period, void *ctx, hal_pin_inst_t *pins) {
  (void)period, (void)ctx, (void)pins;
}
static void t_nrt(void *ctx, hal_pin_inst_t *pins) {
  (void)ctx, (void)pins;
}
static hal_comp_t tst_comp = {
    .name      = "tst",
    .rt        = t_rt,
    .frt       = t_rt,
    .nrt       = t_nrt,
    .ctx_size  = 0,
    .pin_count = 2,  // rt_prio, frt_prio
};
const hal_comp_t *comps[] = {&tst_comp};
const pin_t pins[]         = {"rt_prio", "frt_prio"};
const uint32_t comp_count  = 1;
const uint32_t pin_count   = 2;

static int n, fails;
static void ok(int c, const char *name) {
  n++;
  fails += !c;
  printf("%s %d - hal_reset: %s\n", c ? "ok" : "not ok", n, name);
}

static void peaks(void) {  // as start-up left them
  hal.rt_max_ticks                  = 182;
  hal.frt_max_ticks                 = 5;
  hal.nrt_max_ticks                 = 800;
  hal.comp_insts[0].rt_max_ticks    = 59;
  hal.comp_insts[0].frt_max_ticks   = 3;
  hal.comp_insts[0].nrt_max_ticks   = 700;
  hal.rt_ticks                      = 115;  // the last run's time stays
}

static int all_zero(void) {
  return hal.rt_max_ticks == 0 && hal.frt_max_ticks == 0 && hal.nrt_max_ticks == 0 &&
         hal.comp_insts[0].rt_max_ticks == 0 && hal.comp_insts[0].frt_max_ticks == 0 &&
         hal.comp_insts[0].nrt_max_ticks == 0;
}

int main(void) {
  hal_init(0.0002, 0.00005);
  hal_set_debug_level(2);
  load_comp(comp_by_name("tst"));
  hal.comp_insts[0].pin_insts[0].value = 1.0;
  hal.comp_insts[0].pin_insts[1].value = 1.0;
  hal_start();

  peaks();
  char plain[] = "";
  hal_term_print_info(plain);
  ok(hal.rt_max_ticks == 182 && hal.comp_insts[0].rt_max_ticks == 59, "plain `hal` keeps the maxima");

  char rst[] = " reset";
  hal_term_print_info(rst);
  ok(all_zero(), "`hal reset` clears rt, frt, nrt and the functions' maxima");
  ok(hal.rt_ticks == 115, "`hal reset` leaves the last run's time");
  ok(hal.rt_state == RT_SLEEP, "`hal reset` leaves the rt running");

  peaks();
  hal_reset_max();
  ok(all_zero(), "hal_reset_max() clears them too");

  printf("1..%d\n", n);
  return fails != 0;
}
