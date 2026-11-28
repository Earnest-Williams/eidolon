import argparse
from pathlib import Path
import tempfile
import signal
import subprocess
import sys
import time
parser = argparse.ArgumentParser(description="Exercise interruption and log invalidation in the package gate.")
parser.add_argument("--machine", required=True)
parser.add_argument("--build-dir", required=True)
args = parser.parse_args()
with tempfile.TemporaryDirectory(prefix="eid59-resume-") as directory:
    state = Path(directory)
    base = [sys.executable, "tools/check_native_package_gate.py", "--machine", args.machine,
            "--build-dir", args.build_dir, "--state-dir", str(state)]
    with subprocess.Popen(base+["--stage","handoff-512","--stage","handoff-4096"],
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as p:
        for line in p.stdout:
            print(line.rstrip(), flush=True)
            if line.strip() == "RUN handoff-4096":
                time.sleep(.25)
                p.send_signal(signal.SIGTERM)
        assert p.wait(timeout=15)==130
    assert (state/"handoff-512.pass.json").is_file()
    assert not (state/"handoff-4096.pass.json").exists()
    print("Interruption witnessed after a completed stage and before next receipt",flush=True)
    subprocess.run(base, check=True)
    print("Checking receipt reuse on another invocation",flush=True)
    again=subprocess.check_output(base,text=True)
    print(again,end="")
    assert again.count("REUSE ")==9 and "RUN " not in again
    print("Corrupting one test log to verify only that stage is repeated",flush=True)
    with (state/"handoff-4096.log").open("a") as f:
        f.write("changed after receipt\n")
    again=subprocess.check_output(base+["--stage","handoff-512","--stage","handoff-4096"],text=True)
    print(again,end="")
    assert "REUSE handoff-512" in again and "RUN handoff-4096" in again and "PASS handoff-4096:" in again
    print("Resume, interrupted-stage rerun, and stale log invalidation PASS",flush=True)
