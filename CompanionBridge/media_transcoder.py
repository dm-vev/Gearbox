#!/usr/bin/env python3
"""Aspect-preserving image transcoder to <=320x240 RGB565 LE.

Supports JPEG, PNG, WebP, and GIF via Pillow (when installed) plus zero-dep
fallback decoders for PPM (P6/P3), uncompressed 24-bit BMP, and raw RGB888.
"""

from __future__ import annotations

from dataclasses import dataclass
import io
import struct

try:
    from PIL import Image

    _HAS_PILLOW = True
except ImportError:
    Image = None  # type: ignore[assignment]
    _HAS_PILLOW = False

MAX_OUTPUT_WIDTH = 320
MAX_OUTPUT_HEIGHT = 240
MAX_INPUT_DIMENSION = 8192
MAX_INPUT_PIXELS = 4096 * 4096
_PILLOW_FORMATS = ("jpeg", "jpg", "png", "webp", "gif")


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
        if ch in (9, 10, 12, 13, 32):
            idx += 1
        elif ch == 35:
            while idx < n and data[idx] != 10:
                idx += 1
        else:
            break
    return idx


def _read_ppm_token(data: bytes, idx: int) -> tuple[bytes, int]:
    idx = _skip_ppm_ws_and_comments(data, idx)
    if idx >= len(data):
        raise TranscodeError("unexpected EOF in PPM header")
    start, n = idx, len(data)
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
        width, height, maxval = int(w_tok), int(h_tok), int(max_tok)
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
        for i in range(expected_samples):
            val = raw[i] if sample_size == 1 else (raw[2 * i] << 8) | raw[2 * i + 1]
            out[i] = (val * 255) // maxval
        return width, height, bytes(out), "ppm-p6"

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
    if len(data) < 54 or data[0:2] != b"BM":
        raise TranscodeError("invalid or truncated BMP header")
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
    row_stride = (width * 3 + 3) & ~3
    if file_size > len(data) or pixel_offset + row_stride * height > len(data):
        raise TranscodeError("truncated BMP pixel array")

    rgb = bytearray(width * height * 3)
    for dst_y in range(height):
        src_row = pixel_offset + (dst_y if top_down else (height - 1 - dst_y)) * row_stride
        dst_row = dst_y * width * 3
        for x in range(width):
            sp, dp = src_row + x * 3, dst_row + x * 3
            rgb[dp], rgb[dp + 1], rgb[dp + 2] = data[sp + 2], data[sp + 1], data[sp]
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
        out_w, out_h = max_w, max(1, (src_h * max_w + src_w // 2) // src_w)
    else:
        out_h, out_w = max_h, max(1, (src_w * max_h + src_h // 2) // src_h)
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
            srow, drow = ((dy * src_h) // dst_h) * src_w * 3, dy * dst_w * 3
            for dx, sx in enumerate(x_map):
                sp, dp = srow + sx * 3, drow + dx * 3
                out[dp : dp + 3] = src_rgb[sp : sp + 3]
        return bytes(out)

    x_spans = [((dx * src_w) // dst_w, max(((dx * src_w) // dst_w) + 1, ((dx + 1) * src_w) // dst_w)) for dx in range(dst_w)]
    for dy in range(dst_h):
        y0 = (dy * src_h) // dst_h
        y1 = max(y0 + 1, ((dy + 1) * src_h) // dst_h)
        drow = dy * dst_w * 3
        for dx, (x0, x1) in enumerate(x_spans):
            r_sum = g_sum = b_sum = count = 0
            for sy in range(y0, y1):
                base = sy * src_w * 3
                for sx in range(x0, x1):
                    p = base + sx * 3
                    r_sum += src_rgb[p]
                    g_sum += src_rgb[p + 1]
                    b_sum += src_rgb[p + 2]
                    count += 1
            dp = drow + dx * 3
            out[dp], out[dp + 1], out[dp + 2] = r_sum // count, g_sum // count, b_sum // count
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
        val = ((rgb[base] & 0xF8) << 8) | ((rgb[base + 1] & 0xFC) << 3) | (rgb[base + 2] >> 3)
        pack_into(out, i * 2, val)
    return bytes(out)


def _detect_format(data: bytes) -> str:
    if data[:2] in (b"P6", b"P3"):
        return "ppm"
    if data[:2] == b"BM":
        return "bmp"
    if data[:3] == b"\xff\xd8\xff":
        return "jpeg"
    if data[:8] == b"\x89PNG\r\n\x1a\n":
        return "png"
    if len(data) >= 12 and data[:4] == b"RIFF" and data[8:12] == b"WEBP":
        return "webp"
    if data[:6] in (b"GIF87a", b"GIF89a"):
        return "gif"
    raise TranscodeError("cannot auto-detect image format")


def _transcode_with_pillow(
    data: bytes, fmt_hint: str, max_width: int, max_height: int
) -> TranscodedImage:
    if not _HAS_PILLOW or Image is None:
        raise TranscodeError(f"Pillow is required to decode {fmt_hint} images")
    prev_max = Image.MAX_IMAGE_PIXELS
    Image.MAX_IMAGE_PIXELS = MAX_INPUT_PIXELS
    try:
        with Image.open(io.BytesIO(data)) as img:
            src_w, src_h = img.size
            _validate_dims(src_w, src_h)
            raw_fmt = (img.format or fmt_hint).lower()
            detected = "jpeg" if raw_fmt == "jpg" else raw_fmt
            if detected not in _PILLOW_FORMATS:
                raise TranscodeError(f"unsupported Pillow image format: {raw_fmt}")
            rgb_img = img.convert("RGB")
            dst_w, dst_h = compute_fit_dimensions(src_w, src_h, max_width, max_height)
            if (dst_w, dst_h) != (src_w, src_h):
                rgb_img = rgb_img.resize((dst_w, dst_h), Image.Resampling.LANCZOS)
            rgb_bytes = rgb_img.tobytes()
    except TranscodeError:
        raise
    except (OSError, SyntaxError, ValueError) as exc:
        raise TranscodeError(f"Pillow decode failed: {exc}") from exc
    finally:
        Image.MAX_IMAGE_PIXELS = prev_max
    return TranscodedImage(dst_w, dst_h, rgb888_to_rgb565_le(rgb_bytes), detected)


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
    """Transcode JPEG/PNG/WebP/GIF (Pillow), PPM, BMP24, or raw RGB888 to RGB565 LE."""
    fmt = source_format.lower()
    if fmt == "auto":
        fmt = _detect_format(data)

    if fmt in _PILLOW_FORMATS:
        return _transcode_with_pillow(data, fmt, max_width, max_height)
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
