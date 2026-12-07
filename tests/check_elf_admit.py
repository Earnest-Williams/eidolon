import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile


BASE = 0x60000000
PAGE = 4096
MAX_FILE = 4 * 1024 * 1024
EHDR = struct.Struct("<16sHHIQQQIHHHHHH")
PHDR = struct.Struct("<IIQQQQQQ")
PT_LOAD = 1
PT_GNU_STACK = 0x6474E551
R, RX, RW, RWX = 4, 5, 6, 7

ENTRY = BASE + PAGE
DATA = BASE + 2 * PAGE
STACK = 3
ADMIT = "admit entry=0x60001000 phdr=0x60000040 load_segments=3 static_pages=0 mapped_pages=3\n"
# Zero-filled statics may run past the 4 MiB image window to the end of the
# program range; they are counted apart from the pages that hold file bytes.
RANGE_END = 0x80000000
STATICS = 200 * 1024 * 1024
ADMIT_STATICS = ("admit entry=0x60001000 phdr=0x60000040 load_segments=3 "
                 f"static_pages={STATICS // PAGE - 1} mapped_pages=3\n")
REFUSE = "refuse: invalid stored ELF\n"


def load(flags, offset, file_size, memory_size):
    address = BASE + offset
    return (PT_LOAD, flags, offset, address, address, file_size, memory_size, PAGE)


def fixtures():
    code = bytes.fromhex("31c0c3")
    initial_data = b"\x2a"
    program_headers = (
        load(R, 0, EHDR.size + 4 * PHDR.size, EHDR.size + 4 * PHDR.size),
        load(RX, PAGE, len(code), len(code)),
        load(RW, 2 * PAGE, len(initial_data), 16),
        (PT_GNU_STACK, RW, 0, 0, 0, 0, 0, 0),
    )
    header = EHDR.pack(
        b"\x7fELF\x02\x01\x01" + bytes(9),
        2, 62, 1, ENTRY, EHDR.size, 0, 0, EHDR.size, PHDR.size, 4, 0, 0, 0,
    )
    image = bytearray(3 * PAGE)
    image[:EHDR.size] = header
    for index, phdr in enumerate(program_headers):
        PHDR.pack_into(image, EHDR.size + index * PHDR.size, *phdr)
    image[PAGE:PAGE + len(code)] = code
    image[2 * PAGE:2 * PAGE + len(initial_data)] = initial_data

    def change(fmt, field_offset, value):
        mutant = bytearray(image)
        assert struct.unpack_from(fmt, mutant, field_offset)[0] != value
        struct.pack_into(fmt, mutant, field_offset, value)
        return bytes(mutant)

    def phdr_offset(segment, field_offset):
        return EHDR.size + segment * PHDR.size + field_offset

    return {
        "conforming": bytes(image),
        "writable-text": change("<I", phdr_offset(1, 4), RWX),
        "writable-headers": change("<I", phdr_offset(0, 4), RW),
        "missing-stack": change("<H", 56, 3),
        "executable-stack": change("<I", phdr_offset(STACK, 4), RWX),
        "dynamic": change("<H", 16, 3),
        "large-align": change("<Q", phdr_offset(0, 48), 2 * 1024 * 1024),
        "linux-osabi": change("<B", 7, 3),
        "nonzero-flags": change("<I", 48, 1),
        "data-entry": change("<Q", 24, DATA),
        "below-window": change("<Q", phdr_offset(2, 16), BASE - PAGE),
        "large-statics": change("<Q", phdr_offset(2, 40), STATICS),
        "statics-past-range": change("<Q", phdr_offset(2, 40), RANGE_END - DATA + 1),
    }


def run(tool, *args):
    return subprocess.run(
        [str(tool), *args], capture_output=True, text=True, timeout=5,
    )


def expect(tool, path, status, stdout, stderr):
    result = run(tool, str(path))
    actual = (result.returncode, result.stdout, result.stderr)
    expected = (status, stdout, stderr)
    if actual != expected:
        raise AssertionError(f"{path.name}: expected {expected!r}; got {actual!r}")


def check_fixtures(tool, directory):
    directory.mkdir(parents=True, exist_ok=True)
    corpus = fixtures()
    for name, blob in corpus.items():
        path = directory / f"{name}.elf"
        path.write_bytes(blob)
        if name == "conforming":
            expect(tool, path, 0, ADMIT, "")
        elif name == "large-statics":
            expect(tool, path, 0, ADMIT_STATICS, "")
        else:
            expect(tool, path, 1, "", REFUSE)
    print(f"elf-admit: 2 admitted, {len(corpus) - 2} layout refusals verified")


def check_cli(tool, directory):
    path = directory / "boundary.elf"
    path.write_bytes(fixtures()["conforming"][:EHDR.size + PHDR.size])
    expect(tool, path, 1, "", REFUSE)
    path.write_bytes(fixtures()["conforming"])
    with path.open("r+b") as output:
        output.truncate(MAX_FILE)
    expect(tool, path, 0, ADMIT, "")
    with path.open("r+b") as output:
        output.truncate(MAX_FILE + 1)
    expect(tool, path, 1, "", REFUSE)

    for path in (directory / "missing.elf", directory, directory / "fifo"):
        if path.name == "fifo":
            os.mkfifo(path)
        message = f"elf-admit: cannot read a stable regular file: {path}\n"
        expect(tool, path, 2, "", message)
    usage = "usage: elf-admit FILE\n"
    for args in ((), ("x", "y")):
        result = run(tool, *args)
        if (result.returncode, result.stdout, result.stderr) != (2, "", usage):
            raise AssertionError(f"wrong usage result: {result!r}")
    print("elf-admit: file-size boundaries and CLI errors verified")


def main():
    parser = argparse.ArgumentParser(description="Check stored-ELF admission")
    parser.add_argument("elf_admit", type=Path)
    parser.add_argument("--fixture-dir", type=Path)
    args = parser.parse_args()
    tool = args.elf_admit.resolve(strict=True)
    with tempfile.TemporaryDirectory() as work:
        directory = Path(work)
        check_fixtures(tool, args.fixture_dir or directory)
        check_cli(tool, directory)


if __name__ == "__main__":
    main()
