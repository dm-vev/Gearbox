# Gearbox6 OS — Feature Design Specification: `M0-04`

**Feature ID:** `M0-04`
**Title:** Bare-Metal ESP32-S3 2nd-Stage Bootloader, Standalone Recovery UI & Android Fastboot USB Bulk
**Target Hardware:** LilyGO T-Deck Plus (ESP32-S3 QFN56 rev v0.2, 16 MB Quad Flash `c8:4018`, 8 MB Octal/Embedded PSRAM `AP_3v3`, 40 MHz XTAL, 320×240 ST7789V IPS, Trackball GPIO 0/1/2/3/15, ESP32-C3 I2C QWERTY `0x55`, MAC `f0:9e:9e:00:ad:18`)
**Layer:** Layer 1 (`Bootloader/`) — zero FreeRTOS, zero ESP-IDF OS runtime, zero `Api/`/`Environment/`/`Applications/` dependencies, zero OS/app domain concepts, zero `*And*` identifiers.

---

## 1. Frozen 16 MB Internal Flash Partition Map

Matches `Bootloader/include/gbx/Bootloader/BootPartitionTable.hpp` exactly:

| ID | Label | Offset | End (incl.) | Size | Purpose |
|---|---|---|---|---|---|
| 0 | `bootloader` | `0x000000` | `0x00FFFF` | 64 KB | Stage-2 bare-metal bootloader (`gbx_stage2.bin`, ESP32-S3 ROM image format) |
| 1 | `boot_meta` | `0x010000` | `0x01FFFF` | 64 KB | Redundant metadata sectors (see §2) |
| 2 | `kernel_a` | `0x020000` | `0x21FFFF` | 2 MB | Kernel Slot A (XIP executable, A/B OTA) |
| 3 | `kernel_b` | `0x220000` | `0x41FFFF` | 2 MB | Kernel Slot B (XIP executable, A/B OTA) |
| 4 | `recovery` | `0x420000` | `0x51FFFF` | 1 MB | Standalone Recovery UI + Android Fastboot (`gbx_recovery.bin`) |
| 5 | `littlefs_cfg` | `0x520000` | `0x71FFFF` | 2 MB | Persistent config & crash minidumps |
| 6 | `flash_xip` | `0x720000` | `0xFFFFFF` | 8.875 MB | 142 × 64 KB Flash XIP cache pages |

### `boot_meta` (`0x010000` – `0x01FFFF`) Sector Layout

| Offset | Size | Content |
|---|---|---|
| `0x010000` | 4 KB | Primary `BootOtaMetadata` (128 B, magic `0x47425431` `"GBT1"`, v1, IEEE CRC32) |
| `0x011000` | 4 KB | Backup `BootOtaMetadata` (power-fail safe copy) |
| `0x012000` | 4 KB | Primary `BootControlBlock` (128 B, magic `0x47424342` `"GBCB"`, v1, IEEE CRC32) |
| `0x013000` | 4 KB | Backup `BootControlBlock` (power-fail safe copy) |
| `0x014000` | 4 KB | `BootEventLog` (header + 64 fixed transition records) |
| `0x015000`–`0x01FFFF` | 44 KB | Reserved / zeroed |

Dual-copy load picks the highest valid `sequence_number` across primary and backup sectors. Dual-copy commit increments `sequence_number`, recomputes CRC32, erases & writes backup first, then primary.

---

## 2. Frozen Binary Structures (`BootControlBlock.hpp`)

### `BootRequestMode` (`uint8_t`)
- `Normal = 0`
- `Recovery = 1`
- `Fastboot = 2`
- `FactoryReset = 3`

### `BootloaderLockState` (`uint8_t`)
- `DevUnlocked = 0` (default on DEV/DEBUG hardware)
- `ProductionLockdown = 1`

### `BootControlBlock` (`alignas(8)`, `sizeof == 128`)
```cpp
struct alignas(8) BootControlBlock {
  std::uint32_t magic;                 // 0x00: 0x47424342U ("GBCB")
  std::uint16_t struct_version;        // 0x04: 1U
  std::uint16_t struct_size;           // 0x06: 128U
  std::uint64_t sequence_number;       // 0x08
  BootRequestMode request_mode;        // 0x10
  BootloaderLockState lock_state;      // 0x11
  std::uint8_t owner_key_present;      // 0x12
  std::uint8_t last_crash_slot;        // 0x13 (0=A, 1=B, 2=Recovery, 0xFF=none)
  std::uint32_t flags;                 // 0x14 (bit0: pending_wipe_on_unlock)
  std::uint32_t last_fault_pc;         // 0x18
  std::uint32_t last_exception_cause;  // 0x1C
  std::uint32_t last_reset_reason;     // 0x20
  std::uint32_t reserved0;             // 0x24
  char last_process_name[24];          // 0x28..0x3F
  std::array<std::uint8_t, 32> ed25519_owner_pubkey; // 0x40..0x5F
  std::array<std::uint8_t, 28> reserved1;            // 0x60..0x7B
  std::uint32_t control_crc32;         // 0x7C..0x7F (IEEE CRC32 of bytes 0..123 LE)
};
```

