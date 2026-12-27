/* Gearbox6 OS - Verified ESP32-S3 Wi-Fi, PHY, PP, Net80211 & Libc ROM Symbols
 *
 * Source: Espressif esp-idf (Apache-2.0) ESP32-S3 mask ROM linker scripts:
 *   - components/esp_rom/esp32s3/ld/esp32s3.rom.ld
 *   - components/esp_rom/esp32s3/ld/esp32s3.rom.libgcc.ld
 *   - components/esp_rom/esp32s3/ld/esp32s3.rom.libc.ld
 *   - components/esp_rom/esp32s3/ld/esp32s3.rom.newlib.ld
 *
 * Zero duplicates with esp32s3_rom_symbols.ld; zero FreeRTOS / ESP-IDF OS symbols.
 * PROVIDE() keeps IRAM-resident FreestandingRuntime.cpp overrides winning.
 */

/* Wi-Fi / PP / Net80211 / PHY Mask ROM */
PROVIDE( Basic11BGSched_ptr = 0x3fcef8f0 );
PROVIDE( ap_no_lr_ptr = 0x3fcef900 );
PROVIDE( esp_net80211_rom_version_get = 0x400059b8 );
PROVIDE( esp_pp_rom_version_get = 0x40005250 );
PROVIDE( ets_backup_dma_copy = 0x40000624 );
PROVIDE( g_chm = 0x3fcef850 );
PROVIDE( g_config_func = 0x3fcef8c0 );
PROVIDE( g_eb_list_desc_ptr = 0x3fcef92c );
PROVIDE( g_esp_mesh_quick_funcs_ptr = 0x3fcef8dc );
PROVIDE( g_hmac_cnt_ptr = 0x3fcef848 );
PROVIDE( g_ic_ptr = 0x3fcef84c );
PROVIDE( g_intr_lock_mux = 0x3fcef920 );
PROVIDE( g_lmac_cnt_ptr = 0x3fcef934 );
PROVIDE( g_mac_sleep_en_ptr = 0x3fcef8d4 );
PROVIDE( g_mesh_init_ps_type_ptr = 0x3fcef8c8 );
PROVIDE( g_mesh_is_root_ptr = 0x3fcef8d0 );
PROVIDE( g_mesh_is_started_ptr = 0x3fcef8c4 );
PROVIDE( g_mesh_topology_ptr = 0x3fcef8cc );
PROVIDE( g_net80211_tx_func = 0x3fcef8bc );
PROVIDE( g_osi_funcs_p = 0x3fcef940 );
PROVIDE( g_per_conn_trc = 0x3fcef860 );
PROVIDE( g_pm_cfg_ptr = 0x3fcef8e0 );
PROVIDE( g_pm_cnt_ptr = 0x3fcef8e8 );
PROVIDE( g_pm_ptr = 0x3fcef8e4 );
PROVIDE( g_scan = 0x3fcef854 );
PROVIDE( g_timer_func = 0x3fcef8b8 );
PROVIDE( g_tx_cacheq_ptr = 0x3fcef844 );
PROVIDE( g_tx_done_cb_func = 0x3fcef8ac );
PROVIDE( g_txop_queue_status_ptr = 0x3fcef8d8 );
PROVIDE( g_wdev_last_desc_reset_ptr = 0x3ff1ee54 );
PROVIDE( g_wifi_global_lock = 0x3fcef91c );
PROVIDE( g_wifi_menuconfig_ptr = 0x3fcef908 );
PROVIDE( if_ctrl_ptr = 0x3fcef924 );
PROVIDE( lmacConfMib_ptr = 0x3fcef950 );
PROVIDE( mesh_rxcb = 0x3fcef83c );
PROVIDE( net80211_funcs = 0x3fcef858 );
PROVIDE( our_controls_ptr = 0x3ff1ee50 );
PROVIDE( our_instances_ptr = 0x3ff1ee58 );
PROVIDE( our_tx_eb = 0x3fcef948 );
PROVIDE( our_wait_eb = 0x3fcef94c );
PROVIDE( pTxRx = 0x3fcef954 );
PROVIDE( phy_get_romfuncs = 0x40005c58 );
PROVIDE( pp_sig_cnt_ptr = 0x3fcef930 );
PROVIDE( pp_task_hdl = 0x3fcef914 );
PROVIDE( pp_wdev_funcs = 0x3fcef944 );
PROVIDE( rc11BSchedTbl_ptr = 0x3fcef8fc );
PROVIDE( rc11NSchedTbl_ptr = 0x3fcef8f8 );
PROVIDE( rcLoRaSchedTbl_ptr = 0x3fcef8f4 );
PROVIDE( rom_phy_param_addr = 0x40006324 );
PROVIDE( rom_read_hw_noisefloor = 0x40005ec8 );
PROVIDE( rom_rx_gain_force = 0x4000642c );
PROVIDE( roundup2 = 0x40005b14 );
PROVIDE( s_encap_amsdu_func = 0x3fcef85c );
PROVIDE( s_fragment_ptr = 0x3fcef928 );
PROVIDE( s_michael_mic_failure_cb = 0x3fcef8b4 );
PROVIDE( s_netstack_free = 0x3fcef840 );
PROVIDE( s_pp_task_create_sem = 0x3fcef910 );
PROVIDE( s_pp_task_del_sem = 0x3fcef90c );
PROVIDE( s_wifi_queue = 0x3fcef918 );
PROVIDE( sta_rxcb = 0x3fcef838 );
PROVIDE( trc_ctl_ptr = 0x3fcef8ec );
PROVIDE( wDevCtrl_ptr = 0x3fcef93c );
PROVIDE( wDevMacSleep_ptr = 0x3fcef938 );
PROVIDE( wifi_sta_rx_probe_req = 0x3fcef8b0 );
PROVIDE( xphyQueue = 0x3fcef904 );

/* Libc Mask ROM (PROVIDE so IRAM FreestandingRuntime wins) */
PROVIDE( memcmp = 0x4000120c );
PROVIDE( memcpy = 0x400011f4 );
PROVIDE( memmove = 0x40001200 );
PROVIDE( memset = 0x400011e8 );
PROVIDE( strcpy = 0x40001218 );
PROVIDE( strlen = 0x40001248 );
PROVIDE( strncmp = 0x4000123c );
PROVIDE( strncpy = 0x40001224 );
PROVIDE( strnlen = 0x400013f8 );

/* Libgcc Soft-Float / 64-bit Arithmetic Mask ROM */
PROVIDE( __adddf3 = 0x40002184 );
PROVIDE( __bswapsi2 = 0x400021d8 );
PROVIDE( __divdf3 = 0x40002250 );
PROVIDE( __divdi3 = 0x4000225c );
PROVIDE( __divsf3 = 0x40002274 );
PROVIDE( __extendsfdf2 = 0x400022a4 );
PROVIDE( __fixdfsi = 0x400022d4 );
PROVIDE( __floatsidf = 0x40002334 );
PROVIDE( __floatundisf = 0x40002358 );
PROVIDE( __floatunsidf = 0x40002364 );
PROVIDE( __moddi3 = 0x400023f4 );
PROVIDE( __muldf3 = 0x40002418 );
PROVIDE( __subdf3 = 0x400024fc );
PROVIDE( __truncdfsf2 = 0x4000252c );
PROVIDE( __udivdi3 = 0x40002544 );
PROVIDE( __umoddi3 = 0x40002574 );
