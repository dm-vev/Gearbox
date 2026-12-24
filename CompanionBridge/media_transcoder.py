#!/usr/bin/env python3
"""Pure-Python aspect-preserving image transcoder to <=320x240 RGB565 LE.

Supports PPM (P6 binary / P3 ASCII), uncompressed 24-bit BMP, and raw RGB888.
Zero external dependencies.
"""

from __future__ import annotations

from dataclasses import dataclass
import struct

MAX_OUTPUT_WIDTH = 320
MAX_OUTPUT_HEIGHT = 240
MAX_INPUT_DIMENSION = 8192
MAX_INPUT_PIXELS = 4096 * 4096


class TranscodeError(ValueError):
    """Raised when image decoding or transcoding fails validation."""


@dataclass(frozen=True)
class TranscodedImage:
    width: int
    height: int
    rgb565_le: bytes
    source_format: str


def _skip_ppm_ws_and_comments(data: bytes, idx: int) -> int:
    n = len(data)
    while idx < n:
        ch = data[idx]
        if ch in (9, 10, 12, 13, 32):  # \t \n \f \r space
            idx += 1
        elif ch == 35:  # '#'
            while idx < n and data[idx] != 10:
                idx += 1
        else:
            break
    return idx


def _read_ppm_token(data: bytes, idx: int) -> tuple[bytes, int]:
    idx = _skip_ppm_ws_and_comments(data, idx)
    if idx >= len(data):
        raise TranscodeError("unexpected EOF in PPM header")
    start = idx
    n = len(data)
    while idx < n and data[idx] not in (9, 10, 12, 13, 32, 35):
        idx += 1
    return data[start:idx], idx


def _validate_dims(width: int, height: int) -> None:
    if width <= 0 or height <= 0:
        raise TranscodeError(f"invalid dimensions: {width}x{height}")
    if width > MAX_INPUT_DIMENSION or height > MAX_INPUT_DIMENSION:
        raise TranscodeError(f"image dimension exceeds limit: {width}x{height}")
    if width * height > MAX_INPUT_PIXELS:
        raise TranscodeError(f"image pixel count exceeds limit: {width * height}")


def decode_ppm(data: bytes) -> tuple[int, int, bytes, str]:
    """Decode PPM P6 (binary) or P3 (ASCII) into (width, height, rgb888, format)."""
    if len(data) < 7:
        raise TranscodeError("PPM data too short")
    magic, idx = _read_ppm_token(data, 0)
    if magic not in (b"P6", b"P3"):
        raise TranscodeError(f"unsupported PPM magic: {magic!r}")
    w_tok, idx = _read_ppm_token(data, idx)
    h_tok, idx = _read_ppm_token(data, idx)
    max_tok, idx = _read_ppm_token(data, idx)
    try:
        width = int(w_tok)
        height = int(h_tok)
        maxval = int(max_tok)
    except ValueError as exc:
        raise TranscodeError("invalid integer in PPM header") from exc
    _validate_dims(width, height)
    if maxval <= 0 or maxval > 65535:
        raise TranscodeError(f"unsupported PPM maxval: {maxval}")

    expected_samples = width * height * 3
    if magic == b"P6":
        if idx >= len(data) or data[idx] not in (9, 10, 12, 13, 32):
            raise TranscodeError("missing whitespace before P6 raster")
        idx += 1
        sample_size = 1 if maxval < 256 else 2
        expected_bytes = expected_samples * sample_size
        raw = data[idx : idx + expected_bytes]
        if len(raw) < expected_bytes:
            raise TranscodeError(f"truncated P6 raster: got {len(raw)}, expected {expected_bytes}")
        if maxval == 255:
            return width, height, bytes(raw), "ppm-p6"
        out = bytearray(expected_samples)
        if sample_size == 1:
            for i in range(expected_samples):
                out[i] = (raw[i] * 255) // maxval
        else:
            for i in range(expected_samples):
                val = (raw[2 * i] << 8) | raw[2 * i + 1]
                out[i] = (val * 255) // maxval
        return width, height, bytes(out), "ppm-p6"

    # P3 ASCII
    out = bytearray(expected_samples)
    for i in range(expected_samples):
        tok, idx = _read_ppm_token(data, idx)
        try:
            val = int(tok)
        except ValueError as exc:
            raise TranscodeError("invalid sample in P3 raster") from exc
        if val < 0 or val > maxval:
            raise TranscodeError(f"P3 sample out of range: {val}")
        out[i] = val if maxval == 255 else (val * 255) // maxval
    return width, height, bytes(out), "ppm-p3"


