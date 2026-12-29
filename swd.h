#ifndef SWD_H
#define SWD_H

#include <stdint.h>
#include <stdbool.h>

/* SWD ACK codes */
#define SWD_ACK_OK      (0x1U)
#define SWD_ACK_WAIT    (0x2U)
#define SWD_ACK_FAULT   (0x4U)

/* DP register offsets (A[3:2]) */
#define DP_REG_DPIDR    (0x0U)  /* Read  */
#define DP_REG_ABORT    (0x0U)  /* Write */
#define DP_REG_CTRLSTAT (0x4U)  /* R/W   */
#define DP_REG_SELECT   (0x8U)  /* Write */
#define DP_REG_RDBUFF   (0xCU)  /* Read  */

/* AP register offsets (bank 0) */
#define AP_REG_CSW      (0x0U)
#define AP_REG_TAR      (0x4U)
#define AP_REG_DRW      (0xCU)

/* Leave all target lines High-Z (idle / safe disconnect state) */
void swd_deinit(void);

/* Enable SWCLK/SWDIO pins for an active programming session */
void swd_init(void);

/* Open-drain target reset control (true = hold LOW, false = High-Z release) */
void swd_rst_assert(bool hold_low);

/* ARM JTAG-to-SWD switch sequence + line reset */
void swd_jtag_to_swd(void);

/* Raw DP / AP transfers */
uint8_t swd_transfer(bool ap, bool rnw, uint8_t reg, uint32_t *data);
bool swd_dp_read(uint8_t reg, uint32_t *val);
bool swd_dp_write(uint8_t reg, uint32_t val);
bool swd_ap_read(uint8_t reg, uint32_t *val);
bool swd_ap_write(uint8_t reg, uint32_t val);

/* Power up debug domain and select MEM-AP 0 bank 0 */
bool swd_debug_powerup(uint32_t *dpidr_out);

/* Convenience MEM-AP memory access (8, 16, and 32-bit exact bus widths) */
bool swd_mem_read32(uint32_t addr, uint32_t *val);
bool swd_mem_write32(uint32_t addr, uint32_t val);
bool swd_mem_read8(uint32_t addr, uint8_t *val);
bool swd_mem_write8(uint32_t addr, uint8_t val);
bool swd_mem_read16(uint32_t addr, uint16_t *val);
bool swd_mem_write16(uint32_t addr, uint16_t val);

/* Send idle clocks with SWDIO low */
void swd_idle_clocks(uint32_t count);

/* Diagnostics: raw ACK from last swd_transfer and last DPIDR/pin read */
uint8_t swd_last_ack(void);
uint32_t swd_last_dpidr(void);
bool swd_read_swdio_raw(void);

#endif /* SWD_H */
