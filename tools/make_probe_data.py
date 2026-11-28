"""Build one known removable-media test file and its header."""
from pathlib import Path
from hashlib import sha256
import sys

blob = bytes((i*i*3 + i*19 + (i>>4)) & 255 for i in range(4096))
crc = 0xffffffff
for b in blob:
    crc ^= b
    for _ in range(8):
        crc = (crc>>1) ^ (0x82f63b78 if crc & 1 else 0)
crc ^= 0xffffffff
Path(sys.argv[1]).write_bytes(blob)
Path(sys.argv[2]).write_text(
    f"enum {{ PROBE_DATA_SIZE = {len(blob)} }};\n"
    f"static const uint32_t fixture_crc = 0x{crc:08x}u;\n"
    "static const uint8_t fixture_sha[] = {"
    + ",".join(str(x) for x in sha256(blob).digest()) + "};\n"
)