def decode_bmp24(data: bytes) -> tuple[int, int, bytes, str]:
    """Decode uncompressed 24-bit BMP into (width, height, rgb888, 'bmp24')."""
    if len(data) < 54:
        raise TranscodeError("BMP data too short")
    if data[0:2] != b"BM":
        raise TranscodeError("bad BMP magic")
    file_size, _r1, _r2, pixel_offset = struct.unpack_from("<IHHI", data, 2)
    dib_size = struct.unpack_from("<I", data, 14)[0]
    if dib_size < 40:
        raise TranscodeError(f"unsupported BMP DIB header size: {dib_size}")
    width, signed_height, planes, bpp, compression = struct.unpack_from("<iiHHI", data, 18)
    top_down = signed_height < 0
    height = -signed_height if top_down else signed_height
    _validate_dims(width, height)
    if planes != 1 or bpp != 24 or compression != 0:
        raise TranscodeError(f"unsupported BMP format: planes={planes} bpp={bpp} comp={compression}")
    if file_size > len(data):
        raise TranscodeError("truncated BMP file")

    row_stride = (width * 3 + 3) & ~3
    required_end = pixel_offset + row_stride * height
    if required_end > len(data):
        raise TranscodeError("truncated BMP pixel array")

    rgb = bytearray(width * height * 3)
    for dst_y in range(height):
        src_y = dst_y if top_down else (height - 1 - dst_y)
        src_row = pixel_offset + src_y * row_stride
        dst_row = dst_y * width * 3
        for x in range(width):
            sp = src_row + x * 3
            dp = dst_row + x * 3
            # BMP stores BGR
            rgb[dp] = data[sp + 2]
            rgb[dp + 1] = data[sp + 1]
            rgb[dp + 2] = data[sp]
    return width, height, bytes(rgb), "bmp24"


