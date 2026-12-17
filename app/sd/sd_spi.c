/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — MicroSD SPI1 Block Driver & Host Mock (Phase 2). */
#include "sd_spi.h"

static uint8_t sd_is_ready;
static uint8_t sd_is_hc;
static uint8_t sd_hw_absent;
#if defined(PLAT_HOST) || defined(SD_HOST_TEST)
static uint32_t sd_probe_calls;
#endif

#if defined(PLAT_HOST) || defined(SD_HOST_TEST)

static sd_mock_read_fn mock_read;
static void *mock_ctx;

void sd_spi_mock_attach(sd_mock_read_fn fn, void *ctx)
{
    mock_read = fn;
    mock_ctx = ctx;
    sd_is_ready = 0;
    sd_is_hc = 1;
    sd_hw_absent = 0;
}

void sd_spi_mock_detach(void)
{
    mock_read = 0;
    mock_ctx = 0;
    sd_is_ready = 0;
    sd_hw_absent = 1;
}

sd_err_t sd_spi_init(void)
{
    sd_probe_calls++;
    if (!mock_read) {
        sd_is_ready = 0;
        sd_hw_absent = 1;
        return SD_ERR_NOCARD;
    }
    sd_is_ready = 1;
    sd_is_hc = 1;
    sd_hw_absent = 0;
    return SD_OK;
}

sd_err_t sd_spi_read_sector(uint32_t lba, uint8_t *dst)
{
    if (!dst)
        return SD_ERR_PARAM;
    if (!sd_is_ready || sd_hw_absent || !mock_read)
        return SD_ERR_NOCARD;
    return mock_read(mock_ctx, lba, dst) == 0 ? SD_OK : SD_ERR_IO;
}

#elif defined(BOARD_SMK37) && BOARD_SMK37

#include "fm1_sd_hw.h"

#define SD_LSB_MHZ 60u

static uint8_t sd_cmd(uint8_t c, uint32_t arg)
{
    uint8_t r = 0xFFu;
    int i;
    fm1_sd_select(0);
    (void)fm1_sd_xfer(0xFFu);
    fm1_sd_select(1);
    (void)fm1_sd_xfer(0xFFu);
    (void)fm1_sd_xfer((uint8_t)(0x40u | c));
    (void)fm1_sd_xfer((uint8_t)(arg >> 24));
    (void)fm1_sd_xfer((uint8_t)(arg >> 16));
    (void)fm1_sd_xfer((uint8_t)(arg >> 8));
    (void)fm1_sd_xfer((uint8_t)arg);
    (void)fm1_sd_xfer(c == 0u ? 0x95u : c == 8u ? 0x87u : 0x01u);
    for (i = 0; i < 16; i++) {
        r = fm1_sd_xfer(0xFFu);
        if ((r & 0x80u) == 0u)
            break;
    }
    return r;
}

sd_err_t sd_spi_init(void)
{
    uint8_t r = 0xFFu;
    int i, v2 = 0;

    sd_is_ready = 0;
    sd_is_hc = 0;
    sd_hw_absent = 0;

    fm1_sd_session_open(SD_LSB_MHZ);
    fm1_sd_select(0);
    for (i = 0; i < 10; i++)
        (void)fm1_sd_xfer(0xFFu);

    /* Fast-fail on stock boards without MicroSD/74HC14 (PB5 reads 0xFF -> exits in ~3.5 ms) */
    for (i = 0; i < 8; i++) {
        r = sd_cmd(0u, 0u);
        if (r == 1u)
            break;
    }
    if (r != 1u) {
        fm1_sd_session_close();
        sd_hw_absent = 1;
        return SD_ERR_NOCARD;
    }

    if (sd_cmd(8u, 0x1AAu) == 1u) {
        v2 = 1;
        for (i = 0; i < 4; i++)
            (void)fm1_sd_xfer(0xFFu);
    }

    for (i = 0; i < 1000; i++) {
        (void)sd_cmd(55u, 0u);
        r = sd_cmd(41u, v2 ? (1u << 30) : 0u);
        if (r == 0u)
            break;
    }
    if (r != 0u) {
        fm1_sd_session_close();
        return SD_ERR_TIMEOUT;
    }

    if (v2 && sd_cmd(58u, 0u) == 0u) {
        sd_is_hc = (fm1_sd_xfer(0xFFu) & 0x40u) ? 1u : 0u;
        (void)fm1_sd_xfer(0xFFu);
        (void)fm1_sd_xfer(0xFFu);
        (void)fm1_sd_xfer(0xFFu);
    }
    fm1_sd_session_close();
    sd_is_ready = 1;
    return SD_OK;
}

sd_err_t sd_spi_read_sector(uint32_t lba, uint8_t *dst)
{
    uint32_t i;
    uint8_t r;
    sd_err_t err = SD_ERR_IO;

    if (!dst)
        return SD_ERR_PARAM;
    if (!sd_is_ready || sd_hw_absent)
        return SD_ERR_NOCARD;

    fm1_sd_session_open(SD_LSB_MHZ);
    fm1_sd_set_fast_clock(SD_LSB_MHZ);

    if (sd_cmd(17u, sd_is_hc ? lba : (lba << 9)) == 0u) {
        r = fm1_sd_xfer(0xFFu);
        for (i = 0; r == 0xFFu && i < 100000u; i++)
            r = fm1_sd_xfer(0xFFu);
        if (r == 0xFEu) {
            for (i = 0; i < SD_SECTOR_SIZE; i++)
                dst[i] = fm1_sd_xfer(0xFFu);
            (void)fm1_sd_xfer(0xFFu); /* CRC16 */
            (void)fm1_sd_xfer(0xFFu);
            err = SD_OK;
        } else {
            err = SD_ERR_TIMEOUT;
        }
    }

    fm1_sd_session_close();
    return err;
}

#else

/* Non-SMK37 target (e.g. FM-1 without SMK SD mod): graceful fallback */
sd_err_t sd_spi_init(void)
{
    sd_is_ready = 0;
    return SD_ERR_NOCARD;
}

sd_err_t sd_spi_read_sector(uint32_t lba, uint8_t *dst)
{
    (void)lba;
    (void)dst;
    return SD_ERR_NOCARD;
}

#endif

int sd_spi_ready(void) { return (int)sd_is_ready; }
int sd_spi_hw_absent(void) { return (int)sd_hw_absent; }
void sd_spi_reset(void) { sd_is_ready = 0; sd_hw_absent = 0; }
#if defined(PLAT_HOST) || defined(SD_HOST_TEST)
uint32_t sd_spi_probe_count(void) { return sd_probe_calls; }
void sd_spi_reset_probe_count(void) { sd_probe_calls = 0u; }
#endif
