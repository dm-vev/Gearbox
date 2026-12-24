#!/usr/bin/env python3
"""Zero-dependency Linux usbdevfs client for Gearbox6 Android Fastboot v0.4.

Connects to USB VID 0x18D1, PID 0x4EE0 (interface class 0xFF/0x42/0x03,
Bulk OUT 0x01, Bulk IN 0x81) directly via /dev/bus/usb/BBB/DDD ioctls.
"""

from __future__ import annotations

import argparse
import ctypes
import dataclasses
import errno
import fcntl
import os
import pathlib
import sys
from typing import Optional

FASTBOOT_VID = 0x18D1
FASTBOOT_PID = 0x4EE0
FASTBOOT_CLASS = 0xFF
FASTBOOT_SUBCLASS = 0x42
FASTBOOT_PROTOCOL = 0x03
DEFAULT_EP_OUT = 0x01
DEFAULT_EP_IN = 0x81
DOWNLOAD_CHUNK_BYTES = 16 * 1024
RESPONSE_MAX_BYTES = 256
DEFAULT_TIMEOUT_MS = 10000
LONG_TIMEOUT_MS = 60000

# Linux asm-generic/ioctl.h encoding.
_IOC_NRBITS = 8
_IOC_TYPEBITS = 8
_IOC_SIZEBITS = 14
_IOC_NRSHIFT = 0
_IOC_TYPESHIFT = _IOC_NRSHIFT + _IOC_NRBITS
_IOC_SIZESHIFT = _IOC_TYPESHIFT + _IOC_TYPEBITS
_IOC_DIRSHIFT = _IOC_SIZESHIFT + _IOC_SIZEBITS
_IOC_WRITE = 1
_IOC_READ = 2


def _ioc(direction: int, ioc_type: int, nr: int, size: int) -> int:
    return (
        (direction << _IOC_DIRSHIFT)
        | (ioc_type << _IOC_TYPESHIFT)
        | (nr << _IOC_NRSHIFT)
        | (size << _IOC_SIZESHIFT)
    )


def _ior(ioc_type: str, nr: int, size: int) -> int:
    return _ioc(_IOC_READ, ord(ioc_type), nr, size)


def _iowr(ioc_type: str, nr: int, size: int) -> int:
    return _ioc(_IOC_READ | _IOC_WRITE, ord(ioc_type), nr, size)


class _UsbDevFsBulkTransfer(ctypes.Structure):
    _fields_ = [
        ("ep", ctypes.c_uint),
        ("len", ctypes.c_uint),
        ("timeout", ctypes.c_uint),
        ("data", ctypes.c_void_p),
    ]


USBDEVFS_BULK = _iowr("U", 2, ctypes.sizeof(_UsbDevFsBulkTransfer))
USBDEVFS_CLAIMINTERFACE = _ior("U", 15, ctypes.sizeof(ctypes.c_uint))
USBDEVFS_RELEASEINTERFACE = _ior("U", 16, ctypes.sizeof(ctypes.c_uint))


@dataclasses.dataclass(frozen=True)
class FastbootDeviceInfo:
    sysfs_path: pathlib.Path
    dev_path: pathlib.Path
    busnum: int
    devnum: int
    serial: str
    product: str
    interface_num: int
    ep_out: int
    ep_in: int


class FastbootError(RuntimeError):
    """Raised on USB transport, protocol, or remote FAIL errors."""


def _read_sysfs_text(path: pathlib.Path) -> str:
    try:
        return path.read_text(encoding="utf-8", errors="replace").strip()
    except OSError:
        return ""


def _parse_fastboot_interface(desc_path: pathlib.Path) -> Optional[tuple[int, int, int]]:
    """Parse raw USB descriptors for interface class 0xFF/0x42/0x03 and bulk EPs."""
    try:
        raw = desc_path.read_bytes()
    except OSError:
        return None

    idx = 0
    matched_iface: Optional[int] = None
    ep_out: Optional[int] = None
    ep_in: Optional[int] = None

    while idx + 2 <= len(raw):
        length = raw[idx]
        dtype = raw[idx + 1]
        if length < 2 or idx + length > len(raw):
            break
        chunk = raw[idx : idx + length]
        if dtype == 0x04 and length >= 9:  # Interface Descriptor
            iface_num = chunk[2]
            cls = chunk[5]
            sub = chunk[6]
            proto = chunk[7]
            if matched_iface is not None:
                # Reached next interface descriptor after finding a match.
                break
            if (cls, sub, proto) == (FASTBOOT_CLASS, FASTBOOT_SUBCLASS, FASTBOOT_PROTOCOL):
                matched_iface = iface_num
                ep_out = None
                ep_in = None
        elif dtype == 0x05 and length >= 7 and matched_iface is not None:  # Endpoint Descriptor
            ep_addr = chunk[2]
            bm_attrs = chunk[3]
            if (bm_attrs & 0x03) == 0x02:  # Bulk transfer
                if ep_addr & 0x80:
                    ep_in = ep_addr
                else:
                    ep_out = ep_addr
        idx += length

    if matched_iface is None:
        return None
    return (matched_iface, ep_out or DEFAULT_EP_OUT, ep_in or DEFAULT_EP_IN)


