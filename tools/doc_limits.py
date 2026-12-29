import argparse
import ast
from functools import lru_cache
import operator
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
NUM = re.compile(r"\b(0[xX][\da-fA-F]+|\d+)[uUlL]+\b")
COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)
ARITHMETIC = {
    ast.Add: operator.add, ast.Sub: operator.sub, ast.Mult: operator.mul,
    ast.LShift: operator.lshift, ast.RShift: operator.rshift,
}
FILES = {
    "launch": "guest/launch.h",
    "jobs": "guest/job_table.h",
    "runtime": "guest/runtime.h",
    "abi": "guest/guest_abi.h",
    "process": "guest/kernel_worker_start.inc",
    "pool": "src/core_pool.h",
    "ap": "guest/kernel_ap_execution.inc",
    "frames": "guest/frame_seed.h",
    "handoff": "src/handoff.h",
    "storage": "src/efs.h",
    "packages": "shell/eid_package_limits.h",
    "model": "guest/model_link.h",
    "wire": "guest/model_wire.h",
    "model_kernel": "guest/model_link.inc",
    "conversation": "guest/conversation.h",
    "conversation_store": "guest/conversation.inc",
}


class Limits:
    def __init__(self, root):
        self.root = root

    @lru_cache
    def source(self, path):
        return COMMENT.sub("", (self.root / path).read_text(encoding="utf-8"))

    def expression(self, family, node):
        if isinstance(node, ast.Constant) and type(node.value) is int:
            return node.value
        if isinstance(node, ast.Name):
            return self.constant(family, node.id)
        if isinstance(node, ast.BinOp) and type(node.op) in ARITHMETIC:
            return ARITHMETIC[type(node.op)](self.expression(family, node.left),
                                            self.expression(family, node.right))
        raise ValueError(f"unsupported C constant expression: {ast.unparse(node)}")

    @lru_cache
    def constant(self, family, name):
        path = FILES[family]
        source = self.source(path)
        macros = re.findall(rf"^\s*#define[ \t]+{name}[ \t]+([^\n]+)", source, re.M)
        enums = [value for body in re.findall(r"\benum\s*\{([^{}]*)\}", source)
                 for value in re.findall(rf"\b{name}\s*=\s*([^,]+)", body)]
        values = macros + enums
        if len(values) != 1:
            raise ValueError(f"{path}: expected one explicit definition of {name}, found {len(values)}")
        value = re.sub(r"\bUINT(?:32|64)_C\(([^()]+)\)", r"(\1)", values[0])
        node = ast.parse(NUM.sub(r"\1", value).strip(), mode="eval").body
        return self.expression(family, node)

    def setting(self, key, kind):
        path = "src/settings.c"
        values = re.findall(
            rf'\[{key}\]\s*=\s*\{{"[^"]+","[^"]+",SETTING_{kind},\s*(\d+),\s*(\d+),\s*(\d+),',
            self.source(path),
        )
        if len(values) != 1:
            raise ValueError(f"{path}: could not resolve {key}")
        return tuple(map(int, values[0]))


def size(n):
    for factor, unit in ((1024**3, "GiB"), (1024**2, "MiB"), (1024, "KiB")):
        if n and n % factor == 0:
            return f"{n // factor:,} {unit}"
    return f"{n:,} bytes"


def milliseconds(ns):
    return f"{ns // 10**6:,} ms" if ns % 10**6 == 0 else f"{ns:,} ns"


