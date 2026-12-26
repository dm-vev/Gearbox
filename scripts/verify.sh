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

echo "[1/5] Checking static architectural invariants & header compilation..."
if [ "$STRICT" -eq 1 ]; then
  python3 scripts/check_invariants.py --strict
  ./scripts/verify_headers.sh
else
  python3 scripts/check_invariants.py
fi

echo "[2/5] Building Host target (Ninja + ASan/UBSan), running CTest & gbx_sim smoke test..."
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

echo "[3/5] Running auto-linter suite (strict only)..."
if [ "$STRICT" -eq 1 ] && [ -x "./scripts/lint.sh" ]; then
  ./scripts/lint.sh --strict
else
  echo "  (skipped in non-strict mode; run ./scripts/lint.sh directly)"
fi

echo "[4/5] Checking ESP32-S3 cross-compilation (optional until xtensa toolchain installed)..."
if ! command -v xtensa-esp32s3-elf-g++ >/dev/null 2>&1 && [ -d "$HOME/toolchains/xtensa-esp-elf/bin" ]; then
  export PATH="$HOME/toolchains/xtensa-esp-elf/bin:$PATH"
fi
if [ -f "CMakeLists.txt" ] && command -v xtensa-esp32s3-elf-g++ >/dev/null 2>&1; then
  BUILD_ESP="build-esp32s3"
  cmake -S . -B "$BUILD_ESP" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=cmake/esp32s3-toolchain.cmake \
    -DGEARBOX_TARGET=esp32s3 \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo
  cmake --build "$BUILD_ESP"

  check_bin_limit() {
    local file="$1"
    local max_bytes="$2"
    local mode="$3"
    if [ ! -f "$file" ]; then
      echo "ERROR: Expected ESP32-S3 image missing: $file" >&2
      exit 1
    fi
    local sz
    sz="$(stat -c%s "$file")"
    echo "  $file: $sz bytes (limit: $mode $max_bytes bytes)"
    if [ "$mode" = "eq" ] && [ "$sz" -ne "$max_bytes" ]; then
      echo "ERROR: $file must be exactly $max_bytes bytes (got $sz)" >&2
      exit 1
    elif [ "$mode" = "le" ] && [ "$sz" -gt "$max_bytes" ]; then
      echo "ERROR: $file exceeds partition limit of $max_bytes bytes (got $sz)" >&2
      exit 1
    fi
  }

  check_bin_limit "$BUILD_ESP/gbx_stage2.bin" 65536 le
  check_bin_limit "$BUILD_ESP/gbx_recovery.bin" 1048576 le
  check_bin_limit "$BUILD_ESP/gbx_kernel_stub.bin" 2097152 le
  check_bin_limit "$BUILD_ESP/gbx_tdeck_os.bin" 2097152 le
  check_bin_limit "$BUILD_ESP/gbx_sample_app.gbx" 524288 le
  APP_GBX_COUNT=0
  for app_gbx in "$BUILD_ESP"/gbx_app_*.gbx; do
    check_bin_limit "$app_gbx" 524288 le
    APP_GBX_COUNT=$((APP_GBX_COUNT + 1))
  done
  if [ "$APP_GBX_COUNT" -lt 18 ]; then
    echo "ERROR: Expected at least 18 standalone .gbx apps (got $APP_GBX_COUNT)" >&2
    exit 1
  fi
  echo "  Verified $APP_GBX_COUNT standalone World1 .gbx applications."
  check_bin_limit "$BUILD_ESP/gbx_boot_meta.bin" 65536 eq
else
  echo "  (skipped: requires CMakeLists.txt and xtensa-esp32s3-elf-g++ in PATH)"
fi

echo "[5/5] Verification summary complete."
echo "=== VERIFY PASSED ==="
