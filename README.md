# FLASH_X — Multi-Protocol Standalone Microchip Programmer

Converts one **PIC32CM5164LS00048 Curiosity Nano** (3.3 V host) into a PC-free programmer that **auto-detects** the connected target across **3 Microchip programming protocols**:

1. **ARM SWD** (auto-detect via `DSU.DID`):
   - `PIC32CM LS00 / LS60`, `SAM L11` (`NVMCTRL_U2802` Secure `0x41005000`, 64 B / 256 B)
   - `PIC32CM LE00`, `SAM L10` (`NVMCTRL_U2802` Non-Secure `0x41004000`, 64 B / 256 B)
   - `PIC32CM MC00 / JH00 / JH01`, `SAM D21 / D20 / L21 / C21` (`NVMCTRL_U2207` `0x41004000`, halfword addr, 64 B / 256 B)
   - `SAM D51 / E51 / E53 / E54` (`NVMCTRL_U2409` `0x41004000`, 512 B / 8192 B, `CTRLB` commands)
2. **AVR UPDI** (single-wire 8E2 @ 57600 baud, auto-detect via 16-byte `SIB`):
   - `tinyAVR 0/1/2`, `megaAVR-0` (`ATmega4809`), `AVR-DA / DB / DD / EA`
3. **PIC ICSP LVP** (3.3 V, `'MCHP'` key, auto-detect via Device ID):
   - `PIC18FxxQxx`, `PIC16F1xxxx`

> **Safety rule:** Each family has its own firmware slot in `fw_registry.c`. If a chip is detected whose slot is empty, `FLASH_X` logs the chip name/ID over UART and blinks **6 times** (`NO_IMAGE`) rather than flashing an incompatible binary. Right now, **`PIC32CM LS00/LS60`** has the compiled 912-byte `PA15` LED blink image embedded and ready to flash.

---

## Unified 6-Pin Wiring (Host → Target)

| Host Pin | ARM SWD (`PIC32CM` / `SAM`) | AVR UPDI (`tiny` / `mega0` / `Dx`) | PIC ICSP LVP (`PIC16F1` / `PIC18F Q`) |
| :--- | :--- | :--- | :--- |
| **`GND`** | `GND` | `GND` | `GND` |
| **`PA03`** | `RESET` | *(leave disconnected)* | `MCLR` (3.3 V) |
| **`PA04`** | `SWCLK` (`PA30`) | *(leave disconnected)* | `PGEC` / `ICSPCLK` |
| **`PA05`** | `SWDIO` (`PA31`) | `UPDI` (1-wire) | `PGED` / `ICSPDAT` |
| **`PA07`** *(auto-detect)* | `3V3` / `VDD` | `3V3` / `VDD` | `3V3` / `VDD` |
| **`PA06`** *(alt detect)* | `GND` | `GND` | `GND` |

> **Manual trigger:** Press host **`SW0` (`PA23`)** to scan & flash anytime.

> **Curiosity Nano note:** On a **slave Curiosity Nano**, cut the onboard debugger (`nEDBG`) straps for the programming pins (`SWCLK`/`SWDIO` on ARM, `UPDI` on AVR, `PGEC`/`PGED`/`MCLR` on PIC) so nEDBG does not drive against the host.

> **Voltage note:** Host GPIOs are **3.3 V only** — do not connect directly to 5 V targets without a level shifter.

---

## Host Status LED (`PA15`, active-low)

| Pattern | Meaning |
| :--- | :--- |
| **Slow blink (1 Hz)** | Waiting — all target pins High-Z (nothing sent) |
| **Fast blink (~8 Hz)** | Scanning / erasing / writing / verifying |
| **Solid ON** | **Success!** Target programmed and verified |
| **2 blinks** | No supported target responded on SWD / UPDI / ICSP |
| **3 blinks** | Erase failed |
| **4 blinks** | Write failed |
| **5 blinks** | Readback verify mismatch |
| **6 blinks** | Target **detected OK**, but no firmware image loaded in its slot yet |
| **7 blinks** | Target remained locked after unlock/erase |

## Serial Diagnostic Log (Optional)

Host USB Virtual COM port (`SERCOM3`: `PB08` TX, `PB09` RX) at **115200 baud, 8N1** (enable **DTR**).

## Loading Firmware Into Any Family Slot

```powershell
# Rebuild default PIC32CM5164LS00048 blink image and rebuild host:
powershell -ExecutionPolicy Bypass -File .\update_firmware.ps1 -Target PIC32CM_LS -RebuildHost

# Add a .hex file for any other family slot and rebuild host:
powershell -ExecutionPolicy Bypass -File .\update_firmware.ps1 -Target SAM_D21 -HexFile C:\path\to\samd21_blink.hex -RebuildHost
```

Valid `-Target` values: `PIC32CM_LS`, `PIC32CM_LE`, `SAM_L11`, `SAM_L10`, `PIC32CM_MC_JH`, `SAM_D21`, `SAM_D51`, `AVR_TINY_MEGA`, `AVR_DX`, `PIC18F_Q`, `PIC16F1`.

*(Host output: `dist/default/production/FLASH_X.X.production.hex` — 12,890 bytes flash, 120 bytes RAM.)*
