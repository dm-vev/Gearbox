#!/usr/bin/env bash
set -euo pipefail

# Usage:
#   ./scripts/flash_tdeck.sh [PORT=/dev/ttyACM0] [--mode recovery|fastboot|normal] [--with-kernel-stub|--with-os]

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build-esp32s3"
BACKUP_PATH="/tmp/tdeck_orig_bootloader_backup.bin"

PORT="/dev/ttyACM0"
PORT_SET=0
MODE="recovery"
WITH_KERNEL_STUB=0
WITH_OS=0

while [ "$#" -gt 0 ]; do
  case "$1" in
    --mode)
      if [ "$#" -lt 2 ]; then
        echo "ERROR: --mode requires an argument (recovery|fastboot|normal)" >&2
        exit 2
      fi
      MODE="$2"
      shift 2
      ;;
    --mode=*)
      MODE="${1#*=}"
      shift
      ;;
    --with-kernel-stub)
      WITH_KERNEL_STUB=1
      shift
      ;;
    --with-os)
      WITH_OS=1
      shift
      ;;
    -h|--help)
      echo "Usage: $0 [PORT=/dev/ttyACM0] [--mode recovery|fastboot|normal] [--with-kernel-stub|--with-os]"
      exit 0
      ;;
    -*)
      echo "ERROR: Unknown option: $1" >&2
      exit 2
      ;;
    *)
      if [ "$PORT_SET" -eq 0 ]; then
        PORT="$1"
        PORT_SET=1
        shift
      else
        echo "ERROR: Unexpected positional argument: $1" >&2
        exit 2
      fi
      ;;
  esac
done

case "$MODE" in
  recovery|fastboot|normal) ;;
  *)
    echo "ERROR: Invalid --mode '$MODE'. Must be one of: recovery, fastboot, normal" >&2
    exit 2
    ;;
esac

if command -v esptool >/dev/null 2>&1; then
  ESPTOOL="$(command -v esptool)"
elif [ -x "${HOME}/.local/bin/esptool" ]; then
  ESPTOOL="${HOME}/.local/bin/esptool"
elif command -v esptool.py >/dev/null 2>&1; then
  ESPTOOL="$(command -v esptool.py)"
elif [ -x "${HOME}/.local/bin/esptool.py" ]; then
  ESPTOOL="${HOME}/.local/bin/esptool.py"
else
  echo "ERROR: esptool not found in PATH or ${HOME}/.local/bin" >&2
  exit 1
fi

if [ "$WITH_KERNEL_STUB" -eq 1 ] && [ "$WITH_OS" -eq 1 ]; then
  echo "ERROR: --with-kernel-stub and --with-os are mutually exclusive" >&2
  exit 2
fi

STAGE2_BIN="${BUILD_DIR}/gbx_stage2.bin"
BOOT_META_BIN="${BUILD_DIR}/gbx_boot_meta.bin"
RECOVERY_BIN="${BUILD_DIR}/gbx_recovery.bin"
KERNEL_STUB_BIN="${BUILD_DIR}/gbx_kernel_stub.bin"
OS_BIN="${BUILD_DIR}/gbx_tdeck_os.bin"

for req in "$STAGE2_BIN" "$RECOVERY_BIN"; do
  if [ ! -f "$req" ]; then
    echo "ERROR: Missing image: $req (run ESP32-S3 build first)" >&2
    exit 1
  fi
done

STAGE2_SIZE="$(stat -c%s "$STAGE2_BIN")"
RECOVERY_SIZE="$(stat -c%s "$RECOVERY_BIN")"
if [ "$STAGE2_SIZE" -gt 65536 ]; then
  echo "ERROR: $STAGE2_BIN ($STAGE2_SIZE B) exceeds 64 KB bootloader partition" >&2
  exit 1
fi
if [ "$RECOVERY_SIZE" -gt 1048576 ]; then
  echo "ERROR: $RECOVERY_BIN ($RECOVERY_SIZE B) exceeds 1 MB recovery partition" >&2
  exit 1
fi

META_ARGS=(--mode "$MODE" --output "$BOOT_META_BIN")
FLASH_PAIRS=(
  0x000000 "$STAGE2_BIN"
  0x010000 "$BOOT_META_BIN"
  0x420000 "$RECOVERY_BIN"
)

if [ "$WITH_KERNEL_STUB" -eq 1 ]; then
  if [ ! -f "$KERNEL_STUB_BIN" ]; then
    echo "ERROR: Missing image: $KERNEL_STUB_BIN (run ESP32-S3 build first)" >&2
    exit 1
  fi
  KERNEL_SIZE="$(stat -c%s "$KERNEL_STUB_BIN")"
  if [ "$KERNEL_SIZE" -gt 2097152 ]; then
    echo "ERROR: $KERNEL_STUB_BIN ($KERNEL_SIZE B) exceeds 2 MB kernel_a partition" >&2
    exit 1
  fi
  META_ARGS+=(--slot-a-size "$KERNEL_SIZE")
  FLASH_PAIRS+=(0x020000 "$KERNEL_STUB_BIN")
elif [ "$WITH_OS" -eq 1 ]; then
  if [ ! -f "$OS_BIN" ]; then
    echo "ERROR: Missing image: $OS_BIN (run ESP32-S3 build first)" >&2
    exit 1
  fi
  OS_SIZE="$(stat -c%s "$OS_BIN")"
  if [ "$OS_SIZE" -gt 2097152 ]; then
    echo "ERROR: $OS_BIN ($OS_SIZE B) exceeds 2 MB kernel_a partition" >&2
    exit 1
  fi
  META_ARGS+=(--slot-a-size "$OS_SIZE")
  FLASH_PAIRS+=(0x020000 "$OS_BIN")
fi

KERNEL_LABEL="skipped"
if [ "$WITH_KERNEL_STUB" -eq 1 ]; then
  KERNEL_LABEL="with gbx_kernel_stub.bin"
elif [ "$WITH_OS" -eq 1 ]; then
  KERNEL_LABEL="with gbx_tdeck_os.bin"
fi

echo "=== Gearbox6 T-Deck Plus Flash Tool ==="
echo "  Port:     $PORT"
echo "  Mode:     $MODE"
echo "  esptool:  $ESPTOOL"
echo "  Kernel:   $KERNEL_LABEL"

if [ ! -f "$BACKUP_PATH" ]; then
  echo "Saving one-time backup of original bootloader (0x000000, 64 KB) to $BACKUP_PATH ..."
  "$ESPTOOL" --chip esp32s3 --port "$PORT" --baud 921600 \
    read-flash 0x000000 0x10000 "$BACKUP_PATH"
  echo "Backup saved: $BACKUP_PATH ($(stat -c%s "$BACKUP_PATH") bytes)"
else
  echo "Existing bootloader backup preserved: $BACKUP_PATH ($(stat -c%s "$BACKUP_PATH") bytes)"
fi

echo "Generating $BOOT_META_BIN ..."
python3 "${ROOT_DIR}/Bootloader/tools/make_boot_meta.py" "${META_ARGS[@]}"

echo "Flashing Gearbox6 images to $PORT ..."
"$ESPTOOL" --chip esp32s3 --port "$PORT" --baud 921600 --after watchdog-reset \
  write-flash --flash-mode dio --flash-freq 80m --flash-size 16MB \
  "${FLASH_PAIRS[@]}"

echo "=== Flash complete ==="