### `BootEventRecord` (`sizeof == 16`) & `BootEventLog` (`sizeof <= 4096`)
- `BootEventRecord`: `uint64_t sequence_number`, `uint8_t slot`, `uint8_t from_state`, `uint8_t to_state`, `uint8_t reset_reason`, `uint32_t detail_code`.
- `BootEventLog`: magic `0x47424C47U` (`"GBLG"`), version `1`, `write_index`, `entry_count`, `std::array<BootEventRecord, 64> entries`, trailing CRC32.

---

## 3. Platform Abstraction Interfaces (`BootPlatform.hpp`)

All portable bootloader logic links against pure abstract C++20 interfaces (zero virtual RTTI, `-fno-exceptions -fno-rtti`):
- `IBootFlashStorage`: `total_bytes()`, `sector_bytes()`, `read(offset, dst, len)`, `erase_sector(offset)`, `write(offset, src, len)`.
- `IBootDisplay`: `width()`, `height()`, `blit_rgb565(const std::uint16_t* framebuffer)`, `set_backlight(bool on)`.
- `IBootInput`: `poll()` returning `BootInputEvent`, `read_boot_trackball()` returning `BootTrackballState` (direct ESP32-S3 GPIOs `0/1/2/3/15`; NEVER polled I2C keyboard during early boot).
- `IBootTransport`: `available_bytes()`, `read(dst, max_len)`, `write(src, len)`, `is_connected()`, `link_speed_mbps()`.
- `ISecurityHardware`: `read_snapshot()` returning `HardwareSecuritySnapshot` (`secure_boot_v2_enabled`, `flash_encryption_xts_aes256`, `efuse_anti_rollback_version`, `efuse_hmac_slot_present`, `owner_ed25519_key_set`).
- `IBootSystemActions`: `reboot_system()`, `power_off()`, `boot_from_ram(const std::uint8_t* image, std::size_t size)`, `log_line(std::string_view line)`, `monotonic_ms()`, `available_psram_bytes()`, `device_serial()`.

---

## 4. Input & Security Rules

1. **No keyboard boot combos:** T-Deck Plus ESP32-C3 keyboard firmware is I2C poll-only. Early boot recovery/fastboot entry checks ONLY:
   - One-shot `BootControlBlock::request_mode` (`Recovery` / `Fastboot` / `FactoryReset`)
   - `BootOtaMetadata::recovery_requested`
   - Direct ESP32-S3 Trackball Click (`GPIO 0` LOW) -> Recovery Menu. (On LilyGO T-Deck Plus, GPIOs `1/2/3/15` are Hall-effect sensors whose resting logic state depends on magnet angle, so only mechanical pushbutton `CLICK` is used as a held boot trigger; Fastboot entry uses `BCB.request_mode = Fastboot` or Recovery menu.)
   - 3-strike A/B rollback exhaustion with no bootable kernel slot -> Recovery Menu
2. **Recovery Menu Navigation:** Trackball 4-way + Click, plus polled I2C QWERTY `Enter` (`0x0D`/`0x0A`), `Backspace` (`0x08`/`0x7F`), `Esc` (`0x1B`). Swallow initial press until release; auto-repeat ONLY on Up/Down (350 ms initial delay, 85 ms repeat); restore main-menu cursor on return; always open `WipeConfirm` on `NO -- Cancel`.
3. **Security Lockdown Policy:**
   - Default state: `DEV UNLOCKED`.
   - `ProductionLockdown` cannot report `LOCKED` unless all 5 hardware requirements hold (`Secure Boot v2`, `XTS-AES-256 Flash Enc`, `eFuse Anti-Rollback > 0`, `eFuse HMAC Slot`, `Ed25519 Owner Key`).
   - Unlocking from `ProductionLockdown` (via USB `oem unlock` or menu) requires **physical Trackball click confirmation** on-device AND **mandatory Wipe Data** (`littlefs_cfg` + `flash_xip`) before clearing `lock_state` to `DevUnlocked`.

---

## 5. Android Fastboot v0.4 USB Bulk Protocol (`FastbootProtocol.hpp`)