def rows(limits):
    get = limits.constant

    def numbers(family, labels):
        return [(label, f"{get(family, name):,}") for label, name in labels]

    def sizes(family, labels):
        return [(label, size(get(family, name))) for label, name in labels]

    default_wait, min_wait, max_wait = limits.setting("SET_MODEL_WAIT_SECONDS", "UINT")
    interrupts = limits.setting("SET_STORAGE_INTERRUPTS", "BOOL")[0]
    if interrupts not in (0, 1):
        raise ValueError("storage.interrupts has an invalid Boolean fallback")
    launch = numbers("launch", [
        ("Arguments, including `argv[0]`", "GU_ARG_COUNT_MAX"),
        ("Bytes per argument", "GU_ARG_BYTES_MAX"),
        ("Total argument bytes", "GU_ARG_TOTAL_MAX"),
        ("Startup capability table slots", "GU_LAUNCH_CAPS_MAX"),
        ("Direct file grants per launch", "GU_LAUNCH_FILES_MAX"),
        ("Directory grants per launch", "GU_LAUNCH_DIRS_MAX"),
        ("Simultaneously open files from a directory grant", "GU_LAUNCH_OPEN_MAX"),
        ("Proposed file edits per launch", "GU_LAUNCH_WRITES_MAX"),
    ])
    launch += sizes("launch", [
        ("Factory default anonymous budget", "GU_LAUNCH_MEMORY_DEFAULT"),
        ("Architectural maximum anonymous budget", "GU_LAUNCH_MEMORY_MAX"),
        ("Resident console output per period", "GU_RESIDENT_OUTPUT_PER_PERIOD"),
    ])
    launch += [(label, f"{get('launch', name):,} ms") for label, name in (
        ("Factory default finite deadline", "GU_LAUNCH_TIME_DEFAULT_MS"),
        ("Factory maximum finite deadline", "GU_LAUNCH_TIME_FACTORY_MAX_MS"),
        ("Default resident CPU allowance per period", "GU_RESIDENT_CPU_DEFAULT_MS"),
        ("Maximum resident CPU allowance per period", "GU_RESIDENT_CPU_MAX_MS"),
    )]
    launch += numbers("launch", [("Resident kernel entries per period", "GU_RESIDENT_CALLS_PER_PERIOD")])
    calls, calls_min, calls_max = limits.setting("SET_LAUNCH_CALLS_PER_PERIOD", "UINT")
    draft, draft_min, draft_max = limits.setting("SET_LAUNCH_DRAFT_BYTES", "UINT")
    output, output_min, output_max = limits.setting("SET_LAUNCH_OUTPUT_PER_PERIOD", "UINT")
    launch += [
        ("Launch calls per period (`launch.calls_per_period`)",
         f"{calls:,} (setting, {calls_min:,} to {calls_max:,})"),
        ("Foreground draft bytes (`launch.draft_bytes`)",
         f"{size(draft)} (setting, {size(draft_min)} to {size(draft_max)})"),
        ("Launch console output per period (`launch.output_per_period`)",
         f"{size(output)} (setting, {size(output_min)} to {size(output_max)})"),
    ]
    launch += numbers("jobs", [("Kept job records per volume", "GU_KEPT_JOBS")])
    launch += [
        ("Accounting period", milliseconds(get("pool", "CP_PERIOD_NS"))),
        ("Anonymous address range", f"`[0x{get('runtime', 'GU_ANON_LOW'):x}, 0x{get('runtime', 'GU_RT_WINDOW_END'):x})`"),
        ("Maximum admitted ELF file size", size(get("runtime", "GU_RT_STATIC_ELF_FILE_MAX"))),
        ("Maximum file-backed image pages", f"{get('runtime', 'GU_RT_IMAGE_MAX') // 4096:,}"),
    ]
    runtime = numbers("process", [
        ("Child entries per launch tree", "PROCESS_TREE_CHILDREN"),
        ("Child entries machine-wide", "PROCESS_CHILDREN"),
        ("Background roots", "DETACHED_ROOTS"),
    ]) + numbers("abi", [("Extra threads per sandbox", "GU_EXTRA_THREADS")])
    runtime += numbers("handoff", [("Logical processor slots, including the boot processor", "EIDOLON_APIC_LIMIT")])
    runtime += numbers("frames", [("Reserved recovery frames", "FRAME_SEED_RECOVERY_FRAMES")])
    runtime += sizes("runtime", [
        ("Embedded Luau VM arena", "GU_NATIVE_VM_BYTES"),
        ("Embedded Luau compiler arena", "GU_NATIVE_CC_BYTES"),
    ])
    runtime += [("Unacknowledged AP slice timeout", milliseconds(get("ap", "AP_LEASE_TIMEOUT_NS")))]
    storage = sizes("storage", [("Filesystem block", "EFS_BLOCK"),
                                 ("Path field, including terminator", "EFS_PATH"),
                                 ("Maximum streamed object", "EFS_STREAM_MAX")])
    storage += numbers("storage", [
        ("Entries per root", "EFS_ENTRIES"), ("Extent records", "EFS_EXTENTS"),
        ("Dirty RAM draft pages", "EFS_RAM_PAGES"),
        ("Further draft pages kept for the publication receipt", "EFS_RESERVED_PAGES"),
        ("Archived boot pins", "EFS_PIN_COUNT"),
        ("Open file leases", "EFS_FILE_LEASES"), ("Shared leased extent records", "EFS_LEASE_EXTENTS"),
    ])
    storage += [("Default NVMe completion mode", "MSI-X interrupt" if interrupts else "Polling")]
    packages = numbers("packages", [
        ("Maximum package label bytes", "PK_LABEL"), ("Maximum file name bytes", "PK_FILE"),
        ("Files per package", "PK_FILES"), ("Dependencies per package", "PK_DEPS"),
        ("Package views per worker", "PK_VIEWS"), ("Active packages", "PK_ACTIVE"),
    ]) + sizes("packages", [("Per-file source", "PK_SOURCE"), ("Combined package source", "PK_TOTAL")])
    model = sizes("model", [("Packed request", "GU_MODEL_PROMPT_MAX"), ("Text reply", "GU_MODEL_REPLY_MAX")])
    model += numbers("wire", [("Messages per request", "MW_MAX_MESSAGES")])
    model += numbers("model_kernel", [("Requests per finite launch", "MODEL_REQUESTS")])
    model += [
        ("Default guest wait for one reply", f"{default_wait:,} s"),
        ("Guest setting range", f"{min_wait:,}–{max_wait:,} s"),
        ("Maximum per-launch wait override", f"{get('model', 'GU_MODEL_WAIT_MAX_SECONDS'):,} s"),
    ]
    conversation = sizes("conversation", [
        ("Conversation name", "GU_CONVERSATION_NAME_MAX"), ("Record payload", "GU_CONVERSATION_TEXT_MAX"),
    ]) + sizes("conversation_store", [("Shared store including metadata", "CONVERSATION_BYTES")])
    conversation += numbers("conversation_store", [
        ("Conversations", "CONVERSATION_COUNT"), ("Records including conversation creation", "CONVERSATION_RECORDS"),
    ])
    return {
        "launch": ("docs/native-launch-contract.md", launch),
        "runtime": ("docs/current-runtime.md", runtime),
        "storage": ("docs/current-storage.md", storage),
        "packages": ("docs/current-storage.md", packages),
        "model": ("docs/host-model-capability.md", model),
        "conversation": ("docs/conversation.md", conversation),
    }


