#include "usbd_cdc_if.h"
#include "usbd_cdc_core.h"
#include "usbd_usr.h"
#include "usbd_desc.h"
#include "usbd_conf.h"
#include "usb_dcd_int.h"
#include "stm32f4xx.h"
#include "stm32f4xx_conf.h"

#define RX_QUEUE_SIZE 512

struct ringbuf usb_rx_buf = {.buf = (char[RX_QUEUE_SIZE]){0}, .bufsize = RX_QUEUE_SIZE};


static USB_OTG_CORE_HANDLE USB_OTG_dev;
volatile uint8_t usb_dtr = 0;  // see VCP_Ctrl

// The CDC IN side's state, into the flash error log: when the console
// stops sending but still takes input, `usbdiag`, then `reset`, then
// `errlog` shows how it got stuck (DEBUGNOTES 2026-10-29).
#include <stdio.h>
#include "commands.h"
#include "errlog.h"
#include "main.h"
#include "cdc_in.h"

volatile uint32_t usb_tx_dropped;  // bytes the host read too slowly for (shared/cdc_in.h)
extern uint8_t USB_Tx_State;
extern uint32_t APP_Rx_ptr_in, APP_Rx_ptr_out, APP_Rx_length;
extern volatile uint32_t usb_tx_healed, usb_sof_count;
int errlog_note(uint32_t code, uint32_t a, uint32_t b, uint32_t c);  // errlog_f4.c

void usbdiag(char *ptr) {
  (void)ptr;
  uint32_t ep   = CDC_IN_EP & 0x7F;
  uint32_t ctl  = USB_OTG_READ_REG32(&USB_OTG_dev.regs.INEP_REGS[ep]->DIEPCTL);
  uint32_t siz  = USB_OTG_READ_REG32(&USB_OTG_dev.regs.INEP_REGS[ep]->DIEPTSIZ);
  uint32_t ints = USB_OTG_READ_REG32(&USB_OTG_dev.regs.INEP_REGS[ep]->DIEPINT);
  uint32_t sof0 = usb_sof_count;
  Wait(20);
  uint32_t sofs = usb_sof_count - sof0;  // ~20 while the host keeps the bus up
  errlog_note(1, USB_Tx_State | (sofs & 0xff) << 8 | (usb_tx_healed & 0xffff) << 16, APP_Rx_ptr_in << 16 | (APP_Rx_ptr_out & 0xffff), APP_Rx_length | (uint32_t)usb_dtr << 31);
  errlog_note(2, ctl, siz, ints);
  printf("usb: dtr %u, tx state %u, sofs/20ms %lu, healed %lu, in %lu out %lu len %lu, dropped %lu, diepctl %08lx dieptsiz %08lx diepint %08lx\n",
         usb_dtr, USB_Tx_State, sofs, usb_tx_healed, APP_Rx_ptr_in, APP_Rx_ptr_out, APP_Rx_length, usb_tx_dropped, ctl, siz, ints);
  // the core around the IN endpoint (DEBUGNOTES 2026-10-29 "USB console stops
  // sending": 2026-12-15 it stayed silent through a bus reset): a global IN
  // NAK (DCTL GINSTS), the FIFO's space (DTXFSTS), the empty-FIFO interrupt
  // mask (DIEPEMPMSK), pending core interrupts (GINTSTS / GINTMSK)
  USB_OTG_GREGS *g = USB_OTG_dev.regs.GREGS;
  USB_OTG_DREGS *d = USB_OTG_dev.regs.DREGS;
  uint32_t dctl = USB_OTG_READ_REG32(&d->DCTL), dsts = USB_OTG_READ_REG32(&d->DSTS);
  uint32_t gsts = USB_OTG_READ_REG32(&g->GINTSTS), gmsk = USB_OTG_READ_REG32(&g->GINTMSK);
  uint32_t emp = USB_OTG_READ_REG32(&d->DIEPEMPMSK), fst = USB_OTG_READ_REG32(&USB_OTG_dev.regs.INEP_REGS[ep]->DTXFSTS);
  uint32_t daint = USB_OTG_READ_REG32(&d->DAINT), damsk = USB_OTG_READ_REG32(&d->DAINTMSK);
  uint32_t iemsk = USB_OTG_READ_REG32(&d->DIEPMSK), rst = USB_OTG_READ_REG32(&g->GRSTCTL);
  uint32_t ctl0 = USB_OTG_READ_REG32(&USB_OTG_dev.regs.INEP_REGS[0]->DIEPCTL);
  uint32_t txf = USB_OTG_READ_REG32(&g->DIEPTXF[ep - 1]), txf0 = USB_OTG_READ_REG32(&g->DIEPTXF0_HNPTXFSIZ);
  errlog_note(3, dctl, gsts, gmsk);
  errlog_note(4, emp, fst, daint);
  printf("usb core: dctl %08lx dsts %08lx gintsts %08lx gintmsk %08lx diepempmsk %08lx dtxfsts %08lx daint %08lx daintmsk %08lx diepmsk %08lx grstctl %08lx diepctl0 %08lx dieptxf %08lx txf0 %08lx\n",
         dctl, dsts, gsts, gmsk, emp, fst, daint, damsk, iemsk, rst, ctl0, txf, txf0);
}
COMMAND("usbdiag", usbdiag, "the USB console's send state, also into the error log");

static uint16_t VCP_Init(void) {
  return USBD_OK;
}

static uint16_t VCP_DeInit(void) {
  return USBD_OK;
}

// DTR from SET_CONTROL_LINE_STATE: the host has the port open (Linux
// cdc_acm sets it on open, clears it on close). The CDC IN heal only
// unsticks a transfer while it's set (usbd_cdc_core.c).

