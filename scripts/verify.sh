#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

STRICT=0
for arg in "$@"; do
  case "$arg" in
    --strict) STRICT=1 ;;
    *) echo "Unknown flag: $arg" >&2; exit 2 ;;
  esac
done

echo "=== Gearbox6 Verification Gate (strict=$STRICT) ==="

echo "[1/4] Checking static architectural invariants & header compilation..."
if [ "$STRICT" -eq 1 ]; then
  python3 scripts/check_invariants.py --strict
  ./scripts/verify_headers.sh
else
  python3 scripts/check_invariants.py
fi

echo "[2/4] Building Host target (Ninja + ASan/UBSan), running CTest & gbx_sim smoke test..."
if [ -f "CMakeLists.txt" ]; then
  BUILD_DIR="build-host"
  cmake -S . -B "$BUILD_DIR" -G Ninja \
    -DGEARBOX_TARGET=host \
    -DGEARBOX_ENABLE_SANITIZERS=ON \
    -DCMAKE_BUILD_TYPE=Debug
  cmake --build "$BUILD_DIR"
  ctest --test-dir "$BUILD_DIR" --output-on-failure
  "./$BUILD_DIR/gbx_sim" --headless --smoke-test
else
  echo "  (skipped: CMakeLists.txt not yet created — expected before M0-01)"
fi

echo "[3/4] Checking ESP32-S3 cross-compilation (optional until xtensa toolchain installed)..."
if [ -f "CMakeLists.txt" ] && command -v xtensa-esp32s3-elf-g++ >/dev/null 2>&1; then
  BUILD_ESP="build-esp32s3"
  cmake -S . -B "$BUILD_ESP" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=cmake/esp32s3-toolchain.cmake \
    -DGEARBOX_TARGET=esp32s3 \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo
  cmake --build "$BUILD_ESP"
else
  echo "  (skipped: requires CMakeLists.txt and xtensa-esp32s3-elf-g++ in PATH)"
fi

echo "[4/4] Verification summary complete."
echo "=== VERIFY PASSED ==="
