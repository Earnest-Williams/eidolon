"""Headless mGBA integration test using the libretro ABI, no Nintendo BIOS."""
from ctypes import (CDLL, CFUNCTYPE, POINTER, Structure, byref, c_bool, c_char_p,
                    c_int16, c_size_t, c_uint, c_uint8, c_void_p, cast, string_at)
from hashlib import sha256
from pathlib import Path
from struct import pack, unpack_from
import sys
import zlib

ENV = CFUNCTYPE(c_bool, c_uint, c_void_p)
VIDEO = CFUNCTYPE(None, c_void_p, c_uint, c_uint, c_size_t)
POLL = CFUNCTYPE(None)
INPUT = CFUNCTYPE(c_int16, c_uint, c_uint, c_uint, c_uint)
AUDIO = CFUNCTYPE(None, c_int16, c_int16)
BATCH = CFUNCTYPE(c_size_t, c_void_p, c_size_t)


class Game(Structure):
    _fields_ = [("path", c_char_p), ("data", c_void_p), ("size", c_size_t), ("meta", c_char_p)]


class System(Structure):
    _fields_ = [("name", c_char_p), ("version", c_char_p), ("extensions", c_char_p),
                ("need_fullpath", c_bool), ("block_extract", c_bool)]


def check_header(rom):
    if not (192 < len(rom) <= 32 * 1024 * 1024 and len(rom) & (len(rom) - 1) == 0):
        raise ValueError("invalid padded size")
    if unpack_from("<I", rom)[0] != 0xea00002e:
        raise ValueError("not an ARM B to cartridge startup")
    if sha256(rom[4:160]).hexdigest() != "08a0153cfd6b0ea54b938f7d209933fa849da0d56f5a34c481060c9ff2fad818":
        raise ValueError("invalid logo field")
    if rom[0xb2] != 0x96 or ((sum(rom[0xa0:0xbe]) + 0x19) & 255):
        raise ValueError("invalid fixed byte or complement")


