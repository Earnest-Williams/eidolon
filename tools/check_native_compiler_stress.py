#!/usr/bin/env python3
"""Grammar, optimizer and language-limit conformance for Eidolon's native Luau."""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from dataclasses import replace
import hashlib
import os
from pathlib import Path
import random
import time

from check_boot import firmware
from check_native_compiler_fuzz import Case, exercise, host_outputs
from check_trial import require


def grammar(rng, depth, names):
    """An expression and its independent bounded integer value."""
    if depth == 0:
        if names and rng.randrange(3) == 0:
            return rng.choice(names)
        n = rng.randrange(20)
        return rng.choice((str(n), hex(n), bin(n))), n
    left, a = grammar(rng, depth - 1, names)
    right, b = grammar(rng, depth - 1, names)
    op = rng.randrange(5)
    if op == 0:
        return f"({left}+{right})", a + b
    if op == 1:
        return f"({left}-{right})", a - b
    if op == 2:
        return f"({left}*{right})", a * b
    if op == 3:
        return f"(if {left}>0 then {right} else 0)", b if a > 0 else 0
    return f"({left}%({right}%17+1))", a % (b % 17 + 1)


def serial_corpus(rng, count):
    for i in range(count):
        a, b, c = (rng.randrange(100) for _ in range(3))
        expr, n = grammar(rng, rng.randrange(1, 3), [("x", a), ("y", b)])
        mode = i % 12
        if mode == 0:
            yield Case(f"local x,y={a},{b}; return {expr}", "ok", str(n))
        elif mode == 1:
            yield Case(f"local function f(x,y) return {expr} end; return f({a},{b})", "ok", str(n))
        elif mode == 2:
            yield Case(f"local function f(x,y,...) local z=...; return ({expr})+z end; return f({a},{b},{c})",
                       "ok", str(n + c))
        elif mode == 3:
            yield Case(f'local x,y={a},{b}; return `v={{{expr}}}`', "ok", "v=" + str(n))
        elif mode == 4:
            yield Case(f"local t={{{a},{b},{c}}}; local x,y=t[1],t[2]; t[1],t[3]=t[3],t[1]; return ({expr})+t[1]",
                       "ok", str(n + c))
        elif mode == 5:
            yield Case(f"local x,y={a},{b}; local function f() x+=y; return x end; f(); return f()", "ok", str(a + 2*b))
        elif mode == 6:
            yield Case(f"local n=0; repeat n+=1; if n<{a} then continue end; break until n>=100; return n",
                       "ok", str(max(1, a)))
        elif mode == 7:
            yield Case(f"local x,y={a},{b}; return ({expr}]","compile")
        elif mode == 8:
            yield Case(f"local function f(x: number, y: number return {expr} end","compile")
        elif mode == 9:
            yield Case(f"local function f() break end; return {a}","compile")
        elif mode == 10:
            yield Case(f"local x={a}; local t={{[x]=}}; return {b}","compile")
        else:
            yield Case(f'local s=[=[{a}]=]; assert(#s==0,"case-{b}-{c}")',"runtime")


def stored_corpus(rng):
    for i in range(48):
        x, y = rng.randrange(100), rng.randrange(100)
        terms = [grammar(rng, 2, [("x", x), ("y", y)]) for _ in range(rng.randrange(12, 65))]
        header = ("type Box<T> = {value: T}\n"
                  "local function box<T>(value: T): Box<T> return {value=value} end\n"
                  f"local x,y={x},{y}\nlocal total=0\n")
        body = "".join(f"do local t=box({e}); total+=t.value end\n" for e, _ in terms)
        src = header + body + f"return total -- résultat {i}\n"
        if i % 4 == 0:
            # Fail at distinct points deep in multiline input, after valid declarations.
            at = rng.randrange(len(terms))
            lines = body.splitlines(keepends=True)
            lines[at] = lines[at].replace("t.value end", "t. end", 1)
            yield Case(header + "".join(lines) + "return total\n", "compile")
        else:
            yield Case(src, "ok", str(sum(n for _, n in terms)))

    # Language limits. These are ordinary programs with known results, not
    # adversarial bytecode or instruction streams.
    for n in (32, 150, 400, 800, 900, 999, 1000, 1001):
        yield Case("return " + "(" * n + "42" + ")" * n,
                   "ok" if n < 999 else "compile", "42" if n < 999 else None)
    for n in (198, 199, 200, 201, 202):
        decl = "".join(f"local x{i}=input+{i}\n" for i in range(n))
        yield Case("local input=... or 1\n"+decl+"local total=0\n"+"".join(f"total+=x{i}\n" for i in range(n))+"return total", "ok" if n < 200 else "compile",
                   str(n*(n+1)//2) if n < 200 else None)
    for n in (252, 253, 254, 255, 256, 257):
        decl = ",".join(str(i) for i in range(n))
        # A fixed-argument call loads each argument into a VM register.
        yield Case(f"local function f(first,...) return first end\nreturn f({decl})",
                   "ok" if n <= 253 else "compile", "0" if n <= 253 else None)
    for size in (4095, 4096, 4097, 16384, 32768, 65535, 65536):
        tail = "\nreturn #s"
        data = "abcd" * (size // 4)
        overhead = len("local s=[==[]==]") + len(tail)
        payload = data[:size-overhead]
        src = "local s=[==[" + payload + "]==]" + tail
        require(len(src.encode()) == size, "stored byte count")
        yield Case(src, "ok", str(len(payload)))
    yield Case("--" + " " * 65519 + "\nreturn 'open", "compile")


def corpus(seed, count):
    rng = random.Random(seed)
    cases = list(serial_corpus(rng, count))
    stored = [replace(c, leaf=f"stress-{i:02}.luau") for i, c in enumerate(stored_corpus(rng))]
    # Interleave large compiles with small ones to test heap reuse and make
    # each storage operation count toward the correct input's budget.
    for i, c in enumerate(stored):
        cases.insert((i+1) * (count // len(stored)), c)
    require(all(len(c.src.encode()) <= (65536 if c.leaf else 255) for c in cases), "transport limit")
    return cases


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--machine", required=True)
    p.add_argument("--build-dir", type=Path, required=True)
    p.add_argument("--qemu", default=os.environ.get("QEMU", "qemu-system-x86_64"))
    p.add_argument("--seed", type=lambda x: int(x, 0), default=0x56c0de)
    p.add_argument("--cases", type=int, default=4096)
    args = p.parse_args()
    if not 76 <= args.cases <= 16000:
        p.error("--cases must be 76 through 16000")
    args.selector = "guest-native-source"
    args.disk_blocks = 768
    args.run_label = "compiler-stress"
    start = time.monotonic()
    cases = corpus(args.seed, args.cases)
    stored = [c for c in cases if c.leaf]
    counts = Counter(c.kind for c in stored)
    digest = hashlib.sha256("\0".join(c.src for c in cases).encode()).hexdigest()
    print(f"Stress corpus seed={args.seed:#x} sha256={digest}; {len(cases)-len(stored)} serial, "
          f"{len(stored)} stored ({counts['ok']} valid, {counts['compile']} invalid, "
          f"{sum(len(c.src.encode()) for c in stored)} stored bytes)", flush=True)
    wanted = host_outputs(args.build_dir/"host/luau-compiler-oracle", cases)
    code, variables = firmware()
    with ThreadPoolExecutor(max_workers=2) as pool:
        runs = [pool.submit(exercise,args,code,variables,w,cases,wanted) for w in (512,4096)]
        mismatches = sum(f.result() for f in runs)
    print(f"Stress run completed in {time.monotonic()-start:.2f} seconds", flush=True)
    if mismatches:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