Device descriptor: VID `0x18D1`, PID `0x4EE0`, Class `0xFF`, SubClass `0x42`, Protocol `0x03`, Bulk OUT `0x01` (64 B MPS), Bulk IN `0x81` (64 B MPS), Serial `GBX-<MAC>`.

Supported commands:
- `getvar:all` and individual `getvar:<name>` (`version`, `version-bootloader`, `product`, `serialno`, `current-slot`, `slot-count`, `slot-successful:a`, `slot-successful:b`, `slot-unbootable:a`, `slot-unbootable:b`, `unlocked`, `secure`, `max-download-size`, `partition-size:<p>`, `partition-type:<p>`)
- `download:<8-hex-size>` -> `DATA<8-hex-size>` -> Bulk payload stream with live SHA-256 & progress -> `OKAY` / `FAIL<reason>`
- `flash:<partition>` -> lock policy check, bounds check, 4 KB erase/write, SHA-256 readback verify, updates `BootOtaMetadata` for `kernel_a`/`kernel_b` ONLY after 100% completion (`PendingVerify`, `remaining_boot_attempts = 3`)
- `erase:<partition>` -> erases `littlefs_cfg`, `flash_xip`, `kernel_a`, `kernel_b` (protects `bootloader`, `boot_meta`, `recovery` when locked)
- `set_active:<a|b>` -> validates bootability and updates `active_slot`
- `boot` -> validates staged image fits in available PSRAM and calls `boot_from_ram`
- `oem unlock`, `oem lock`, `oem wipe-data`, `oem recovery`
- `reboot`, `reboot-recovery`, `reboot-bootloader`

---

## 6. ESP32-S3 Memory Map & Linker Scripts

- **Stage-2 Bootloader (`gbx_stage2.elf`, `esp32s3_stage2.ld`):**
  - IRAM: `0x403CA000`, length `0x12000` (72 KB, phys alias `0x3FCDA000..0x3FCEC000`)
  - DRAM: `0x3FCD8000`, length `0x02000` (8 KB, ends at `0x3FCDA000`, zero DIRAM overlap)
  - Stack top: `0x3FCDA000` (uses ROM stack when invoked from ROM)
  - Image size budget: **< 64 KB** (`0x10000`)
- **Recovery / Fastboot (`gbx_recovery.elf`, `esp32s3_recovery.ld`):**
  - IROM (XIP Flash): `0x42000020`, length `0x080000` (512 KB, MMU entries `0..7`)
  - DROM (XIP Flash): `0x3C080020`, length `0x040000` (256 KB, MMU entries `8..11`)
  - IRAM (`.iram1`): `0x40378000`, length `0x08000` (32 KB, phys alias `0x3FC88000..0x3FC90000`)
  - DRAM (`.data`, `.bss`, framebuffer `153,600 B`, Fastboot staging `131,072 B`): `0x3FC90000`, length `0x50000` (320 KB, stack top `0x3FCE0000`)
- **Kernel Stub (`gbx_kernel_stub.elf`, `esp32s3_kernel.ld`):**
  - IROM (XIP Flash): `0x42000020`, length `0x180000` (1.5 MB, MMU entries `0..23`)
  - DROM (XIP Flash): `0x3C180020`, length `0x040000` (256 KB, MMU entries `24..27`)
  - IRAM (`.iram1`): `0x40378000`, length `0x08000` (32 KB, phys alias `0x3FC88000..0x3FC90000`)
  - DRAM (`.data`, `.bss`, framebuffer `153,600 B`): `0x3FC90000`, length `0x40000` (256 KB, stack top `0x3FCD0000`)

---

## 7. Verification Gates
1. `python3 scripts/check_invariants.py --strict` — 0 violations.
2. `./scripts/verify_headers.sh` — all C++20 headers (including `Bootloader/esp32s3/`) & C2x headers syntax-check cleanly on host `g++`/`gcc`.
3. Host ASan/UBSan CTest suite including `TestBootloaderRecovery` + `gbx_sim --headless --smoke-test`.
4. ESP32-S3 cross-build producing `gbx_stage2.bin` (< 64 KB), `gbx_recovery.bin` (< 1 MB), `gbx_kernel_stub.bin` (< 2 MB), `gbx_boot_meta.bin` (64 KB).
5. Live flash & hardware test on `/dev/ttyACM0` (LilyGO T-Deck Plus): Stage-2 serial banner, Recovery chainload, ST7789 UI bring-up, USB Bulk Fastboot enumeration `18d1:4ee0`, `gbxfastboot.py getvar all`, `flash kernel_a`, `set_active a`, `reboot` into `kernel_a`.
