"""Write the Display P3 portrait used by the print acceptance tests."""

from pathlib import Path
import struct
import sys
import zlib


def chunk(kind, data):
    contents = kind + data
    return struct.pack(">I", len(data)) + contents + struct.pack(">I", zlib.crc32(contents))


def main(path):
    width, height = 3072, 4096
    profile = Path(__file__).with_name("display-p3.icc").read_bytes()
    compressor = zlib.compressobj()
    rows = bytearray()
    for y in range(height):
        level = round(255 * y / (height - 1))
        rows.extend(compressor.compress(b"\0" + bytes((level, level, 255 - level)) * width))
    rows.extend(compressor.flush())
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
        + chunk(b"iCCP", b"Display P3\0\0" + zlib.compress(profile))
        + chunk(b"IDAT", rows)
        + chunk(b"IEND", b"")
    )


if __name__ == "__main__":
    main(Path(sys.argv[1]))
