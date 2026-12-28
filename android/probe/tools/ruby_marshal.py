#!/usr/bin/env python3
"""Minimal Ruby Marshal 4.8 encoder/decoder for the probe fixtures.

Only the subset needed by RGSS Scripts.* packs is implemented:
  Array, Integer (Fixnum payloads), UTF-8 String (with :E ivar), binary String,
  true/false/nil and Symbols (for ivar keys).

The encoder framing is byte-identical to Ruby 3.1/3.3 Marshal.dump for the
same values (zlib payload bytes naturally depend on the zlib implementation).
The decoder is intentionally strict so verify_fixtures.py can reject malformed
packs without a Ruby runtime.
"""

from __future__ import annotations

import struct
from typing import Any

HEADER = b"\x04\x08"


def encode_fixnum(n: int) -> bytes:
    if n == 0:
        return b"\x00"
    if 1 <= n <= 122:
        return bytes([n + 5])
    if -123 <= n <= -1:
        return bytes([(n - 5) & 0xFF])
    if 123 <= n <= 0xFF:
        return b"\x01" + bytes([n])
    if 0x100 <= n <= 0xFFFF:
        return b"\x02" + struct.pack("<H", n)
    if 0x10000 <= n <= 0xFFFFFF:
        return b"\x03" + n.to_bytes(3, "little")
    if 0x1000000 <= n <= 0x3FFFFFFF:
        return b"\x04" + struct.pack("<I", n)
    raise ValueError(f"integer out of supported Marshal range: {n}")


def _encode_utf8_string(value: str) -> bytes:
    raw = value.encode("utf-8")
    # Ruby writes UTF-8 strings as I"<len><bytes><ivar count=1>:E T
    return (
        b'I"'
        + encode_fixnum(len(raw))
        + raw
        + encode_fixnum(1)
        + b":"
        + encode_fixnum(1)
        + b"E"
        + b"T"
    )


def _encode_binary_string(value: bytes) -> bytes:
    return b'"' + encode_fixnum(len(value)) + value


def encode(value: Any) -> bytes:
    if value is None:
        return b"0"
    if value is True:
        return b"T"
    if value is False:
        return b"F"
    if isinstance(value, int):
        return b"i" + encode_fixnum(value)
    if isinstance(value, str):
        return _encode_utf8_string(value)
    if isinstance(value, (bytes, bytearray)):
        return _encode_binary_string(bytes(value))
    if isinstance(value, (list, tuple)):
        return b"[" + encode_fixnum(len(value)) + b"".join(encode(v) for v in value)
    raise TypeError(f"unsupported Marshal value type: {type(value)!r}")


def dumps(value: Any) -> bytes:
    return HEADER + encode(value)


class MarshalError(ValueError):
    pass


class _Decoder:
    def __init__(self, data: bytes) -> None:
        if not data.startswith(HEADER):
            raise MarshalError("missing Marshal 4.8 header")
        self.data = data
        self.pos = len(HEADER)

    def byte(self) -> int:
        if self.pos >= len(self.data):
            raise MarshalError("truncated Marshal stream")
        b = self.data[self.pos]
        self.pos += 1
        return b

    def read(self, n: int) -> bytes:
        if n < 0 or self.pos + n > len(self.data):
            raise MarshalError("truncated Marshal stream")
        out = self.data[self.pos : self.pos + n]
        self.pos += n
        return out

    def fixnum(self) -> int:
        b = self.byte()
        if b == 0:
            return 0
        if 1 <= b <= 4:
            return int.from_bytes(self.read(b), "little", signed=False)
        if 6 <= b <= 127:
            return b - 5
        if 128 <= b <= 255:
            # -123..-1 are stored as (n - 5) & 0xff
            return b - 251
        raise MarshalError(f"invalid fixnum payload byte {b}")

    def symbol(self) -> str:
        if self.byte() != ord(":"):
            raise MarshalError("expected symbol")
        n = self.fixnum()
        raw = self.read(n)
        return raw.decode("utf-8")

    def string(self, has_ivar: bool) -> Any:
        if self.byte() != ord('"'):
            raise MarshalError("expected string")
        n = self.fixnum()
        raw = self.read(n)
        encoding = None
        if has_ivar:
            count = self.fixnum()
            for _ in range(count):
                key = self.symbol()
                val = self.value()
                if key == "E":
                    encoding = val
        if encoding is True:
            return raw.decode("utf-8")
        return raw

    def value(self) -> Any:
        tag = self.byte()
        if tag == ord("0"):
            return None
        if tag == ord("T"):
            return True
        if tag == ord("F"):
            return False
        if tag == ord("i"):
            return self.fixnum()
        if tag == ord("["):
            n = self.fixnum()
            return [self.value() for _ in range(n)]
        if tag == ord('"'):
            self.pos -= 1
            return self.string(False)
        if tag == ord("I"):
            return self.string(True)
        if tag == ord(":"):
            self.pos -= 1
            return self.symbol()
        raise MarshalError(f"unsupported Marshal tag 0x{tag:02x} at {self.pos - 1}")

    def finish(self) -> Any:
        value = self.value()
        if self.pos != len(self.data):
            raise MarshalError(f"trailing bytes: {len(self.data) - self.pos}")
        return value


def loads(data: bytes) -> Any:
    return _Decoder(data).finish()


def _self_test() -> None:
    sample = [1, "Main", b"binary\x00\xff", 42, -1, True, False, None]
    encoded = dumps(sample)
    decoded = loads(encoded)
    assert decoded == sample, decoded
    print("ruby_marshal self-test ok:", encoded[:16].hex())


if __name__ == "__main__":
    _self_test()
