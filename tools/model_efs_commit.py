#!/usr/bin/env python3
"""Bounded durability specification, independent of the C reader/writer."""

from itertools import product

# Two older complete roots S0 -> M0 -> A and S1 -> M1 -> B. The new
# generation overwrites S0/M0 in their bank, but its data C,D must be free.
initial = dict(s0=0, s1=1, m0=0, m1=1, a="A", b="B", c=None, d=None)
prepare = [("c", "C"), ("d", "D"), ("m0", 2)]
publish = [("s0", 2)]
torn = "!torn!"


def replay(disk):
    complete = []
    for gen, bank in ((0, 0), (1, 1), (2, 0)):
        if disk[f"s{bank}"] == disk[f"m{bank}"] == gen:
            complete.append(gen)
    chosen = max(complete)
    contents = {0: ("a", "A"), 1: ("b", "B"), 2: ("c", "C")}[chosen]
    assert disk[contents[0]] == contents[1], (disk, chosen)
    if chosen == 2:
        assert disk["d"] == "D", disk
    return chosen


def states(disk, writes):
    for choices in product(range(3), repeat=len(writes)):
        new = dict(disk)
        for k, (at, value) in zip(choices, writes):
            if k:
                new[at] = value if k == 1 else torn
        yield new


def run():
    assert not ({a for a, _ in prepare} & {"a", "b"})
    cases = 0
    for i in range(len(prepare)+1):
        for disk in states(initial, prepare[:i]):
            assert replay(disk) == 1
            cases += 1
    prepared = dict(initial, **dict(prepare))  # a successful first flush
    for disk in states(prepared, publish):
        g = replay(disk)
        assert g == (2 if disk["s0"] == 2 else 1)
        cases += 1
    assert replay(dict(prepared, **dict(publish))) == 2  # final flush success
    cases += 1
    # Removing the first fence must produce a concrete invalid schedule.
    counterexamples = 0
    for disk in states(initial, prepare+publish):
        try:
            replay(disk)
        except AssertionError:
            counterexamples += 1
    assert counterexamples
    print(f"commit model: {cases} crash/flush outcomes valid; "
          f"omitting first fence produces {counterexamples} counterexamples")


if __name__ == "__main__":
    run()
