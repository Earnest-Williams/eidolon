#!/usr/bin/env python3
"""Run the bounded experiment and write a generated C driver plus evidence."""
import argparse
from dataclasses import asdict
import json
from pathlib import Path

from device import Device, PAGE, WORDS
from learner import infer, generate


class ScratchPort:
    words = WORDS
    opcodes = tuple(range(1, 5))

    def __init__(self, seed, stall=False, mirror=False):
        self.__device = Device(bytearray(PAGE), seed, stall=stall, mirror=mirror)
        self.budget = 4000

    def reset(self):
        self.__device.reset()

    def write(self, word, value):
        if not 0 <= word < self.words or not 0 <= value < 2**32:
            raise ValueError("outside writable scratch words")
        self.__device.host_write(word, value)

    def snapshot(self):
        return tuple(self.__device.host_read(i) for i in range(self.words))

    def step(self):
        if self.budget == 0:
            raise ValueError("experiment budget exhausted")
        self.budget -= 1
        self.__device.tick()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seed", type=int, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    recipe, counts = infer(ScratchPort(args.seed))
    result = dict(recipe=asdict(recipe), discovery_trials=counts[0],
                  discovery_hypotheses=counts[1], confirmation_trials=counts[2],
                  ack_trials=counts[3], seed=args.seed)
    args.output.write_text(generate(recipe))
    args.output.with_suffix(".json").write_text(json.dumps(result, sort_keys=True, indent=2) + "\n")
    print(json.dumps(result, sort_keys=True))


if __name__ == "__main__":
    main()
