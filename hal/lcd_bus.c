/* lcd_bus.c — ILI9488 transport + backlight, register values as stock 1.10d:
 *   SPI3 (0x0801cb0a): CFG1 DSIZE=8 bit, TXDMAEN, MBR /2; CFG2 MASTER, CPOL, CPHA,
 *        SSM, SSIOP; kernel = pll1_q 120 MHz (SPI123SEL=0, stock default) -> 60 MHz SCK
 *   pins: PC10 SCK, PC11 MISO, PC12 MOSI (AF6); PA15 CS, PD0 DC, PD1 RST (GPIO)
 *   pixels: DMA1 Stream2 <- DMAMUX1 ch2 = 62 (SPI3_TX), 8-bit, very high prio (0x0801ce50)
 *   backlight (0x08009880): TIM4 CH3 on PB8 AF2, PSC 2, ARR 1279 -> 62.5 kHz */
#include "hal.h"
#include "ili9488.h"
#include "FreeRTOS.h"
#include "task.h"

#define CS(v)  (GPIOA->BSRR = (v) ? (1u << 15) : (1u << 31))
#define DC(v)  (GPIOD->BSRR = (v) ? (1u << 0)  : (1u << 16))

static volatile bool s_dma_busy;

static void gpio_af(GPIO_TypeDef *p, uint32_t pin, uint32_t af)
{
    p->AFR[pin >> 3] = (p->AFR[pin >> 3] & ~(0xfu << ((pin & 7) * 4))) | (af << ((pin & 7) * 4));
    p->MODER = (p->MODER & ~(3u << (2 * pin))) | (2u << (2 * pin));
    p->OSPEEDR |= 3u << (2 * pin);
}
static void gpio_out(GPIO_TypeDef *p, uint32_t pin, bool v)
{
    p->BSRR = v ? (1u << pin) : (1u << (pin + 16));
    p->MODER = (p->MODER & ~(3u << (2 * pin))) | (1u << (2 * pin));
    p->OSPEEDR |= 3u << (2 * pin);
}

void lcd_bus_init(void)
{
    RCC->APB1LENR |= RCC_APB1LENR_SPI3EN | RCC_APB1LENR_TIM4EN;
    RCC->AHB1ENR  |= RCC_AHB1ENR_DMA1EN;
    NVIC_SetPriority(DMA1_Stream2_IRQn, 6);                   /* pixel strip done: wakes the drawing task (FreeRTOS) */
    NVIC_EnableIRQ(DMA1_Stream2_IRQn);
    (void)RCC->AHB1ENR;
    RCC->D2CCIP1R &= ~RCC_D2CCIP1R_SPI123SEL;          /* pll1_q (stock default) */

    gpio_af(GPIOC, 10, 6); gpio_af(GPIOC, 11, 6); gpio_af(GPIOC, 12, 6);
    gpio_out(GPIOA, 15, 1); gpio_out(GPIOD, 0, 1); gpio_out(GPIOD, 1, 1);

    SPI3->CR1 = 0;
    SPI3->CFG1 = (7u << SPI_CFG1_DSIZE_Pos) | SPI_CFG1_TXDMAEN;           /* MBR=0: /2 */
    SPI3->CFG2 = SPI_CFG2_CPOL | SPI_CFG2_CPHA | SPI_CFG2_SSM | SPI_CFG2_SSIOP | SPI_CFG2_MASTER;
    SPI3->CR2 = 0;                                                         /* TSIZE 0: endless */
    SPI3->CR1 = SPI_CR1_SPE;

    /* backlight PWM */
    gpio_af(GPIOB, 8, 2);
    /* 1.0 kHz (PSC 187; stock: 2 = 62.5 kHz). The stock rate put lines 28 dB over the noise floor
     * at 62.5 kHz and spurs across LF and 160 m; at 1 kHz they are gone (bench, issue #18) */
    TIM4->PSC = 187; TIM4->ARR = 1279; TIM4->CCR3 = 639;
    TIM4->CCMR2 = (TIM4->CCMR2 & ~0xffu) | 0x68u;                          /* PWM1, preload */
    TIM4->CCER |= TIM_CCER_CC3E;
    TIM4->EGR = TIM_EGR_UG;
    TIM4->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
}

void lcd_backlight(uint8_t percent)
{
    if (percent > 100) percent = 100;
    /* stock: 50 % -> 639. At 100 % the compare is past the period (ARR 1279), so the output stays
     * high: no 62.5 kHz switching at all (at 1279 it still dropped for one count a period) */
    TIM4->CCR3 = percent >= 100 ? 1280u : 1279u * percent / 100u;
}

static void spi_wait_txc(void)
{
    while (!(SPI3->SR & SPI_SR_TXC)) {}
    while (SPI3->SR & SPI_SR_RXP) (void)*(volatile uint8_t *)&SPI3->RXDR;  /* drain */
    SPI3->IFCR = SPI_IFCR_OVRC | SPI_IFCR_UDRC | SPI_IFCR_EOTC | SPI_IFCR_TXTFC;
}

