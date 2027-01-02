// Gearbox6 OS - link-time definitions for disabled radio features. Include in the glue TU only.
#pragma once
#include <cstdint>

#if defined(GEARBOX_TARGET_ESP32S3)
// Minimal non-ROM symbols referenced by Espressif radio archives when Mesh/FTM are disabled.
// clang-format off
extern "C"
{
    const char* WIFI_EVENT = "WIFI_EVENT";
    extern const std::uint8_t g_espnow_user_oui[3] = {0x18U, 0xFEU, 0x34U};
    std::uint8_t g_mt[16]{};
    extern const std::uint8_t regdomain_table[16]{};
    extern const std::uint8_t regulatory_data[16]{};
    int mt_get_peer_info(void*, void*) { return -1; }
    int mesh_get_rssi_threshold() { return -127; }
    void mesh_clear_parent_candidate() {}
    void* mesh_get_parent_candidate() { return nullptr; }
    void* mesh_get_parent_monitor_config() { return nullptr; }
    int ieee80211_init_mesh_assoc_ie(void*, void*) { return 0; }
    int ieee80211_vnd_mesh_quick_get(void*, void*) { return 0; }
    int ieee80211_vnd_mesh_quick_set(void*, void*) { return 0; }
    int ieee80211_vnd_mesh_roots_get(void*, void*) { return 0; }
    int ieee80211_vnd_mesh_roots_set(void*, void*) { return 0; }
    int mesh_set_ie_crypto_config(void*) { return 0; }
    int mesh_set_parent_candidate(void*) { return 0; }
    int mesh_set_parent_monitor_config(void*) { return 0; }
    int mesh_set_rssi_threshold(int) { return 0; }
#define GBX_FTM(s) std::int32_t est_PHY_INIT_FTM_COMP_##s=0, est_PHY_INIT_FTM_COMP_##s##_DIS=0, est_PHY_RESP_FTM_COMP_##s=0, est_PHY_RESP_FTM_COMP_##s##_DIS=0
    GBX_FTM(20_20D_MHZ); GBX_FTM(20_20U_MHZ); GBX_FTM(20_40D_MHZ);
    GBX_FTM(20_40U_MHZ); GBX_FTM(40_40D_MHZ); GBX_FTM(40_40U_MHZ);
#undef GBX_FTM
}
// clang-format on
#endif
