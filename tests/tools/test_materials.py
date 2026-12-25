"""Run with python3 -I tests/tools/test_materials.py build/check/apps/oe-tool/oe-tool."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))


def fixture(path, width, row):
    header = struct.pack(">IIBBBBB", width, 1, 8, 6, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                     chunk(b"IDAT", zlib.compress(b"\x00" + row)) + chunk(b"IEND", b""))


def first_row(path):
    png = path.read_bytes()
    pos = 8
    compressed = b""
    while pos < len(png):
        size, kind = struct.unpack_from(">I4s", png, pos)
        if kind == b"IDAT":
            compressed += png[pos+8:pos+8+size]
        pos += size + 12
    data = zlib.decompress(compressed)
    row = bytearray(data[1:])
    for i in range(4, len(row)):
        if data[0] in (1, 4):
            row[i] = (row[i] + row[i-4]) % 256
        elif data[0] == 3:
            row[i] = (row[i] + row[i-4] // 2) % 256
    return row


def test(tool, folder):
    cmd = [tool, "material-pack", "--out", str(folder / "test")]
    normal, height = folder / "normal.png", folder / "height.png"
    fixture(normal, 1, bytes([66, 75, 255, 255]))
    fixture(height, 3, bytes([0]*4 + [255]*4 + [0]*4))
    surface = folder / "test.surface.png"
    response = folder / "test.response.png"
    subprocess.run(cmd + [normal, "0.5", "1", "0", "1", "0.5", "0.25"], check=True)
    assert first_row(surface) == bytes([66, 75, 128, 255])
    assert first_row(response) == bytes([0, 255, 128, 64])
    subprocess.run(cmd + ["2", height, "0", "1", "0", "0", "1"], check=True)
    pixels = first_row(surface)
    assert pixels[0] < 128 and pixels[4] == 128 and pixels[8] > 128
    assert pixels[2::4] == bytes([0, 255, 0])
    for invalid in ([normal, height, "0"], ["1", "0", "2"], ["1", "nan", "0"]):
        assert subprocess.run(cmd + invalid + ["0"]*4, capture_output=True).returncode != 0
    assert first_row(surface) == pixels


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as root:
        test(sys.argv[1], Path(root))
