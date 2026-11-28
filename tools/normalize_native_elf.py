#!/usr/bin/env python3
"""Normalize only a verified static x86-64 ELF produced by the guest linker."""
import re
import subprocess
import sys

elf=sys.argv[1]
headers=subprocess.check_output(["readelf","-lW",elf],text=True)
symbols=subprocess.check_output(["readelf","-sW",elf],text=True)
relocs=subprocess.check_output(["readelf","-rW",elf],text=True)
if (re.search(r"\b(INTERP|DYNAMIC|TLS|RWE)\b",headers) or
        re.search(r"\b(UNIQUE|IFUNC)\b",symbols) or
        "There are no relocations" not in relocs):
    raise SystemExit("native artifact has a loader/runtime feature it does not support")
# Scan all executable sections, not just the conventional .text output.
# A segment-relative instruction need not have PT_TLS or any relocations.
instructions=subprocess.check_output(["objdump","-d","-w","--no-show-raw-insn",elf],text=True)
for line in instructions.splitlines():
    match=re.match(r"^\s*[0-9a-f]+:\s+([^#]+)",line)
    if match and re.search(r"\b(?:syscall|sysenter|sysretq?|sysexitq?|rdfsbase|rdgsbase|wrfsbase|wrgsbase)\b|%[fg]s\b",match[1].split("<",1)[0]):
        raise SystemExit("native artifact has unsupported instruction: "+line.strip())
subprocess.run(["elfedit","--input-mach","x86_64","--input-type","exec",
                "--output-osabi","none",elf],check=True)
