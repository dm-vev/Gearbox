/* Gearbox6 OS - Verified ESP32-S3 ROM Symbol Addresses
 *
 * Verified read-only against ESP32-S3 ROM tables:
 *   - components/esp_rom/esp32s3/ld/esp32s3.rom.ld
 *   - components/esp_rom/esp32s3/ld/esp32s3.rom.api.ld
 * Zero FreeRTOS / ESP-IDF OS runtime dependencies.
 */

/* Reset, timing & UART console */
PROVIDE( rtc_get_reset_reason = 0x4000057c );
PROVIDE( ets_delay_us = 0x40000600 );
PROVIDE( uart_tx_one_char = 0x40000648 );
PROVIDE( uart_tx_one_char2 = 0x40000654 );
PROVIDE( uart_tx_flush = 0x40000690 );
PROVIDE( uart_tx_wait_idle = 0x4000069c );
PROVIDE( ets_write_char_uart = 0x400006b4 );
PROVIDE( software_reset = 0x400006d8 );
PROVIDE( software_reset_cpu = 0x400006e4 );

/* CPU clock helpers */
PROVIDE( ets_get_cpu_frequency = 0x40001a40 );
PROVIDE( ets_update_cpu_frequency = 0x40001a4c );

/* Internal Analog I2C Master (BBPLL & DIG_REG calibration) */
PROVIDE( rom_i2c_readReg_Mask = 0x40005d54 );
PROVIDE( rom_i2c_writeReg = 0x40005d60 );
PROVIDE( rom_i2c_writeReg_Mask = 0x40005d6c );

/* GPIO pad helpers */
PROVIDE( gpio_pad_hold = 0x40001ad0 );
PROVIDE( gpio_pad_input_disable = 0x40001adc );
PROVIDE( gpio_pad_input_enable = 0x40001ae8 );
PROVIDE( gpio_pad_pulldown = 0x40001af4 );
PROVIDE( gpio_pad_pullup = 0x40001b00 );
PROVIDE( gpio_pad_select_gpio = 0x40001b0c );
PROVIDE( gpio_pad_set_drv = 0x40001b18 );
PROVIDE( gpio_pad_unhold = 0x40001b24 );

/* CRC32 */
PROVIDE( crc32_le = 0x40001c98 );
PROVIDE( crc32_be = 0x40001ca4 );

/* SPI1 flash operations */
PROVIDE( esp_rom_spiflash_wait_idle = 0x40000960 );
PROVIDE( esp_rom_spiflash_erase_chip = 0x4000099c );
PROVIDE( _esp_rom_spiflash_erase_sector = 0x400009a8 );
PROVIDE( _esp_rom_spiflash_erase_block = 0x400009b4 );
PROVIDE( _esp_rom_spiflash_write = 0x400009c0 );
PROVIDE( _esp_rom_spiflash_read = 0x400009cc );
PROVIDE( _esp_rom_spiflash_unlock = 0x400009d8 );
PROVIDE( esp_rom_spiflash_erase_sector = 0x400009fc );
PROVIDE( esp_rom_spiflash_erase_block = 0x40000a08 );
PROVIDE( esp_rom_spiflash_write = 0x40000a14 );
PROVIDE( esp_rom_spiflash_read = 0x40000a20 );
PROVIDE( esp_rom_spiflash_unlock = 0x40000a2c );
PROVIDE( esp_rom_spiflash_config_param = 0x40000a50 );
PROVIDE( esp_rom_spiflash_select_qio_pins = 0x40000a68 );
PROVIDE( esp_rom_spiflash_config_clk = 0x40000a98 );
PROVIDE( esp_rom_spiflash_config_readmode = 0x40000aa4 );
PROVIDE( esp_rom_spiflash_read_status = 0x40000ab0 );
PROVIDE( esp_rom_spiflash_read_statushigh = 0x40000abc );
PROVIDE( esp_rom_spiflash_write_status = 0x40000ac8 );
PROVIDE( esp_rom_spiflash_auto_wait_idle = 0x40000ae0 );
PROVIDE( spi_flash_attach = 0x40000aec );
PROVIDE( esp_rom_opiflash_pin_config = 0x40000894 );
PROVIDE( esp_rom_opiflash_exec_cmd = 0x400008b8 );
PROVIDE( esp_rom_spi_set_dtr_swap_mode = 0x4000093c );
PROVIDE( esp_rom_spiflash_write_disable = 0x400011d0 );
PROVIDE( rom_spiflash_legacy_data = 0x3fceffe4 );
PROVIDE( rom_spiflash_legacy_funcs = 0x3fceffe8 );