def discover_devices(serial_filter: Optional[str] = None) -> list[FastbootDeviceInfo]:
    usb_root = pathlib.Path("/sys/bus/usb/devices")
    if not usb_root.exists():
        return []

    devices: list[FastbootDeviceInfo] = []
    for entry in sorted(usb_root.iterdir()):
        vid_s = _read_sysfs_text(entry / "idVendor")
        pid_s = _read_sysfs_text(entry / "idProduct")
        if not vid_s or not pid_s:
            continue
        try:
            vid = int(vid_s, 16)
            pid = int(pid_s, 16)
        except ValueError:
            continue
        if vid != FASTBOOT_VID or pid != FASTBOOT_PID:
            continue

        bus_s = _read_sysfs_text(entry / "busnum")
        dev_s = _read_sysfs_text(entry / "devnum")
        if not bus_s or not dev_s:
            continue
        busnum = int(bus_s, 10)
        devnum = int(dev_s, 10)
        serial = _read_sysfs_text(entry / "serial") or "unknown"
        product = _read_sysfs_text(entry / "product") or "Gearbox6"

        if serial_filter and serial != serial_filter:
            continue

        parsed = _parse_fastboot_interface(entry / "descriptors")
        if parsed is None:
            iface_num, ep_out, ep_in = 0, DEFAULT_EP_OUT, DEFAULT_EP_IN
        else:
            iface_num, ep_out, ep_in = parsed

        dev_path = pathlib.Path(f"/dev/bus/usb/{busnum:03d}/{devnum:03d}")
        devices.append(
            FastbootDeviceInfo(
                sysfs_path=entry,
                dev_path=dev_path,
                busnum=busnum,
                devnum=devnum,
                serial=serial,
                product=product,
                interface_num=iface_num,
                ep_out=ep_out,
                ep_in=ep_in,
            )
        )
    return devices


