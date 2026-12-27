# Vendored Espressif ESP32-S3 Radio Archives (Apache-2.0)

Official precompiled Xtensa LX7 (`esp32s3`) radio archives for Gearbox6 OS World0 bare-metal Wi-Fi / PHY / Coexistence bring-up. Linked strictly **privately** into `GbxHardwareRealizations` on `GEARBOX_TARGET=esp32s3` via Gearbox6's zero-FreeRTOS `wifi_osi_funcs_t` v9 adapter (`Esp32S3WifiBlobOsiV9.cpp`).

Zero FreeRTOS headers or runtime symbols are included or linked.

| Archive | Upstream Repo | Pinned Commit | License |
|---|---|---|---|
| `libnet80211.a` | `https://github.com/espressif/esp32-wifi-lib` | `bae8036` | Apache-2.0 |
| `libpp.a` | `https://github.com/espressif/esp32-wifi-lib` | `bae8036` | Apache-2.0 |
| `libcore.a` | `https://github.com/espressif/esp32-wifi-lib` | `bae8036` | Apache-2.0 |
| `libphy.a` | `https://github.com/espressif/esp-phy-lib` | `cecd9b9` | Apache-2.0 |
| `libcoexist.a` | `https://github.com/espressif/esp-coex-lib` | `0e53906` | Apache-2.0 |

## Verified ABI Fingerprint (`esp32-wifi-lib@bae8036`)

- `ESP_WIFI_OS_ADAPTER_VERSION`: `0x00000009`
- `ESP_WIFI_OS_ADAPTER_MAGIC`: `0xDEADBEAF`
- `WIFI_INIT_CONFIG_MAGIC`: `0x1F2F3F4F`
- `g_wifi_osi_funcs_md5`: `"25e898e"`
- `g_esp_wifi_md5`: `"7ff2f02"`
- `g_wifi_type_md5`: `"56b5fed"`
- `g_wifi_crypto_funcs_md5`: `"233f839"`
- ESP32-S3 `wifi_osi_funcs_t` layout (after `#if` filtering out ESP32/S2/C6/C5/C61/S31/HE-only slots):
  - **120** 4-byte fields (`sizeof == 480 == 0x1E0`)
  - `_wifi_zalloc` at offset `0x174` (verified via disassembly)
  - `_magic` at offset `0x1DC` (verified via `wifi_osi_funcs_register`: `l32i a12, a2, 0x1dc`)
- ESP32-S3 `wifi_init_config_t` layout:
  - `sizeof == 160` bytes
  - `feature_caps` at offset `128` (`0x80`)
  - `magic` at offset `156` (`0x9C`) (verified via `wifi_menuconfig_init`: `l32i a14, a2, 156`)