def compute_fit_dimensions(
    src_w: int, src_h: int, max_w: int = MAX_OUTPUT_WIDTH, max_h: int = MAX_OUTPUT_HEIGHT
) -> tuple[int, int]:
    """Compute aspect-preserving output dimensions fitting inside (max_w, max_h)."""
    _validate_dims(src_w, src_h)
    if max_w <= 0 or max_h <= 0:
        raise TranscodeError("max dimensions must be positive")
    if src_w <= max_w and src_h <= max_h:
        return src_w, src_h
    if src_w * max_h >= src_h * max_w:
        out_w = max_w
        out_h = max(1, (src_h * max_w + src_w // 2) // src_w)
    else:
        out_h = max_h
        out_w = max(1, (src_w * max_h + src_h // 2) // src_h)
    return min(out_w, max_w), min(out_h, max_h)


def resize_rgb888(
    src_rgb: bytes, src_w: int, src_h: int, dst_w: int, dst_h: int, mode: str = "box"
) -> bytes:
    """Resize RGB888 buffer using 'box' (area average) or 'nearest' sampling."""
    if len(src_rgb) != src_w * src_h * 3:
        raise TranscodeError("RGB888 buffer size mismatch")
    if dst_w == src_w and dst_h == src_h:
        return src_rgb
    if mode not in ("box", "nearest"):
        raise TranscodeError(f"unsupported resize mode: {mode}")

    out = bytearray(dst_w * dst_h * 3)
    if mode == "nearest" or (dst_w > src_w and dst_h > src_h):
        x_map = [(x * src_w) // dst_w for x in range(dst_w)]
        for dy in range(dst_h):
            sy = (dy * src_h) // dst_h
            srow = sy * src_w * 3
            drow = dy * dst_w * 3
            for dx, sx in enumerate(x_map):
                sp = srow + sx * 3
                dp = drow + dx * 3
                out[dp : dp + 3] = src_rgb[sp : sp + 3]
        return bytes(out)

    # Box average downsampling
    x_spans = [((dx * src_w) // dst_w, max(((dx * src_w) // dst_w) + 1, ((dx + 1) * src_w) // dst_w)) for dx in range(dst_w)]
    for dy in range(dst_h):
        y0 = (dy * src_h) // dst_h
        y1 = max(y0 + 1, ((dy + 1) * src_h) // dst_h)
        drow = dy * dst_w * 3
        for dx, (x0, x1) in enumerate(x_spans):
            r_sum = 0
            g_sum = 0
            b_sum = 0
            count = 0
            for sy in range(y0, y1):
                base = sy * src_w * 3
                for sx in range(x0, x1):
                    p = base + sx * 3
                    r_sum += src_rgb[p]
                    g_sum += src_rgb[p + 1]
                    b_sum += src_rgb[p + 2]
                    count += 1
            dp = drow + dx * 3
            out[dp] = r_sum // count
            out[dp + 1] = g_sum // count
            out[dp + 2] = b_sum // count
    return bytes(out)


def rgb888_to_rgb565_le(rgb: bytes) -> bytes:
    """Convert tightly packed RGB888 bytes to little-endian RGB565."""
    if len(rgb) % 3 != 0:
        raise TranscodeError("RGB888 byte length must be a multiple of 3")
    pixel_count = len(rgb) // 3
    out = bytearray(pixel_count * 2)
    pack_into = struct.Struct("<H").pack_into
    for i in range(pixel_count):
        base = i * 3
        r = rgb[base]
        g = rgb[base + 1]
        b = rgb[base + 2]
        val = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
        pack_into(out, i * 2, val)
    return bytes(out)


def transcode_to_rgb565(
    data: bytes,
    *,
    source_format: str = "auto",
    raw_width: int = 0,
    raw_height: int = 0,
    max_width: int = MAX_OUTPUT_WIDTH,
    max_height: int = MAX_OUTPUT_HEIGHT,
    mode: str = "box",
) -> TranscodedImage:
    """Transcode PPM (P6/P3), 24-bit BMP, or raw RGB888 to <=320x240 RGB565 LE."""
    fmt = source_format.lower()
    if fmt == "auto":
        if data[:2] in (b"P6", b"P3"):
            fmt = "ppm"
        elif data[:2] == b"BM":
            fmt = "bmp"
        else:
            raise TranscodeError("cannot auto-detect image format")

    if fmt in ("ppm", "ppm-p6", "ppm-p3"):
        src_w, src_h, rgb, detected = decode_ppm(data)
    elif fmt in ("bmp", "bmp24"):
        src_w, src_h, rgb, detected = decode_bmp24(data)
    elif fmt in ("rgb888", "raw"):
        _validate_dims(raw_width, raw_height)
        if len(data) != raw_width * raw_height * 3:
            raise TranscodeError("raw RGB888 length mismatch")
        src_w, src_h, rgb, detected = raw_width, raw_height, bytes(data), "rgb888"
    else:
        raise TranscodeError(f"unsupported source format: {source_format}")

    dst_w, dst_h = compute_fit_dimensions(src_w, src_h, max_width, max_height)
    resized = resize_rgb888(rgb, src_w, src_h, dst_w, dst_h, mode=mode)
    return TranscodedImage(dst_w, dst_h, rgb888_to_rgb565_le(resized), detected)