class FastbootClient:
    def __init__(self, info: FastbootDeviceInfo) -> None:
        self.info = info
        self._fd: Optional[int] = None
        self._claimed = False

    def open(self) -> None:
        try:
            self._fd = os.open(str(self.info.dev_path), os.O_RDWR)
        except PermissionError as exc:
            raise FastbootError(
                f"Permission denied opening {self.info.dev_path}. "
                "Add a udev rule for 18d1:4ee0 or run with sudo."
            ) from exc
        except OSError as exc:
            raise FastbootError(f"Failed to open {self.info.dev_path}: {exc}") from exc

        iface = ctypes.c_uint(self.info.interface_num)
        try:
            fcntl.ioctl(self._fd, USBDEVFS_CLAIMINTERFACE, iface)
            self._claimed = True
        except OSError as exc:
            self.close()
            raise FastbootError(
                f"Failed to claim USB interface {self.info.interface_num} on "
                f"{self.info.dev_path}: {exc}"
            ) from exc

    def close(self) -> None:
        if self._fd is not None:
            if self._claimed:
                iface = ctypes.c_uint(self.info.interface_num)
                try:
                    fcntl.ioctl(self._fd, USBDEVFS_RELEASEINTERFACE, iface)
                except OSError:
                    pass
                self._claimed = False
            try:
                os.close(self._fd)
            except OSError:
                pass
            self._fd = None

    def __enter__(self) -> "FastbootClient":
        self.open()
        return self

    def __exit__(self, exc_type: object, exc: object, tb: object) -> None:
        self.close()

    def _bulk_write(self, data: bytes, timeout_ms: int = DEFAULT_TIMEOUT_MS) -> int:
        assert self._fd is not None
        buf = ctypes.create_string_buffer(data, len(data))
        xfer = _UsbDevFsBulkTransfer(
            ep=self.info.ep_out,
            len=len(data),
            timeout=timeout_ms,
            data=ctypes.addressof(buf),
        )
        try:
            res = fcntl.ioctl(self._fd, USBDEVFS_BULK, xfer)
        except OSError as exc:
            if exc.errno == errno.ETIMEDOUT:
                raise FastbootError(f"USB Bulk OUT timeout after {timeout_ms} ms") from exc
            raise FastbootError(f"USB Bulk OUT error: {exc}") from exc
        if res < 0:
            raise FastbootError(f"USB Bulk OUT failed with status {res}")
        return res

    def _bulk_read(self, max_bytes: int = RESPONSE_MAX_BYTES, timeout_ms: int = DEFAULT_TIMEOUT_MS) -> bytes:
        assert self._fd is not None
        buf = ctypes.create_string_buffer(max_bytes)
        xfer = _UsbDevFsBulkTransfer(
            ep=self.info.ep_in,
            len=max_bytes,
            timeout=timeout_ms,
            data=ctypes.addressof(buf),
        )
        try:
            nbytes = fcntl.ioctl(self._fd, USBDEVFS_BULK, xfer)
        except OSError as exc:
            if exc.errno == errno.ETIMEDOUT:
                raise FastbootError(f"USB Bulk IN timeout after {timeout_ms} ms") from exc
            raise FastbootError(f"USB Bulk IN error: {exc}") from exc
        if nbytes < 0:
            raise FastbootError(f"USB Bulk IN failed with status {nbytes}")
        return buf.raw[:nbytes]

    def read_response(self, timeout_ms: int = DEFAULT_TIMEOUT_MS) -> tuple[str, str]:
        while True:
            raw = self._bulk_read(RESPONSE_MAX_BYTES, timeout_ms=timeout_ms)
            if len(raw) < 4:
                raise FastbootError(f"Short Fastboot response ({len(raw)} B): {raw!r}")
            tag = raw[:4].decode("ascii", errors="replace")
            msg = raw[4:].decode("utf-8", errors="replace").rstrip("\x00")
            if tag == "INFO":
                print(f"(bootloader) {msg}")
                continue
            if tag in ("OKAY", "FAIL", "DATA"):
                return (tag, msg)
            raise FastbootError(f"Unexpected Fastboot response prefix: {raw!r}")

    def send_command(self, cmd: str, timeout_ms: int = DEFAULT_TIMEOUT_MS) -> tuple[str, str]:
        encoded = cmd.encode("ascii")
        if len(encoded) > 64:
            raise FastbootError(f"Fastboot command exceeds 64 bytes: {cmd!r}")
        self._bulk_write(encoded, timeout_ms=timeout_ms)
        return self.read_response(timeout_ms=timeout_ms)

    def require_okay(self, cmd: str, timeout_ms: int = DEFAULT_TIMEOUT_MS) -> str:
        tag, msg = self.send_command(cmd, timeout_ms=timeout_ms)
        if tag == "OKAY":
            return msg
        raise FastbootError(f"Command '{cmd}' failed: {tag} {msg}")

    def download_bytes(self, payload: bytes, timeout_ms: int = LONG_TIMEOUT_MS) -> None:
        size = len(payload)
        if size == 0:
            raise FastbootError("Cannot download empty payload")
        tag, msg = self.send_command(f"download:{size:08x}", timeout_ms=timeout_ms)
        if tag != "DATA":
            raise FastbootError(f"Expected DATA response, got {tag} {msg}")
        try:
            accepted = int(msg[:8], 16)
        except ValueError as exc:
            raise FastbootError(f"Invalid DATA length from device: {msg!r}") from exc
        if accepted != size:
            raise FastbootError(f"Device accepted {accepted} bytes, expected {size}")

        offset = 0
        while offset < size:
            chunk = payload[offset : offset + DOWNLOAD_CHUNK_BYTES]
            written = self._bulk_write(chunk, timeout_ms=timeout_ms)
            if written <= 0:
                raise FastbootError(f"Short write at offset {offset}/{size}")
            offset += written

        tag, msg = self.read_response(timeout_ms=timeout_ms)
        if tag != "OKAY":
            raise FastbootError(f"Download finalize failed: {tag} {msg}")


