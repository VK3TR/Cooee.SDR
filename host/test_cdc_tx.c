/* test_cdc_tx: the screen mirror port opens again while its last IN transfer is still pending.
 * The transfer reads its packets straight from the CDC stream's FIFO (dwc2 slave mode), so the
 * FIFO must keep those bytes: emptied, the copy to the core gives 0 bytes and the radio hangs in
 * an endless USB interrupt (hal/cdc_tx_guard.h). Uses TinyUSB's own FIFO. */
#include "cdc_tx_guard.h"
#include "tusb.h"                            /* tusb_fifo.h through it: osal needs it first */
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

/* what hal/usb_cdc.c mirror_pump() does when the port connects */
static void on_connect(tu_fifo_t *ff, bool pending)
{
    if (cdc_tx_may_clear(pending)) tu_fifo_clear(ff);
}

int main(void)
{
    static uint8_t mem[512];                        /* CFG_TUD_CDC_TX_BUFSIZE */
    tu_fifo_t ff;
    tu_fifo_config(&ff, mem, sizeof mem, false);

    /* a 64-byte packet queued, the transfer started (it owns these bytes), then the host
     * closed the port and stopped reading */
    uint8_t pkt[64];
    for (int i = 0; i < 64; ++i) pkt[i] = (uint8_t)(0xC5 + i);
    tu_fifo_write_n(&ff, pkt, sizeof pkt);

    on_connect(&ff, true);                          /* reopened: the transfer is still pending */
    uint8_t out[64] = {0};
    const uint16_t n = tu_fifo_read_n(&ff, out, sizeof out);   /* the core's TXFE copy */
    CHECK(n == 64, "pending transfer copied %u bytes, want 64 (0 = endless TXFE interrupt)", n);
    CHECK(memcmp(out, pkt, sizeof pkt) == 0, "pending transfer copied other bytes");

    tu_fifo_write_n(&ff, pkt, 10);                  /* stale bytes, no transfer pending */
    on_connect(&ff, false);
    CHECK(tu_fifo_count(&ff) == 0, "idle port kept %u stale bytes", tu_fifo_count(&ff));

    if (!fails) printf("test_cdc_tx: OK\n");
    return fails ? 1 : 0;
}
