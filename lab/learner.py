"""Constrained protocol inference for a user-owned synthetic scratch device."""
from dataclasses import asdict, dataclass
import hashlib
import json
import itertools


# This broker contract is deliberately tiny. The learner is not given the
# register layout, opcode assignments, or a direct handle to the model.
@dataclass(frozen=True)
class Recipe:
    input: int
    output: int
    command: int
    status: int
    start: int
    ack: int
    idle: int
    ready: int


def infer(port):
    first = 0x3B19A7E2
    vectors = (0xB0DC3179, 0x4DE83A61, 0xACE62912)
    hypotheses = []
    screens = confirmations = ack_trials = 0

    def sample(src, trigger, opcode, value):
        port.reset()
        idle = port.snapshot()
        port.write(src, value)
        port.write(trigger, opcode)
        before = port.snapshot()
        port.step()
        busy = port.snapshot()
        for _ in range(7):
            port.step()
        return idle, before, busy, port.snapshot()

    # Pass 1: look for an output that changed only after the operation and
    # a second word that follows an idle→busy→ready progression.
    for src, trigger in itertools.permutations(range(port.words), 2):
        for opcode in port.opcodes:
            screens += 1
            idle, before, busy, after = sample(src, trigger, opcode, first)
            for out, status in itertools.permutations(range(port.words), 2):
                if len({src, trigger, out, status}) != 4:
                    continue
                if after[out] == first and busy[out] != first and before[out] != first:
                    if len({idle[status], busy[status], after[status]}) == 3 and before[status] == idle[status]:
                        hypotheses.append((src, out, trigger, status, opcode, idle[status], busy[status], after[status]))

    # Pass 2: corroborate with different data; a matching constant or a
    # masked/mirrored value is not sufficient.
    confirmed = []
    for h in hypotheses:
        src, out, trigger, status, opcode, idle, busy, ready = h
        for value in vectors:
            confirmations += 1
            a, b, c, d = sample(src, trigger, opcode, value)
            if (a[status], b[status], c[status], d[status]) != (idle, idle, busy, ready) or d[out] != value:
                break
        else:
            confirmed.append(h)

    # Pass 3: learn how to retire the operation. Prove a second request
    # on the same device without using the experiment-reset primitive.
    recipes = []
    for src, out, trigger, status, opcode, idle, busy, ready in confirmed:
        for ack in port.opcodes:
            ack_trials += 1
            sample(src, trigger, opcode, vectors[0])
            port.write(trigger, ack)
            port.step()
            if port.snapshot()[status] != idle:
                continue
            port.write(src, vectors[1])
            port.write(trigger, opcode)
            port.step()
            if port.snapshot()[status] != busy:
                continue
            for _ in range(7):
                port.step()
            live = port.snapshot()
            if live[status] == ready and live[out] == vectors[1]:
                recipes.append(Recipe(src, out, trigger, status, opcode, ack, idle, ready))
    if len(recipes) != 1:
        raise ValueError(f"refusing synthesis: {len(recipes)} independently plausible recipes")
    return recipes[0], (screens, len(hypotheses), confirmations, ack_trials)


def generate(recipe):
    digest = hashlib.sha256(json.dumps(asdict(recipe), sort_keys=True, separators=(",", ":")).encode()).hexdigest()
    return f"""/* Generated from bounded loopback observations, not from a register map. */
#include "driver_lab.h"

const char *lab_recipe_id(void) {{ return "{digest}"; }}

int lab_roundtrip(volatile uint32_t *regs, uint32_t input, uint32_t *output) {{
    if (!lab_wait(regs + {recipe.status}, {recipe.idle})) return 0;
    regs[{recipe.input}] = input;
    regs[{recipe.command}] = {recipe.start};
    if (!lab_wait(regs + {recipe.status}, {recipe.ready})) return 0;
    *output = regs[{recipe.output}];
    regs[{recipe.command}] = {recipe.ack};
    return lab_wait(regs + {recipe.status}, {recipe.idle});
}}
"""
