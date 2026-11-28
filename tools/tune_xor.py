"""Model-free candidate emitter and conservative selection for the bounded XOR fixture."""
from pathlib import Path
import re

from assemble_catalog import make, store
from check_cpu import PROFILE, record
from build_plan import extract

IDENTITY = rb"^EIDOLON_TUNE_CPU ([0-9a-f]{72})\r?$"
SHAPES = {"short": {"bytes": 23, "batch": 512, "alignment_offset": 1}, "bulk": {"bytes": 8191, "batch": 16, "alignment_offset": 1}}
BASELINE = (1, 1)
MAX_CANDIDATES = 5


def observed(log):
    extract(log)  # Require a completed single guest boot, not a free-form CPU string.
    cpu = record(PROFILE, log)
    signature = record(IDENTITY, log)
    if signature.start() < cpu.end():
        raise ValueError("CPU signature order")
    leaf, xsave, avx, avx2, state, _ = (int(v, 16) for v in cpu.groups())
    return signature[1].decode() + f":{state:08x}", bool(leaf >= 13 and xsave and avx and avx2 and state & 6 == 6)


def candidates(has_avx2):
    for width in (1, 8, 32):
        if width == 32 and not has_avx2:
            continue
        for unroll in ((1,) if width == 1 else (1, 4)):
            yield width, unroll


def label(params):
    return "w%02du%d" % params


def emit(params):
    if params not in set(candidates(True)):
        raise ValueError("outside the finite audited generation grammar")
    width, unroll = params
    chunk = width * unroll
    code = [".text", ".globl generated_xor", ".p2align 4", "generated_xor:"]
    # Microsoft x64 ABI: RCX=dst, RDX=left, R8=right, R9=remaining.
    if width != 1:
        code += [f"    cmpq ${chunk}, %r9", "    jb .Ltail", ".Lchunk:"]
        for offset in range(0, chunk, width):
            if width == 32:
                code += [f"    vmovdqu {offset}(%rdx), %ymm0",
                         f"    vpxor {offset}(%r8), %ymm0, %ymm0",
                         f"    vmovdqu %ymm0, {offset}(%rcx)"]
            else:
                code += [f"    movq {offset}(%rdx), %r10",
                         f"    xorq {offset}(%r8), %r10",
                         f"    movq %r10, {offset}(%rcx)"]
        code += [f"    addq ${chunk}, %{r}" for r in ("rcx", "rdx", "r8")]
        code += [f"    subq ${chunk}, %r9", f"    cmpq ${chunk}, %r9", "    jae .Lchunk"]
        if width == 32:
            code += ["    vzeroupper"]
    code += [".Ltail:", "    testq %r9, %r9", "    jz .Ldone", ".Lbyte:",
             "    movb (%rdx), %r10b", "    xorb (%r8), %r10b", "    movb %r10b, (%rcx)",
             "    incq %r8", "    incq %rdx", "    incq %rcx", "    decq %r9", "    jnz .Lbyte",
             ".Ldone:", "    retq"]
    return ("\n".join(code) + "\n").encode("ascii")


def assemble(root: Path, params):
    out = root / label(params)
    store(out / "generated_xor.S", emit(params))
    store(out / "tune_config.h",
          f'#define TUNE_AVX2 {int(params[0] == 32)}\n#define TUNE_ID "{label(params)}"\n'.encode())
    return make(out, "tune")


def choose(samples, expected_batches=8192, max_search_ticks=1 << 39):
    """Only prefer a measured win with separated ranges and >=5% savings.
    Amortization is for target measurement effort, not host compilation.
    """
    baseline = label(BASELINE)
    allowed = {label(params) for params in candidates(True)}
    if (baseline not in samples or len(samples) > MAX_CANDIDATES or not set(samples) <= allowed or
            any(len(s) != 5 or any(type(v) is not int or not 0 < v < (1 << 40) for v in s)
                for s in samples.values())):
        raise ValueError("invalid measurement set")
    cost = sum(sum(ticks) for ticks in samples.values())
    if cost > max_search_ticks:
        return baseline, "budget"
    best_base = min(samples[baseline])
    winners = [name for name, ticks in samples.items() if name != baseline
               and max(ticks)*100 <= best_base*95]
    if not winners:
        return baseline, "no-clear-win"
    name = min(winners, key=lambda k: (max(samples[k]), k))
    if (best_base - max(samples[name])) * expected_batches < cost:
        return baseline, "no-payback"
    return name, "measured-win"


def cache_path(root, shape):
    if shape not in SHAPES:
        raise ValueError("unknown workload")
    return root / (shape + ".json")
