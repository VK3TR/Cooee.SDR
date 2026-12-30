/* cdc_tx_guard.h — drop a CDC port's unsent output only while no IN transfer reads from it.
 *
 * With the dwc2 core in slave mode (CFG_TUD_EDPT_DEDICATED_HWFIFO) a CDC IN transfer copies each
 * packet straight from the stream's software FIFO into the core's TX FIFO. If that software FIFO
 * is emptied while the transfer is still pending, the copy gives 0 bytes, but dcd_dwc2.c
 * epin_write_tx_fifo() counts them as written: the TX FIFO stays empty, its TXFE interrupt stays
 * set, and OTG_FS (priority 2) runs again and again. Nothing at a lower priority runs after that
 * (the RTOS tick neither), and the IWDG resets the radio about 8 s later.
 * Seen on the radio 2026-12-30: the screen mirror port opened again while the last transfer
 * before it closed was still pending (the host stops reading a closed port); the tick-stall
 * record showed IN endpoint 8 (the mirror) as the only USB interrupt, DIEPEMPMSK unchanged.
 * Header only, so the host tests build it. */
#ifndef CDC_TX_GUARD_H
#define CDC_TX_GUARD_H
#include <stdbool.h>
#include <stdint.h>

/* the screen mirror's CDC endpoints (app/usb_desc.c uses these; hal/usb_cdc.c asks for the IN one) */
#define CDC_MIRROR_EP_NOTIF 0x87
#define CDC_MIRROR_EP_OUT   0x08
#define CDC_MIRROR_EP_IN    0x88

/* true: the stream's FIFO may be cleared now. A pending transfer keeps the old bytes; a client
 * that joins mid-stream finds the next frame by its sync bytes (web/index.html does). */
static inline bool cdc_tx_may_clear(bool in_xfer_pending)
{
    return !in_xfer_pending;
}
#endif
