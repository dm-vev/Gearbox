#!/usr/bin/env python3
"""Pure-stdlib deterministic RFC 8949 CBOR codec for Gearbox6 CompanionBridge.

Supports uint, negint (64-bit arg), bytes, UTF-8 str, list, dict (canonical
bytewise key order), bool, and None. Rejects indefinite lengths, reserved AI,
trailing bytes, invalid UTF-8, duplicate map keys, and nesting > max_depth.
"""

from __future__ import annotations

from typing import Any

MAX_DEPTH = 16
MAX_UINT64 = 0xFFFFFFFFFFFFFFFF


class CborError(ValueError):
    """Raised when CBOR encoding or decoding fails validation."""


def _encode_head(major: int, argument: int) -> bytes:
    if argument < 0 or argument > MAX_UINT64:
        raise CborError(f"CBOR argument out of uint64 range: {argument}")
    prefix = major << 5
    if argument < 24:
        return bytes((prefix | argument,))
    for limit, add_info, size in ((0xFF, 24, 1), (0xFFFF, 25, 2), (0xFFFFFFFF, 26, 4)):
        if argument <= limit:
            return bytes((prefix | add_info,)) + argument.to_bytes(size, "big")
    return bytes((prefix | 27,)) + argument.to_bytes(8, "big")


def _encode_item(obj: Any, out: bytearray, depth: int, max_depth: int) -> None:
    if obj is None:
        out.append(0xF6)
    elif isinstance(obj, bool):
        out.append(0xF5 if obj else 0xF4)
    elif isinstance(obj, int):
        if obj >= 0:
            if obj > MAX_UINT64:
                raise CborError(f"uint out of range: {obj}")
            out.extend(_encode_head(0, obj))
        else:
            neg_arg = -1 - obj
            if neg_arg > MAX_UINT64:
                raise CborError(f"negint out of range: {obj}")
            out.extend(_encode_head(1, neg_arg))
    elif isinstance(obj, (bytes, bytearray, memoryview)):
        raw = bytes(obj)
        out.extend(_encode_head(2, len(raw)))
        out.extend(raw)
    elif isinstance(obj, str):
        try:
            utf8 = obj.encode("utf-8", errors="strict")
        except UnicodeEncodeError as exc:
            raise CborError("invalid UTF-8 string") from exc
        out.extend(_encode_head(3, len(utf8)))
        out.extend(utf8)
    elif isinstance(obj, (list, tuple)):
        if depth >= max_depth:
            raise CborError(f"CBOR nesting depth exceeds {max_depth}")
        out.extend(_encode_head(4, len(obj)))
        for item in obj:
            _encode_item(item, out, depth + 1, max_depth)
    elif isinstance(obj, dict):
        if depth >= max_depth:
            raise CborError(f"CBOR nesting depth exceeds {max_depth}")
        pairs: list[tuple[bytes, bytes]] = []
        seen: set[bytes] = set()
        for key, value in obj.items():
            kbuf, vbuf = bytearray(), bytearray()
            _encode_item(key, kbuf, depth + 1, max_depth)
            _encode_item(value, vbuf, depth + 1, max_depth)
            kbytes = bytes(kbuf)
            if kbytes in seen:
                raise CborError("duplicate CBOR map key")
            seen.add(kbytes)
            pairs.append((kbytes, bytes(vbuf)))
        pairs.sort(key=lambda pair: pair[0])  # RFC 8949 §4.2.1 bytewise order.
        out.extend(_encode_head(5, len(pairs)))
        for kbytes, vbytes in pairs:
            out.extend(kbytes)
            out.extend(vbytes)
    else:
        raise CborError(f"unsupported CBOR type: {type(obj).__name__}")


def dumps(obj: Any, *, max_depth: int = MAX_DEPTH) -> bytes:
    """Encode a Python value into deterministic RFC 8949 CBOR bytes."""
    if max_depth < 1:
        raise CborError("max_depth must be >= 1")
    out = bytearray()
    _encode_item(obj, out, 0, max_depth)
    return bytes(out)


class _Decoder:
    def __init__(self, data: bytes, max_depth: int) -> None:
        self._data = data
        self._pos = 0
        self._len = len(data)
        self._max_depth = max_depth

    @property
    def pos(self) -> int:
        return self._pos

    def _read_exact(self, count: int) -> bytes:
        end = self._pos + count
        if count < 0 or end > self._len:
            raise CborError("unexpected EOF in CBOR stream")
        chunk = self._data[self._pos : end]
        self._pos = end
        return chunk

    def _read_arg(self, add_info: int) -> int:
        if add_info < 24:
            return add_info
        sizes = {24: 1, 25: 2, 26: 4, 27: 8}
        if add_info not in sizes:
            raise CborError(f"unsupported CBOR additional info: {add_info}")
        return int.from_bytes(self._read_exact(sizes[add_info]), "big")

    def decode_item(self, depth: int) -> Any:
        if self._pos >= self._len:
            raise CborError("unexpected EOF in CBOR stream")
        initial = self._data[self._pos]
        self._pos += 1
        major, add_info = initial >> 5, initial & 0x1F
        if major == 0:
            return self._read_arg(add_info)
        if major == 1:
            return -1 - self._read_arg(add_info)
        if major == 2:
            return self._read_exact(self._read_arg(add_info))
        if major == 3:
            raw = self._read_exact(self._read_arg(add_info))
            try:
                return raw.decode("utf-8", errors="strict")
            except UnicodeDecodeError as exc:
                raise CborError("invalid UTF-8 in CBOR text string") from exc
        if major == 4:
            if depth >= self._max_depth:
                raise CborError(f"CBOR nesting depth exceeds {self._max_depth}")
            count = self._read_arg(add_info)
            if count > self._len - self._pos:
                raise CborError("CBOR array length exceeds remaining bytes")
            return [self.decode_item(depth + 1) for _ in range(count)]
        if major == 5:
            if depth >= self._max_depth:
                raise CborError(f"CBOR nesting depth exceeds {self._max_depth}")
            count = self._read_arg(add_info)
            if count * 2 > self._len - self._pos:
                raise CborError("CBOR map length exceeds remaining bytes")
            result: dict[Any, Any] = {}
            seen: set[bytes] = set()
            for _ in range(count):
                kstart = self._pos
                key = self.decode_item(depth + 1)
                kwire = self._data[kstart : self._pos]
                if kwire in seen:
                    raise CborError("duplicate CBOR map key")
                if not isinstance(key, (int, bytes, str, bool)) and key is not None:
                    raise CborError(f"unhashable CBOR map key type: {type(key).__name__}")
                seen.add(kwire)
                result[key] = self.decode_item(depth + 1)
            return result
        if major == 7 and add_info in (20, 21, 22):
            return {20: False, 21: True, 22: None}[add_info]
        raise CborError(f"unsupported CBOR major/ai: {major}/{add_info}")


def loads(data: bytes | bytearray | memoryview, *, max_depth: int = MAX_DEPTH) -> Any:
    """Decode a single RFC 8949 CBOR item, rejecting trailing bytes."""
    if not isinstance(data, (bytes, bytearray, memoryview)) or max_depth < 1:
        raise CborError("invalid CBOR input or max_depth")
    raw = bytes(data)
    if not raw:
        raise CborError("empty CBOR input")
    decoder = _Decoder(raw, max_depth)
    value = decoder.decode_item(0)
    if decoder.pos != len(raw):
        raise CborError(f"trailing bytes after CBOR item: {len(raw) - decoder.pos}")
    return value