def generate(root, check):
    updates = {}
    for name, (relative, table) in rows(Limits(root)).items():
        path = root / relative
        prior = updates[path] if path in updates else path.read_text(encoding="utf-8")
        start = f"<!-- BEGIN GENERATED LIMITS: {name} -->"
        end = f"<!-- END GENERATED LIMITS: {name} -->"
        if prior.count(start) != 1 or prior.count(end) != 1 or prior.index(start) > prior.index(end):
            raise ValueError(f"{relative}: expected one ordered pair of {name} markers")
        header, body = prior.split(start)
        _, footer = body.split(end)
        content = "\n".join(f"| {label} | {value} |" for label, value in table)
        updates[path] = f"{header}{start}\n\n| Limit | Value |\n| --- | --- |\n{content}\n\n{end}{footer}"

    stale = [p for p, expected in updates.items() if p.read_text(encoding="utf-8") != expected]
    if check and stale:
        names = ", ".join(str(p.relative_to(root)) for p in stale)
        raise SystemExit(f"Stale generated limits: {names}. Run python3 tools/doc_limits.py.")
    for path in stale:
        path.write_text(updates[path], encoding="utf-8")
    print(f"{'Checked' if check else 'Generated'} six limits tables in {len(updates)} documents.")


def main():
    parser = argparse.ArgumentParser(description="Generate status tables from Eidolon's implementation limits.")
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    try:
        generate(args.root.resolve(), args.check)
    except (OSError, ValueError, SyntaxError, RecursionError) as error:
        raise SystemExit(str(error)) from error


if __name__ == "__main__":
    main()
