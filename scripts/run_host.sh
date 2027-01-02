#!/usr/bin/env bash
# Build and launch Gearbox6 OS full-parity Linux host simulator (`gbx_sim`).
# Options passed through to `gbx_sim`:
#   --state-dir <path>      Persistent /flash & default /sd dir
#   --sd-dir <path>         Override virtual FAT32 SD directory
#   --sd-import <dir>       Import host directory files into /sd/
#   --mode <normal|recovery|fastboot>
#   --bridge <host:port>    CompanionBridge TCP endpoint override
#   --bridge-token <tok>    CompanionBridge bearer auth token
#   --bridge-spki <b64>     CompanionBridge SPKI SHA-256 pin override
#   --gps <lat>,<lon>       Simulated GNSS coordinates (or --no-gps)
#   --lora-udp-port <port>  UDP multicast LoRa port (default 4403, 0 disables)
#   --fastboot-port <port>  Localhost Fastboot TCP port (default 5554, 0 disables)
# Hotkeys: F1=Menu F2=IME F5=Reboot F6=GPS F7=Recovery F8=Fastboot F9=Lock F10=Power F11=Shot F12=Quit
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PRESET="host-release"
BUILD_DIR="${ROOT_DIR}/build-host-release"
APP_ARGS=()

for arg in "$@"; do
    if [[ "${arg}" == "--debug" ]]; then
        PRESET="host-debug"
        BUILD_DIR="${ROOT_DIR}/build-host"
    else
        APP_ARGS+=("${arg}")
    fi
done

if [[ ! -f "${BUILD_DIR}/build.ninja" ]]; then
    cmake --preset "${PRESET}" -S "${ROOT_DIR}"
fi
cmake --build "${BUILD_DIR}" --target gbx_sim -j"$(nproc)"
exec "${BUILD_DIR}/gbx_sim" "${APP_ARGS[@]}"