/* Cache & External Memory MMU */
PROVIDE( Cache_Set_ICache_Mode = 0x40001620 );
PROVIDE( Cache_Set_DCache_Mode = 0x4000162c );
PROVIDE( Cache_Set_Default_Mode = 0x40001650 );
PROVIDE( Cache_Enable_Defalut_ICache_Mode = 0x4000165c );
PROVIDE( ROM_Boot_Cache_Init = 0x40001668 );
PROVIDE( Cache_Invalidate_ICache_Items = 0x40001674 );
PROVIDE( Cache_Invalidate_DCache_Items = 0x40001680 );
PROVIDE( Cache_Invalidate_ICache_All = 0x400016d4 );
PROVIDE( Cache_Invalidate_DCache_All = 0x400016e0 );
PROVIDE( Cache_Clean_All = 0x400016ec );
PROVIDE( Cache_WriteBack_All = 0x400016f8 );
PROVIDE( Cache_Mask_All = 0x40001704 );
PROVIDE( Cache_Disable_ICache = 0x4000186c );
PROVIDE( Cache_Enable_ICache = 0x40001878 );
PROVIDE( Cache_Disable_DCache = 0x40001884 );
PROVIDE( Cache_Enable_DCache = 0x40001890 );
PROVIDE( rom_Cache_Suspend_ICache = 0x4000189c );
PROVIDE( Cache_Resume_ICache = 0x400018a8 );
PROVIDE( rom_Cache_Suspend_DCache = 0x400018b4 );
PROVIDE( Cache_Resume_DCache = 0x400018c0 );
PROVIDE( Cache_Owner_Init = 0x40001974 );
PROVIDE( Cache_Occupy_ICache_MEMORY = 0x40001980 );
PROVIDE( Cache_MMU_Init = 0x40001998 );
PROVIDE( Cache_Ibus_MMU_Set = 0x400019a4 );
PROVIDE( Cache_Dbus_MMU_Set = 0x400019b0 );
PROVIDE( rom_Cache_Count_Flash_Pages = 0x400019bc );

/* eFuse ROM queries */
PROVIDE( ets_efuse_read = 0x40001e90 );
PROVIDE( ets_efuse_get_key_purpose = 0x40001ecc );
PROVIDE( ets_efuse_secure_boot_enabled = 0x40001f08 );
PROVIDE( ets_efuse_cache_encryption_enabled = 0x40001f20 );
PROVIDE( ets_efuse_get_mac = 0x40001f68 );
PROVIDE( ets_efuse_get_spiconfig = 0x40001f74 );

/* USB-OTG DWC2 ROM Device Controller */
PROVIDE( chip_usb_dw_did_persist = 0x400026e8 );
PROVIDE( chip_usb_dw_init = 0x400026f4 );
PROVIDE( chip_usb_dw_prepare_persist = 0x4000270c );
PROVIDE( usb_dc_prepare_persist = 0x40002808 );
PROVIDE( usb_dw_isr_handler = 0x40002814 );
PROVIDE( usb_dc_attach = 0x40002820 );
PROVIDE( usb_dc_detach = 0x4000282c );
PROVIDE( usb_dc_reset = 0x40002838 );
PROVIDE( usb_dc_set_address = 0x40002844 );
PROVIDE( usb_dc_ep_check_cap = 0x40002850 );
PROVIDE( usb_dc_ep_configure = 0x4000285c );
PROVIDE( usb_dc_ep_set_stall = 0x40002868 );
PROVIDE( usb_dc_ep_clear_stall = 0x40002874 );
PROVIDE( usb_dc_ep_halt = 0x40002880 );
PROVIDE( usb_dc_ep_is_stalled = 0x4000288c );
PROVIDE( usb_dc_ep_enable = 0x40002898 );
PROVIDE( usb_dc_ep_disable = 0x400028a4 );
PROVIDE( usb_dc_ep_flush = 0x400028b0 );
PROVIDE( usb_dc_ep_write_would_block = 0x400028bc );
PROVIDE( usb_dc_ep_write = 0x400028c8 );
PROVIDE( usb_dc_ep_read_wait = 0x400028d4 );
PROVIDE( usb_dc_ep_read_continue = 0x400028e0 );
PROVIDE( usb_dc_ep_read = 0x400028ec );
PROVIDE( usb_dc_ep_set_callback = 0x400028f8 );
PROVIDE( usb_dc_set_status_callback = 0x40002904 );
PROVIDE( usb_dc_ep_mps = 0x40002910 );
PROVIDE( usb_dc_check_poll_for_interrupts = 0x4000291c );
PROVIDE( usb_dev_deinit = 0x40002a60 );
PROVIDE( usb_dw_ctrl_deinit = 0x40002a6c );
PROVIDE( rom_usb_osglue = 0x3fceffac );

PROVIDE( ets_set_appcpu_boot_addr = 0x40000720 );
