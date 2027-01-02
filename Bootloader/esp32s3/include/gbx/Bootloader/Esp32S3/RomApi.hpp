/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   RomApi.hpp
 *
 * Minimal self-contained C declarations matching verified ESP32-S3 ROM symbols
 * in `Bootloader/ld/esp32s3_rom_symbols.ld` (reset, timing, analog I2C, SPI1
 * flash, cache/MMU, and USB-OTG DWC2). Zero external ESP-IDF header deps.
 */

#pragma once

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

/// MMU access flag selecting external SPI flash backing.
inline constexpr u32 kSocMmuAccessFlash = 0;

/// Return status codes from ESP32-S3 ROM SPI flash routines.
enum class RomSpiFlashResult : i32
{
    Ok = 0,
    Error = 1,
    Timeout = 2,
};

/// Status callback events emitted by the ROM USB-OTG DWC2 device stack.
enum class RomUsbDcStatusCode : i32
{
    Error = 0,
    Reset = 1,
    Connected = 2,
    Configured = 3,
    Disconnected = 4,
    Suspend = 5,
    Resume = 6,
    Interface = 7,
    SetHalt = 8,
    ClearHalt = 9,
    Unknown = 10,
};

/// Endpoint callback events emitted by the ROM USB-OTG DWC2 device stack.
enum class RomUsbDcEpCbStatusCode : i32
{
    Setup = 0,
    DataOut = 1,
    DataIn = 2,
};

/// USB endpoint transfer types accepted by `usb_dc_ep_configure`.
enum class RomUsbDcEpType : i32
{
    Control = 0,
    Isochronous = 1,
    Bulk = 2,
    Interrupt = 3,
};

/// Endpoint configuration descriptor passed to `usb_dc_ep_configure`.
struct RomUsbDcEpCfgData
{
    u8 epAddr;
    u16 epMps;
    RomUsbDcEpType epType;
};

using RomUsbDcEpCallback = void (*)(u8 ep, RomUsbDcEpCbStatusCode cbStatus);
using RomUsbDcStatusCallback = void (*)(RomUsbDcStatusCode cbStatus, u8* param);

using RomUsbOsGlueIntFn = void (*)(void);
using RomUsbOsGlueWaitFn = int (*)(int delayUs);

/// Minimal OS-glue hook table consumed by the ROM USB-OTG DWC2 controller.
struct RomUsbOsGlueData
{
    RomUsbOsGlueIntFn intDisProc;
    RomUsbOsGlueIntFn intEnaProc;
    RomUsbOsGlueWaitFn waitProc;
};

#if defined(__XTENSA__)
extern "C"
{

    // Reset, timing, console
    u32 rtc_get_reset_reason(int cpuNo);
    void ets_delay_us(u32 us);
    void gpio_pad_unhold(u32 gpioNum);
    int uart_tx_one_char(u8 ch);
    void uart_tx_wait_idle(u8 uartNo);
    void software_reset(void);
    u32 ets_get_cpu_frequency(void);
    void ets_update_cpu_frequency(u32 ticksPerUs);

    // Internal Analog I2C Master (BBPLL & DIG_REG calibration)
    u8 rom_i2c_readReg_Mask(u8 block, u8 hostId, u8 regAdd, u8 msb, u8 lsb);
    void rom_i2c_writeReg(u8 block, u8 hostId, u8 regAdd, u8 data);
    void rom_i2c_writeReg_Mask(u8 block, u8 hostId, u8 regAdd, u8 msb, u8 lsb, u8 data);

    // SPI1 flash
    void spi_flash_attach(u32 ishspi, bool legacy);
    RomSpiFlashResult esp_rom_spiflash_config_param(u32 deviceId, u32 chipSize, u32 blockSize,
                                                    u32 sectorSize, u32 pageSize, u32 statusMask);
    RomSpiFlashResult esp_rom_spiflash_unlock(void);
    RomSpiFlashResult esp_rom_spiflash_erase_sector(u32 sectorNum);
    RomSpiFlashResult esp_rom_spiflash_read(u32 srcAddr, u32* dest, i32 len);
    RomSpiFlashResult esp_rom_spiflash_write(u32 destAddr, const u32* src, i32 len);

    // Cache & MMU
    void Cache_Set_Default_Mode(void);
    void Cache_Enable_Defalut_ICache_Mode(void);
    void Cache_Owner_Init(void);
    void Cache_Occupy_ICache_MEMORY(u32 icacheLow, u32 icacheHigh);
    void ROM_Boot_Cache_Init(void);
    void Cache_MMU_Init(void);
    int Cache_Ibus_MMU_Set(u32 extRam, u32 vaddr, u32 paddr, u32 psizeKb, u32 numPages, u32 fixed);
    int Cache_Dbus_MMU_Set(u32 extRam, u32 vaddr, u32 paddr, u32 psizeKb, u32 numPages, u32 fixed);
    void Cache_Invalidate_ICache_All(void);
    void Cache_Invalidate_DCache_All(void);
    void Cache_WriteBack_All(void);
    void Cache_Disable_ICache(void);
    void Cache_Enable_ICache(u32 autoload);
    void Cache_Disable_DCache(void);
    void Cache_Enable_DCache(u32 autoload);
    u32 rom_Cache_Suspend_ICache(void);
    void Cache_Resume_ICache(u32 autoload);
    u32 rom_Cache_Suspend_DCache(void);
    void Cache_Resume_DCache(u32 autoload);

    // USB-OTG DWC2 device controller
    int chip_usb_dw_init(void);
    int usb_dc_attach(void);
    int usb_dc_detach(void);
    int usb_dc_reset(void);
    int usb_dc_set_address(u8 addr);
    int usb_dc_set_status_callback(RomUsbDcStatusCallback cb);
    int usb_dc_ep_configure(const RomUsbDcEpCfgData* cfg);
    int usb_dc_ep_set_stall(u8 ep);
    int usb_dc_ep_clear_stall(u8 ep);
    int usb_dc_ep_is_stalled(u8 ep, u8* stalled);
    int usb_dc_ep_enable(u8 ep);
    int usb_dc_ep_disable(u8 ep);
    int usb_dc_ep_flush(u8 ep);
    int usb_dc_ep_write_would_block(u8 ep);
    int usb_dc_ep_write(u8 ep, const u8* data, u32 dataLen, u32* retBytes);
    int usb_dc_ep_read_wait(u8 ep, u8* data, u32 maxDataLen, u32* readBytes);
    int usb_dc_ep_read_continue(u8 ep);
    int usb_dc_ep_set_callback(u8 ep, RomUsbDcEpCallback cb);
    void usb_dw_isr_handler(void);
    void usb_dc_check_poll_for_interrupts(void);
    void usb_dev_deinit(void);
    void usb_dw_ctrl_deinit(void);

    extern RomUsbOsGlueData rom_usb_osglue;

} // extern "C"
#endif

} // namespace gbx::bootloader::esp32s3
