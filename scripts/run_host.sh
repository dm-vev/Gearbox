#!/usr/bin/env bash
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
