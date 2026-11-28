"""Synthetic loopback peripheral. This is the black-box side, not builder input."""
import random
import struct

WORDS = 8
PAGE = 4096


class Device:
    def __init__(self, backing, seed, delay=2, stall=False, mirror=False):
        r = random.Random(seed)
        self.input, self.output, self.command, self.status, self.decoy = r.sample(range(WORDS), 5)
        self.start, self.ack = r.sample(range(1, 5), 2)
        self.codes = r.sample(range(0x10, 0x100), 3)
        self.mem, self.delay, self.stall, self.mirror = backing, delay, stall, mirror
        self.events = []
        self.reset()

    def host_read(self, word):
        return struct.unpack_from("<I", self.mem, word * 4)[0]

    def host_write(self, word, value):
        struct.pack_into("<I", self.mem, word * 4, value)

    def reset(self):
        self.mem[:WORDS * 4] = b"\0" * (WORDS * 4)
        self.phase = self.left = self.value = 0
        self.host_write(self.status, self.codes[0])
        self.events.clear()

    def tick(self):
        # A write into this transport is shared RAM. Only model state advances
        # the protocol; writes to model-owned words have no command semantics.
        command = self.host_read(self.command)
        if command:
            self.host_write(self.command, 0)
            if self.phase == 0 and command == self.start:
                self.value = self.host_read(self.input)
                self.events.append(("start", self.value))
                self.phase, self.left = 1, self.delay
                self.host_write(self.decoy, self.value & 0xFF)
                self.host_write(self.status, self.codes[1])
                return
            if self.phase == 2 and command == self.ack:
                self.events.append(("ack", self.value))
                self.phase = 0
                self.host_write(self.status, self.codes[0])
                return
        if self.phase == 1 and not self.stall:
            self.left -= 1
            if self.left == 0:
                self.host_write(self.output, self.value)
                if self.mirror:
                    self.host_write(self.decoy, self.value)
                self.host_write(self.status, self.codes[2])
                self.phase = 2
                self.events.append(("complete", self.value))