static void spi_byte(uint8_t b)
{
    SPI3->CR1 |= SPI_CR1_CSTART;
    *(volatile uint8_t *)&SPI3->TXDR = b;
    spi_wait_txc();
}

void lcd_bus_reset_pin(bool high) { GPIOD->BSRR = high ? (1u << 1) : (1u << 17); }
void lcd_bus_delay_ms(uint32_t ms) { board_delay_ms(ms); }

void lcd_bus_cmd(uint8_t cmd, const uint8_t *d, size_t n)
{
    DC(0); CS(0);
    spi_byte(cmd);
    CS(1);
    if (n) {
        DC(1); CS(0);
        for (size_t i = 0; i < n; ++i) spi_byte(d[i]);
        CS(1);
    }
}

/* FreeRTOS: a task waiting for a pixel strip sleeps until the DMA's transfer-complete interrupt
 * (priority 6, under the kernel mask) instead of spinning. A full panorama frame is about 137 KB,
 * about 18 ms at 60 MHz SPI, 10 times a second: that time now goes to the decode task. Before the
 * scheduler runs (the splash), it spins as before. */
static TaskHandle_t volatile s_dma_waiter;

void DMA1_Stream2_IRQHandler(void)
{
    DMA1_Stream2->CR &= ~DMA_SxCR_TCIE;
    BaseType_t woken = pdFALSE;
    TaskHandle_t t = s_dma_waiter;
    s_dma_waiter = NULL;
    if (t) vTaskNotifyGiveFromISR(t, &woken);
    portYIELD_FROM_ISR(woken);
}

static void dma_wait(void)
{
    if (!s_dma_busy) return;
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING && !(DMA1->LISR & DMA_LISR_TCIF2)) {
        (void)ulTaskNotifyTake(pdTRUE, 0);                        /* no stale wake-up */
        s_dma_waiter = xTaskGetCurrentTaskHandle();
        DMA1_Stream2->CR |= DMA_SxCR_TCIE;
        if (!(DMA1->LISR & DMA_LISR_TCIF2)) (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20));   /* a strip: under 1 ms */
        DMA1_Stream2->CR &= ~DMA_SxCR_TCIE;
        s_dma_waiter = NULL;
        NVIC_ClearPendingIRQ(DMA1_Stream2_IRQn);
    }
    while (!(DMA1->LISR & DMA_LISR_TCIF2)) {}
    DMA1->LIFCR = DMA_LIFCR_CTCIF2 | DMA_LIFCR_CHTIF2 | DMA_LIFCR_CTEIF2 | DMA_LIFCR_CDMEIF2 | DMA_LIFCR_CFEIF2;
    s_dma_busy = false;
}

void lcd_bus_pixels_begin(void) { DC(1); CS(0); SPI3->CR1 |= SPI_CR1_CSTART; }

void lcd_bus_pixels(const uint8_t *rgb, size_t n)
{
    dma_wait();                                                   /* previous strip done */
    DMA1_Stream2->CR = 0; while (DMA1_Stream2->CR & DMA_SxCR_EN) {}
    DMAMUX1_Channel2->CCR = 62;                                   /* SPI3_TX */
    DMA1_Stream2->PAR = (uint32_t)&SPI3->TXDR;
    DMA1_Stream2->M0AR = (uint32_t)rgb;                           /* .d2_dma: non-cacheable */
    DMA1_Stream2->NDTR = (uint32_t)n;
    DMA1_Stream2->FCR = 0;
    DMA1->LIFCR = DMA_LIFCR_CTCIF2 | DMA_LIFCR_CHTIF2 | DMA_LIFCR_CTEIF2 | DMA_LIFCR_CDMEIF2 | DMA_LIFCR_CFEIF2;
    DMA1_Stream2->CR = (1u << DMA_SxCR_DIR_Pos) | DMA_SxCR_MINC | (3u << DMA_SxCR_PL_Pos) | DMA_SxCR_EN;
    s_dma_busy = true;
}

void lcd_bus_pixels_end(void)
{
    dma_wait();
    spi_wait_txc();
    CS(1);
}

/* the SPI clock divider (MBR: 0 = /2, 60 MHz as stock; 1 = /4; 2 = /8; 3 = /16), between transfers */
void lcd_bus_set_div(uint8_t mbr)
{
    dma_wait();
    spi_wait_txc();
    SPI3->CR1 = 0;                                                         /* MBR may change only with SPE off */
    SPI3->CFG1 = (7u << SPI_CFG1_DSIZE_Pos) | SPI_CFG1_TXDMAEN | ((uint32_t)(mbr & 7u) << SPI_CFG1_MBR_Pos);
    SPI3->CR1 = SPI_CR1_SPE;
}

/* the backlight PWM's prescaler (console emi): 2 = 62.5 kHz (stock); 187 = 1.0 kHz (ours); 749 = 250 Hz */
void lcd_backlight_psc(uint16_t psc) { TIM4->PSC = psc; TIM4->EGR = TIM_EGR_UG; }
