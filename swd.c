/*
 * Bit-banged ARM Serial Wire Debug (SWD) Host Driver for PIC32CM5164LS00048
 *
 * Timing follows ARM ADIv5/v6 (IHI 0031):
 *   - SWCLK idles LOW
 *   - Host write: drive SWDIO, pulse SWCLK HIGH -> LOW (target samples rising edge)
 *   - Turnaround to read: SWDIO High-Z, pulse SWCLK HIGH -> LOW
 *   - Host read: sample SWDIO (driven by target on previous rising edge), pulse SWCLK HIGH -> LOW
 *   - Turnaround to write: pulse SWCLK HIGH -> LOW, re-enable SWDIO output
 *
 * Conservative ~200 kHz bit rate works reliably even over long jumper wires.
 */

#include <stddef.h>
#include "swd.h"
#include "board_pins.h"

#define SWD_MAX_WAIT_RETRIES    (100U)

/* AP.CSW common flags: HPROT/Prot[1]=Priv, Prot[0]=Data (0x23000000), DbgSwEnable=1 */
#define AP_CSW_BASE             (0x23000000UL)
#define AP_CSW_SIZE_8           (0x0UL)
#define AP_CSW_SIZE_16          (0x1UL)
#define AP_CSW_SIZE_32          (0x2UL)
#define AP_CSW_ADDRINC_OFF      (0x00UL)

static uint32_t g_cached_csw = 0xFFFFFFFFUL;
static uint8_t  g_last_ack   = 0xFFU;
static uint32_t g_last_dpidr = 0x00000000UL;

uint8_t  swd_last_ack(void)       { return g_last_ack; }
uint32_t swd_last_dpidr(void)     { return g_last_dpidr; }
bool     swd_read_swdio_raw(void) { return (PORTA_SEC.PORT_IN & SWDIO_MSK) != 0UL; }

static inline void swd_delay(void)
{
    /* ~2.5 us half-period at 16 MHz -> ~200 kHz SWD clock */
    for (volatile uint32_t i = 0; i < 8U; i++) {
        __NOP();
    }
}

static inline void swclk_high(void) { PORTA_SEC.PORT_OUTSET = SWCLK_MSK; }
static inline void swclk_low(void)  { PORTA_SEC.PORT_OUTCLR = SWCLK_MSK; }
static inline void swdio_out(void)  { PORTA_SEC.PORT_DIRSET = SWDIO_MSK; }
static inline void swdio_in(void)   { PORTA_SEC.PORT_DIRCLR = SWDIO_MSK; }
static inline void swdio_set(bool high)
{
    if (high) {
        PORTA_SEC.PORT_OUTSET = SWDIO_MSK;
    } else {
        PORTA_SEC.PORT_OUTCLR = SWDIO_MSK;
    }
}
static inline bool swdio_get(void)
{
    return (PORTA_SEC.PORT_IN & SWDIO_MSK) != 0UL;
}

static inline uint8_t parity32(uint32_t v)
{
    v ^= v >> 16;
    v ^= v >> 8;
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return (uint8_t)(v & 1UL);
}

static inline void swd_write_bit(uint8_t bit)
{
    swdio_set(bit != 0U);
    swd_delay();
    swclk_high();
    swd_delay();
    swclk_low();
}

static inline uint8_t swd_read_bit(void)
{
    swd_delay();
    uint8_t bit = swdio_get() ? 1U : 0U;
    swclk_high();
    swd_delay();
    swclk_low();
    return bit;
}

static inline void swd_trn_to_read(void)
{
    swdio_in();
    swd_delay();
    swclk_high();
    swd_delay();
    swclk_low();
}

static inline void swd_trn_to_write(void)
{
    swd_delay();
    swclk_high();
    swd_delay();
    swclk_low();
    swdio_out();
}

static void swd_write_bits(uint32_t val, uint8_t count)
{
    for (uint8_t i = 0; i < count; i++) {
        swd_write_bit((uint8_t)(val & 1UL));
        val >>= 1;
    }
}

void swd_deinit(void)
{
    /* Return SWCLK, SWDIO, and TGT_RST to pure High-Z inputs (no pulls) */
    PORTA_SEC.PORT_DIRCLR = SWCLK_MSK | SWDIO_MSK | TGT_RST_MSK;
    PORTA_SEC.PORT_OUTCLR = SWCLK_MSK | SWDIO_MSK | TGT_RST_MSK;
    PORTA_SEC.PORT_PINCFG[SWCLK_PIN]   = 0x00U;
    PORTA_SEC.PORT_PINCFG[SWDIO_PIN]   = 0x00U;
    PORTA_SEC.PORT_PINCFG[TGT_RST_PIN] = 0x00U;
    g_cached_csw = 0xFFFFFFFFUL;
}

