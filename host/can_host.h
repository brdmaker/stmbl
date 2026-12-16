#pragma once
#include "stmblcan_bus.h"
// host/can_host.c: a simulated CAN bus between the simulated drive and
// LinuxCNC's end (linuxcnc/stmblcan's bus code on a simulated MCP2515)
int can_host_init(int node, float vel_scale);
// ask the drive for its description (discovery): 0 ok, < 0 none
int can_host_discover(int node, char *buf, int len, void (*wait)(void *ctx, int us));
stmblcan_node_t *can_host_node(void);  // the node LinuxCNC talks to
void can_host_read(void);              // LinuxCNC's servo thread: first
void can_host_write(void);             // ... and last
void can_host_run(double us);          // bus time
void can_host_drive_attached(int on);  // unplug the drive
void can_host_stat(void);
// only the bus, the chip and the drive: LinuxCNC's end talks SPI to the chip
void can_host_attach(void);
int can_host_xfer(mcp_seg_t *segs, int n);  // mcp_xfer_fn on the chip
// the same with a Zynq PS CAN controller as LinuxCNC's end (xcan_sim.c)
void can_host_attach_xcan(void);
uint32_t can_host_xcan_rd(uint32_t off);  // its registers
void can_host_xcan_wr(uint32_t off, uint32_t val);
