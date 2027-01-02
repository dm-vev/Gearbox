"""Emit a little-endian v1 GbxPackageHeader followed by the linked ELF32 image."""

import hashlib
import json
import pathlib
import struct
import sys
import zlib


def package(elf, manifest):
    if elf[:7] != b"\x7fELF\x01\x01\x01" or struct.unpack_from("<HH", elf, 16) != (3, 94):
        raise ValueError("Expected Xtensa ET_DYN ELF32")
    name = manifest["app_id"].encode("ascii")
    scopes = manifest["directory_scopes"]
    if not name or len(name) > 31 or len(scopes) > 16:
        raise ValueError("Manifest exceeds the v1 identifier or scope capacity")
    # The device app ceiling currently permits only read access. Never infer
    # kernel privileges from application-specific service tokens.
    profile = bytearray(1040)
    struct.pack_into("<IIQ", profile, 0, len(profile), len(scopes), int(bool(scopes)))
    for index, rule in enumerate(scopes):
        path = rule["path"].encode("utf-8")
        if not path.startswith(b"/") or len(path) >= 60 or b"\0" in path:
            raise ValueError("Invalid directory scope")
        if rule["access"] not in ("read_only", "read_write"):
            raise ValueError("Unknown directory access mode")
        struct.pack_into("<BBH60s", profile, 16 + index * 64, 1, 1, len(path), path)
    header = bytearray(1152)
    digest = int.from_bytes(hashlib.sha256(elf).digest()[:8], "little")
    struct.pack_into("<IHHHHHHQII", header, 0, 0x36584247, 1, 94, 1, 0, 0, 0,
                     digest, len(header), len(elf))
    struct.pack_into("<I", header, 52, zlib.crc32(elf))
    struct.pack_into("<I32sBBBBII", header, 56, 1096, name, 0,
                     manifest.get("checkpoint_supported", False), 0, 0,
                     manifest["psram_quota_bytes"], manifest["main_thread_stack_bytes"])
    header[112:] = profile
    struct.pack_into("<I", header, 48, zlib.crc32(header))
    return header + elf


if __name__ == "__main__":
    source, meta, output = map(pathlib.Path, sys.argv[1:])
    output.write_bytes(package(source.read_bytes(), json.loads(meta.read_text(encoding="utf8"))))
