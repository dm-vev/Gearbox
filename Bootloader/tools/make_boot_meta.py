#!/usr/bin/env python3
"""Generate a 64 KB Gearbox6 `boot_meta` Flash partition image (0x010000-0x01FFFF).

Layout (matches BootPartitionTable.hpp and plans/M0-04-spec.md):
  0x0000 (4 KB): Primary BootOtaMetadata (128 B LE + IEEE CRC32)
  0x1000 (4 KB): Backup  BootOtaMetadata (128 B LE + IEEE CRC32)
  0x2000 (4 KB): Primary BootControlBlock (128 B LE + IEEE CRC32)
  0x3000 (4 KB): Backup  BootControlBlock (128 B LE + IEEE CRC32)
  0x4000 (4 KB): BootEventLog (header + 64 x 16 B records + trailing IEEE CRC32)
  0x5000..0xFFFF (44 KB): Reserved / zeroed
"""

from __future__ import annotations

import argparse
import pathlib
import struct
import sys
import zlib

BOOT_META_TOTAL_BYTES = 64 * 1024
SECTOR_BYTES = 4096

# Sector offsets within boot_meta partition.
OFFSET_OTA_PRIMARY = 0x0000
OFFSET_OTA_BACKUP = 0x1000
OFFSET_BCB_PRIMARY = 0x2000
OFFSET_BCB_BACKUP = 0x3000
OFFSET_EVENT_LOG = 0x4000

# BootOtaMetadata constants (BootPartitionTable.hpp).
BOOT_OTA_MAGIC = 0x47425431  # "GBT1"
BOOT_OTA_VERSION = 1
BOOT_OTA_SIZE = 128
DEFAULT_MAX_BOOT_ATTEMPTS = 3

# BootSlotId values.
SLOT_A = 0
SLOT_B = 1

# BootSlotHealthState values.
SLOT_HEALTH_EMPTY = 0
SLOT_HEALTH_CONFIRMED_HEALTHY = 2

# BootControlBlock constants (plans/M0-04-spec.md).
BOOT_BCB_MAGIC = 0x47424342  # "GBCB"
BOOT_BCB_VERSION = 1
BOOT_BCB_SIZE = 128
LAST_CRASH_SLOT_NONE = 0xFF

# BootEventLog constants (BootControlBlock.hpp).
BOOT_LOG_MAGIC = 0x47424C47  # "GBLG"
BOOT_LOG_VERSION = 1
BOOT_LOG_SIZE = 1048
BOOT_LOG_CAPACITY = 64
BOOT_LOG_RECORD_SIZE = 16

MODE_MAP = {
    "normal": 0,
    "recovery": 1,
    "fastboot": 2,
    "factory_reset": 3,
}

SLOT_MAP = {
    "a": SLOT_A,
    "b": SLOT_B,
}

LOCK_STATE_MAP = {
    "unlocked": 0,
    "locked": 1,
}