class Mgba:
    def __init__(self, path):
        self.lib = CDLL(path)
        self.fmt = 0
        self.raw = None
        self.size = None
        self.pitch = None
        self.key = 0
        self.callbacks = (ENV(self.environment), VIDEO(self.video), POLL(lambda: None),
                          INPUT(self.input), AUDIO(lambda _a, _b: None), BATCH(lambda _a, n: n))
        for name, cb in zip(("environment", "video_refresh", "input_poll", "input_state",
                             "audio_sample", "audio_sample_batch"), self.callbacks):
            setter = getattr(self.lib, "retro_set_" + name)
            setter.argtypes = (type(cb),)
            setter.restype = None
            setter(cb)
        self.lib.retro_get_system_info.argtypes = (POINTER(System),)
        self.lib.retro_get_system_info.restype = None
        self.lib.retro_load_game.argtypes = (POINTER(Game),)
        self.lib.retro_load_game.restype = c_bool
        for name in ("retro_init", "retro_deinit", "retro_unload_game", "retro_run"):
            getattr(self.lib, name).restype = None

    def environment(self, cmd, data):
        if cmd == 10:  # RETRO_ENVIRONMENT_SET_PIXEL_FORMAT
            self.fmt = cast(data, POINTER(c_uint))[0]
            return self.fmt in (0, 1, 2)
        # No system directory or BIOS file, no save directory, no core options.
        return False

    def input(self, port, device, index, button):
        return int(port == 0 and device == 1 and index == 0 and button == 8 and self.key)

    def video(self, data, w, h, pitch):
        if data and (w, h) == (240, 160):
            self.raw = string_at(data, pitch * h)
            self.pitch = pitch
            self.size = (w, h)

    def start(self, rom):
        self.raw, self.key = None, 0
        # Keep backing bytes alive for the lifetime of this loaded ROM.
        self.buffer = (c_uint8 * len(rom)).from_buffer_copy(rom)
        game = Game(b"eidolon-agb.gba", cast(self.buffer, c_void_p), len(rom), None)
        assert self.lib.retro_load_game(byref(game)), "mGBA refused cartridge"

    def frame(self, n):
        for _ in range(n):
            self.lib.retro_run()
        assert self.size == (240, 160) and self.raw is not None
        raw, rgb = self.raw, bytearray(240 * 160 * 3)
        for y in range(160):
            for x in range(240):
                i = 3 * (y * 240 + x)
                if self.fmt == 1:  # XRGB8888
                    j = y * self.pitch + x * 4
                    rgb[i:i+3] = raw[j:j+3][::-1]
                else:
                    j = y * self.pitch + x * 2
                    c = raw[j] | raw[j+1] << 8
                    h, mask = (11, 63) if self.fmt == 2 else (10, 31)
                    rgb[i:i+3] = bytes(((c >> h & 31) * 255 // 31,
                                         (c >> 5 & mask) * 255 // mask, (c & 31) * 255 // 31))
        return bytes(rgb)


def png(path, rgb):
    def chunk(tag, data):
        return pack(">I", len(data)) + tag + data + pack(">I", zlib.crc32(tag + data))
    scanlines = b"".join(b"\0" + rgb[i:i+720] for i in range(0, len(rgb), 720))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", pack(">2I5B", 240, 160, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(scanlines)) + chunk(b"IEND", b""))


def sample(frame, x, y):
    i = 3 * (240 * y + x)
    return frame[i:i+3]


def is_green(rgb):
    return rgb[1] >= 220 and rgb[0] < 100 and rgb[2] > 125


def is_red(rgb):
    return rgb[0] >= 220 and rgb[1] < 120 and rgb[2] < 150


if __name__ == "__main__":
    core, path, out = sys.argv[1:]
    out = Path(out)
    rom = Path(path).read_bytes()
    check_header(rom)
    for at in (4, 0xbd):
        damaged = bytearray(rom)
        damaged[at] ^= 1
        try:
            check_header(damaged)
        except ValueError:
            pass
        else:
            raise AssertionError("bad header accepted")
    c = Mgba(core)
    info = System()
    c.lib.retro_get_system_info(byref(info))
    assert info.name == b"mGBA" and not info.need_fullpath
    print(f"{info.name.decode()} {info.version.decode()} libretro, built-in BIOS substitute")
    c.lib.retro_init()
    try:
        c.start(rom)
        c.key = 1
        cold_held = c.frame(180)
        assert is_green(sample(cold_held, 0, 0))
        assert all(is_green(sample(cold_held, 176, y)) for y in (66, 82, 98)), "missing self-test results"
        c.key = 0
        boot = c.frame(3)
        assert boot == cold_held, "boot-held A should not acknowledge keypad"
        png(out / "boot.png", boot)
        c.key = 1
        a = c.frame(6)
        assert a[:143 * 720] == boot[:143 * 720] and a[143 * 720:] != boot[143 * 720:]
        assert any(is_green(sample(a, x, y)) for y in range(144, 151) for x in range(14, 120))
        png(out / "keypad.png", a)
        print("cartridge boot: CPU ARM/Thumb, IWRAM/EWRAM and shared SHA-256 rows all PASS")
        print("keypad: boot-held A ignored; release and new press updated LCD")
        c.lib.retro_unload_game()

        abc_digest = sha256(b"abc").digest()
        assert rom.count(abc_digest) == 1
        c.start(rom.replace(abc_digest, bytes(b ^ 1 for b in abc_digest)))
        fail = c.frame(120)
        assert is_red(sample(fail, 0, 0)) and is_red(sample(fail, 176, 98)), (sample(fail, 0, 0), sample(fail, 176, 98))
        assert all(is_green(sample(fail, 176, y)) for y in (66, 82))
        c.key = 1
        assert c.frame(6) == fail, "failed seed should not service keypad"
        png(out / "hash-fail.png", fail)
        print("mutated hash oracle: hash row FAIL, boot refused and keypad ignored")
        c.lib.retro_unload_game()
    finally:
        c.lib.retro_deinit()