static uint16_t VCP_Ctrl(uint32_t Cmd, uint8_t *Buf, uint32_t Len) {
  if(Cmd == SET_CONTROL_LINE_STATE && Buf) {  // no data: Buf is the request
    usb_dtr = ((USB_SETUP_REQ *)Buf)->wValue & 1;
  }
  return USBD_OK;
}

// this function is not called
static uint16_t VCP_DataTx(void) {
  return USBD_OK;
}

static uint16_t VCP_DataRx(uint8_t *buf, uint32_t len) {
  rb_write(&usb_rx_buf, buf, len);
  return USBD_OK;
}

const CDC_IF_Prop_TypeDef VCP_fops = {
    .pIf_Init   = VCP_Init,
    .pIf_DeInit = VCP_DeInit,
    .pIf_Ctrl   = VCP_Ctrl,
    .pIf_DataTx = VCP_DataTx,
    .pIf_DataRx = VCP_DataRx};

void usb_init(void) {
  USBD_Init(&USB_OTG_dev, USB_OTG_FS_CORE_ID, &USR_desc, &USBD_CDC_cb, &USR_cb);
}

void OTG_FS_IRQHandler(void) {
  USBD_OTG_ISR_Handler(&USB_OTG_dev);
}

void USB_OTG_BSP_Init(USB_OTG_CORE_HANDLE *pdev) {
  // Enable peripheral clocks
  //
  RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
  RCC->AHB2ENR |= RCC_APB2ENR_SYSCFGEN;
  RCC->AHB2ENR |= RCC_AHB2ENR_OTGFSEN;

  // enable I/O compensation cell to reduce the I/O noise on power supply
  SYSCFG->CMPCR = SYSCFG_CMPCR_CMP_PD;

  // Configure DM and DP Pins
  //
  GPIO_PinAFConfig(GPIOA, GPIO_PinSource11, GPIO_AF_OTG1_FS);
  GPIO_PinAFConfig(GPIOA, GPIO_PinSource12, GPIO_AF_OTG1_FS);

  GPIO_Init(GPIOA, &(GPIO_InitTypeDef){.GPIO_Pin = GPIO_Pin_11 | GPIO_Pin_12, .GPIO_Speed = GPIO_Speed_50MHz, .GPIO_Mode = GPIO_Mode_AF, .GPIO_OType = GPIO_OType_PP, .GPIO_PuPd = GPIO_PuPd_NOPULL});
}

void USB_OTG_BSP_EnableInterrupt(USB_OTG_CORE_HANDLE *pdev) {
  NVIC_Init(&(NVIC_InitTypeDef){
      .NVIC_IRQChannel                   = OTG_FS_IRQn,
      .NVIC_IRQChannelPreemptionPriority = 15,
      .NVIC_IRQChannelSubPriority        = 0,
      .NVIC_IRQChannelCmd                = ENABLE});
}


void USB_OTG_BSP_uDelay(const uint32_t usec) {
  uint32_t count       = 0;
  const uint32_t utime = (120 * usec / 7);
  do {
    if(++count > utime) {
      return;
    }
  } while(1);
}


void USB_OTG_BSP_mDelay(const uint32_t msec) {
  USB_OTG_BSP_uDelay(msec * 1000);
}

// USB_Usr

enum {
  USB_CDC_DETACHED,
  USB_CDC_CONNECTED
} E_USB_STAT;

uint8_t usb_cdc_status = USB_CDC_DETACHED;

void USBD_USR_Init(void) {
  usb_cdc_status = USB_CDC_DETACHED;
}

void USBD_USR_DeviceReset(uint8_t speed) {
  usb_cdc_status = USB_CDC_DETACHED;
  usb_dtr        = 0;  // no port open after a bus reset
}

void USBD_USR_DeviceConfigured(void) {
  usb_cdc_status = USB_CDC_CONNECTED;
}

void USBD_USR_DeviceConnected(void) {
  usb_cdc_status = USB_CDC_DETACHED;
}

void USBD_USR_DeviceDisconnected(void) {
  usb_cdc_status = USB_CDC_DETACHED;
}

void USBD_USR_DeviceSuspended(void) {
  usb_cdc_status = USB_CDC_DETACHED;
}

void USBD_USR_DeviceResumed(void) {
  usb_cdc_status = USB_CDC_DETACHED;
}

USBD_Usr_cb_TypeDef USR_cb =
    {
        USBD_USR_Init,
        USBD_USR_DeviceReset,
        USBD_USR_DeviceConfigured,
        USBD_USR_DeviceSuspended,
        USBD_USR_DeviceResumed,
        USBD_USR_DeviceConnected,
        USBD_USR_DeviceDisconnected,
};

uint8_t USB_CDC_is_connected(void) {
  return usb_cdc_status;
}

//TODO: implement new term API
void cdc_init(void) {}

int cdc_tx(void *data, uint32_t len) {
  if(!cdc_is_connected()){
    return 0;
  }
  // a scope frame whole or not at all, never over unsent bytes (shared/cdc_in.h)
  uint32_t w = cdc_in_put(APP_Rx_Buffer, APP_RX_DATA_SIZE, &APP_Rx_ptr_in, CDC_IN_OUT, data, len, 1);
  usb_tx_dropped += len - w;
  return w;
}

int cdc_getline(char *ptr, int len) {
  // usb_rx_buf is written from the USB interrupt (VCP_DataRx); keep it out
  // while reading, as pos and len are shared
  NVIC_DisableIRQ(OTG_FS_IRQn);
  int ret = rb_getline(&usb_rx_buf, ptr, len);
  NVIC_EnableIRQ(OTG_FS_IRQn);
  return ret;
}

int cdc_is_connected() {
  return USB_CDC_is_connected();
}

void cdc_poll() {}