def crc32_ieee(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def pack_slot_record(image_size: int) -> bytes:
    """Pack a 48-byte little-endian BootSlotRecord."""
    if image_size > 0:
        health_state = SLOT_HEALTH_CONFIRMED_HEALTHY
        remaining_attempts = DEFAULT_MAX_BOOT_ATTEMPTS
        version_code = 1
    else:
        health_state = SLOT_HEALTH_EMPTY
        remaining_attempts = 0
        version_code = 0
    rollback_counter = 0
    image_crc32 = 0
    sha256_zero = b"\x00" * 32
    rec = struct.pack(
        "<BBHIII32s",
        health_state,
        remaining_attempts,
        rollback_counter,
        image_size,
        image_crc32,
        version_code,
        sha256_zero,
    )
    assert len(rec) == 48, f"BootSlotRecord must be 48 bytes, got {len(rec)}"
    return rec


def build_ota_metadata(
    *,
    active_slot: int,
    recovery_requested: int,
    slot_a_size: int,
    slot_b_size: int,
    sequence_number: int = 1,
) -> bytes:
    """Build a 128-byte little-endian BootOtaMetadata block with IEEE CRC32."""
    header = struct.pack(
        "<IHHQBBBBII",
        BOOT_OTA_MAGIC,
        BOOT_OTA_VERSION,
        BOOT_OTA_SIZE,
        sequence_number,
        active_slot,
        active_slot,  # last_known_good_slot
        recovery_requested,
        DEFAULT_MAX_BOOT_ATTEMPTS,
        0,  # last_reset_reason
        0,  # reserved0
    )
    assert len(header) == 28
    payload = header + pack_slot_record(slot_a_size) + pack_slot_record(slot_b_size)
    assert len(payload) == 124
    crc = crc32_ieee(payload)
    block = payload + struct.pack("<I", crc)
    assert len(block) == BOOT_OTA_SIZE
    return block


def build_control_block(
    *,
    request_mode: int,
    lock_state: int,
    sequence_number: int = 1,
) -> bytes:
    """Build a 128-byte little-endian BootControlBlock with IEEE CRC32."""
    header = struct.pack(
        "<IHHQBBBBIIIII",
        BOOT_BCB_MAGIC,
        BOOT_BCB_VERSION,
        BOOT_BCB_SIZE,
        sequence_number,
        request_mode,
        lock_state,
        0,  # owner_key_present
        LAST_CRASH_SLOT_NONE,
        0,  # flags
        0,  # last_fault_pc
        0,  # last_exception_cause
        0,  # last_reset_reason
        0,  # reserved0
    )
    assert len(header) == 40
    last_process_name = b"\x00" * 24
    ed25519_owner_pubkey = b"\x00" * 32
    reserved1 = b"\x00" * 28
    payload = header + last_process_name + ed25519_owner_pubkey + reserved1
    assert len(payload) == 124
    crc = crc32_ieee(payload)
    block = payload + struct.pack("<I", crc)
    assert len(block) == BOOT_BCB_SIZE
    return block


def build_empty_event_log() -> bytes:
    """Build an empty 1048-byte BootEventLog with IEEE CRC32."""
    header = struct.pack(
        "<IHHII",
        BOOT_LOG_MAGIC,
        BOOT_LOG_VERSION,
        BOOT_LOG_SIZE,
        0,  # write_index
        0,  # entry_count
    )
    assert len(header) == 16
    entries = b"\x00" * (BOOT_LOG_CAPACITY * BOOT_LOG_RECORD_SIZE)
    payload = header + entries
    assert len(payload) == 1040
    crc = crc32_ieee(payload)
    block = payload + struct.pack("<II", crc, 0)  # log_crc32 + reserved0
    assert len(block) == BOOT_LOG_SIZE
    assert len(block) <= SECTOR_BYTES
    return block


def generate_boot_meta(
    *,
    mode: str,
    active_slot: str,
    lock_state: str,
    slot_a_size: int,
    slot_b_size: int,
) -> bytes:
    if slot_a_size < 0 or slot_a_size > 2 * 1024 * 1024:
        raise ValueError(f"--slot-a-size out of range [0, 2097152]: {slot_a_size}")
    if slot_b_size < 0 or slot_b_size > 2 * 1024 * 1024:
        raise ValueError(f"--slot-b-size out of range [0, 2097152]: {slot_b_size}")

    request_mode = MODE_MAP[mode]
    slot_id = SLOT_MAP[active_slot]
    lock_val = LOCK_STATE_MAP[lock_state]
    # BCB.request_mode is the single source of truth for one-shot boot requests.
    recovery_requested = 0

    ota = build_ota_metadata(
        active_slot=slot_id,
        recovery_requested=recovery_requested,
        slot_a_size=slot_a_size,
        slot_b_size=slot_b_size,
    )
    bcb = build_control_block(
        request_mode=request_mode,
        lock_state=lock_val,
    )
    event_log = build_empty_event_log()

    image = bytearray(BOOT_META_TOTAL_BYTES)
    image[OFFSET_OTA_PRIMARY : OFFSET_OTA_PRIMARY + len(ota)] = ota
    image[OFFSET_OTA_BACKUP : OFFSET_OTA_BACKUP + len(ota)] = ota
    image[OFFSET_BCB_PRIMARY : OFFSET_BCB_PRIMARY + len(bcb)] = bcb
    image[OFFSET_BCB_BACKUP : OFFSET_BCB_BACKUP + len(bcb)] = bcb
    image[OFFSET_EVENT_LOG : OFFSET_EVENT_LOG + len(event_log)] = event_log
    assert len(image) == BOOT_META_TOTAL_BYTES
    return bytes(image)


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Generate a 64 KB Gearbox6 boot_meta Flash image."
    )
    parser.add_argument(
        "--mode",
        choices=tuple(MODE_MAP.keys()),
        default="recovery",
        help="Initial BootRequestMode (default: recovery).",
    )
    parser.add_argument(
        "--active-slot",
        choices=tuple(SLOT_MAP.keys()),
        default="a",
        help="Active A/B kernel slot (default: a).",
    )
    parser.add_argument(
        "--lock-state",
        choices=tuple(LOCK_STATE_MAP.keys()),
        default="unlocked",
        help="Bootloader lock state (default: unlocked).",
    )
    parser.add_argument(
        "--slot-a-size",
        type=lambda s: int(s, 0),
        default=0,
        help="Kernel Slot A image size in bytes (default: 0).",
    )
    parser.add_argument(
        "--slot-b-size",
        type=lambda s: int(s, 0),
        default=0,
        help="Kernel Slot B image size in bytes (default: 0).",
    )
    parser.add_argument(
        "--output",
        type=pathlib.Path,
        required=True,
        help="Output file path for the 64 KB image.",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        image = generate_boot_meta(
            mode=args.mode,
            active_slot=args.active_slot,
            lock_state=args.lock_state,
            slot_a_size=args.slot_a_size,
            slot_b_size=args.slot_b_size,
        )
    except ValueError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(image)
    print(
        f"wrote {len(image)} bytes to {args.output} "
        f"(mode={args.mode}, active_slot={args.active_slot}, "
        f"lock={args.lock_state}, slot_a={args.slot_a_size} B, slot_b={args.slot_b_size} B)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