def _open_single_device(serial_filter: Optional[str]) -> FastbootClient:
    devices = discover_devices(serial_filter=serial_filter)
    if not devices:
        hint = f" (serial={serial_filter})" if serial_filter else ""
        raise FastbootError(
            f"No Fastboot device ({FASTBOOT_VID:04x}:{FASTBOOT_PID:04x}) found{hint}."
        )
    if len(devices) > 1:
        names = ", ".join(d.serial for d in devices)
        raise FastbootError(
            f"Multiple Fastboot devices found ({names}); select one with -s <serial>."
        )
    return FastbootClient(devices[0])


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Gearbox6 Linux usbdevfs Fastboot v0.4 client (18d1:4ee0)."
    )
    parser.add_argument(
        "-s",
        "--serial",
        default=None,
        help="Select target device by USB serial number.",
    )
    parser.add_argument(
        "--timeout",
        type=int,
        default=DEFAULT_TIMEOUT_MS,
        help=f"USB bulk timeout in ms for short commands (default: {DEFAULT_TIMEOUT_MS}).",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("devices", help="List connected Fastboot devices.")

    p_getvar = sub.add_parser("getvar", help="Query a Fastboot variable (or 'all').")
    p_getvar.add_argument("name", help="Variable name or 'all'.")

    p_flash = sub.add_parser("flash", help="Download and flash a partition image.")
    p_flash.add_argument("partition", help="Partition label (e.g. kernel_a, kernel_b).")
    p_flash.add_argument("file", type=pathlib.Path, help="Binary image path.")

    p_erase = sub.add_parser("erase", help="Erase a partition.")
    p_erase.add_argument("partition", help="Partition label.")

    p_active = sub.add_parser("set_active", help="Select active A/B slot.")
    p_active.add_argument("slot", choices=("a", "b"), help="Slot identifier.")

    p_boot = sub.add_parser("boot", help="Download and boot an image from RAM.")
    p_boot.add_argument("file", type=pathlib.Path, help="Binary image path.")

    p_oem = sub.add_parser("oem", help="Send an OEM command.")
    p_oem.add_argument("args", nargs=argparse.REMAINDER, help="OEM command arguments.")

    sub.add_parser("reboot", help="Reboot into normal OS.")
    sub.add_parser("reboot-recovery", help="Reboot into Recovery UI.")
    sub.add_parser("reboot-bootloader", help="Reboot into Fastboot mode.")

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)

    if args.command == "devices":
        devices = discover_devices(serial_filter=args.serial)
        for dev in devices:
            print(
                f"{dev.serial}\tfastboot\t{dev.dev_path} "
                f"(iface={dev.interface_num}, out=0x{dev.ep_out:02x}, in=0x{dev.ep_in:02x}, "
                f"product={dev.product})"
            )
        return 0

    try:
        with _open_single_device(args.serial) as client:
            cmd = args.command
            short_t = args.timeout
            long_t = max(args.timeout, LONG_TIMEOUT_MS)

            if cmd == "getvar":
                msg = client.require_okay(f"getvar:{args.name}", timeout_ms=short_t)
                if args.name != "all" or msg:
                    print(f"{args.name}: {msg}" if args.name != "all" else msg)
                print("OKAY")
            elif cmd == "flash":
                data = args.file.read_bytes()
                print(f"Sending '{args.partition}' ({len(data)} bytes) ...")
                client.download_bytes(data, timeout_ms=long_t)
                print(f"Writing '{args.partition}' ...")
                msg = client.require_okay(f"flash:{args.partition}", timeout_ms=long_t)
                print(f"OKAY {msg}".rstrip())
            elif cmd == "erase":
                print(f"Erasing '{args.partition}' ...")
                msg = client.require_okay(f"erase:{args.partition}", timeout_ms=long_t)
                print(f"OKAY {msg}".rstrip())
            elif cmd == "set_active":
                msg = client.require_okay(f"set_active:{args.slot}", timeout_ms=short_t)
                print(f"OKAY {msg}".rstrip())
            elif cmd == "boot":
                data = args.file.read_bytes()
                print(f"Sending boot image ({len(data)} bytes) ...")
                client.download_bytes(data, timeout_ms=long_t)
                print("Booting ...")
                msg = client.require_okay("boot", timeout_ms=short_t)
                print(f"OKAY {msg}".rstrip())
            elif cmd == "oem":
                if not args.args:
                    raise FastbootError("oem requires at least one argument")
                oem_cmd = "oem " + " ".join(args.args)
                msg = client.require_okay(oem_cmd, timeout_ms=long_t)
                print(f"OKAY {msg}".rstrip())
            elif cmd in ("reboot", "reboot-recovery", "reboot-bootloader"):
                msg = client.require_okay(cmd, timeout_ms=short_t)
                print(f"OKAY {msg}".rstrip())
            else:
                raise FastbootError(f"Unhandled command: {cmd}")
    except (FastbootError, OSError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
