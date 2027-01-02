// Gearbox6 OS — ESP32-S3 Wi-Fi blob entry points. Disabled feature stubs live in
// Esp32S3WifiPhyInit.cpp.
#pragma once
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"
#include <cstdint>

#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
namespace gbx::hardware::realizations
{
extern "C"
{
    using WifiRxCb = int (*)(void* buffer, std::uint16_t len, void* eb);
    int esp_wifi_init_internal(const EspWifiInitConfig* config);
    int esp_wifi_set_mode(int mode);
    int esp_wifi_set_config(int ifx, const void* conf);
    int esp_wifi_set_ps(int type);
    int esp_wifi_start();
    int esp_wifi_stop();
    int esp_wifi_connect_internal();
    int esp_wifi_sta_connect_internal(const std::uint8_t* bssid);
    int esp_wifi_enable_sta_privacy_internal();
    int esp_wifi_sta_prof_is_wpa_internal();
    int esp_wifi_disconnect_internal();
    int esp_wifi_get_mac(int ifx, std::uint8_t mac[6]);
    int esp_wifi_internal_reg_rxcb(int ifx, WifiRxCb fn);
    int esp_wifi_internal_tx(int ifx, void* buffer, std::uint16_t len);
    void esp_wifi_internal_free_rx_buffer(void* buffer);
    int esp_wifi_register_wpa_cb_internal(const void* cb);
    using WifiEapolTxDoneCb = void (*)(const std::uint8_t* buf, std::size_t len, int status);
    int esp_wifi_register_eapol_txdonecb_internal(WifiEapolTxDoneCb fn);
    int esp_wifi_set_sta_key_internal(int alg, const std::uint8_t* addr, int keyIdx, int setTx,
                                      const std::uint8_t* seq, std::size_t seqLen,
                                      const std::uint8_t* key, std::size_t keyLen,
                                      std::uint32_t keyFlag);
    int esp_wifi_auth_done_internal();
    int esp_wifi_set_appie_internal(std::uint8_t type, const std::uint8_t* ie, std::uint16_t len,
                                    std::uint8_t flag);
    int esp_wifi_unset_appie_internal(std::uint8_t type);
    extern std::uint32_t g_log_level;
}

} // namespace gbx::hardware::realizations
#endif
