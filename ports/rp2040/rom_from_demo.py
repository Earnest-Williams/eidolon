"""Extract the known RP2040 B1 bootrom fixture from Wokwi's bootrom.ts."""
from hashlib import sha256
from pathlib import Path
import re
from struct import pack
import sys

source = Path(sys.argv[1]).read_text()
words = source.split("export const bootromB1 = new Uint32Array([", 1)[1].split("]);", 1)[0]
rom = b"".join(pack("<I", int(word, 16)) for word in re.findall(r"0x[0-9a-fA-F]+", words))
known_digest = "90b31e108faedfa6bbcfcc33ba05dac61e645108cfbbdc385f8dafc71fde44ae"
if len(rom) != 16384 or sha256(rom).hexdigest() != known_digest:
    raise SystemExit("not the expected B1 ROM")
Path(sys.argv[2]).write_bytes(rom)
