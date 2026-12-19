"""Turns the preview's .ppm files into .png with the round screen's corners cut. No packages."""
import pathlib
import struct
import sys
import zlib

for src in pathlib.Path(sys.argv[1]).glob("*.ppm"):
    head, px = src.read_bytes().split(b" 255\n", 1)
    w, h = map(int, head.split()[1:3])
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        for x in range(w):
            inside = (2 * x + 1 - w) ** 2 + (2 * y + 1 - h) ** 2 <= w * w
            i = 3 * (y * w + x)
            rows += px[i:i + 3] + (b"\xff" if inside else b"\0")
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    src.with_suffix(".png").write_bytes(
        b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))
    src.unlink()