void swd_init(void)
{
    g_cached_csw = 0xFFFFFFFFUL;

    /* SWCLK output, starts LOW */
    PORTA_SEC.PORT_PINCFG[SWCLK_PIN] = 0x00U;
    PORTA_SEC.PORT_OUTCLR = SWCLK_MSK;
    PORTA_SEC.PORT_DIRSET = SWCLK_MSK;

    /* SWDIO input buffer enabled so reads work; starts as output HIGH */
    PORTA_SEC.PORT_PINCFG[SWDIO_PIN] = PORT_PINCFG_INEN_Msk;
    PORTA_SEC.PORT_OUTSET = SWDIO_MSK;
    PORTA_SEC.PORT_DIRSET = SWDIO_MSK;
}

void swd_rst_assert(bool hold_low)
{
    PORTA_SEC.PORT_PINCFG[TGT_RST_PIN] = 0x00U;
    if (hold_low) {
        /* Open-drain active LOW */
        PORTA_SEC.PORT_OUTCLR = TGT_RST_MSK;
        PORTA_SEC.PORT_DIRSET = TGT_RST_MSK;
    } else {
        /* Release to High-Z (target board pull-up pulls RESET high) */
        PORTA_SEC.PORT_DIRCLR = TGT_RST_MSK;
    }
}

void swd_idle_clocks(uint32_t count)
{
    swdio_out();
    for (uint32_t i = 0; i < count; i++) {
        swd_write_bit(0U);
    }
}

void swd_jtag_to_swd(void)
{
    swdio_out();
    /* Line reset: >= 50 cycles HIGH */
    for (uint8_t i = 0; i < 56U; i++) {
        swd_write_bit(1U);
    }
    /* JTAG-to-SWD switch sequence: 0xE79E (LSB first) */
    swd_write_bits(0xE79EUL, 16U);
    /* Second line reset: >= 50 cycles HIGH */
    for (uint8_t i = 0; i < 56U; i++) {
        swd_write_bit(1U);
    }
    /* >= 2 idle cycles LOW */
    swd_idle_clocks(8U);
}

static uint8_t swd_transfer_once(bool ap, bool rnw, uint8_t reg, uint32_t *data)
{
    uint8_t a2 = (reg >> 2) & 1U;
    uint8_t a3 = (reg >> 3) & 1U;
    uint8_t ap_bit  = ap  ? 1U : 0U;
    uint8_t rnw_bit = rnw ? 1U : 0U;
    uint8_t p = (uint8_t)(ap_bit ^ rnw_bit ^ a2 ^ a3);

    /* Request byte: Start(1), APnDP, RnW, A[2], A[3], Parity, Stop(0), Park(1) */
    uint8_t req = (uint8_t)(0x81U | (ap_bit << 1) | (rnw_bit << 2) |
                            (a2 << 3) | (a3 << 4) | (p << 5));

    swdio_out();
    swd_write_bits(req, 8U);

    /* Turnaround -> Read 3-bit ACK */
    swd_trn_to_read();
    uint8_t ack = 0U;
    ack |= (uint8_t)(swd_read_bit() << 0);
    ack |= (uint8_t)(swd_read_bit() << 1);
    ack |= (uint8_t)(swd_read_bit() << 2);

    if (ack == SWD_ACK_OK) {
        if (rnw) {
            uint32_t val = 0UL;
            for (uint8_t i = 0; i < 32U; i++) {
                val |= ((uint32_t)swd_read_bit() << i);
            }
            uint8_t rpar = swd_read_bit();
            swd_trn_to_write();
            swd_idle_clocks(2U);

            if (rpar != parity32(val)) {
                return 0xFFU; /* Parity error */
            }
            if (data != NULL) {
                *data = val;
            }
            return SWD_ACK_OK;
        } else {
            swd_trn_to_write();
            uint32_t val = (data != NULL) ? *data : 0UL;
            swd_write_bits(val, 32U);
            swd_write_bit(parity32(val));
            swd_idle_clocks(2U);
            return SWD_ACK_OK;
        }
    }

    /* WAIT or FAULT: turn line back to host with idle clocks */
    swd_trn_to_write();
    swd_idle_clocks(2U);
    return ack;
}

uint8_t swd_transfer(bool ap, bool rnw, uint8_t reg, uint32_t *data)
{
    uint8_t ack = 0U;
    for (uint32_t retry = 0; retry < SWD_MAX_WAIT_RETRIES; retry++) {
        ack = swd_transfer_once(ap, rnw, reg, data);
        if (ack != SWD_ACK_WAIT) {
            g_last_ack = ack;
            return ack;
        }
    }
    g_last_ack = ack;
    return ack;
}

bool swd_dp_read(uint8_t reg, uint32_t *val)
{
    return swd_transfer(false, true, reg, val) == SWD_ACK_OK;
}

bool swd_dp_write(uint8_t reg, uint32_t val)
{
    return swd_transfer(false, false, reg, &val) == SWD_ACK_OK;
}

bool swd_ap_read(uint8_t reg, uint32_t *val)
{
    uint32_t dummy = 0UL;
    if (swd_transfer(true, true, reg, &dummy) != SWD_ACK_OK) {
        return false;
    }
    return swd_dp_read(DP_REG_RDBUFF, val);
}

bool swd_ap_write(uint8_t reg, uint32_t val)
{
    return swd_transfer(true, false, reg, &val) == SWD_ACK_OK;
}

