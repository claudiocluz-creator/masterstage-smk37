/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception
 * Master Stage Firmware — MicroSD SPI1 Block Driver & Host Mock (Phase 2).
 *
 * Target (BOARD_SMK37 && !PLAT_HOST): drives SPI1 via boards/smk37/fm1_sd_hw.h (m-bootloader mod).
 * Host (PLAT_HOST or standalone unit test): reads 512-byte sectors from a registered mock backend. */
#ifndef SD_SPI_H
#define SD_SPI_H

#include <stdint.h>

#define SD_SECTOR_SIZE 512u

typedef enum {
    SD_OK = 0,
    SD_ERR_NOCARD = -1,
    SD_ERR_TIMEOUT = -2,
    SD_ERR_IO = -3,
    SD_ERR_PARAM = -4,
} sd_err_t;

/* Initialize/probe card (main loop only). Returns SD_OK if a card responds. */
sd_err_t sd_spi_init(void);

/* Read a single 512-byte sector at LBA into dst (must be >= 512 bytes). Main loop only. */
sd_err_t sd_spi_read_sector(uint32_t lba, uint8_t *dst);

/* Returns 1 if card was successfully initialized, 0 otherwise. */
int sd_spi_ready(void);

/* Returns 1 if boot probing confirmed no SD hardware/card is attached (latched, zero runtime SPI). */
int sd_spi_hw_absent(void);

/* Force card state back to uninitialized (e.g. after error or simulated removal). */
void sd_spi_reset(void);

#if defined(PLAT_HOST) || defined(SD_HOST_TEST)
typedef int (*sd_mock_read_fn)(void *ctx, uint32_t lba, uint8_t *dst);
void sd_spi_mock_attach(sd_mock_read_fn fn, void *ctx);
void sd_spi_mock_detach(void);
uint32_t sd_spi_probe_count(void);
void sd_spi_reset_probe_count(void);
#endif

#endif /* SD_SPI_H */
