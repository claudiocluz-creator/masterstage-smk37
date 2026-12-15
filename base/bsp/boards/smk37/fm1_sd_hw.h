/* SPDX-License-Identifier: MPL-2.0
 * Master Stage Firmware — SMK-37 MicroSD SPI1 Hardware Helper (m-bootloader mod spec).
 *
 * Wiring (m-bootloader/rust/src/sdboot.rs & fm1_lcd_hw.h):
 *   SPI1 Group A (IOMAP_CON1 bit4 = 0):
 *     CLK = PB6, MOSI (DI) = PB7, MISO (DO) = PB5 (shared with LCD D/C)
 *     CS_SD = NOT PC8 (hardware inverter on LCD CS: SD selected while PC8 is HIGH)
 *
 * Lives in boards/smk37/ so all MMIO accesses remain strictly inside felucca-bsp.
 * Must ONLY be called from the main loop (never from audio ISR or 1 kHz timer ISR). */
#pragma once
#include <stdint.h>
#include "fm1_cc.h"
#include "fm1_lcd_hw.h"

#define FM1_SD_PB_PU  (*(volatile uint32_t *)0x5004Cu)
#define FM1_SD_PB_DIE (*(volatile uint32_t *)0x50054u)

FM1_INLINE uint8_t fm1_sd_xfer(uint8_t b)
{
    uint32_t n;
    FM1_LCD_SPI_CON |= 0x4000u;           /* clear pending */
    FM1_LCD_SPI_BUF = b;
    for (n = 0; n < 400000u && !(FM1_LCD_SPI_CON & 0x8000u); n++)
        ;
    return (uint8_t)FM1_LCD_SPI_BUF;
}

/* on=1 selects SD (PC8 HIGH -> inverter drives SD CS LOW); on=0 deselects SD */
FM1_INLINE void fm1_sd_select(int on)
{
    if (on)
        FM1_LCD_PC_OUT |= FM1_LCD_CS;
    else
        FM1_LCD_PC_OUT &= ~FM1_LCD_CS;
}

/* Acquire SPI1 from LCD/PadLEDs: wait for DMA, send LCD NOP, switch PB5 to MISO, set ~400 kHz. */
FM1_INLINE void fm1_sd_session_open(uint32_t lsb_mhz)
{
    uint32_t baud = (lsb_mhz * 5u) / 2u;
    fm1_lcd_wait();
    FM1_LCD_IOMAP_CON1 &= ~FM1_LCD_GROUP_B;
    /* Send LCD NOP (0x00) with D/C=0, CS=0 so bytes clocked while CS=1 are ignored by panel */
    FM1_LCD_PB_OUT &= ~FM1_LCD_DC;
    FM1_LCD_PC_OUT &= ~FM1_LCD_CS;
    FM1_LCD_SPI_CON = 0x4021u;
    (void)fm1_sd_xfer(0x00u);
    /* Switch PB5 (LCD D/C) to input with pull-up for SD MISO and SPI1 to separate DI/DO */
    FM1_LCD_PB_DIR |= FM1_LCD_DC;
    FM1_SD_PB_PU   |= FM1_LCD_DC;
    FM1_SD_PB_DIE  |= FM1_LCD_DC;
    FM1_LCD_SPI_CON = 0x4029u;
    FM1_LCD_SPI_BAUD = baud > 0u ? baud - 1u : 149u;
}

/* Raise SPI1 clock for data transfers (~15 MHz at LSB = 60 MHz). */
FM1_INLINE void fm1_sd_set_fast_clock(uint32_t lsb_mhz)
{
    uint32_t baud = lsb_mhz / 4u;
    FM1_LCD_SPI_BAUD = baud > 0u ? baud - 1u : 3u;
}

/* Release SPI1 back to LCD/PadLEDs and restore PB5 as output HIGH (exact fm1_lcd_hw_init state). */
FM1_INLINE void fm1_sd_session_close(void)
{
    fm1_sd_select(0);
    (void)fm1_sd_xfer(0xFFu);
    FM1_LCD_SPI_CON = 0x4021u;
    FM1_LCD_SPI_BAUD = fm1_lcd_cur_baud;
    FM1_SD_PB_PU   &= ~FM1_LCD_DC;        /* disable input pull-up before returning PB5 to LCD D/C output */
    FM1_LCD_PB_OUT |= FM1_LCD_DC;
    FM1_LCD_PB_DIR &= ~FM1_LCD_DC;
    FM1_LCD_PC_OUT |= FM1_LCD_CS;         /* LCD idle deselected */
}

/* m-bootloader SPEC §11.5: put a freshly powered MicroSD card into SPI mode (80 clocks + CMD0)
 * immediately after fm1_lcd_hw_init() and BEFORE any ST7789 init commands hit PB7 (DI/CMD),
 * preventing cards in native SD mode from locking up ACMD41 until power-cycle.
 * Fast-aborts (< 2 ms) when no SD/74HC14 hardware is installed (PB5 reads 0xFF). */
FM1_INLINE void fm1_sd_early_spi_mode(uint32_t lsb_mhz)
{
    int i, j;
    fm1_sd_session_open(lsb_mhz);
    fm1_sd_select(0);
    for (i = 0; i < 10; i++)
        (void)fm1_sd_xfer(0xFFu);
    for (i = 0; i < 4; i++) {
        uint8_t r = 0xFFu;
        fm1_sd_select(0);
        (void)fm1_sd_xfer(0xFFu);
        fm1_sd_select(1);
        (void)fm1_sd_xfer(0xFFu);
        (void)fm1_sd_xfer(0x40u); /* CMD0 */
        (void)fm1_sd_xfer(0x00u);
        (void)fm1_sd_xfer(0x00u);
        (void)fm1_sd_xfer(0x00u);
        (void)fm1_sd_xfer(0x00u);
        (void)fm1_sd_xfer(0x95u);
        for (j = 0; j < 12; j++) {
            r = fm1_sd_xfer(0xFFu);
            if ((r & 0x80u) == 0u)
                break;
        }
        if (r == 1u)
            break;
    }
    fm1_sd_session_close();
}