bool swd_debug_powerup(uint32_t *dpidr_out)
{
    uint32_t dpidr = 0UL;
    g_last_dpidr = 0UL;
    if (!swd_dp_read(DP_REG_DPIDR, &dpidr)) {
        return false;
    }
    g_last_dpidr = dpidr;
    if (dpidr == 0x00000000UL || dpidr == 0xFFFFFFFFUL) {
        return false;
    }
    if (dpidr_out != NULL) {
        *dpidr_out = dpidr;
    }

    /* Clear all sticky errors */
    if (!swd_dp_write(DP_REG_ABORT, 0x0000001EUL)) {
        return false;
    }

    /* Select DP bank 0 */
    if (!swd_dp_write(DP_REG_SELECT, 0x00000000UL)) {
        return false;
    }

    /* Request system and debug domain power-up */
    if (!swd_dp_write(DP_REG_CTRLSTAT, 0x50000000UL)) {
        return false;
    }

    /* Wait for CSYSPWRUPACK (bit 31) and CDBGPWRUPACK (bit 29) */
    for (uint32_t i = 0; i < 5000U; i++) {
        uint32_t status = 0UL;
        if (!swd_dp_read(DP_REG_CTRLSTAT, &status)) {
            return false;
        }
        if ((status & 0xA0000000UL) == 0xA0000000UL) {
            /* Select AP 0, Bank 0 */
            return swd_dp_write(DP_REG_SELECT, 0x00000000UL);
        }
    }
    return false;
}

static bool swd_set_csw(uint32_t csw)
{
    if (csw == g_cached_csw) {
        return true;
    }
    if (!swd_ap_write(AP_REG_CSW, csw)) {
        return false;
    }
    g_cached_csw = csw;
    return true;
}

bool swd_mem_read32(uint32_t addr, uint32_t *val)
{
    if (!swd_set_csw(AP_CSW_BASE | AP_CSW_SIZE_32 | AP_CSW_ADDRINC_OFF)) {
        return false;
    }
    if (!swd_ap_write(AP_REG_TAR, addr)) {
        return false;
    }
    return swd_ap_read(AP_REG_DRW, val);
}

bool swd_mem_write32(uint32_t addr, uint32_t val)
{
    if (!swd_set_csw(AP_CSW_BASE | AP_CSW_SIZE_32 | AP_CSW_ADDRINC_OFF)) {
        return false;
    }
    if (!swd_ap_write(AP_REG_TAR, addr)) {
        return false;
    }
    if (!swd_ap_write(AP_REG_DRW, val)) {
        return false;
    }
    /* Ensure write completes cleanly on AHB */
    uint32_t dummy = 0UL;
    return swd_dp_read(DP_REG_RDBUFF, &dummy);
}

bool swd_mem_read8(uint32_t addr, uint8_t *val)
{
    if (!swd_set_csw(AP_CSW_BASE | AP_CSW_SIZE_8 | AP_CSW_ADDRINC_OFF)) {
        return false;
    }
    if (!swd_ap_write(AP_REG_TAR, addr)) {
        return false;
    }
    uint32_t word = 0UL;
    if (!swd_ap_read(AP_REG_DRW, &word)) {
        return false;
    }
    *val = (uint8_t)((word >> ((addr & 3U) * 8U)) & 0xFFUL);
    return true;
}

bool swd_mem_write8(uint32_t addr, uint8_t val)
{
    if (!swd_set_csw(AP_CSW_BASE | AP_CSW_SIZE_8 | AP_CSW_ADDRINC_OFF)) {
        return false;
    }
    if (!swd_ap_write(AP_REG_TAR, addr)) {
        return false;
    }
    uint32_t lane = ((uint32_t)val) << ((addr & 3U) * 8U);
    if (!swd_ap_write(AP_REG_DRW, lane)) {
        return false;
    }
    uint32_t dummy = 0UL;
    return swd_dp_read(DP_REG_RDBUFF, &dummy);
}

bool swd_mem_read16(uint32_t addr, uint16_t *val)
{
    if (!swd_set_csw(AP_CSW_BASE | AP_CSW_SIZE_16 | AP_CSW_ADDRINC_OFF)) {
        return false;
    }
    if (!swd_ap_write(AP_REG_TAR, addr)) {
        return false;
    }
    uint32_t word = 0UL;
    if (!swd_ap_read(AP_REG_DRW, &word)) {
        return false;
    }
    *val = (uint16_t)((word >> ((addr & 2U) * 8U)) & 0xFFFFUL);
    return true;
}

bool swd_mem_write16(uint32_t addr, uint16_t val)
{
    if (!swd_set_csw(AP_CSW_BASE | AP_CSW_SIZE_16 | AP_CSW_ADDRINC_OFF)) {
        return false;
    }
    if (!swd_ap_write(AP_REG_TAR, addr)) {
        return false;
    }
    uint32_t lane = ((uint32_t)val) << ((addr & 2U) * 8U);
    if (!swd_ap_write(AP_REG_DRW, lane)) {
        return false;
    }
    uint32_t dummy = 0UL;
    return swd_dp_read(DP_REG_RDBUFF, &dummy);
}
